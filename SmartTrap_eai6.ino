/*
 * ============================================================================
 * SMARTTRAP FIRMWARE v2.0 (BLE-NATIVE — NO BUTTON, NO LCD)
 * ============================================================================
 *
 * Copyright (c) 2024-2026 Penn State University / CSIR-CRI Ghana
 * Licensed under CC BY-NC-SA 4.0
 * https://creativecommons.org/licenses/by-nc-sa/4.0/
 *
 * Attribution required. Non-commercial use only.
 *
 * ============================================================================
 *
 * CHANGELOG v2.0 (mobile-app / button-less / screen-less):
 * ────────────────────────────────────────────────────────
 * [REMOVED] Physical BUTTON (D3/GPIO4) — all interaction is over BLE now.
 * [REMOVED] 16x2 I2C LCD — status is delivered to the phone app over BLE.
 *           (The DS3231 RTC still shares the I2C bus on D4/D5.)
 * [NEW] BLE re-added using the NimBLE-Arduino stack (h2zero). NimBLE uses far
 *       less RAM than Bluedroid, which is what lets BLE coexist with the
 *       camera (BLE was cut in v1.5 for exactly this RAM reason). The phone
 *       app is now the "human interface" that replaces the button + LCD.
 * [NEW] Live BLE pushes: EVENT: on each detection, BEAM: on beam health change.
 * [NEW] BLE command set: STATUS/DIAG/DETECTIONS/PING (open) and
 *       LIST/CD/GET/DELETE/RESET/SETTIME/WIFI/USB (bonded link).
 * [NEW] SETTIME writes the RTC (the app sets the clock — no more SetRTC sketch
 *       needed for routine time-setting). SetRTC/SetRTC.ino is kept as the
 *       bench fallback: SETTIME needs a bonded BLE link, and it can't tell you
 *       whether a failure means the DS3231 is missing or just unset. SetRTC
 *       probes the bus and prints that. See its header.
 * [NEW] On-demand WiFi SoftAP + tiny HTTP server for FAST bulk image download
 *       (a 10-frame JPEG burst is painfully slow over BLE). Raised by WIFI:ON,
 *       torn down by WIFI:OFF, off by default to save power.
 * [CHANGE] Deep-sleep wake is now RTC-timer only (no button ext0 wake).
 * [CHANGE] USB Mass Storage is started on the BLE `USB` command instead of the
 *          boot-time button press.
 *
 * The protocol is specified in docs/SmartTrap_v2.0_BLE_Protocol.md — keep the
 * firmware and that document in sync.
 *
 * ── LIBRARY REQUIRED ──────────────────────────────────────────────────────
 *   NimBLE-Arduino  (Library Manager → "NimBLE-Arduino" by h2zero, v1.4.x)
 *   Do NOT also enable the classic Bluedroid BLE — NimBLE replaces it.
 *
 * ── Pin Configuration (v2.0) ──────────────────────────────────────────────
 *   D0 (GPIO1)  = IR LED pair #2 (LEDs #3+#4 via 100Ω each, 38kHz PWM)
 *   D3 (GPIO4)  = FREE (was Button — removed)
 *   D4 (GPIO5)  = I2C SDA (RTC only; LCD removed)
 *   D5 (GPIO6)  = I2C SCL (RTC only; LCD removed)
 *   D6 (GPIO43) = IR LED pair #1 (LEDs #1+#2 via 100Ω each, 38kHz PWM)
 *   D7 (GPIO44) = IR Receivers x4 (all OUT in parallel, INPUT_PULLUP)
 *   Camera / Mic / SD via Sense-board B2B connector (unchanged).
 * ============================================================================
 */

#include "esp_camera.h"
#include "esp_sleep.h"
#include "driver/i2s_pdm.h"
#include "FS.h"
#include "SD_MMC.h"
#include "USB.h"
#include "USBMSC.h"
#include <Wire.h>
#include <RTClib.h>
#include <Preferences.h>   // NVS-backed runtime settings (see `cfg`)
// NOTE: the debug-LCD include lives with the DEBUG_LCD #define further down, not
// here — it has to come *after* the define or the #if evaluates 0 and silently
// skips the include.

// BLE (NimBLE) + WiFi
#include <NimBLEDevice.h>

// ── NimBLE version requirement ────────────────────────────────────────────────
// The BLE code below targets the NimBLE-Arduino 2.x API, and >= 2.3.8 specifically.
//
// Why not 1.4.x (which this firmware originally used): NimBLE 1.4.x CRASHES inside
// NimBLEDevice::init() on ESP32 Arduino core >= 3.3.7 — the device boot-loops in
// esp_bt_controller_init before setup() ever finishes. No BLE, no detection, and
// no clue why. NimBLE fixed it in 2.3.8 ("Crash on init with esp32 devices with
// Arduino core 3.3.7 and later"); 1.4.x is end-of-life and never got the fix.
// Verified on hardware (XIAO ESP32S3 Sense, core 3.3.10): a sketch containing
// nothing but NimBLEDevice::init() boot-loops on 1.4.3 and runs clean on 2.5.0.
// It is not a RAM problem — 215 KB of internal heap was free at the crash.
//
// NIMBLE_CPP_VERSION* come from NimBLECppVersion.h, which only 2.x ships and only
// 2.x's NimBLEDevice.h includes — so "not defined" means a 1.x install. (Do NOT
// guard on NIMBLE_VERSION_MAJOR: no released version defines it, so it silently
// never fires.) See docs/SmartTrap_v2.0_Audit.md F20.
#if !defined(NIMBLE_CPP_VERSION_MAJOR)
#  error "NimBLE-Arduino 1.x detected. This firmware requires NimBLE-Arduino >= 2.3.8 — 1.4.x boot-loops on ESP32 core >= 3.3.7. In Library Manager, update NimBLE-Arduino to 2.3.8 or later."
#elif NIMBLE_CPP_VERSION < NIMBLE_CPP_VERSION_VAL(2, 3, 8)
#  error "NimBLE-Arduino >= 2.3.8 required: earlier versions crash on init with ESP32 core >= 3.3.7. Update NimBLE-Arduino in Library Manager."
#endif

#include <WiFi.h>
#include <WebServer.h>

// ============================================================================
// PIN CONFIGURATION
// ============================================================================

// ── IR Detection (4-beam, dual-pin) ──────────────────────────────────────────
// Two independent beam groups, so a detection can say WHICH beams broke.
//   group A: LEDs #1+#2 on D6  ->  receivers #1+#2 wired-OR onto D7
//   group B: LEDs #3+#4 on D0  ->  receivers #3+#4 wired-OR onto D1
#define IR_LED_PIN_1       43   // D6 — group A LEDs (38kHz PWM)
#define IR_LED_PIN_2        1   // D0 — group B LEDs (38kHz PWM)
#define IR_RECEIVER_PIN_A  44   // D7 — group A receivers (parallel)
#define IR_RECEIVER_PIN_B   2   // D1 — group B receivers (parallel)
//
// NOT D8. On the XIAO ESP32S3 D8 = GPIO7 = SD_MMC_CLK (below) — the Sense board's
// microSD lives on D8/D9/D10. A receiver there costs the card, and with it every
// image and the CSV this feature exists to write.
// NOT D2 either: D2 = GPIO3, an ESP32-S3 strapping pin (JTAG select) sampled at
// reset. A receiver holding it low at boot is an intermittent nobody would find.
// D1 = GPIO2 has no strapping role. D3 = GPIO4 is the other safe spare.

// ── I2C Bus (RTC, + optional debug LCD) ──────────────────────────────────────
#define I2C_SDA             5   // D4 — RTC (+ LCD if DEBUG_LCD)
#define I2C_SCL             6   // D5 — RTC (+ LCD if DEBUG_LCD)

// ── Debug LCD (v2.0 removed the LCD from the product; this is a BENCH AID) ───
// v2.0's interface is the phone. But during bench work there is often no phone
// paired and no serial monitor attached, and the trap is then completely opaque:
// no way to tell "booted and advertising" from "boot-looping" without a laptop.
// This puts that on the 16x2 the hardware still carries.
//
// Set DEBUG_LCD 0 for field builds — it is not part of the v2.0 product, and the
// power table in README.md assumes no backlight.
#define DEBUG_LCD           1
#define DEBUG_LCD_ADDR      0x27   // PCF8574 backpack; probed at boot, 0x3F also tried

#if DEBUG_LCD
#include <LiquidCrystal_I2C.h>     // must follow the #define above, not sit with the other includes
#endif

// ── SD Card (internal, via Sense Board B2B) ──────────────────────────────────
#define SD_MMC_CLK          7
#define SD_MMC_CMD          9
#define SD_MMC_D0_PIN       8

// ── Camera (internal, via Sense Board B2B) ───────────────────────────────────
#define PWDN_GPIO_NUM      -1
#define RESET_GPIO_NUM     -1
#define XCLK_GPIO_NUM      10
#define SIOD_GPIO_NUM      40
#define SIOC_GPIO_NUM      39
#define Y9_GPIO_NUM        48
#define Y8_GPIO_NUM        11
#define Y7_GPIO_NUM        12
#define Y6_GPIO_NUM        14
#define Y5_GPIO_NUM        16
#define Y4_GPIO_NUM        18
#define Y3_GPIO_NUM        17
#define Y2_GPIO_NUM        15
#define VSYNC_GPIO_NUM     38
#define HREF_GPIO_NUM      47
#define PCLK_GPIO_NUM      13

// ============================================================================
// CONFIGURATION
// ============================================================================

// ── Runtime settings, editable from the app ──────────────────────────────────
// These are FIRST-BOOT DEFAULTS. The live values live in `cfg` (below), are held
// in NVS, and are what the code must read. Changing a #define here only affects a
// trap that has never been configured.
#define DEFAULT_DEVICE_NAME "SmartTrap_001"
#define DEFAULT_BURST_COUNT 10
// 21 = the ~10.3s burst (10 frames x 1000ms + 300ms warmup) + ~10s of real idle
// listening. The cooldown is timed from DETECTION and the burst sits inside it, so
// "10s of quiet after the capture" is 21 here, not 10 — a 10 would expire before the
// burst even ended and suppress nothing at all.
#define DEFAULT_COOLDOWN_S  21
#define DEFAULT_PASSKEY     123456

// Bounds. Rejected outright rather than clamped, so a typo can't quietly become a
// different setting than the one you asked for.
#define CFG_BURST_MIN       1
#define CFG_BURST_MAX       60      // 60 frames = a ~60s burst; see the note in cfgApplyCooldownFloor
#define CFG_COOLDOWN_MIN_S  1
#define CFG_COOLDOWN_MAX_S  3600
#define CFG_NAME_MAX        20      // must fit the 31-byte scan response alongside its header

#define FIRMWARE_VERSION    "2.0"

// ── BLE ──────────────────────────────────────────────────────────────────────
#define BLE_SERVICE_UUID    "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
#define BLE_NOTIFY_UUID     "beb5483e-36e1-4688-b7f5-ea07361b26a8"  // device → phone
#define BLE_CMD_UUID        "beb5483e-36e1-4688-b7f5-ea07361b26a9"  // phone → device
#define REQUIRE_AUTH        true        // gate data commands behind an encrypted link
#define AUTH_PASSWORD       "smart2025" // legacy plaintext fallback (old web client)

// ── WiFi (on-demand image download) ──────────────────────────────────────────
#define WIFI_AP_PASSWORD    "trap12345"  // >= 8 chars for WPA2
#define ENABLE_WIFI         true

// ── IR Detection ─────────────────────────────────────────────────────────────
#define IR_PWM_FREQUENCY    38000
#define IR_PWM_DUTY         128
#define IR_PWM_RESOLUTION   8
#define IR_DEBOUNCE_MS      150
#define BEAM_BLOCKED_WARN_MS   30000
#define BEAM_HEALTH_CHECK_MS   5000
#define IR_BEAM_BROKEN_STATE   LOW

// After the first beam fires, how long to keep listening before recording, so the
// OTHER beam gets a chance to report. A moth crosses two beams milliseconds apart,
// not simultaneously — and recordEvent() disables the interrupt the moment it
// starts, so without this window the second beam could never be seen and every
// detection would log as single-beam. That would make the new column a very
// convincing lie. Costs this much latency on every detection.
#define IR_COINCIDENCE_MS      200

// ── Detections CSV ───────────────────────────────────────────────────────────
// `beams` records WHICH group broke: AB (both), A, or B. Bump the header whenever
// the columns change — migrateDetectionsCsv() compares against it and rotates.
#define DETECTIONS_CSV      "/logs/detections.csv"
#define DETECTIONS_CSV_HDR  "timestamp,detection_num,event_dir,burst_timestamp,frames,audio_file,beams"

// ── Scheduled Daily Photo ────────────────────────────────────────────────────
#define DAILY_PHOTO_HOUR    8
#define DAILY_PHOTO_HOUR_2  -1

// ── Recording (on IR detection) ──────────────────────────────────────────────
// Frame count is runtime now — cfg.burstCount. The interval stays compile-time:
// exposing it as well would let the app change burst DURATION by two different
// routes, and the cooldown floor below has to be re-derived on every such change.
// One knob for duration is enough until there's a reason for two.
#define JPEG_BURST_INTERVAL_MS  1000
#define BURST_WARMUP_MS         300     // the warmup frame + settle before frame 1
#define AUDIO_SAMPLE_RATE    16000
#define AUDIO_BITS           16

// Blind time after a moth = cfg.cooldownS, measured from the moment of DETECTION.
// The burst runs with the IR interrupt disabled and sits INSIDE that window, so the
// trap is idle for roughly (cooldown - burst) once the burst finishes.
//
// Was 60s and timed from the END of the burst — stacking ~11s of recording on top of
// the full 60 for ~71s blind per moth, invisible from the app.
//
// The cooldown MUST exceed the burst duration or the window expires before the burst
// ends and the cooldown stops doing anything at all. Now that both are user-editable,
// that is no longer a comment for a maintainer to respect — it is a rule the firmware
// has to enforce. See cfgCooldownFloorS() / cfgApplyCooldownFloor().
#define RECORDING_DURATION_MS(frames)  ((frames) * JPEG_BURST_INTERVAL_MS + BURST_WARMUP_MS)

// ── USB mass-storage offload (F8) ────────────────────────────────────────────
// USB MSC is EXCLUSIVE: while the host holds the card, the trap must not write to
// it. The host writes RAW SECTORS and bypasses FATFS entirely, so both sides cache
// FAT and directory state independently — a burst mid-copy cross-links clusters or
// leaves the card unmountable. Detection therefore STOPS for the duration.
//
// Which means MSC needs a way OUT, or plugging in a cable turns a trap into a brick
// until somebody drives back out to power-cycle it. Two exits, both automatic:
//   - host ejects       -> reboot into detection mode (the clean path)
//   - host goes idle    -> reboot anyway (covers a yanked cable, a crashed laptop,
//                          or an operator who simply walked away)
// Idle means no READ10/WRITE10 at all; a real copy keeps the card busy continuously,
// so this cannot fire mid-transfer.
#define USB_MSC_IDLE_TIMEOUT_MS  300000   // 5 min with no host I/O

// ── Power Saving ─────────────────────────────────────────────────────────────
#define ENABLE_SCHEDULED_SLEEP  false
#define ACTIVE_START_HOUR       20
#define ACTIVE_END_HOUR         6
#define SLEEP_CHECK_INTERVAL    300000
#define WAKE_CHECK_INTERVAL     1800000
#define STARTUP_GRACE_PERIOD    30000
#define USB_MSC_ENABLED         true

// ============================================================================
// OBJECTS
// ============================================================================

RTC_DS3231 rtc;
i2s_chan_handle_t mic_handle = NULL;

#if DEBUG_LCD
LiquidCrystal_I2C lcd(DEBUG_LCD_ADDR, 16, 2);
bool lcdOK = false;
#endif

// ============================================================================
// STATE VARIABLES
// ============================================================================

bool rtcOK = false;
bool cameraOK = false, micOK = false, sdOK = false;

volatile bool irTriggered = false;          // either group fired — drives loop()
volatile unsigned long lastIRTime = 0;
// Which group fired, latched per detection and cleared when the event is recorded.
// Both ISRs write these; loop() reads and clears them inside the coincidence window.
volatile bool irTriggeredA = false;
volatile bool irTriggeredB = false;
// Debounce is per group: the two beams are independent sensors, and sharing one
// timestamp would let a break on A swallow a genuine break on B 10ms later —
// silently turning a both-beams event into a single-beam one.
volatile unsigned long lastIRTimeA = 0;
volatile unsigned long lastIRTimeB = 0;
volatile unsigned long lastDetectionTime = 0;
// volatile because irBeamBreakISR() reads this to enforce the post-detection
// cooldown, while loop() and cmdReset() write it. cmdReset() is the live race:
// unlike the recording path (which brackets its writes with irInterruptDisable/
// Enable), it clears the flag with the interrupt armed. Without volatile the
// compiler is free to sink the store past the volatile lastDetectionTime write
// next to it, letting the ISR observe hasDetected=true against a stale timestamp
// and fire a detection during cooldown.
volatile bool hasDetected = false;
volatile unsigned long irTransitionCount = 0;
volatile bool isRecording = false;

bool irPWMActive = false;

unsigned long beamBlockedSince = 0;
unsigned long lastBeamHealthCheck = 0;
bool beamBlockedWarning = false;

unsigned long detectionCount = 0;

// ── Runtime settings (NVS-backed, editable from the app) ─────────────────────
// Read these, never the DEFAULT_* defines. cooldownS is stored in SECONDS because
// that is the unit the operator thinks in and the unit the protocol speaks; the ISR
// converts once, at the comparison.
Preferences prefs;
struct TrapConfig {
    int    burstCount;      // frames per detection
    int    cooldownS;       // post-detection blind window, from the moment of detection
    String name;            // BLE advertised name + WiFi SoftAP SSID
    int    passkey;         // 6-digit BLE pairing passkey
    // Per-group kill switches. A dead LED or failing receiver chatters and buries the
    // real count in junk; this is the way to silence it from the app without driving
    // out to the trap. At least one group must stay on — see cmdSet.
    bool   beamA;           // group A: LEDs D6 -> receivers D7
    bool   beamB;           // group B: LEDs D0 -> receivers D1
} cfg = { DEFAULT_BURST_COUNT, DEFAULT_COOLDOWN_S, DEFAULT_DEVICE_NAME, DEFAULT_PASSKEY, true, true };

// What the ISR actually compares against. cfg.cooldownS is the operator's value, in
// the unit they think in; this is the derived one, mirrored on every config change.
// It exists because the ISR must not reach into `cfg` — that struct holds a String,
// so it can't be volatile, and F14 is precisely the bug where the ISR reads a
// non-volatile value its neighbours got a barrier for. 32-bit, so the read is atomic.
volatile unsigned long cooldownWindowMs = (unsigned long)DEFAULT_COOLDOWN_S * 1000UL;

// Smallest cooldown that still means anything for a given burst: the burst itself
// plus a margin, so there is a real idle gap rather than the window expiring inside
// the capture. 4s is arbitrary but non-zero on purpose — a cooldown that ends the
// instant the burst does would re-arm mid-shutter-settle.
int cfgCooldownFloorS(int burstCount) {
    return (RECORDING_DURATION_MS(burstCount) + 999) / 1000 + 4;
}

// The rule that used to be a comment. Returns true if it had to move the cooldown,
// so callers can tell the operator rather than silently rewriting their setting.
bool cfgApplyCooldownFloor() {
    int floorS = cfgCooldownFloorS(cfg.burstCount);
    if (cfg.cooldownS < floorS) { cfg.cooldownS = floorS; return true; }
    return false;
}

// Call after ANY change to cfg.cooldownS. Single writer (loop task), and the ISR
// only ever reads — so no lock is needed, but the mirror must never be forgotten.
void cfgSyncDerived() {
    cooldownWindowMs = (unsigned long)cfg.cooldownS * 1000UL;
}

struct SensorData {
    String timestamp;
} sensors;

bool isActiveHours = true;
unsigned long lastSleepCheck = 0;

int lastPhotoDayTaken  = -1;
int lastPhotoHourTaken = -1;

USBMSC msc;
bool usbMscMode = false;
// Written from the TinyUSB task, read from loop() — volatile, and 32-bit so the
// read is atomic on this core.
volatile unsigned long lastMscActivity = 0;
// Set from the MSC callback, acted on in loop(): ESP.restart() from inside a USB
// callback would tear down the stack that is currently calling us.
volatile bool mscEjected = false;

SemaphoreHandle_t sdMutex = NULL;

// ── BLE state ────────────────────────────────────────────────────────────────
NimBLEServer*         bleServer   = nullptr;
NimBLECharacteristic* bleNotifyCh = nullptr;
volatile bool bleConnected = false;
volatile bool bleEncrypted = false;   // link is bonded/encrypted
bool          legacyAuthed = false;   // AUTH:password fallback
volatile uint16_t bleMTU   = 23;      // negotiated ATT MTU (default until exchange)

// Command queue (BLE callback -> loop()). Small ring buffer, critical-section guarded.
#define CMD_QUEUE_LEN 8
String   cmdQueue[CMD_QUEUE_LEN];
volatile int cmdHead = 0, cmdTail = 0;
portMUX_TYPE cmdMux = portMUX_INITIALIZER_UNLOCKED;

// File-download cancel flag (set by GETCANCEL, read by the GET streamer)
volatile bool getCancel = false;

// Working directory for the file browser
String currentDir = "/";

// ── WiFi state ───────────────────────────────────────────────────────────────
WebServer httpServer(80);
bool wifiUp = false;

// Defined below with the ISR, but the LCD status screen (further down) reads it —
// declare it here rather than leaning on Arduino's auto-prototype generation.
unsigned long cooldownRemainingS();

// ============================================================================
// DEBUG LCD — bench visibility (see DEBUG_LCD at the top)
// ============================================================================
// Deliberately dumb: no state machine, no scheduler, no refresh logic beyond a
// 1 Hz tick from loop(). Four calls:
//   dbgLcdInit()          probe + init; safe to call with no LCD attached
//   dbgLcd(l1, l2)        overwrite both lines (boot/one-shot messages)
//   dbgLcdLine2(s)        overwrite line 2 only (burst progress)
//   dbgLcdStatus()        the standing status screen
// Every entry point no-ops when the display isn't found, so a trap with the LCD
// unplugged behaves exactly as it does now. Compiled out entirely at DEBUG_LCD 0.

#if DEBUG_LCD
void dbgLcdInit() {
    // Probe both common backpack addresses rather than trusting the #define —
    // these modules ship as either 0x27 or 0x3F, and writing to an address that
    // isn't there just silently does nothing, which is worse than looking.
    for (uint8_t addr : {(uint8_t)DEBUG_LCD_ADDR, (uint8_t)0x3F}) {
        Wire.beginTransmission(addr);
        if (Wire.endTransmission() == 0) {
            lcd = LiquidCrystal_I2C(addr, 16, 2);
            lcd.init();
            lcd.backlight();
            lcdOK = true;
            Serial.printf("[LCD] debug display OK at 0x%02X\n", addr);
            return;
        }
    }
    Serial.println("[LCD] no display found — debug LCD disabled (harmless)");
}

void dbgLcd(const String& l1, const String& l2) {
    if (!lcdOK) return;
    lcd.clear();
    lcd.setCursor(0, 0); lcd.print(l1.substring(0, 16));
    lcd.setCursor(0, 1); lcd.print(l2.substring(0, 16));
}

// Overwrite line 2 only. captureJPEGBurst() blocks loop() for ~11s, so the 1 Hz
// status tick is not running during a burst — the burst has to draw its own
// progress or the display just freezes on the frame before it.
void dbgLcdLine2(const String& s) {
    if (!lcdOK) return;
    char b[17];
    snprintf(b, sizeof(b), "%-16s", s.substring(0, 16).c_str());
    lcd.setCursor(0, 1);
    lcd.print(b);
}

// Standing status screen.
//   line 1: clock, or why we haven't got one
//   line 2: detections / state / BLE — what you actually want when you glance at it
void dbgLcdStatus() {
    if (!lcdOK) return;
    char l1[20], l2[20];

    if (rtcOK) {
        DateTime n = rtc.now();
        snprintf(l1, sizeof(l1), "%02d/%02d %02d:%02d:%02d   ",
                 n.month(), n.day(), n.hour(), n.minute(), n.second());
    } else {
        // F19: !rtcOK means the time is untrustworthy — not necessarily that the
        // chip is missing. Say that, rather than showing a confident 2000-01-01.
        snprintf(l1, sizeof(l1), "NO CLOCK-SETTIME");
    }

    // 16 columns, no room for everything. The middle field earns its place by
    // priority: a live cooldown beats the beam state, because "why isn't it
    // counting?" is the question this display exists to answer. Beam state shows
    // when there's nothing more urgent — which is exactly when it matters.
    //   D:65  C:12 PAIR
    //   D:65  BLK  adv
    char state[8];
    unsigned long cool = cooldownRemainingS();
    if (usbMscMode)           snprintf(state, sizeof(state), "USB ");   // F8: not detecting
    else if (isRecording)     snprintf(state, sizeof(state), "REC ");
    else if (cool > 0)        snprintf(state, sizeof(state), "C:%-2lu", cool);
    else if (beamBlockedWarning) snprintf(state, sizeof(state), "BLK ");
    else                      snprintf(state, sizeof(state), "OK  ");

    snprintf(l2, sizeof(l2), "D:%-4lu %-4s %-4s",
             detectionCount,
             state,
             bleConnected ? (bleEncrypted ? "PAIR" : "CONN") : "adv");

    // Overwrite in place instead of clear() — clear() makes the display visibly
    // flicker at 1 Hz and costs an extra I2C round trip on a bus shared with the RTC.
    lcd.setCursor(0, 0); lcd.print(l1);
    lcd.setCursor(0, 1); lcd.print(l2);
}
#else
inline void dbgLcdInit() {}
inline void dbgLcd(const String&, const String&) {}
inline void dbgLcdLine2(const String&) {}
inline void dbgLcdStatus() {}
#endif

// ============================================================================
// FORWARD DECLARATIONS
// ============================================================================

void initComponents();
void initCamera();
void initMicrophone();
void initSDCard();
void migrateDetectionsCsv();
void restoreDetectionCount();
void recordEvent(bool beamA, bool beamB);
int  captureJPEGBurst(String eventDir, String timestamp);
void logDetection(String eventDir, String timestamp, String audioPath, int framesCaptured, const String& beams);
void logBeamWarning(String event);
void checkBeamHealth();
void checkAndTakeDailyPhoto();
void logDailyPhoto(String path, DateTime now);
bool irBeamBrokenNow();
void irLedOn();
void irLedOff();
void irInterruptEnable();
void irInterruptDisable();
String getTimestamp();
String getDatePath();
void createDirectory(String path);
bool isWithinActiveHours();
int  getMinutesUntilActive();
void prepareSleep();
void enterDeepSleep(int sleepMinutes);
void wakeUp();
void checkScheduleAndSleep();
void setActiveMode(bool active);
bool startUSBMassStorage();

// BLE
void initBLE();
void bleSend(const String& line);
void bleQueueCommand(const String& cmd);
void processBLECommands();
void handleCommand(const String& cmd);
bool isAuthed();
void cmdStatus();
void cmdDiag();
void cmdList(const String& path);
void cmdCd(const String& dir);
void cmdGet(const String& name);
void cmdDelete(const String& name);
void cmdReset();
void cmdSetTime(const String& iso);
void cmdConfig();
void cmdSet(const String& body);
String joinPath(const String& base, const String& leaf);
bool removePathRecursive(const String& path);

// WiFi
void wifiStart();
void wifiStop();
void httpHandleList();
void httpHandleFile();
void httpHandleEvents();

// ============================================================================
// RUNTIME SETTINGS (NVS)
// ============================================================================

void cfgLoad() {
    prefs.begin("smarttrap", true);              // read-only
    cfg.burstCount = prefs.getInt("burst", DEFAULT_BURST_COUNT);
    cfg.cooldownS  = prefs.getInt("cool", DEFAULT_COOLDOWN_S);
    cfg.name       = prefs.getString("name", DEFAULT_DEVICE_NAME);
    cfg.passkey    = prefs.getInt("passkey", DEFAULT_PASSKEY);
    cfg.beamA      = prefs.getBool("beamA", true);
    cfg.beamB      = prefs.getBool("beamB", true);
    prefs.end();
    cfgSyncDerived();

    // Re-validate on the way in. NVS survives firmware changes, so a value that was
    // legal under an older build (or a flash that got scribbled on) can arrive here
    // out of range. Refusing to trust our own storage is cheaper than a trap that
    // boots with burstCount = 0 and never records anything.
    if (cfg.burstCount < CFG_BURST_MIN || cfg.burstCount > CFG_BURST_MAX) cfg.burstCount = DEFAULT_BURST_COUNT;
    if (cfg.cooldownS < CFG_COOLDOWN_MIN_S || cfg.cooldownS > CFG_COOLDOWN_MAX_S) cfg.cooldownS = DEFAULT_COOLDOWN_S;
    if (cfg.name.length() == 0 || cfg.name.length() > CFG_NAME_MAX) cfg.name = DEFAULT_DEVICE_NAME;
    if (cfg.passkey < 0 || cfg.passkey > 999999) cfg.passkey = DEFAULT_PASSKEY;
    // A trap with both groups off is deaf and says nothing about it. Never boot that way.
    if (!cfg.beamA && !cfg.beamB) { cfg.beamA = cfg.beamB = true; Serial.println("[CFG] both beam groups were off — re-enabling both"); }

    if (cfgApplyCooldownFloor()) {
        Serial.printf("[CFG] cooldown raised to %ds to cover a %d-frame burst\n",
                      cfg.cooldownS, cfg.burstCount);
    }
    cfgSyncDerived();
    Serial.printf("[CFG] name=%s burst=%d cool=%ds passkey=%06d beams=%s%s\n",
                  cfg.name.c_str(), cfg.burstCount, cfg.cooldownS, cfg.passkey,
                  cfg.beamA ? "A" : "-", cfg.beamB ? "B" : "-");
}

void cfgSave() {
    prefs.begin("smarttrap", false);             // read-write
    prefs.putInt("burst", cfg.burstCount);
    prefs.putInt("cool", cfg.cooldownS);
    prefs.putString("name", cfg.name);
    prefs.putInt("passkey", cfg.passkey);
    prefs.putBool("beamA", cfg.beamA);
    prefs.putBool("beamB", cfg.beamB);
    prefs.end();
}

// Seconds remaining in the post-detection cooldown; 0 when not cooling down.
// One definition shared by the ISR's gate, the LCD, STATUS and the heartbeat, so
// they cannot disagree about whether the trap is blind. Rounds up: reporting "0s"
// while the ISR is still rejecting breaks is exactly the confusion this fixes.
unsigned long cooldownRemainingS() {
    if (!hasDetected) return 0;
    unsigned long window = cooldownWindowMs;
    unsigned long elapsed = millis() - lastDetectionTime;
    if (elapsed >= window) return 0;
    return (window - elapsed + 999) / 1000;
}

// ============================================================================
// IR BEAM-BREAK ISR (debounce + cooldown)
// ============================================================================

// One body, two instances. Kept as a single inlined helper so the two beams cannot
// drift apart in their debounce or cooldown behaviour — if they did, "both fired"
// would start meaning something different for A than for B.
// "Is a beam broken right now?" — either group counts. Health, DIAG and the
// heartbeat all ask this, and all of them mean "is anything obstructed", not
// "is group A obstructed".
bool irBeamBrokenNow() {
    // Only enabled groups count. A group is usually disabled BECAUSE it is stuck
    // reporting "broken" — letting it keep driving beam health would leave the app
    // showing BEAM:BLOCKED forever and defeat the point of the switch.
    if (cfg.beamA && digitalRead(IR_RECEIVER_PIN_A) == IR_BEAM_BROKEN_STATE) return true;
    if (cfg.beamB && digitalRead(IR_RECEIVER_PIN_B) == IR_BEAM_BROKEN_STATE) return true;
    return false;
}

static inline void IRAM_ATTR irBeamBreak(volatile unsigned long& lastForThisBeam,
                                         volatile bool& triggeredForThisBeam) {
    unsigned long now = millis();
    if (now - lastForThisBeam < IR_DEBOUNCE_MS) return;
    if (hasDetected && now - lastDetectionTime < cooldownWindowMs) return;
    lastForThisBeam = now;
    triggeredForThisBeam = true;
    irTriggered = true;          // "something fired" — what loop() waits on
    lastIRTime = now;
    irTransitionCount++;
}

void IRAM_ATTR irBeamBreakISR_A() { irBeamBreak(lastIRTimeA, irTriggeredA); }
void IRAM_ATTR irBeamBreakISR_B() { irBeamBreak(lastIRTimeB, irTriggeredB); }

// ============================================================================
// IR LED PWM CONTROL (DUAL PIN — D6 + D0)
// ============================================================================

void irLedOn() {
    // A disabled group's LEDs stay dark. If the emitter is the fault, leaving it lit
    // keeps feeding whatever is misbehaving — and it is wasted current besides.
    if (cfg.beamA) {
        ledcAttach(IR_LED_PIN_1, IR_PWM_FREQUENCY, IR_PWM_RESOLUTION);
        ledcWrite(IR_LED_PIN_1, IR_PWM_DUTY);
    }
    if (cfg.beamB) {
        ledcAttach(IR_LED_PIN_2, IR_PWM_FREQUENCY, IR_PWM_RESOLUTION);
        ledcWrite(IR_LED_PIN_2, IR_PWM_DUTY);
    }
    irPWMActive = true;
    Serial.printf("[IR] LEDs ON — %s%s, 38kHz PWM, duty=%d/255 (%.0f%%)\n",
        cfg.beamA ? "D6 " : "", cfg.beamB ? "D0" : "",
        IR_PWM_DUTY, (IR_PWM_DUTY / 255.0) * 100);
}

void irLedOff() {
    ledcDetach(IR_LED_PIN_1);
    ledcDetach(IR_LED_PIN_2);
    digitalWrite(IR_LED_PIN_1, LOW);
    digitalWrite(IR_LED_PIN_2, LOW);
    irPWMActive = false;
    Serial.println("[IR] LEDs OFF — D6 + D0");
}

// ============================================================================
// IR INTERRUPT MANAGEMENT
// ============================================================================

void irInterruptEnable() {
    // A disabled group gets no interrupt at all — that is what makes the switch
    // effective against a receiver chattering thousands of edges a minute.
    if (cfg.beamA) attachInterrupt(digitalPinToInterrupt(IR_RECEIVER_PIN_A), irBeamBreakISR_A, FALLING);
    if (cfg.beamB) attachInterrupt(digitalPinToInterrupt(IR_RECEIVER_PIN_B), irBeamBreakISR_B, FALLING);
    Serial.printf("[IR] Interrupts enabled (FALLING) — %s%s\n",
        cfg.beamA ? "group A on D7 " : "", cfg.beamB ? "group B on D1" : "");
}

void irInterruptDisable() {
    detachInterrupt(digitalPinToInterrupt(IR_RECEIVER_PIN_A));
    detachInterrupt(digitalPinToInterrupt(IR_RECEIVER_PIN_B));
    Serial.println("[IR] Interrupts disabled");
}

// ============================================================================
// BEAM HEALTH MONITORING
// ============================================================================

void checkBeamHealth() {
    if (millis() - lastBeamHealthCheck < BEAM_HEALTH_CHECK_MS) return;
    lastBeamHealthCheck = millis();

    bool beamBroken = irBeamBrokenNow();

    if (beamBroken) {
        if (beamBlockedSince == 0) {
            beamBlockedSince = millis();
        } else if (millis() - beamBlockedSince > BEAM_BLOCKED_WARN_MS) {
            if (!beamBlockedWarning) {
                beamBlockedWarning = true;
                Serial.println("[IR] WARNING: Beam blocked for >30s — check for obstruction!");
                bleSend("BEAM:BLOCKED");
                if (sdOK) logBeamWarning("BLOCKED");
            }
            beamBlockedSince = millis();
        }
    } else {
        if (beamBlockedWarning) {
            Serial.println("[IR] Beam restored — obstruction cleared");
            beamBlockedWarning = false;
            bleSend("BEAM:RESTORED");
            if (sdOK) logBeamWarning("RESTORED");
        }
        beamBlockedSince = 0;
    }
}

void logBeamWarning(String event) {
    if (!sdOK || usbMscMode) return;   // F8: never write under a mounted host
    String logPath = "/logs/beam_health.csv";
    bool newFile = !SD_MMC.exists(logPath);
    File logFile = SD_MMC.open(logPath, FILE_APPEND);
    if (logFile) {
        if (newFile) logFile.println("timestamp,event,ir_receiver_state");
        bool broken = irBeamBrokenNow();
        logFile.printf("%s,%s,%s\n", getTimestamp().c_str(), event.c_str(),
            broken ? "BROKEN" : "INTACT");
        logFile.close();
    }
}

// ============================================================================
// USB MASS STORAGE
// ============================================================================

// Runs on the TinyUSB task, NOT loop(). Touch nothing here that loop() also touches.
static int32_t onMscRead(uint32_t lba, uint32_t offset, void* buffer, uint32_t bufsize) {
    lastMscActivity = millis();     // the host is alive; hold off the idle reboot
    uint32_t sectorSize = SD_MMC.sectorSize();
    if (sectorSize == 0) return -1;
    // F12: an open/close of the FS root used to sit here, on EVERY READ10. It threw
    // away USB throughput, and — the reason it goes with F8 rather than after it —
    // it issued an FS operation from this task against the very filesystem loop()
    // was using. Raw sector access is the whole point of MSC; the probe proved
    // nothing and was itself part of the race.
    uint8_t* buf = (uint8_t*)buffer;
    for (uint32_t i = 0; i < bufsize / sectorSize; i++) {
        if (!SD_MMC.readRAW((uint8_t*)(buf + i * sectorSize), lba + i)) return -1;
    }
    return bufsize;
}

static int32_t onMscWrite(uint32_t lba, uint32_t offset, uint8_t* buffer, uint32_t bufsize) {
    lastMscActivity = millis();
    uint32_t sectorSize = SD_MMC.sectorSize();
    if (sectorSize == 0) return -1;
    for (uint32_t i = 0; i < bufsize / sectorSize; i++) {
        if (!SD_MMC.writeRAW((uint8_t*)(buffer + i * sectorSize), lba + i)) return -1;
    }
    return bufsize;
}

static bool onMscStartStop(uint8_t power_condition, bool start, bool load_eject) {
    lastMscActivity = millis();
    // The host's "eject" / "safely remove". It means the host has flushed its cache
    // and let go of the card — the one moment we know it is safe to take it back.
    if (load_eject && !start) {
        mscEjected = true;          // loop() reboots; restarting from here would
    }                               // pull the stack out from under this call
    return true;
}

bool startUSBMassStorage() {
    if (!sdOK) { Serial.println("[USB MSC] SD card not available"); return false; }
    if (usbMscMode) return true;                 // idempotent: a second USB is a no-op

    // ── F8: become exclusive BEFORE the host can touch a sector ──────────────
    // Order is the fix. Set the flag first so loop() starts nothing new, THEN
    // silence the beam, THEN drain anything already in flight. Reversed, a moth
    // arriving between the disable and the flag still gets a burst written under
    // the host's feet.
    usbMscMode = true;
    irInterruptDisable();
    irLedOff();

    // Belt and braces. Today this cannot spin: processBLECommands() (our caller)
    // and recordEvent() both run on the loop task, so isRecording is false here by
    // construction — that is the single-task invariant F9 relies on. It is written
    // out because F4 proposes moving the burst to its own task, and on that day this
    // becomes load-bearing rather than decorative. Bounded so a wedged flag can
    // never hang the command.
    unsigned long waitStart = millis();
    while (isRecording && millis() - waitStart < 15000) delay(10);
    if (isRecording) {
        Serial.println("[USB] *** recording did not finish — refusing MSC to protect the card ***");
        usbMscMode = false;
        irInterruptEnable();
        irLedOn();
        return false;
    }

    Serial.println("[USB] Detection STOPPED — the host owns the card until eject/idle");
    dbgLcd("USB DRIVE MODE", "NOT detecting");

    uint32_t sectorCount = SD_MMC.totalBytes() / SD_MMC.sectorSize();
    uint32_t sectorSize = SD_MMC.sectorSize();
    lastMscActivity = millis();
    mscEjected = false;
    msc.vendorID("SmartTrap");
    msc.productID("SD Card");
    msc.productRevision("1.0");
    msc.onRead(onMscRead);
    msc.onWrite(onMscWrite);
    msc.onStartStop(onMscStartStop);
    msc.mediaPresent(true);
    msc.begin(sectorCount, sectorSize);
    USB.begin();
    Serial.printf("[USB] Mass Storage started — auto-reboot on eject, or after %lus idle\n",
                  (unsigned long)(USB_MSC_IDLE_TIMEOUT_MS / 1000));
    return true;
}

// ============================================================================
// SETUP
// ============================================================================

void setup() {
    Serial.begin(115200);
    delay(2000);

    Serial.println();
    Serial.println("╔══════════════════════════════════════════╗");
    Serial.println("║     SMARTTRAP FIRMWARE v2.0              ║");
    Serial.println("║   BLE-native · no button · no LCD       ║");
    Serial.println("╚══════════════════════════════════════════╝");
    Serial.println();

    // Before initBLE(): the advertised name and the pairing passkey are baked in at
    // NimBLEDevice::init(), so loading settings after it would advertise the old name
    // and pair with the old passkey until the next reboot — the settings would look
    // saved and not be in effect.
    cfgLoad();

    wakeUp();
    initComponents();
    initBLE();

    pinMode(IR_RECEIVER_PIN_A, INPUT_PULLUP);
    pinMode(IR_RECEIVER_PIN_B, INPUT_PULLUP);

    if (isWithinActiveHours()) {
        irLedOn();
        irInterruptEnable();
        isActiveHours = true;
    } else {
        irLedOff();
        isActiveHours = false;
    }

    Serial.println();
    Serial.println("┌──────────────────────────────────────────┐");
    Serial.println("│           COMPONENT STATUS               │");
    Serial.println("├──────────────────────────────────────────┤");
    Serial.printf("│  RTC:         %s                         │\n", rtcOK ? "OK" : "FAIL");
    Serial.printf("│  Camera:      %s                         │\n", cameraOK ? "OK" : "FAIL");
    Serial.printf("│  Microphone:  %s                         │\n", micOK ? "OK" : "FAIL");
    Serial.printf("│  SD Card:     %s                         │\n", sdOK ? "OK" : "FAIL");
    Serial.printf("│  BLE:         advertising as %s\n", cfg.name.c_str());
    Serial.println("└──────────────────────────────────────────┘");

    if (isActiveHours) {
        delay(500);
        bool beamOK = !irBeamBrokenNow();
        if (!beamOK) {
            Serial.println("[IR] WARNING: Beam NOT detected at startup!");
        } else {
            Serial.println("[IR] Beam intact at startup — all 4 beams OK");
        }
    }

    if (sdOK) {
        createDirectory("/events");
        createDirectory("/logs");
        createDirectory("/daily");
    }

    Serial.println(">>> System ready. Connect with the SmartTrap app (BLE). <<<\n");
}

// ============================================================================
// COMPONENT INITIALIZATION
// ============================================================================

void initComponents() {
    Wire.begin(I2C_SDA, I2C_SCL);

    // LCD first, so it can narrate the rest of the boot. If the trap dies during
    // init (as it did for every build before the NimBLE 2.x port — see audit F20),
    // the last line left on the display names the step that killed it.
    dbgLcdInit();
    dbgLcd("SmartTrap v2.0", "booting...");

    // ── RTC init ─────────────────────────────────────────────────────────────
    // v2.0: the RTC can be set from the phone app (SETTIME). On boot we only
    // read it; if the clock looks invalid we keep running, but rtcOK stays false
    // so field timestamps aren't silently trusted until the user syncs.
    //
    // rtcOK means "the time is trustworthy" — NOT merely "the chip answered".
    // A dead coin cell leaves the DS3231 responding perfectly while reading
    // 2000-01-01, and treating that as OK filed every detection under a
    // fictional date while DIAG cheerfully reported rtc=OK, so nothing ever
    // told the operator to sync. The fallbacks downstream already handle
    // !rtcOK honestly: /events/unknown + millis() timestamps, "unknown" in
    // STATUS, no daily photo, and no sleeping on a schedule we can't read.
    // SETTIME clears the oscillator-stop flag, so syncing from the app is what
    // makes this true again — see cmdSetTime.
    Serial.print("[RTC] Initializing... ");
    if (rtc.begin()) {
        DateTime now = rtc.now();
        rtcOK = !rtc.lostPower() && now.year() >= 2024;
        Serial.printf("%s  %04d-%02d-%02d %02d:%02d:%02d\n",
            rtcOK ? "OK" : "INVALID",
            now.year(), now.month(), now.day(),
            now.hour(), now.minute(), now.second());
        if (!rtcOK) {
            Serial.println("[RTC] *** clock invalid/lostPower — DIAG will report rtc=FAIL and "
                           "timestamps fall back until the app sends SETTIME ***");
        }
    } else {
        Serial.println("FAIL — DS3231 not responding (SDA=5 SCL=6)");
    }

    dbgLcd("Booting...", rtcOK ? "RTC ok" : "RTC INVALID");
    initSDCard();
    dbgLcd("Booting...", sdOK ? "SD ok" : "SD FAIL");
    migrateDetectionsCsv();      // must precede the count — it moves rows into the base
    restoreDetectionCount();
    dbgLcd("Booting...", "camera...");
    initCamera();
    dbgLcd("Booting...", cameraOK ? "camera ok" : "camera FAIL");
    initMicrophone();
    dbgLcd("Booting...", "BLE init...");   // the step that used to never return
}

void initSDCard() {
    Serial.print("[SD] Initializing... ");
    if (sdMutex == NULL) sdMutex = xSemaphoreCreateMutex();
    SD_MMC.end();
    delay(100);
    SD_MMC.setPins(SD_MMC_CLK, SD_MMC_CMD, SD_MMC_D0_PIN);
    if (SD_MMC.begin("/sdcard", true) && SD_MMC.cardType() != CARD_NONE) {
        sdOK = true;
        Serial.printf("OK (%llu MB)\n", SD_MMC.totalBytes() / (1024 * 1024));
    } else Serial.println("FAIL");
}

// Rotate the log when its columns change. Called once at boot, before the count is
// restored.
//
// The alternative — appending 7-field rows under the old 6-field header — yields a
// CSV that pandas rejects outright, which is a poor way to discover a schema change
// six months of fieldwork later. Rewriting the file in place is worse: a season's
// log is megabytes, and a rewrite that dies halfway takes the data with it.
void migrateDetectionsCsv() {
    if (!sdOK || usbMscMode) return;
    if (!SD_MMC.exists(DETECTIONS_CSV)) return;

    File f = SD_MMC.open(DETECTIONS_CSV, FILE_READ);
    if (!f) return;
    String hdr = f.readStringUntil('\n');
    hdr.trim();
    if (hdr == DETECTIONS_CSV_HDR) { f.close(); return; }    // already current

    unsigned long rows = 0;
    while (f.available()) {
        String l = f.readStringUntil('\n');
        if (l.length() > 0) rows++;
    }
    f.close();

    String archive;
    for (int i = 1; ; i++) {
        archive = "/logs/detections_v" + String(i) + ".csv";
        if (!SD_MMC.exists(archive)) break;                  // never clobber an archive
    }
    if (!SD_MMC.rename(DETECTIONS_CSV, archive)) {
        Serial.println("[CSV] *** rename failed — leaving the log alone rather than mixing schemas ***");
        return;
    }

    // THE COUNT MUST SURVIVE THIS. detectionCount is derived from the CSV's line
    // count (F10), so a fresh file would restore as 0 and silently erase every
    // detection the trap has ever reported — the one number it exists to produce.
    // Carry the archived rows forward in NVS as a base.
    prefs.begin("smarttrap", false);
    unsigned long base = prefs.getULong("detbase", 0) + rows;
    prefs.putULong("detbase", base);
    prefs.end();

    Serial.printf("[CSV] schema changed: archived %lu rows to %s (count base now %lu)\n",
                  rows, archive.c_str(), base);
}

void restoreDetectionCount() {
    if (!sdOK) return;

    // Rows archived by past schema migrations. Still counting lines rather than
    // reading the last detection_num (F10 is open), but the base is what stops a
    // rotation from resetting the total to zero.
    prefs.begin("smarttrap", true);
    unsigned long base = prefs.getULong("detbase", 0);
    prefs.end();

    File file = SD_MMC.open(DETECTIONS_CSV, FILE_READ);
    if (file) {
        unsigned long lineCount = 0;
        bool firstLine = true;
        while (file.available()) {
            String line = file.readStringUntil('\n');
            if (firstLine) { firstLine = false; continue; }
            if (line.length() > 0) lineCount++;
        }
        file.close();
        detectionCount = base + lineCount;
        Serial.printf("[SD] Detection count: %lu (%lu in current CSV + %lu archived)\n",
                      detectionCount, lineCount, base);
    } else {
        detectionCount = base;
        Serial.printf("[SD] No current detections.csv — count = %lu (archived)\n", detectionCount);
    }
}

void initCamera() {
    Serial.print("[CAM] Initializing (OV3660)... ");
    camera_config_t config;
    config.ledc_channel = LEDC_CHANNEL_4;
    config.ledc_timer   = LEDC_TIMER_2;
    config.pin_d0 = Y2_GPIO_NUM; config.pin_d1 = Y3_GPIO_NUM;
    config.pin_d2 = Y4_GPIO_NUM; config.pin_d3 = Y5_GPIO_NUM;
    config.pin_d4 = Y6_GPIO_NUM; config.pin_d5 = Y7_GPIO_NUM;
    config.pin_d6 = Y8_GPIO_NUM; config.pin_d7 = Y9_GPIO_NUM;
    config.pin_xclk  = XCLK_GPIO_NUM;  config.pin_pclk  = PCLK_GPIO_NUM;
    config.pin_vsync = VSYNC_GPIO_NUM; config.pin_href  = HREF_GPIO_NUM;
    config.pin_sccb_sda = SIOD_GPIO_NUM; config.pin_sccb_scl = SIOC_GPIO_NUM;
    config.pin_pwdn  = PWDN_GPIO_NUM;  config.pin_reset = RESET_GPIO_NUM;
    config.xclk_freq_hz = 20000000;
    config.frame_size   = FRAMESIZE_VGA;
    config.pixel_format = PIXFORMAT_JPEG;
    config.grab_mode    = CAMERA_GRAB_LATEST;
    config.fb_location  = CAMERA_FB_IN_PSRAM;
    config.jpeg_quality = 10;
    config.fb_count     = 2;
    if (!psramFound()) {
        config.frame_size  = FRAMESIZE_QVGA;
        config.fb_location = CAMERA_FB_IN_DRAM;
        config.fb_count    = 1;
        config.jpeg_quality = 12;
    }
    if (esp_camera_init(&config) == ESP_OK) {
        cameraOK = true;
        sensor_t* s = esp_camera_sensor_get();
        if (s != NULL) {
            s->set_vflip(s, 1);
            s->set_hmirror(s, 0);
            s->set_brightness(s, 1);
            s->set_saturation(s, 0);
            Serial.printf("OK (PID: 0x%x)\n", s->id.PID);
        } else {
            Serial.println("OK");
        }
    } else {
        Serial.println("FAIL");
    }
}

void initMicrophone() {
    Serial.print("[MIC] Initializing... ");
    if (mic_handle != NULL) {
        i2s_channel_disable(mic_handle);
        i2s_del_channel(mic_handle);
        mic_handle = NULL;
    }
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    if (i2s_new_channel(&chan_cfg, NULL, &mic_handle) != ESP_OK) { Serial.println("FAIL"); return; }
    i2s_pdm_rx_config_t pdm_cfg = {
        .clk_cfg  = I2S_PDM_RX_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE),
        .slot_cfg = I2S_PDM_RX_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = { .clk = GPIO_NUM_42, .din = GPIO_NUM_41, .invert_flags = { .clk_inv = false } },
    };
    if (i2s_channel_init_pdm_rx_mode(mic_handle, &pdm_cfg) == ESP_OK) {
        micOK = true; Serial.println("OK");
    } else {
        i2s_del_channel(mic_handle); mic_handle = NULL; Serial.println("FAIL");
    }
}

// ============================================================================
// TIMESTAMP HELPERS
// ============================================================================

String getTimestamp() {
    if (rtcOK) {
        DateTime now = rtc.now();
        char buf[20];
        sprintf(buf, "%04d%02d%02d_%02d%02d%02d",
            now.year(), now.month(), now.day(),
            now.hour(), now.minute(), now.second());
        return String(buf);
    }
    return String(millis());
}

String getDatePath() {
    if (rtcOK) {
        DateTime now = rtc.now();
        char buf[24];
        sprintf(buf, "/events/%04d%02d%02d", now.year(), now.month(), now.day());
        return String(buf);
    }
    return "/events/unknown";
}

void createDirectory(String path) {
    if (!SD_MMC.exists(path)) SD_MMC.mkdir(path);
}

// ============================================================================
// JPEG BURST CAPTURE (synchronous, main thread)
// ============================================================================

int captureJPEGBurst(String eventDir, String timestamp) {
    Serial.printf("[JPEG] Starting burst: %d frames, dir=%s\n",
        cfg.burstCount, eventDir.c_str());

    if (!cameraOK) {
        Serial.println("[JPEG] ABORT: cameraOK is false");
        return 0;
    }

    camera_fb_t* warmup = esp_camera_fb_get();
    if (warmup) {
        Serial.printf("[JPEG] Warmup frame: %d bytes\n", warmup->len);
        esp_camera_fb_return(warmup);
    } else {
        Serial.println("[JPEG] WARNING: warmup frame was NULL");
    }
    delay(300);

    int captured = 0;

    for (int i = 0; i < cfg.burstCount; i++) {
        unsigned long frameStart = millis();

        // loop() is blocked for the whole burst, so the 1 Hz status tick isn't
        // running — draw progress here or the LCD appears frozen for ~11s.
        dbgLcdLine2("Frame " + String(i + 1) + "/" + String(cfg.burstCount));

        camera_fb_t* fb = esp_camera_fb_get();

        if (!fb) {
            Serial.printf("[JPEG] Frame %d/%d -- NULL\n", i + 1, cfg.burstCount);
        } else if (fb->len == 0) {
            Serial.printf("[JPEG] Frame %d/%d -- empty\n", i + 1, cfg.burstCount);
            esp_camera_fb_return(fb);
        } else {
            char frameNum[4];
            sprintf(frameNum, "%02d", i + 1);
            String path = eventDir + "/img_" + timestamp + "_f" + String(frameNum) + ".jpg";

            File f = SD_MMC.open(path, FILE_WRITE);
            if (f) {
                size_t written = f.write(fb->buf, fb->len);
                f.close();
                if (written == fb->len) {
                    captured++;
                    Serial.printf("[JPEG] Frame %d/%d saved: %d bytes\n",
                        i + 1, cfg.burstCount, written);
                } else {
                    Serial.printf("[JPEG] Frame %d/%d -- partial write %d/%d\n",
                        i + 1, cfg.burstCount, written, fb->len);
                }
            } else {
                Serial.printf("[JPEG] Frame %d/%d -- SD open FAILED\n",
                    i + 1, cfg.burstCount);
            }

            esp_camera_fb_return(fb);
        }

        unsigned long elapsed = millis() - frameStart;
        if (elapsed < (unsigned long)JPEG_BURST_INTERVAL_MS) {
            delay(JPEG_BURST_INTERVAL_MS - elapsed);
        }
    }

    Serial.printf("[JPEG] Burst complete: %d/%d frames saved\n", captured, cfg.burstCount);
    return captured;
}

// ============================================================================
// RECORD EVENT
// ============================================================================

void recordEvent(bool beamA, bool beamB) {
    if (!sdOK) { Serial.println("[REC] SD card not available"); return; }
    // F8, defence in depth. loop() already returns before reaching us in MSC mode,
    // so this is unreachable today — it is here because "the caller checks" is
    // exactly the assumption that rots, and the cost of it being wrong is the card.
    if (usbMscMode) { Serial.println("[REC] refused: USB host owns the card"); return; }

    isRecording = true;
    irInterruptDisable();

    detectionCount++;

    // Cooldown is timed from HERE — the moment of detection — not from the end of
    // the burst. captureJPEGBurst() below blocks for ~10.8s, so timing it from the
    // end stacked the recording on top of the whole window (~71s blind at the old
    // 60s). Timed from here, the burst is absorbed into it.
    //
    // Both writes stay inside the irInterruptDisable() bracket above, which is what
    // keeps F14 honest: the ISR reads this pair, and it cannot observe a torn
    // lastDetectionTime/hasDetected while the interrupt is masked. Keep them here.
    lastDetectionTime = millis();
    hasDetected = true;

    Serial.println("[REC] ================================================");
    Serial.printf("[REC] MOTH DETECTED! Count: %lu (4-beam system)\n", detectionCount);

    // The phone is the interface, and the burst blocks loop() for ~11s — without
    // this the app looks idle for the most interesting 11 seconds of the night.
    bleSend("REC:START:" + String(detectionCount));
    dbgLcd("** MOTH #" + String(detectionCount) + " **", "Capturing...");

    if (rtcOK) {
        DateTime now = rtc.now();
        char buf[20];
        sprintf(buf, "%04d-%02d-%02d %02d:%02d:%02d",
            now.year(), now.month(), now.day(),
            now.hour(), now.minute(), now.second());
        sensors.timestamp = String(buf);
    } else {
        sensors.timestamp = String(millis());
    }

    String datePath  = getDatePath();
    String timestamp = getTimestamp();
    createDirectory(datePath);

    int framesSaved = captureJPEGBurst(datePath, timestamp);

    // "AB" both groups, "A"/"B" one only. Never empty: recordEvent is only reached
    // from a beam break, so a blank here would mean the latch was lost — and a blank
    // field silently reads as missing data rather than as a bug.
    String beams = String(beamA ? "A" : "") + String(beamB ? "B" : "");
    if (beams.length() == 0) beams = "?";

    logDetection(datePath, timestamp, "", framesSaved, beams);

    // Push a live event to the app. cool= is what's LEFT of the cooldown at this
    // instant, not the total — the burst has already eaten most of the window, and
    // the app needs the remainder to run an honest countdown.
    String evt = "EVENT:det=" + String(detectionCount) +
                 ",time=" + sensors.timestamp +
                 ",frames=" + String(framesSaved) +
                 ",dir=" + datePath +
                 ",cool=" + String(cooldownRemainingS()) +
                 ",beams=" + beams;
    bleSend(evt);

    isRecording = false;

    delay(500);
    irTriggered = false;
    irInterruptEnable();

    Serial.println("[REC] ================================================");
}

void logDetection(String eventDir, String timestamp, String audioPath, int frameCount, const String& beams) {
    if (!sdOK || usbMscMode) return;   // F8: never write under a mounted host
    String logPath = DETECTIONS_CSV;
    bool newFile = !SD_MMC.exists(logPath);
    File logFile = SD_MMC.open(logPath, FILE_APPEND);
    if (logFile) {
        if (newFile) {
            logFile.println(DETECTIONS_CSV_HDR);
        }
        String row = sensors.timestamp + "," + String(detectionCount) + ",";
        row += eventDir + "," + timestamp + "," + String(frameCount) + "," + audioPath + "," + beams;
        logFile.println(row);
        logFile.close();
        Serial.println("[LOG] Detection logged to CSV");
    }
}

// ============================================================================
// SCHEDULED DAILY PHOTO
// ============================================================================

void checkAndTakeDailyPhoto() {
    if (!rtcOK || !cameraOK || !sdOK || usbMscMode) return;   // F8
    if (isRecording) return;

    DateTime now = rtc.now();
    int h = now.hour();
    int d = now.day();

    bool isPhotoHour = (h == DAILY_PHOTO_HOUR) ||
                       (DAILY_PHOTO_HOUR_2 >= 0 && h == DAILY_PHOTO_HOUR_2);
    if (!isPhotoHour) return;
    if (lastPhotoDayTaken == d && lastPhotoHourTaken == h) return;

    lastPhotoDayTaken  = d;
    lastPhotoHourTaken = h;

    Serial.printf("[DAILY] Taking scheduled photo — %04d-%02d-%02d %02d:%02d\n",
        now.year(), now.month(), now.day(), now.hour(), now.minute());

    camera_fb_t* warmup = esp_camera_fb_get();
    if (warmup) esp_camera_fb_return(warmup);
    delay(200);

    camera_fb_t* fb = esp_camera_fb_get();

    if (!fb || fb->len == 0) {
        Serial.println("[DAILY] Photo capture failed");
        if (fb) esp_camera_fb_return(fb);
        lastPhotoDayTaken  = -1;
        lastPhotoHourTaken = -1;
        return;
    }

    char path[40];
    sprintf(path, "/daily/%04d%02d%02d_%02d.jpg",
            now.year(), now.month(), now.day(), h);

    File f = SD_MMC.open(path, FILE_WRITE);
    if (f) {
        f.write(fb->buf, fb->len);
        f.close();
        Serial.printf("[DAILY] Saved: %s (%d bytes)\n", path, fb->len);
        logDailyPhoto(String(path), now);
    } else {
        Serial.printf("[DAILY] Failed to write: %s\n", path);
    }

    esp_camera_fb_return(fb);
}

void logDailyPhoto(String path, DateTime now) {
    if (!sdOK || usbMscMode) return;   // F8: never write under a mounted host
    String logPath = "/logs/daily_photos.csv";
    bool newFile = !SD_MMC.exists(logPath);
    File f = SD_MMC.open(logPath, FILE_APPEND);
    if (f) {
        if (newFile) f.println("timestamp,filepath,ir_detections_at_capture");
        char row[80];
        sprintf(row, "%04d-%02d-%02d %02d:%02d,%s,%lu",
            now.year(), now.month(), now.day(), now.hour(), now.minute(),
            path.c_str(), detectionCount);
        f.println(row);
        f.close();
    }
}

// ============================================================================
// BLE — SERVER, CALLBACKS, COMMAND PIPELINE
// ============================================================================

// NimBLE 2.x callback signatures: every one of these takes a NimBLEConnInfo&, and
// the raw ble_gap_conn_desc* of 1.4.x is gone. `override` is deliberate — it turns
// a future signature change into a compile error rather than a callback that
// silently never fires.
class ServerCallbacks : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer* s, NimBLEConnInfo& connInfo) override {
        bleConnected = true;
        Serial.printf("[BLE] Client connected — %s\n",
                      connInfo.getAddress().toString().c_str());
    }
    void onDisconnect(NimBLEServer* s, NimBLEConnInfo& connInfo, int reason) override {
        bleConnected = false;
        bleEncrypted = false;
        legacyAuthed = false;
        bleMTU = 23;
        // reason is a BLE_HS_* / BLE_ERR_* code — worth printing, since a pairing
        // rejection and a walked-away phone look identical without it.
        Serial.printf("[BLE] Client disconnected (reason=0x%02x) — re-advertising\n", reason);
        NimBLEDevice::startAdvertising();
    }
    void onMTUChange(uint16_t MTU, NimBLEConnInfo& connInfo) override {
        bleMTU = MTU;
        Serial.printf("[BLE] MTU = %u\n", MTU);
    }
    void onAuthenticationComplete(NimBLEConnInfo& connInfo) override {
        bleEncrypted = connInfo.isEncrypted();
        Serial.printf("[BLE] Auth complete — encrypted=%d bonded=%d authenticated=%d\n",
                      connInfo.isEncrypted(), connInfo.isBonded(), connInfo.isAuthenticated());
    }
};

class CmdCallbacks : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& connInfo) override {
        // getValue() returns NimBLEAttValue in 2.x; it converts to std::string.
        std::string v = c->getValue();
        if (v.empty()) return;
        bleQueueCommand(String(v.c_str()));
    }
};

void initBLE() {
    NimBLEDevice::init(cfg.name.c_str());
    NimBLEDevice::setPower(9);   // 2.x takes dBm directly; the ESP_PWR_LVL_P9 enum is gone

    // Bonded + passkey pairing (encrypted link). The trap "displays" the passkey
    // (it's fixed in firmware); the phone enters it on first connect.
    NimBLEDevice::setSecurityAuth(true, true, true);   // bond, MITM, secure-connections
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY);
    NimBLEDevice::setSecurityPasskey(cfg.passkey);

    bleServer = NimBLEDevice::createServer();
    bleServer->setCallbacks(new ServerCallbacks());

    NimBLEService* svc = bleServer->createService(BLE_SERVICE_UUID);

    // F1: the _ENC flags are what actually trigger pairing. Without them the
    // central never gets an Insufficient Authentication response, so it never
    // prompts for the passkey, so onAuthenticationComplete never fires, so
    // bleEncrypted stays false forever and every gated command returns
    // ERROR:AuthRequired. Configuring bonding above is necessary but not
    // sufficient — NimBLE does not send a Security Request on its own, and
    // neither iOS nor Android initiates pairing spontaneously.
    //
    // Consequence, deliberate: this makes the *whole* service bonded, including
    // the nominally-open STATUS/DIAG/DETECTIONS/PING. The first write from the
    // app raises the passkey prompt, and everything works after that. If pre-bond
    // STATUS ever needs to be readable by an unpaired phone, give it its own
    // unencrypted characteristic rather than dropping these flags. The protocol
    // doc is updated to match.
    bleNotifyCh = svc->createCharacteristic(
        BLE_NOTIFY_UUID,
        NIMBLE_PROPERTY::NOTIFY | NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC);

    NimBLECharacteristic* cmdCh = svc->createCharacteristic(
        BLE_CMD_UUID,
        NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::WRITE_ENC);
    cmdCh->setCallbacks(new CmdCallbacks());

    svc->start();   // no-op in 2.x (services start with the server); kept for clarity

    NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
    adv->addServiceUUID(BLE_SERVICE_UUID);

    // ORDER MATTERS — enableScanResponse() must come BEFORE setName().
    //
    // 2.x's setName() only puts the name in the scan response if scan response is
    // *already* enabled; otherwise it tries the 31-byte advertisement packet, which
    // here holds flags (3 bytes) + a 128-bit service UUID (18 bytes) = 21, leaving
    // 10. "SmartTrap_001" needs 15. It doesn't fit, setName() returns false, and the
    // name is dropped — the device then advertises its UUID with NO NAME and is
    // invisible to anyone looking for "SmartTrap_001". 1.4.x tolerated the reverse
    // order; 2.x does not. Verified over the air: name was empty until this swap.
    adv->enableScanResponse(true);            // 2.x rename of setScanResponse()
    if (!adv->setName(cfg.name.c_str())) {         // returns bool — do NOT ignore it
        Serial.println("[BLE] *** WARNING: advertised name was REJECTED — the trap will "
                       "be nameless in scanners. Shorten it via SET:name. ***");
    }
    NimBLEDevice::startAdvertising();

    Serial.printf("[BLE] Advertising as \"%s\" (passkey %06d)\n", cfg.name.c_str(), cfg.passkey);
}

// Send one line to the phone (newline-terminated so the app can frame it).
void bleSend(const String& line) {
    if (!bleConnected || bleNotifyCh == nullptr) return;
    String out = line + "\n";
    bleNotifyCh->setValue((uint8_t*)out.c_str(), out.length());
    bleNotifyCh->notify();
    delay(6);   // pace notifications so the phone's stack keeps up
}

void bleQueueCommand(const String& cmd) {
    portENTER_CRITICAL(&cmdMux);
    int next = (cmdHead + 1) % CMD_QUEUE_LEN;
    if (next != cmdTail) {          // drop if full
        cmdQueue[cmdHead] = cmd;
        cmdHead = next;
    }
    portEXIT_CRITICAL(&cmdMux);
    // GETCANCEL must take effect mid-transfer, so honor it immediately too.
    if (cmd == "GETCANCEL") getCancel = true;
}

void processBLECommands() {
    while (true) {
        String cmd;
        portENTER_CRITICAL(&cmdMux);
        if (cmdTail == cmdHead) { portEXIT_CRITICAL(&cmdMux); break; }
        cmd = cmdQueue[cmdTail];
        cmdTail = (cmdTail + 1) % CMD_QUEUE_LEN;
        portEXIT_CRITICAL(&cmdMux);
        handleCommand(cmd);
    }
}

bool isAuthed() {
    if (!REQUIRE_AUTH) return true;
    return bleEncrypted || legacyAuthed;
}

void handleCommand(const String& raw) {
    String cmd = raw;
    cmd.trim();
    Serial.printf("[BLE] CMD: %s\n", cmd.c_str());

    // ── open (no auth) ──
    if (cmd == "STATUS")      { cmdStatus(); return; }
    if (cmd == "DIAG")        { cmdDiag(); return; }
    if (cmd == "DETECTIONS")  { bleSend("DETECTIONS:" + String(detectionCount)); return; }
    if (cmd == "PING")        { bleSend("PONG"); return; }

    // ── F8: the host owns the card — refuse anything that writes to it ──
    // BLE deliberately stays up in MSC mode so the operator can still see status,
    // which leaves the destructive commands reachable while a host has the volume
    // mounted. RESET rewrites the FAT via removePathRecursive; DELETE unlinks. Both
    // are exactly the "two writers, two caches" collision F8 is about — and RESET
    // while mounted would be the most expensive way to discover that.
    if (usbMscMode && (cmd == "RESET" || cmd.startsWith("DELETE:"))) {
        bleSend("ERROR:UsbBusy");
        return;
    }

    // ── legacy plaintext auth (old web client) ──
    if (cmd.startsWith("AUTH:")) {
        legacyAuthed = (cmd.substring(5) == AUTH_PASSWORD);
        bleSend(legacyAuthed ? "AUTH:OK" : "AUTH:FAIL");
        return;
    }
    if (cmd == "LOGOUT") { legacyAuthed = false; bleSend("LOGOUT:OK"); return; }

    // ── protected (bonded link or legacy auth) ──
    if (!isAuthed()) { bleSend("ERROR:AuthRequired"); return; }

    if (cmd.startsWith("LIST"))       { cmdList(cmd.length() > 5 ? cmd.substring(5) : currentDir); return; }
    if (cmd.startsWith("CD:"))        { cmdCd(cmd.substring(3)); return; }
    if (cmd.startsWith("GET:"))       { cmdGet(cmd.substring(4)); return; }
    if (cmd == "GETCANCEL")           { getCancel = true; return; }
    if (cmd.startsWith("DELETE:"))    { cmdDelete(cmd.substring(7)); return; }
    if (cmd == "RESET")               { cmdReset(); return; }
    if (cmd.startsWith("SETTIME:"))   { cmdSetTime(cmd.substring(8)); return; }
    if (cmd == "WIFI:ON")             { wifiStart(); return; }
    if (cmd == "WIFI:OFF")            { wifiStop(); return; }
    if (cmd == "USB")                 { bleSend(startUSBMassStorage() ? "OK:USB" : "ERROR:NoSD"); return; }
    if (cmd == "CONFIG")              { cmdConfig(); return; }
    if (cmd.startsWith("SET:"))       { cmdSet(cmd.substring(4)); return; }
    if (cmd == "REBOOT")              { bleSend("OK:REBOOT"); delay(200); ESP.restart(); return; }

    bleSend("ERROR:UnknownCommand");
}

// ── runtime settings over BLE ────────────────────────────────────────────────

// Always report the EFFECTIVE values — what the trap will actually do, not what was
// asked for. `coolmin` is the floor implied by the current burst, so the app can
// show a valid range instead of guessing and getting an error.
void cmdConfig() {
    String s = "CONFIG:name=" + cfg.name +
               ",burst=" + String(cfg.burstCount) +
               ",cool=" + String(cfg.cooldownS) +
               ",coolmin=" + String(cfgCooldownFloorS(cfg.burstCount)) +
               ",passkey=" + String(cfg.passkey) +
               ",burstms=" + String(JPEG_BURST_INTERVAL_MS) +
               ",beama=" + String(cfg.beamA ? 1 : 0) +
               ",beamb=" + String(cfg.beamB ? 1 : 0);
    bleSend(s);
}

// SET:key=value — one key at a time. Rejects out-of-range rather than clamping: a
// clamp turns a typo into a different setting that looks accepted.
void cmdSet(const String& body) {
    int eq = body.indexOf('=');
    if (eq <= 0) { bleSend("ERROR:BadSet"); return; }
    String key = body.substring(0, eq); key.trim();
    String val = body.substring(eq + 1); val.trim();

    bool needsReboot = false;
    String note;

    if (key == "burst") {
        int n = val.toInt();
        if (n < CFG_BURST_MIN || n > CFG_BURST_MAX) { bleSend("ERROR:BurstRange"); return; }
        cfg.burstCount = n;
        // The coupling, enforced rather than documented. A 30-frame burst runs ~30.8s;
        // leaving a 15s cooldown would let the window expire mid-capture, so every
        // break the instant the burst ended would count — the double-counting the
        // cooldown exists to prevent. Raise it and SAY SO; silently rewriting the
        // operator's setting is how you end up not trusting your own data.
        if (cfgApplyCooldownFloor()) note = "cooldown raised to " + String(cfg.cooldownS) + "s to cover the burst";
        cfgSyncDerived();

    } else if (key == "cool") {
        int n = val.toInt();
        if (n < CFG_COOLDOWN_MIN_S || n > CFG_COOLDOWN_MAX_S) { bleSend("ERROR:CooldownRange"); return; }
        int floorS = cfgCooldownFloorS(cfg.burstCount);
        if (n < floorS) { bleSend("ERROR:CooldownTooShort:" + String(floorS)); return; }
        cfg.cooldownS = n;
        cfgSyncDerived();

    } else if (key == "name") {
        if (val.length() == 0 || val.length() > CFG_NAME_MAX) { bleSend("ERROR:NameLength"); return; }
        cfg.name = val;
        needsReboot = true;      // the name is baked in at NimBLEDevice::init()

    } else if (key == "passkey") {
        if (val.length() != 6) { bleSend("ERROR:PasskeyFormat"); return; }
        for (unsigned i = 0; i < val.length(); i++)
            if (!isDigit(val[i])) { bleSend("ERROR:PasskeyFormat"); return; }
        cfg.passkey = val.toInt();
        needsReboot = true;      // set once, at NimBLE init

    } else if (key == "beama" || key == "beamb") {
        bool on = (val == "1" || val == "true" || val == "on");
        bool isA = (key == "beama");
        // Refuse to switch off the last one. A trap with no beams is deaf, and worse,
        // deaf *quietly* — it would sit there reporting a healthy zero all night.
        if (!on && (isA ? !cfg.beamB : !cfg.beamA)) { bleSend("ERROR:NeedOneBeam"); return; }
        if (isA) cfg.beamA = on; else cfg.beamB = on;

        // Apply NOW, not on reboot. The reason to disable a group is that it is
        // chattering right this minute; a switch that needs a restart to take hold is
        // no use to someone watching junk detections stack up.
        irInterruptDisable();
        irLedOff();
        if (isWithinActiveHours() && !usbMscMode) { irLedOn(); irInterruptEnable(); }
        note = String("beam ") + (isA ? "A" : "B") + (on ? " enabled" : " disabled") + " — took effect now";

    } else {
        bleSend("ERROR:UnknownKey");
        return;
    }

    cfgSave();
    bleSend("OK:SET:" + key + (needsReboot ? ":REBOOT" : ""));
    if (note.length()) bleSend("NOTE:" + note);
    cmdConfig();                 // echo the effective config, so the app never guesses
}

// ── path helpers ─────────────────────────────────────────────────────────────

String joinPath(const String& base, const String& leaf) {
    if (leaf.startsWith("/")) return leaf;                 // absolute
    String b = base;
    if (!b.endsWith("/")) b += "/";
    return b + leaf;
}

void cmdStatus() {
    String time = "unknown";
    if (rtcOK) {
        DateTime n = rtc.now();
        char buf[20];
        sprintf(buf, "%04d-%02d-%02d %02d:%02d:%02d",
            n.year(), n.month(), n.day(), n.hour(), n.minute(), n.second());
        time = String(buf);
    }
    unsigned long upMin = millis() / 60000;
    char sched[16];
    sprintf(sched, "%02d:00-%02d:00", ACTIVE_START_HOUR, ACTIVE_END_HOUR);

    String s = "STATUS:name=" + cfg.name +
               ",v=" + String(FIRMWARE_VERSION) +
               ",uptime=" + String(upMin / 60) + "h" + String(upMin % 60) + "m" +
               ",time=" + time +
               ",sched=" + String(sched) +
               ",active=" + String(isActiveHours ? "YES" : "NO") +
               ",det=" + String(detectionCount) +
               // An app that connects mid-cooldown has no EVENT to learn from, and
               // a blind trap must not look like an idle one.
               ",rec=" + String(isRecording ? "1" : "0") +
               ",cool=" + String(cooldownRemainingS()) +
               // F8: usb=1 means detection is STOPPED while the host holds the card.
               // The single most important thing to say about a trap that isn't
               // counting, and the operator cannot see the cable from the app.
               ",usb=" + String(usbMscMode ? "1" : "0") +
               // Which groups are live. A trap running on one beam still counts, but
               // it is a degraded state the operator chose — and must keep seeing.
               ",beams=" + String(cfg.beamA ? "A" : "") + String(cfg.beamB ? "B" : "");
    bleSend(s);
}

void cmdDiag() {
    String d = "DIAG:cam=" + String(cameraOK ? "OK" : "FAIL") +
               ",mic=" + String(micOK ? "OK" : "FAIL") +
               ",sd=" + String(sdOK ? "OK" : "FAIL") +
               ",rtc=" + String(rtcOK ? "OK" : "FAIL") +
               ",ble=OK" +
               ",ir=" + String(irBeamBrokenNow() ? "BLOCKED" : "CLEAR");
    bleSend(d);

    String m = "MEMORY:heap=" + String(ESP.getFreeHeap() / 1024) + "KB" +
               ",psram=" + String(ESP.getFreePsram() / 1024) + "KB" +
               ",minHeap=" + String(ESP.getMinFreeHeap() / 1024) + "KB";
    bleSend(m);

    if (sdOK) {
        uint64_t total = SD_MMC.totalBytes();
        uint64_t used  = SD_MMC.usedBytes();
        uint64_t freeB = total - used;
        int pct = total ? (int)((used * 100) / total) : 0;
        char sd[96];
        sprintf(sd, "SDINFO:total=%.1fGB,used=%.1fGB,free=%.1fGB,pct=%d",
            total / 1073741824.0, used / 1073741824.0, freeB / 1073741824.0, pct);
        bleSend(String(sd));
    }
}

void cmdList(const String& path) {
    if (!sdOK) { bleSend("ERROR:NoSD"); return; }
    String p = path;
    p.trim();
    if (p.length() == 0) p = currentDir;
    File dir = SD_MMC.open(p);
    if (!dir || !dir.isDirectory()) { bleSend("ERROR:NoSuchDir"); return; }
    currentDir = p;
    bleSend("PATH:" + currentDir);
    File entry = dir.openNextFile();
    while (entry) {
        String name = String(entry.name());
        int slash = name.lastIndexOf('/');
        if (slash >= 0) name = name.substring(slash + 1);
        if (entry.isDirectory()) bleSend("DIR:" + name);
        else                     bleSend("FILE:" + name + ":" + String(entry.size()));
        entry = dir.openNextFile();
    }
    dir.close();
    bleSend("LIST_END");
}

void cmdCd(const String& dir) {
    String target;
    if (dir == "..") {
        int slash = currentDir.lastIndexOf('/');
        target = (slash <= 0) ? "/" : currentDir.substring(0, slash);
    } else {
        target = joinPath(currentDir, dir);
    }
    cmdList(target);
}

void cmdGet(const String& name) {
    if (!sdOK) { bleSend("ERROR:NoSD"); return; }
    String path = joinPath(currentDir, name);
    File f = SD_MMC.open(path, FILE_READ);
    if (!f || f.isDirectory()) { bleSend("ERROR:NoSuchFile"); return; }

    size_t size = f.size();
    bleSend("FILE_START:" + path + ":" + String(size));
    getCancel = false;

    // Chunk size derived from the negotiated MTU: payload = MTU-3, minus the
    // "DATA:" prefix and newline, and hex doubles the bytes. Clamp to a sane min.
    int rawChunk = ((int)bleMTU - 3 - 8) / 2;
    if (rawChunk < 8)   rawChunk = 8;
    if (rawChunk > 240) rawChunk = 240;

    uint8_t buf[256];
    const char* hexd = "0123456789abcdef";
    while (f.available()) {
        if (getCancel) { bleSend("CANCELLED"); f.close(); getCancel = false; return; }
        int n = f.read(buf, rawChunk);
        if (n <= 0) break;
        String line = "DATA:";
        line.reserve(5 + n * 2);
        for (int i = 0; i < n; i++) {
            line += hexd[buf[i] >> 4];
            line += hexd[buf[i] & 0x0F];
        }
        bleSend(line);
    }
    f.close();
    bleSend("FILE_END");
}

void cmdDelete(const String& name) {
    if (!sdOK) { bleSend("ERROR:NoSD"); return; }
    String path = joinPath(currentDir, name);
    if (SD_MMC.remove(path)) bleSend("DELETED:" + name);
    else                     bleSend("ERROR:DeleteFailed");
}

bool removePathRecursive(const String& path) {
    File f = SD_MMC.open(path);
    if (!f) return false;
    if (!f.isDirectory()) { f.close(); return SD_MMC.remove(path); }
    File entry = f.openNextFile();
    while (entry) {
        String child = String(entry.path());
        bool isDir = entry.isDirectory();
        entry.close();
        if (isDir) removePathRecursive(child);
        else       SD_MMC.remove(child);
        entry = f.openNextFile();
    }
    f.close();
    return SD_MMC.rmdir(path);
}

void cmdReset() {
    if (!sdOK) { bleSend("ERROR:NoSD"); return; }
    removePathRecursive("/events");
    removePathRecursive("/logs");
    createDirectory("/events");
    createDirectory("/logs");
    createDirectory("/daily");
    detectionCount = 0;
    hasDetected = false;
    bleSend("RESET:OK");
}

void cmdSetTime(const String& iso) {
    // Expect "YYYY-MM-DD HH:MM:SS"
    int y, mo, d, h, mi, s;
    if (sscanf(iso.c_str(), "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &s) != 6) {
        bleSend("ERROR:BadTimeFormat");
        return;
    }

    // sscanf matched six integers, which says nothing about them being a date.
    // Month 47 would otherwise be written to the chip and read back as garbage.
    if (y < 2024 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31 ||
        h > 23 || mi > 59 || s > 59 || h < 0 || mi < 0 || s < 0) {
        bleSend("ERROR:BadTimeFormat");
        return;
    }

    // Never mark a clock healthy that we cannot talk to. rtcOK means only "the
    // DS3231 answered on I2C" — if it never did, try once more here (the chip
    // may have been reseated since boot) and refuse if it is still silent.
    // Without this, one SETTIME turns an absent RTC into rtc=OK forever and
    // every timestamp after it is fiction.
    if (!rtcOK && !rtc.begin()) {
        Serial.println("[RTC] SETTIME refused — DS3231 not responding (SDA=5 SCL=6)");
        bleSend("ERROR:NoRTC");
        return;
    }

    DateTime target(y, mo, d, h, mi, s);
    rtc.adjust(target);

    // adjust() cannot fail loudly — it writes and returns void. Read back, or a
    // wedged bus looks identical to success. Compare epochs rather than fields
    // so a set at 23:59:59 doesn't false-fail on the date rolling over.
    // Unsigned throughout: unixtime() is uint32_t and passes INT32_MAX in 2038,
    // within the range accepted above. Signed compare happens to work anyway
    // (both sides wrap alike and the difference is small), but only via
    // implementation-defined narrowing — this way there's nothing to reason about.
    // An absent chip reads back as year 2000, so `read < wrote` catches it.
    DateTime rb = rtc.now();
    uint32_t wrote = target.unixtime(), read = rb.unixtime();
    if (read < wrote || read - wrote > 2) {
        rtcOK = false;   // the chip ACKed but did not hold the write
        Serial.printf("[RTC] SETTIME failed readback — wrote %04d-%02d-%02d %02d:%02d:%02d, "
                      "read %04d-%02d-%02d %02d:%02d:%02d\n",
                      y, mo, d, h, mi, s,
                      rb.year(), rb.month(), rb.day(), rb.hour(), rb.minute(), rb.second());
        bleSend("ERROR:NoRTC");
        return;
    }

    rtcOK = true;
    bleSend("OK:SETTIME");
    Serial.printf("[RTC] Set to %04d-%02d-%02d %02d:%02d:%02d (from app)\n", y, mo, d, h, mi, s);
}

// ============================================================================
// WIFI — ON-DEMAND SOFTAP + HTTP FILE SERVER (fast image download)
// ============================================================================

void wifiStart() {
    if (!ENABLE_WIFI) { bleSend("ERROR:WifiDisabled"); return; }
    if (wifiUp) {
        IPAddress ip = WiFi.softAPIP();
        bleSend("WIFI:SSID=" + cfg.name + ",PASS=" + String(WIFI_AP_PASSWORD) +
                ",IP=" + ip.toString() + ",URL=http://" + ip.toString() + "/");
        return;
    }
    WiFi.mode(WIFI_AP);
    if (!WiFi.softAP(cfg.name.c_str(), WIFI_AP_PASSWORD)) { bleSend("ERROR:WifiFailed"); return; }
    IPAddress ip = WiFi.softAPIP();

    httpServer.on("/api/list", httpHandleList);
    httpServer.on("/file", httpHandleFile);
    httpServer.on("/api/events", httpHandleEvents);
    httpServer.onNotFound([]() {
        httpServer.send(200, "text/html",
            "<h2>SmartTrap</h2><p>Image download server. Use /api/list?path=/ and /file?path=...</p>");
    });
    httpServer.begin();
    wifiUp = true;

    Serial.printf("[WIFI] SoftAP up: %s @ %s\n", cfg.name.c_str(), ip.toString().c_str());
    bleSend("WIFI:SSID=" + cfg.name + ",PASS=" + String(WIFI_AP_PASSWORD) +
            ",IP=" + ip.toString() + ",URL=http://" + ip.toString() + "/");
}

void wifiStop() {
    if (!wifiUp) { bleSend("WIFI:DOWN"); return; }
    httpServer.stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
    wifiUp = false;
    Serial.println("[WIFI] SoftAP down");
    bleSend("WIFI:DOWN");
}

static String contentTypeFor(const String& path) {
    String p = path; p.toLowerCase();
    if (p.endsWith(".jpg") || p.endsWith(".jpeg")) return "image/jpeg";
    if (p.endsWith(".csv")) return "text/csv";
    if (p.endsWith(".txt")) return "text/plain";
    if (p.endsWith(".wav")) return "audio/wav";
    return "application/octet-stream";
}

void httpHandleList() {
    String path = httpServer.hasArg("path") ? httpServer.arg("path") : "/";
    if (!sdOK) { httpServer.send(500, "application/json", "{\"error\":\"NoSD\"}"); return; }
    File dir = SD_MMC.open(path);
    if (!dir || !dir.isDirectory()) { httpServer.send(404, "application/json", "{\"error\":\"NoSuchDir\"}"); return; }

    String json = "{\"path\":\"" + path + "\",\"dirs\":[";
    String files = "";
    bool firstDir = true, firstFile = true;
    File entry = dir.openNextFile();
    while (entry) {
        String name = String(entry.name());
        int slash = name.lastIndexOf('/');
        if (slash >= 0) name = name.substring(slash + 1);
        if (entry.isDirectory()) {
            if (!firstDir) json += ",";
            json += "\"" + name + "\"";
            firstDir = false;
        } else {
            if (!firstFile) files += ",";
            files += "{\"name\":\"" + name + "\",\"size\":" + String(entry.size()) + "}";
            firstFile = false;
        }
        entry = dir.openNextFile();
    }
    dir.close();
    json += "],\"files\":[" + files + "]}";
    httpServer.send(200, "application/json", json);
}

void httpHandleFile() {
    if (!httpServer.hasArg("path")) { httpServer.send(400, "text/plain", "missing path"); return; }
    String path = httpServer.arg("path");
    if (!sdOK) { httpServer.send(500, "text/plain", "NoSD"); return; }
    File f = SD_MMC.open(path, FILE_READ);
    if (!f || f.isDirectory()) { httpServer.send(404, "text/plain", "not found"); return; }
    httpServer.streamFile(f, contentTypeFor(path));
    f.close();
}

void httpHandleEvents() {
    if (!sdOK) { httpServer.send(500, "application/json", "{\"error\":\"NoSD\"}"); return; }
    File dir = SD_MMC.open("/events");
    if (!dir || !dir.isDirectory()) { httpServer.send(200, "application/json", "{\"events\":[]}"); return; }
    String json = "{\"events\":[";
    bool first = true;
    File day = dir.openNextFile();
    while (day) {
        if (day.isDirectory()) {
            String name = String(day.name());
            int slash = name.lastIndexOf('/');
            if (slash >= 0) name = name.substring(slash + 1);
            int count = 0;
            File sub = SD_MMC.open(String("/events/") + name);
            if (sub && sub.isDirectory()) {
                File img = sub.openNextFile();
                while (img) { count++; img = sub.openNextFile(); }
                sub.close();
            }
            if (!first) json += ",";
            json += "{\"day\":\"" + name + "\",\"frames\":" + String(count) + "}";
            first = false;
        }
        day = dir.openNextFile();
    }
    dir.close();
    json += "]}";
    httpServer.send(200, "application/json", json);
}

// ============================================================================
// POWER SAVING
// ============================================================================

bool isWithinActiveHours() {
    if (!ENABLE_SCHEDULED_SLEEP) return true;
    if (!rtcOK) return true;
    DateTime now = rtc.now();
    int h = now.hour();
    if (ACTIVE_START_HOUR > ACTIVE_END_HOUR)
        return (h >= ACTIVE_START_HOUR || h < ACTIVE_END_HOUR);
    return (h >= ACTIVE_START_HOUR && h < ACTIVE_END_HOUR);
}

int getMinutesUntilActive() {
    if (!rtcOK) return 60;
    DateTime now = rtc.now();
    int h = now.hour(), m = now.minute();
    int hoursUntil = (h < ACTIVE_START_HOUR) ?
        (ACTIVE_START_HOUR - h) : ((24 - h) + ACTIVE_START_HOUR);
    return (hoursUntil * 60) - m;
}

void prepareSleep() {
    irLedOff();
    irInterruptDisable();
    if (cameraOK) { esp_camera_deinit(); cameraOK = false; }
    if (mic_handle != NULL) {
        i2s_channel_disable(mic_handle);
        i2s_del_channel(mic_handle);
        mic_handle = NULL; micOK = false;
    }
}

void enterDeepSleep(int sleepMinutes) {
    prepareSleep();
    uint64_t sleepTimeUs = (uint64_t)min(sleepMinutes, 60) * 60ULL * 1000000ULL;
    Serial.printf("[POWER] Deep sleep for %d minutes\n", min(sleepMinutes, 60));
    Serial.flush();
    // v2.0: RTC-timer wake only (button ext0 wake removed with the button).
    esp_sleep_enable_timer_wakeup(sleepTimeUs);
    esp_deep_sleep_start();
}

void wakeUp() {
    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    if (cause == ESP_SLEEP_WAKEUP_TIMER) Serial.println("[POWER] Woke from timer");
    else                                  Serial.println("[POWER] Normal boot");
}

void checkScheduleAndSleep() {
    if (!ENABLE_SCHEDULED_SLEEP) return;
    if (millis() < STARTUP_GRACE_PERIOD) return;
    if (isWithinActiveHours()) {
        if (millis() - lastSleepCheck < SLEEP_CHECK_INTERVAL) return;
        lastSleepCheck = millis();
        return;
    }
    if (isRecording) return;
    if (wifiUp || usbMscMode) return;   // don't sleep while a transfer is up
    int sleepMins = min(getMinutesUntilActive(), (int)(WAKE_CHECK_INTERVAL / 60000));
    if (sleepMins < 1) sleepMins = 1;
    enterDeepSleep(sleepMins);
}

void setActiveMode(bool active) {
    isActiveHours = active;
    if (active) {
        irLedOn(); irInterruptEnable();
        if (!cameraOK) initCamera();
        if (!micOK) initMicrophone();
    } else {
        irLedOff(); irInterruptDisable();
    }
}

// ============================================================================
// MAIN LOOP
// ============================================================================

void loop() {
    checkScheduleAndSleep();

    // ── F8: while the host owns the card, the trap does not detect ───────────
    // Not "detects carefully" — does not detect. The host writes raw sectors and
    // bypasses FATFS, so there is no interleaving that is safe. BLE stays up so the
    // operator can still see status and talk to the trap.
    if (usbMscMode) {
        // The way back. A cable must not be able to permanently disarm a trap: an
        // eject says the host is done, and idle covers every way it never says so —
        // yanked cable, dead laptop, operator walked off. Either way we come back as
        // a trap rather than sitting on a pole pretending to be a disk.
        bool idle = (millis() - lastMscActivity) > USB_MSC_IDLE_TIMEOUT_MS;
        if (mscEjected || idle) {
            Serial.printf("[USB] host %s — rebooting into detection mode\n",
                          mscEjected ? "ejected" : "idle");
            dbgLcd("USB done", "rebooting...");
            delay(300);             // let the line flush and the host see the detach
            ESP.restart();          // clean slate; no half-torn-down MSC state
        }
        processBLECommands();
        static unsigned long lastUsbLcd = 0;
        if (millis() - lastUsbLcd >= 1000) {
            lastUsbLcd = millis();
            dbgLcdStatus();
        }
        delay(10);
        return;                     // no detection, no FS writes, no daily photo
    }

    if (isWithinActiveHours()) {
        if (irTriggered && !isRecording) {
            // Hold for the coincidence window with the interrupts STILL ARMED, so the
            // second beam can report. A moth crosses A and B milliseconds apart;
            // recordEvent() disables the interrupt on entry, so going straight there
            // would mean the beam that happened to fire second was never recorded and
            // every event logged as single-beam.
            unsigned long t0 = millis();
            while (millis() - t0 < IR_COINCIDENCE_MS) delay(5);

            // Snapshot and clear together. Anything arriving after this belongs to the
            // next detection, not this one.
            bool a = irTriggeredA, b = irTriggeredB;
            irTriggeredA = irTriggeredB = false;
            irTriggered = false;
            recordEvent(a, b);
        }
        checkBeamHealth();
        checkAndTakeDailyPhoto();
    }

    // BLE command pipeline + WiFi HTTP server.
    processBLECommands();
    if (wifiUp) httpServer.handleClient();

    // Debug LCD tick. 1 Hz is enough to read and keeps the shared I2C bus quiet;
    // no-op when DEBUG_LCD is 0 or no display is attached.
    static unsigned long lastLcd = 0;
    if (millis() - lastLcd >= 1000) {
        lastLcd = millis();
        dbgLcdStatus();
    }

    static unsigned long lastHeartbeat = 0;
    if (millis() - lastHeartbeat > 30000) {
        lastHeartbeat = millis();
        Serial.printf("[HEARTBEAT] Det:%lu IRtrig:%lu Cooldown:%lus Beam:%s BLE:%s WiFi:%s\n",
            detectionCount,
            (unsigned long)irTransitionCount,
            cooldownRemainingS(),   // was inline here; shared now, so it can't drift
            irBeamBrokenNow() ? "Broken" : "Intact",
            bleConnected ? "conn" : "adv",
            wifiUp ? "up" : "off");
    }

    delay(10);
}
