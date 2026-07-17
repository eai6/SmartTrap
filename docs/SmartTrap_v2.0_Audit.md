# SmartTrap v2.0 — Code Audit & Remediation Plan

**Audit date:** 2026-07-16
**Scope:** `SmartTrap_eai6.ino` (1,399 lines), `mobile/` (React Native app, 9 source files),
`docs/SmartTrap_v2.0_BLE_Protocol.md`, `README.md`
**Baseline:** working tree at time of audit — **no commits exist in this repository**
**Method:** static review of both sides of the BLE contract, cross-checked against the
ESP32 Arduino core (3.3.10) sources and the NimBLE-Arduino 1.4.x API. Findings marked
*bench* require hardware to confirm and are called out as such.

---

## 1. Verdict

This is a genuinely complete v2.0, not a prototype. The button and LCD are gone, the wire
contract is written down, and the app implements it faithfully — every command name,
`PREFIX:key=val` shape, and parser offset in `mobile/src/ble/protocol.ts` matches what the
firmware emits. That cross-side consistency is the part teams usually get wrong, and it is
right here.

**The core architecture is the correct call.** Splitting the radios — BLE for
control/status/CSVs, on-demand WiFi SoftAP for the 300–500 KB JPEG bursts — is the right
answer, and choosing NimBLE over Bluedroid is what makes BLE fit in RAM alongside the
camera framebuffers. That was the stated reason BLE was cut in v1.5; v2.0 addresses it
head-on.

> ## ⚠️ Correction — 2026-07-16, from hardware
>
> **The firmware does not run.** Everything below this box was written from static review;
> nobody had flashed it. On a XIAO ESP32S3 Sense with ESP32 core 3.3.10 it **boot-loops
> every ~3 seconds**, crashing inside `NimBLEDevice::init()` before `setup()` ever
> completes. NimBLE-Arduino 1.4.x — which `README.md` mandates and which **F7** proposed to
> *pin harder* — crashes on init with ESP32 core ≥ 3.3.7. NimBLE fixed it in 2.3.8; 1.4.x
> never got the fix. See **F20**, which supersedes F7.
>
> This does not invalidate the architectural verdict below — measured heap actually
> **vindicates** it (215 KB internal free before BLE init; the NimBLE-vs-Bluedroid call was
> right). But every severity ranking here is relative to a device that boots, and this one
> doesn't. **F20 precedes everything.**
>
> The lesson worth keeping: a review that never runs the code can be precise, internally
> consistent, and wrong about the thing that matters most. F7 was rated LOW.

This is a genuinely complete v2.0 in *design*. The button and LCD are gone, the wire
contract is written down, and the app implements it faithfully — every command name,
`PREFIX:key=val` shape, and parser offset in `mobile/src/ble/protocol.ts` matches what the
firmware emits. That cross-side consistency is the part teams usually get wrong, and it is
right here.

**But the app does not currently work past the Dashboard, and the firmware has two
data-corruption paths.** Release-blocking findings:

| # | Finding | Effect |
|---|---------|--------|
| **F20** | **NimBLE 1.4.x boot-loops on ESP32 core ≥ 3.3.7** | **The device never finishes booting. Nothing else below is reachable.** *(hardware-verified)* |
| **F1 / M1** | BLE pairing is never triggered | Every authenticated command fails. Files + Settings are dead. |
| **M3** | Android 12+ scan returns zero devices | The app cannot find the trap at all on modern Android. |
| **M2** | `ERROR:` responses are dropped by the app | First error wedges the UI until app restart. Cancel does nothing. |
| **F8** | USB MSC races with the device's own FATFS writes | SD card corruption — cross-linked clusters, unmountable card. |
| **F2** | Heap allocation inside a critical section | Intermittent field hang with no diagnostic. |

The good news: F1 is a few characters of NimBLE flags, and F1/M1 are the same bug seen
from two sides. ~~The estimated total remediation is **2–3 focused days**~~ — **that
estimate predates F20 and is no longer credible.** If F20 is resolved by porting to NimBLE
2.x (the only forward-looking option), the port overlaps F1's fix and should be done with
it; budget for it explicitly rather than assuming F1 is "a few characters".

---

## 2. Findings

Severity: **CRITICAL** = blocks release or corrupts data · **HIGH** = fails in normal field
use · **MEDIUM** = fails under specific conditions · **LOW** = latent / quality.

### 2.1 Firmware — BLE & connectivity

---

#### F20 · CRITICAL · The firmware boot-loops on contact — NimBLE 1.4.x is broken on ESP32 core ≥ 3.3.7
`SmartTrap_eai6.ino:67` (the `#include`), `README.md:145` · *found 2026-07-16 by flashing real
hardware; **this supersedes F7, whose fix was backwards***

**The device does not run. At all.** Not "the app can't get past the Dashboard" — the
firmware never finishes `setup()`. It boot-loops forever, roughly every 3 seconds:

```
[RTC] Initializing... OK  2026-07-16 18:12:01
[SD] Initializing... OK (15185 MB)          ← every subsystem comes up fine
[CAM] Initializing (OV3660)... OK (PID: 0x3660)
[MIC] Initializing... OK
btdm: bss start 0x3fcef180, len 36          ← BLE controller starts
assert failed: block_locate_free tlsf_control_functions.h:618 (block_size(block) >= *size)
Rebooting...                                 ← ...and again, forever
```

Decoded backtrace:
`setup():456 → initBLE():912 → NimBLEDevice::init() → esp_bt_controller_init() →
btdm_controller_init() → r_llm_env_init() → malloc_internal_wrapper` → TLSF assert.

**Root cause — a library/core incompatibility, not our code.** NimBLE-Arduino's own
changelog for **2.3.8** (2026-03-02) lists: *"Fixed: Crash on init with esp32 devices with
Arduino core 3.3.7 and later."* The installed core is **3.3.10**. NimBLE **1.4.x never
received that fix and is end-of-life** — but 1.4.x is exactly what `README.md:145` mandates
and what F7 proposed to *pin*.

**Verified on hardware, both directions** (XIAO ESP32S3 Sense, core 3.3.10). A sketch
containing nothing but `NimBLEDevice::init()` — no camera, SD, mic, or RTC:

| NimBLE version | Result |
|---|---|
| 1.4.3 (what the README mandates) | boot-loops in `esp_bt_controller_init` |
| 2.5.0 | `init()` returns, device stays alive |

That isolation matters: it removes SmartTrap's code from the equation entirely. Nothing in
this firmware causes the crash.

**It is not RAM.** The obvious suspicion — BLE + camera don't fit, the very reason BLE was
cut in v1.5 — is wrong, and the numbers **vindicate the v2.0 architecture**. Measured on
hardware immediately before `initBLE()`, with camera and mic already up:

```
[HEAP] BEFORE BLE init  internal_free=214952  largest_internal_block=163828  psram_free=8230768
```

215 KB of internal RAM free against a BT controller that needs ~40–60 KB. The NimBLE
decision was sound; camera framebuffers correctly land in PSRAM (`fb_location =
CAMERA_FB_IN_PSRAM`, `:591`). **The architecture is fine. The version pin is fatal.**
This also disposes of the theory that F11's dead microphone starves BLE — the mic costs
4 KB (`214952` before vs `219040` after camera), which is irrelevant here.

**There are exactly two working configurations:**

| Option | Cost | Notes |
|---|---|---|
| **(a)** ESP32 core **< 3.3.7** + NimBLE 1.4.x | Downgrade the core; no code changes | Pins the whole project to an EOL BLE library and an aging core. A dead end, but unblocks a bench demo *today*. |
| **(b)** ESP32 core ≥ 3.3.7 + NimBLE **≥ 2.3.8** | Port the BLE code to the 2.x API | The real fix. `onWrite`/`onRead` callbacks take `NimBLEConnInfo&`, `ble_gap_conn_desc` is replaced, advertising and security APIs moved. Touches every site F1 touches — **do F1 and F20(b) as one job**, not twice. |

**This resequences the whole plan.** Phases 1–3 assume a device that boots. It doesn't.
F20 comes before everything — F1, M1, M2, M3 and the Phase 1 exit test are all unreachable
until BLE initializes. See Phase 0.5.

**Status: FIXED** *(2026-07-16)* — resolved via **option (b)**: the BLE layer was ported to
the NimBLE 2.x API and **F1 was folded into the same pass**, since both rewrite the same
callbacks. The version guard is now inverted — it requires `NIMBLE_CPP_VERSION >= 2.3.8` and
refuses to build against 1.x.

Ported surface (8 sites, all verified against the NimBLE 2.5.0 headers rather than from
memory):

| 1.4.x | 2.x |
|---|---|
| `onConnect(NimBLEServer*)` | `onConnect(NimBLEServer*, NimBLEConnInfo&)` |
| `onDisconnect(NimBLEServer*)` | `onDisconnect(NimBLEServer*, NimBLEConnInfo&, int reason)` |
| `onMTUChange(uint16_t, ble_gap_conn_desc*)` | `onMTUChange(uint16_t, NimBLEConnInfo&)` |
| `onAuthenticationComplete(ble_gap_conn_desc*)` | `onAuthenticationComplete(NimBLEConnInfo&)` |
| `onWrite(NimBLECharacteristic*)` | `onWrite(NimBLECharacteristic*, NimBLEConnInfo&)` |
| `desc->sec_state.encrypted` | `connInfo.isEncrypted()` |
| `setPower(ESP_PWR_LVL_P9)` | `setPower(9)` — dBm; the enum is gone |
| `adv->setScanResponse(true)` | `adv->enableScanResponse(true)` |

All callbacks are now marked `override`, so the next signature change is a compile error
rather than a callback that silently never fires — which is the failure mode that made F1
hard to spot in the first place.

**Verified on hardware** (XIAO ESP32S3 Sense, core 3.3.10, NimBLE 2.5.0). The trap boots and
stays up — a 30-second soak shows **1 boot, 0 asserts, 0 reboots**, versus a reboot every
~3 seconds before:

```
[RTC] Initializing... OK  2026-07-16 18:30:30
[SD] OK (15185 MB)   [CAM] OK (OV3660)   [MIC] OK
[BLE] Advertising as "SmartTrap_001" (passkey 123456)
[IR] Beam intact at startup — all 4 beams OK
>>> System ready. Connect with the SmartTrap app (BLE). <<<
[HEARTBEAT] Det:51 IRtrig:0 Cooldown:0s Beam:Intact BLE:adv WiFi:off
```

Flash cost of the port: **1,394,389 bytes** vs 1,401,586 on 1.4.3 — slightly *smaller*.
RAM: 99,520 vs 99,060 globals. No meaningful change either way; the "1.4.x is lighter"
intuition doesn't hold here.

**Still unverified:** the pairing prompt itself (F1) needs a phone — see the Phase 1 exit
test. The firmware advertises and the `_ENC` flags are set, but nobody has entered the
passkey against this build yet.

---

#### F1 · CRITICAL · Pairing is never triggered; every protected command fails
`SmartTrap_eai6.ino:898-904`

The firmware configures bonding correctly — `setSecurityAuth(true, true, true)`,
`setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY)`, `setSecurityPasskey(BLE_PASSKEY)` — and
`isAuthed()` (`:951-954`) gates `LIST`/`CD`/`GET`/`DELETE`/`RESET`/`SETTIME`/`WIFI`/`USB`
behind `bleEncrypted`. But `bleEncrypted` only flips in `onAuthenticationComplete`, and
**nothing ever causes that callback to fire.**

In BLE, a peripheral triggers pairing by marking a characteristic as requiring encryption;
the central hits *Insufficient Authentication* and prompts the user for the passkey. Both
characteristics here are declared with plain flags:

```cpp
bleNotifyCh = svc->createCharacteristic(BLE_NOTIFY_UUID,
    NIMBLE_PROPERTY::NOTIFY | NIMBLE_PROPERTY::READ);        // no READ_ENC
NimBLECharacteristic* cmdCh = svc->createCharacteristic(BLE_CMD_UUID,
    NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);     // no WRITE_ENC
```

Verified: `_ENC`, `_AUTHEN`, and `startSecurity` appear **nowhere** in the firmware. NimBLE
1.4.x does not send a Security Request on connect on its own, and neither iOS nor Android
initiates pairing spontaneously. So `bleEncrypted` stays `false` forever.

The legacy `AUTH:<password>` path (`:968-972`) would rescue this, but the app never sends
it — `AUTH` appears nowhere in `mobile/src/` (see **M1**). There is no fallback.

**Failure scenario:** user connects → Dashboard populates normally (because `STATUS`,
`DIAG`, `DETECTIONS`, `PING` are deliberately unauthenticated) → taps **Files** →
`ERROR:AuthRequired` → infinite spinner. The Dashboard working is what makes this bug hard
to spot: it looks like a connected, healthy device.

**Fix:** add the encryption flag to the command characteristic. This forces pairing on
first write, which is the intended design:

```cpp
bleNotifyCh = svc->createCharacteristic(BLE_NOTIFY_UUID,
    NIMBLE_PROPERTY::NOTIFY | NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC);
NimBLECharacteristic* cmdCh = svc->createCharacteristic(BLE_CMD_UUID,
    NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::WRITE_ENC);
```

**Caveat:** this makes *all* writes require encryption, including the open `STATUS`/`PING`
commands. That is likely acceptable — and arguably better, since §3 of the protocol doc's
"identify before pairing" goal is already served by the advertised device name. If
pre-bond `STATUS` must genuinely stay open, split it onto a second unencrypted
write characteristic rather than weakening the gate. **Update the protocol doc §3 either
way** — it currently describes a security model the code does not implement.

**Status: FIXED** *(2026-07-16)* — applied as written, folded into the **F20** NimBLE 2.x
port since both rewrite the same callbacks. `READ_ENC` is on the notify characteristic and
`WRITE_ENC` on the command characteristic, so the first write from the app raises the
passkey prompt.

The caveat above was accepted deliberately: the whole service is now bonded, including
`STATUS`/`DIAG`/`DETECTIONS`/`PING`. In practice this *helps* — the app's first `STATUS`
write triggers pairing, which is also the answer to **M1** (the app never sends `AUTH`,
and now it doesn't need to). Protocol doc §3 updated to describe what the code actually
does, closing **D4**.

**Hardware status:** the firmware advertises with the flags set and boots clean (see F20).
~~**The passkey prompt itself is not yet verified**~~ — superseded by the phone test below.

**VERIFIED WITH A PHONE** *(2026-07-16 — Samsung SM-S134DL, Android 13)*. The gate works
end-to-end: the app connects and **`Files` lists the SD card root** (`.Spotlight-V100`,
`events`, `logs`, `daily`). That listing *is* the proof — `LIST` is behind `isAuthed()` →
`bleEncrypted`, and `bleEncrypted` only flips in `onAuthenticationComplete`. A populated
listing is unreachable unless the link encrypted **and** the 2.x callback actually fired.
That closes the loop the port left open: F20 marked all callbacks `override` so a signature
drift becomes a compile error, and this proves the one that matters is invoked at runtime.

Android confirms the bond independently:

```
Bonded devices:
  (Connected) E0:72:A1:F9:AC:49 [ LE ] SmartTrap_001
bt_btm_sec: ... request:encrypt state:encrypted sec_flags:0x3088
```

**The bond is authenticated, not "Just Works"** — which is the part worth checking rather
than assuming, because *both* produce an encrypted link and a working `LIST`, and only one
resists MITM. `sec_flags:0x3088` carries `0x2000` `BTM_SEC_LE_LINK_KEY_AUTHED` (with `0x1000`
LINK_KEY_KNOWN, `0x0080` IN_USE, `0x0008` NAME_KNOWN). Just Works yields a key that is *known
but not authed* — `0x1000` set, `0x2000` clear. So Passkey Entry was genuinely negotiated,
and `BLE_HS_IO_DISPLAY_ONLY` + `setSecurityPasskey` are doing real work. *(Flag decode is
against AOSP `btm_api_types.h` constants; the observable claim is the bit, the naming is the
interpretation.)*

**Still not directly observed: the passkey prompt itself.** The phone was **already bonded**,
so it silently reconnected — correct behaviour (the mobile README promises exactly this), but
it means nobody has watched `123456` be typed against this build. The authenticated key
proves a passkey pairing happened *at some point*; it does not prove the first-contact UX.
**To close this:** forget `SmartTrap_001` in Android Settings → Bluetooth, then reconnect.
`adb shell cmd bluetooth_manager` exposes only `enable`/`disable`, so this cannot be
scripted — it is a manual step. That is the last unproven inch of F1.

---

#### F2 · CRITICAL · Heap allocation inside a critical section → deadlock
`SmartTrap_eai6.ino:927-948`

`bleQueueCommand` runs on the NimBLE host task and assigns an Arduino `String` into the
ring buffer while holding a `portMUX` spinlock with interrupts disabled:

```cpp
portENTER_CRITICAL(&cmdMux);
int next = (cmdHead + 1) % CMD_QUEUE_LEN;
if (next != cmdTail) {
    cmdQueue[cmdHead] = cmd;      // String::operator= → malloc/realloc
    cmdHead = next;
}
portEXIT_CRITICAL(&cmdMux);
```

`processBLECommands` has the same problem on the read side (`cmd = cmdQueue[cmdTail]` is a
`String` copy → `malloc`). The ESP-IDF heap has its own lock; taking it with interrupts
disabled on that core risks deadlock, and allocating in a critical section violates the
FreeRTOS contract outright.

**Failure scenario:** works in every bench test, then hangs after a week in the field with
no serial output and no watchdog trace. This is the worst possible failure mode for a
device mounted on a pole in a maize field.

**Fix:** replace the `String[]` ring with fixed `char` buffers so nothing allocates inside
the lock:

```cpp
#define CMD_QUEUE_LEN  16
#define CMD_MAX_LEN    128
char cmdQueue[CMD_QUEUE_LEN][CMD_MAX_LEN];

void bleQueueCommand(const char* cmd) {
    portENTER_CRITICAL(&cmdMux);
    int next = (cmdHead + 1) % CMD_QUEUE_LEN;
    bool full = (next == cmdTail);
    if (!full) {
        strlcpy(cmdQueue[cmdHead], cmd, CMD_MAX_LEN);   // no heap
        cmdHead = next;
    }
    portEXIT_CRITICAL(&cmdMux);
    if (full) bleSend("ERROR:Busy");                    // see F4 — don't drop silently
    if (strcmp(cmd, "GETCANCEL") == 0) getCancel = true;
}
```

*Note:* the surrounding design is otherwise **correct and worth preserving** — the
`onWrite` callback only enqueues, and all real work (FS, BLE sends) happens in `loop()`.
That is exactly right. Only the allocation needs to go.

---

#### F3 · HIGH · The 23-MTU fallback silently corrupts every download
`SmartTrap_eai6.ino:1095-1097`

The chunk math is correct and then the clamp undoes it:

```cpp
int rawChunk = ((int)bleMTU - 3 - 8) / 2;
if (rawChunk < 8)   rawChunk = 8;      // ← this line is the bug
if (rawChunk > 240) rawChunk = 240;
```

At the default `bleMTU = 23`, max notification payload is `MTU - 3` = **20 bytes**. The
formula correctly yields 6; the clamp then forces 8, producing
`"DATA:"` (5) + 16 hex chars + `"\n"` (1) = **22 bytes**. NimBLE truncates to 20. Two bytes
vanish from every chunk, silently, and the reassembled file is garbage.

`docs/SmartTrap_v2.0_BLE_Protocol.md` §2 explicitly promises this fallback works: *"If
negotiation fails the app falls back to 23-byte (20-byte payload) chunks."* It does not.

**Why it hides:** MTU negotiation to 517 normally succeeds, so this only bites when
negotiation fails or is delayed — and then it corrupts rather than errors.

**Fix:** lower the floor to what a 23-byte MTU can actually carry, and derive it rather
than hard-coding:

```cpp
// payload = MTU-3; "DATA:" = 5, "\n" = 1; hex doubles each byte.
int rawChunk = ((int)bleMTU - 3 - 6) / 2;
if (rawChunk < 1)   rawChunk = 1;
if (rawChunk > 240) rawChunk = 240;
```

At MTU 23 this gives 7 → `5 + 14 + 1 = 20` bytes. Exact fit.

**Consider:** switching `DATA:` from hex to **base64** is a ~33% overhead instead of 100%,
roughly doubling BLE download throughput for a few lines of change on each side. Worth
doing while this code is already open.

---

#### F4 · MEDIUM · Long blocking operations + a 7-deep queue that drops silently
`SmartTrap_eai6.ino:713-759`, `:930-933`, `:1101-1112`

`recordEvent()` blocks `loop()` for **~10.8 s** (10 frames × 1000 ms + warmup + tail), and
`cmdGet` streams a whole file inside `loop()` with `delay(6)` per chunk. Neither
`processBLECommands()` nor `httpServer.handleClient()` runs during those windows. The ring
buffer holds 7 (`CMD_QUEUE_LEN 8`), and `bleQueueCommand` **silently discards** on
overflow — no error to the phone.

**Failure scenario:** a moth triggers a burst while the user is browsing files; the phone's
commands are dropped without response; the app spins forever (compounded by **M2**).
Concurrent HTTP downloads time out.

**Fix:** deepen the queue to 16 and return `ERROR:Busy` on overflow (folded into the F2
patch above). Also add a download watchdog on the app side (**M2**). Longer term, moving
the burst capture off `loop()` onto its own task is the real fix, but the queue + error
response is sufficient for v2.0.

---

#### F5 · MEDIUM · `SETTIME` marks a nonexistent RTC as healthy
`SmartTrap_eai6.ino:1153-1164`

```cpp
if (sscanf(iso.c_str(), "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &s) == 6) {
    rtc.adjust(DateTime(y, mo, d, h, mi, s));
    rtcOK = true;               // ← unconditional, even if rtc.begin() failed
```

If the DS3231 is absent or the I²C bus is broken, `rtcOK` is `false` after init — until a
`SETTIME:` from the app flips it to `true` regardless. Every subsequent `rtc.now()` returns
garbage: `getDatePath()` → `/events/20000101`, all CSV timestamps bogus, `DIAG` reports
`rtc=OK`, and with scheduled sleep enabled `isWithinActiveHours()` makes sleep decisions on
that garbage.

**Fix:**

```cpp
if (!rtcOK && !rtc.begin()) { bleSend("ERROR:NoRTC"); return; }
// ... adjust, then verify the write stuck before trusting it
rtcOK = true;
```

**Status: FIXED** *(2026-07-16)*. `cmdSetTime` now (a) range-checks the parsed fields —
`sscanf` matching six integers said nothing about `2026-47-99` being a date, which would
otherwise have been written to the chip; (b) retries `begin()` once and returns
`ERROR:NoRTC` if the DS3231 is silent, so an absent chip can no longer be declared healthy;
(c) reads the time back and compares epochs, because `adjust()` returns `void` and cannot
report a wedged bus — a chip that ACKs but drops the write now sets `rtcOK = false` rather
than passing. Epochs are compared **unsigned**: `unixtime()` is `uint32_t` and passes
`INT32_MAX` in 2038, inside the range accepted here. Verified against RTClib 2.1.4 sources
and exercised on a host harness with a mock DS3231 (11 cases: absent chip, non-holding chip,
reseat-after-boot recovery, 23:59:59 rollover, year 2099, and four malformed inputs).
`ERROR:NoRTC` is now documented in the protocol doc's `SETTIME` row and error list.

**See F19**, also now fixed — boot used to set `rtcOK = true` on a `lostPower` clock, which
reintroduced exactly what this fix prevents. F5 alone did not make `rtc=OK` trustworthy;
with both applied, presence and validity are required on every path that sets the flag.

---

#### F6 · LOW · Unsanitized path in the HTTP file handler
`SmartTrap_eai6.ino:1246-1254`

`httpHandleFile` passes `?path=` straight to `SD_MMC.open` with no normalization —
`/file?path=/../../secret` reads anything on the card. Mitigated by WPA2 on the SoftAP and
the fact that the card holds only trap data, so this is low-risk in practice. Still worth a
prefix check (`path` must start with `/events`, `/logs`, or `/daily`, and must not contain
`..`) since the fix is three lines.

---

#### F7 · LOW · NimBLE version pin will not compile on a fresh install
`README.md:145`, `SmartTrap_eai6.ino:852-873`

The code uses NimBLE-Arduino **1.4.x** callback signatures (`onConnect(NimBLEServer*)`,
`onAuthenticationComplete(ble_gap_conn_desc*)`). Library Manager now ships **2.x** by
default, where these changed to `onConnect(NimBLEServer*, NimBLEConnInfo&)` etc. A new
contributor following the README gets compile errors.

**Fix:** state the exact version in the README (*"install NimBLE-Arduino **1.4.3**, not
2.x"*), and add a compile-time guard:

```cpp
#include <NimBLEDevice.h>
#if defined(NIMBLE_VERSION_MAJOR) && NIMBLE_VERSION_MAJOR >= 2
#error "SmartTrap v2.0 requires NimBLE-Arduino 1.4.x. Uninstall 2.x via Library Manager."
#endif
```

> **⚠️ SUPERSEDED BY F20 — do not apply the above.** *(2026-07-16, from hardware.)* This
> finding is wrong in both its direction and its mechanism, and acting on it makes things
> worse:
>
> 1. **The direction is backwards.** Pinning to 1.4.x doesn't fix a build inconvenience — it
>    guarantees a **boot loop** on ESP32 core ≥ 3.3.7 (see **F20**). 2.x isn't the hazard to
>    guard against; on a modern core it is the *only* version that runs. The severity was
>    also wrong: LOW, for what is actually the difference between a working device and a
>    brick.
> 2. **The guard is a no-op.** `NIMBLE_VERSION_MAJOR` is **defined by no released version of
>    NimBLE-Arduino** — verified by probing 1.4.3 and 2.5.0 directly. The `#if` never fires,
>    so even on its own terms this code protects nothing. The real macro is
>    `NIMBLE_CPP_VERSION_MAJOR`, from `NimBLECppVersion.h`, which only 2.x ships.
>
> F7's *observation* still holds and is worth keeping: the 1.4.x and 2.x callback signatures
> genuinely differ, so the port in F20(b) is real work. It is the prescription that was
> inverted. See F20 for the guard that was actually applied and verified.

---

### 2.2 Firmware — core

---

#### F8 · CRITICAL · USB Mass Storage races with the device's own filesystem writes
`SmartTrap_eai6.ino:394-423`, `:1345`

`startUSBMassStorage()` sets `usbMscMode = true` — and that flag gates **only deep sleep**
(`:1345`). Verified: those are its only three references in the file. Nothing disarms the IR
interrupt, and nothing blocks FS writes.

So after the app sends `USB`, `loop()` keeps detecting moths and writing JPEGs through the
device's mounted FATFS while the host writes **raw sectors** through `onMscWrite` (which
bypasses FATFS entirely). Both sides cache FAT and directory state independently.

**Failure scenario:** the user mounts the trap over USB to copy images off; a moth triggers
a burst mid-copy; the device's FATFS flushes a stale FAT/directory sector over the host's
(or vice versa) → cross-linked clusters, lost files, or an unmountable card. This also
manufactures exactly the malformed-CSV input that triggers **F10**.

**Fix:** make MSC mode exclusive. Simplest correct version — MSC until reboot:

```cpp
bool startUSBMassStorage() {
    if (!sdOK) return false;
    irInterruptDisable();          // stop new detections
    irLedOff();
    while (isRecording) delay(10); // let an in-flight burst finish
    usbMscMode = true;
    // ... existing MSC init
}
```

…and guard the write paths (`recordEvent`, `logDetection`, `logBeamWarning`,
`checkAndTakeDailyPhoto`) with `if (usbMscMode) return;`.

**Status: FIXED** *(2026-07-16)* — MSC is now exclusive, and the fix goes past what this
finding asked for, because what it asked for is not deployable.

**"MSC until reboot" is wrong for a field device.** The suggested fix above makes the card
safe and leaves the trap bricked: plug in a cable, walk away, and it sits on a pole
pretending to be a disk until somebody drives back out to power-cycle it. A cable must not be
able to permanently disarm a trap. The same objection kills the mitigation this audit reached
for first — *"copy when the beam isn't being triggered"* — which is a procedure, not an
engineering answer, and cannot be honoured in a maize field by the very thing the trap exists
to detect. **Both were rejected by the maintainer, correctly.**

Applied:
- **Exclusive by construction.** `startUSBMassStorage()` sets `usbMscMode` **first**, then
  `irInterruptDisable()` + `irLedOff()`, then drains any in-flight burst — *order is the fix*.
  Reversed, a moth arriving between the disable and the flag still gets a burst written under
  the host's feet. `loop()` returns early in MSC mode: no detection, no FS writes, no daily
  photo. The drain is bounded (15 s) and refuses MSC rather than hanging; it cannot spin today
  (single-task invariant, **F9**) but becomes load-bearing the day **F4** moves the burst to
  its own task.
- **Defence in depth.** `recordEvent`, `logDetection`, `logBeamWarning`, `logDailyPhoto`,
  `checkAndTakeDailyPhoto` each refuse independently. "The caller checks" is the assumption
  that rots, and the cost here is the card.
- **A hole this finding missed.** BLE deliberately stays up in MSC mode, which left `RESET`
  (rewrites the FAT via `removePathRecursive`) and `DELETE` reachable while a host held the
  volume — the same two-writers collision, triggerable from the app. Both now return
  `ERROR:UsbBusy`.
- **Two automatic exits**, which is what makes it field-safe: host **ejects** → reboot into
  detection; host **idle** 5 min (no READ10/WRITE10 at all) → reboot anyway, covering a yanked
  cable, a dead laptop, or an operator who simply left. A real copy keeps the card busy
  continuously, so idle cannot fire mid-transfer. `ESP.restart()` is deferred to `loop()` via
  a flag — restarting from inside the USB callback would tear down the stack mid-call.
- **Visible, not inferred.** LCD shows `USB`; `STATUS` carries `usb=1`; the Dashboard says
  "USB drive mode — not detecting" and explains the recovery. An operator cannot see the cable
  from the app.
- **F12 folded in** — the per-sector open/close of the FS root was itself an FS operation
  issued from the TinyUSB task against the filesystem `loop()` was using. It belonged to this
  race, not to a later throughput pass.

**Verified on hardware** *(XIAO ESP32S3, macOS host, Android 13 app)*. App → USB drive mode →
CDC drops, `/dev/disk5` (15.9 GB FAT32) mounts → **eject** → the trap **rebooted itself**:
`up 0h1m` on the Dashboard within a minute of the eject, detections resumed (76 → 77), all
components OK, IR armed. The eject path is real, not theoretical.

**Known wrinkle — USB CDC does not re-enumerate after the MSC→restart cycle.** The board is
alive and detecting (BLE proves it), but the serial port does not return without a physical
replug; the host never sees a detach/attach. **No field impact** (there is no host on a pole)
and no effect on the fix; it costs a replug on the bench after testing USB mode. Not chased.

**Not verified:** the core guarantee itself — a beam break *during* MSC being refused — needs
someone to break the beam while mounted and confirm the count does not move. Nor is the 5-min
idle timeout exercised (only the eject path was). Both are bench checks, and the exclusivity
argument above rests on the code and the early-return, not on an observation.

---

#### F9 · CRITICAL · `sdMutex` is dead code — it protects nothing
`SmartTrap_eai6.ino:197`, `:516`

```
197: SemaphoreHandle_t sdMutex = NULL;
516:     if (sdMutex == NULL) sdMutex = xSemaphoreCreateMutex();
```

Verified: those are the **only two references in the entire file.** There is not a single
`xSemaphoreTake` or `xSemaphoreGive` anywhere. Every SD access — `recordEvent`,
`logDetection`, `logBeamWarning`, `restoreDetectionCount`, the MSC callbacks, BLE
`cmdGet`/`cmdList`, and all three HTTP handlers — is completely unsynchronized across the
loop task, the TinyUSB task, and the WebServer.

This is worse than having no mutex, because the declaration signals to the next reader that
SD access *is* protected.

**Fix — pick one and be explicit about it:**
- **(a)** Take/give it around every FS access. Correct, but `cmdGet` holds it for the length
  of a whole file transfer, which will starve `recordEvent`.
- **(b) Recommended:** delete `sdMutex` entirely and make the concurrent contexts mutually
  exclusive by construction — MSC becomes exclusive (**F8**), and BLE/HTTP file reads
  already run on the loop task. Then document that invariant in a comment where the mutex
  used to be, so the next person doesn't re-add one.

---

#### F10 · HIGH · Count recovery reads the CSV one byte at a time, unbounded
`SmartTrap_eai6.ino:526-544`

```cpp
while (file.available()) {
    String line = file.readStringUntil('\n');   // one VFS read() per byte
    if (firstLine) { firstLine = false; continue; }
    if (line.length() > 0) lineCount++;
}
```

Two concrete failures:

- **Scale:** a season's log (~100k rows × ~70 B ≈ 7 MB) means millions of single-byte VFS
  reads, blocking `setup()` for **minutes** before BLE ever starts advertising. The user
  sees a trap that won't appear in the scan list.
- **Malformed input:** a CSV with no newline — exactly what **F8** produces — grows the
  `String` toward the whole file size. Arduino `String` allocates from internal heap
  (~300 KB), so the allocation fails, the String self-invalidates, and the loop still
  grinds to EOF → long hang, then `detectionCount = 0`. **The count silently resets to
  zero, which is data loss in the thing the device exists to measure.**

Separately, the count is *"number of data lines"*, so it under-reports if rows were ever
deleted and resets to 0 if the file is missing.

**Fix:** `seek()` to the last ~512 bytes and parse the `detection_num` field out of the last
complete row — O(1) regardless of log size, and it reads the authoritative value rather than
inferring it:

```cpp
void restoreDetectionCount() {
    if (!sdOK) { detectionCount = 0; return; }
    File f = SD_MMC.open("/logs/detections.csv", FILE_READ);
    if (!f) { detectionCount = 0; return; }
    size_t sz = f.size();
    size_t back = sz > 512 ? 512 : sz;
    f.seek(sz - back);
    char buf[513];
    int n = f.read((uint8_t*)buf, back);
    f.close();
    if (n <= 0) { detectionCount = 0; return; }
    buf[n] = '\0';
    // walk back to the start of the last non-empty line, parse field 2
    ...
}
```

---

#### F11 · MEDIUM · Microphone is allocated but never enabled; `DIAG` reports `mic=OK`
`SmartTrap_eai6.ino:589-608`, `:1027`

Verified: `i2s_channel_enable()` appears **zero times** in the file. No audio is ever
captured — `recordEvent` passes `""` as the audio path (`:741`). Yet `micOK = true` and
`DIAG` reports `mic=OK` to the app. The channel holds DMA buffers for nothing, and
`prepareSleep()` calls `i2s_channel_disable()` on a never-enabled channel →
`ESP_ERR_INVALID_STATE` (return value ignored).

**Fix:** decide whether audio is in scope for v2.0. If not, drop the mic init entirely and
reclaim the RAM — that RAM is exactly what BLE + WiFi coexistence needs. If yes, enable and
read the channel. Either way, stop reporting `mic=OK` for a mic that captures nothing; the
`audio_file` column in `detections.csv` should go too, or be filled.

---

#### F12 · MEDIUM · `onMscRead` performs an FS operation on every sector read
`SmartTrap_eai6.ino:384-386`

A pointless open/close of the FS root on every single READ10 — a large throughput hit on
USB transfers *and* an FS operation issued from the TinyUSB task concurrently with `loop()`'s
FS operations (see **F8**). **Fix:** delete it.

---

#### F13 · MEDIUM · MSC callbacks ignore `offset` and silently truncate
`SmartTrap_eai6.ino:388-390`, `:397-399`

`bufsize / sectorSize` truncates: if `bufsize < sectorSize` the loop body never executes and
the function still returns `bufsize`, claiming success — while `onMscRead` leaves `buffer`
uninitialized (host reads garbage) and `onMscWrite` discards the data outright. `offset` is
never applied; the vendor example (`libraries/USB/examples/USBMSC/USBMSC.ino:114-122`) does
honor it.

Latent today because the default `CFG_TUD_MSC_EP_BUFSIZE == 512 == sectorSize` means
`offset` is always 0 — but it is a silent-corruption trapdoor that opens the moment that
config changes. **Fix:** honor `offset`; return `-1` on a non-sector-multiple `bufsize`
instead of reporting success.

---

#### F14 · MEDIUM · `hasDetected` is read from the ISR but is not `volatile`
`SmartTrap_eai6.ino:172` vs `:287`

```
169: volatile bool irTriggered = false;
172: bool hasDetected = false;          // ← read from the ISR at :287
```

Written from loop context at `:752` and `:1149` (`cmdReset`). Unlike its neighbours
`irTriggered` / `lastIRTime` / `lastDetectionTime`, it is a plain `bool`, so the compiler may
reorder or sink the stores. It works today by luck — the ISR happens to reload it per call.
It is still a real violation of the ISR memory contract, and the kind that changes behaviour
on a compiler or optimization-level bump.

**Fix:** `volatile bool hasDetected = false;`

**Status: FIXED** *(2026-07-16)* — applied as written. Two things worth recording, because
both sharpen the finding:

**1. `cmdReset()` is the live race — the recording path isn't.** The detection path
(`:791-792`) writes `lastDetectionTime` then `hasDetected` while the interrupt is *disabled*
(`irInterruptDisable()` at `:757`, re-enabled at `:796`), so it was never exposed.
`cmdReset()` clears the flag at `:1212` with the interrupt **armed** and no bracket. That is
the one site where a sunk store could actually be observed by the ISR — worth naming, since
"it's written from loop context" reads as uniformly safe and isn't.

**2. It was not a no-op — the disassembly proves the fix changes generated code.** Xtensa
emits a `memw` barrier for each volatile access. Before, `hasDetected`'s neighbours each got
one and it did not:

```
  memw                     ← volatile lastIRTime
  l32i.n  a8, a9, 0
  l32r    a8, ... <hasDetected>
  l8ui    a8, a8, 0        ← bare load, no barrier
  memw                     ← volatile lastDetectionTime
  l32i    a8, a8, 0
```

After, the barrier appears on both sides of the contract — the ISR's read:

```
  l32r    a8, ... <hasDetected>
  memw                     ← now emitted
  l8ui    a8, a8, 0
```

…and `cmdReset()`'s write (its `memw` count goes 6 → 7, the new one immediately preceding
the `s8i` that stores `false`). Cost: **20 bytes of flash** (1,394,409 vs 1,394,389). That
is the whole price of the fix.

So the audit's "works today by luck" was right, and more precisely so than it knew: the ISR
*does* reload the value (it's a global read from a non-inlined function, so it must), but it
reloads it **without the barrier its neighbours get**. The latent bug was never the reload —
it was ordering.

**Verified on hardware:** flashed; boots clean, `[IR] Interrupt enabled (FALLING edge, 4
receivers on D7)`, `[IR] Beam intact at startup — all 4 beams OK`, no assert, no reboot.
**Not verified:** an actual beam-break detection under cooldown — that needs someone to break
the beam. The race this fixes is in any case not reproducible on demand; the argument for the
fix is the memory contract and the disassembly above, not a failing test.

---

#### F15 · LOW · No state survives deep sleep → duplicate daily photo, lost cooldown
`SmartTrap_eai6.ino:191-192`

Verified: `RTC_DATA_ATTR` appears **zero times** in the file. `lastPhotoDayTaken` /
`lastPhotoHourTaken` reset to `-1` on every boot, so a wake landing inside
`DAILY_PHOTO_HOUR` retakes the photo and appends a second `daily_photos.csv` row for that
hour. `hasDetected` / `lastDetectionTime` also reset, losing the 60 s cooldown.

`ENABLE_SCHEDULED_SLEEP` is currently `false` (`:147`), so **the entire sleep path is dead
code today** — this is latent until sleep is enabled, which the README's power table
implies is the intended deployment mode. **Fix:** `RTC_DATA_ATTR` on those four variables.

---

#### F16 · LOW · `irLedOff()`'s `digitalWrite` is a verified no-op
`SmartTrap_eai6.ino:310-311`

In core 3.3.10, `__digitalWrite` requires `perimanGetPinBus(pin, ESP32_BUS_TYPE_GPIO)` to be
non-NULL, but `ledcDetach` → `perimanClearPinBus` leaves the pin with no registered bus.
Both calls log `"IO 43 is not set as GPIO"` and return. The LEDs *do* go off — but only
accidentally, because `ledcDetachBus` → `pinMatrixOutDetach` routes the (reset-default 0)
`GPIO_OUT` register to a still-output-enabled pin. Correct behaviour for the wrong reason,
which will break silently on a core upgrade.

**Fix:** `pinMode(pin, OUTPUT);` before `digitalWrite(pin, LOW);`

---

#### F17 · LOW · Daily-photo failure retries with no backoff for a full hour
`SmartTrap_eai6.ino:807-812`

On capture failure the code resets `lastPhotoDayTaken`/`lastPhotoHourTaken` to `-1`, so
`loop()` (10 ms cadence) retries every iteration until the hour rolls over — each attempt
costing 2× `esp_camera_fb_get()` + 200 ms, spamming serial and starving IR/BLE handling for
an hour. **Fix:** an "attempted this hour" flag, or a retry counter with backoff.

---

#### F18 · LOW · `prepareSleep()` leaves the SD card powered
`SmartTrap_eai6.ino:1309-1318`

No `SD_MMC.end()` before `esp_deep_sleep_start()`, so the card stays selected and drawing
current — partly defeating the 14 µA figure in the README's power table. Not a corruption
risk (files are closed after each write). **Fix:** add `SD_MMC.end()` to `prepareSleep()`.

---

#### F19 · MEDIUM · Boot marks an invalid clock healthy — the other half of F5
`SmartTrap_eai6.ino:495-509` · *found 2026-07-16 while fixing F5; not in the original audit*

F5 covered `SETTIME` faking `rtcOK`. The boot path has the mirror defect, and the code
contradicts its own comment. The comment says the warning exists "so field timestamps aren't
silently trusted until the user syncs from the app" — but nothing acts on it:

```cpp
if (rtc.begin()) {
    rtcOK = true;                                   // ← set before the clock is checked
    DateTime now = rtc.now();
    if (rtc.lostPower() || now.year() < 2024) {
        Serial.println("[RTC] *** WARNING: clock invalid/lostPower ... ***");   // warns only
    }
}
```

`rtcOK` conflates two different questions — *"did the DS3231 answer on I²C?"* and *"is its
time trustworthy?"* — and only answers the first. A trap with a dead coin cell boots,
reports `DIAG → rtc=OK`, and timestamps every detection to `/events/20000101`. **The phone
app is never told anything is wrong**, so the user has no reason to send `SETTIME`. The
serial warning is invisible on a pole in a maize field, which is the only place this happens.

This defeats the point of the F5 fix: F5 stops a *bad* `SETTIME` from poisoning `rtcOK`,
while boot poisons it for free. Both paths must agree that `rtc=OK` means "trustworthy".

**Fix** — gate `rtcOK` on validity, not just presence:

```cpp
if (rtc.begin()) {
    DateTime now = rtc.now();
    rtcOK = !rtc.lostPower() && now.year() >= 2024;   // presence AND validity
    if (!rtcOK) Serial.println("[RTC] *** clock invalid — DIAG will report rtc=FAIL until SETTIME ***");
}
```

**This changes field behavior — decide deliberately before applying.** With `rtcOK` false
until synced: the daily photo is skipped (`:786`) rather than filed under a fictional date;
`isWithinActiveHours()` returns `true` (`:1337`) so the trap stays awake instead of sleeping
on a bogus schedule; detection timestamps fall back rather than claiming the year 2000; and
`DIAG` reports `rtc=FAIL`, which is what finally tells the app to call `SETTIME`. Each of
those is arguably more correct than today's behavior, but *skipping the daily photo* is a
real functional change in the field — it is the one to think hardest about. The alternative
is a distinct `rtcTimeValid` flag reported separately in `DIAG`, keeping `rtcOK` as
presence-only and leaving the photo path alone.

**Status: FIXED** *(2026-07-16)* — `rtcOK = !rtc.lostPower() && now.year() >= 2024`, so
presence and validity are both required. Notes from applying it:

- **The daily-photo concern was misplaced, and it argues *for* the fix.** Today a
  `lostPower` trap does not take a working daily photo: `checkAndTakeDailyPhoto` compares
  `h == DAILY_PHOTO_HOUR` against the *fictional* clock, so it fires when the year-2000
  clock reaches 08:00 — an arbitrary real-world moment — and files it under a fake date,
  while `lastPhotoDayTaken` tracks a fictional day. F19 doesn't cost a working feature; it
  stops a misleading one. Nothing was lost by applying it.
- **The downstream fallbacks already existed** and were written for exactly this case; they
  simply never fired, because `rtcOK` was never false for a present-but-invalid chip.
  `getDatePath()` → `/events/unknown`, `getTimestamp()` → `millis()`, `STATUS` → `unknown`,
  `isWithinActiveHours()` → stay awake. No new branches were needed.
- **The fix cannot strand a trap.** `RTC_DS3231::adjust()` clears the oscillator-stop flag
  (verified in RTClib 2.1.4 — `statreg &= ~0x80`), so `SETTIME` both sets the clock and
  makes `lostPower()` false. Dead cell → `rtcOK=false` → `SETTIME` → `rtcOK=true`, and it
  survives the next reboot.
- **The signal reaches the operator.** `DashboardScreen.tsx:34` already renders `diag.rtc`,
  so a dead-cell trap now shows **RTC: FAIL** instead of a confident `OK`, and Settings
  already exposes the sync. Manual, but the loop closes — which it never did before.

Exercised on the host harness alongside F5 (16 cases): dead cell, absent chip, healthy
clock, a stale-but-running clock with OSF clear and year 2000, the full
dead-cell → SETTIME → reboot recovery chain, and confirmation that F19 doesn't weaken F5's
refusal. **Bench-confirm** per the Phase 3 exit test — pull the coin cell.

---

### 2.3 Mobile app

---

#### M1 · CRITICAL · The app never authenticates — no fallback for F1
`mobile/src/ble/protocol.ts:15-30`

`Cmd` has no auth builder and no screen sends one; `AUTH` appears nowhere in `mobile/src/`.
This is the app-side half of **F1**. Fixing F1 (firmware `_ENC` flags) resolves this without
an app change, because the OS handles the passkey prompt.

**If** you instead choose the legacy path, send `AUTH:smart2025` immediately after subscribe
in `TrapClient.connect` — but note that ships a plaintext password over an unencrypted link,
which is strictly worse. **Recommendation: fix F1, leave the app alone here.**

---

#### M2 · CRITICAL · `ERROR:` responses are dropped; the first error wedges the UI forever
`mobile/src/ble/useTrap.tsx:77-118`, `mobile/src/screens/FilesScreen.tsx:30-33`

The message switch in `useTrap` has **no `case 'error'`**. `TrapClient.emit` only intercepts
`fileStart`/`fileData`/`fileEnd`/`cancelled` while `this.dl` is set. `FilesScreen` has no
timeout and never clears `listing` on failure.

**Failure scenario:** tap a file the firmware can't open → `ERROR:NoSuchFile` arrives → is
parsed → is dropped on the floor → `dl` stays set forever. The progress bar freezes at 0%.
**Cancel does nothing**, because the firmware's `getCancel` is only read inside the GET
streaming loop, which isn't running. Every subsequent download is then blocked by both
`if (progress) return` (`FilesScreen.tsx:36`) and `TrapClient.ts:184`'s *"already in
progress"* — **until the app is force-quit.** The same wedge occurs if the trap drops
mid-download.

Note this compounds **F1** exactly: pre-fix, the very first Files tap produces
`ERROR:AuthRequired`, which is dropped, so the user sees a spinner rather than an error
message — which is why F1 presents as "the app is broken" rather than "pairing is required".

**Fix — three parts:**
1. Add `case 'error'` in `useTrap` that clears `listing`, surfaces the reason to the UI, and
   rejects any in-flight download.
2. Have `TrapClient.emit` reject `this.dl` on `kind === 'error'`.
3. Add a watchdog in `TrapClient.downloadFile` — reject if no `fileData` arrives for ~10 s —
   and reject `dl` from the `onDisconnected` handler.

**Status: FIXED** *(2026-07-16)* — all three parts, plus **M10** (which folds in here) and a
fourth the audit didn't ask for. **Verified against the trap on an Android 13 phone.**

**The ~10 s watchdog in part 3 is wrong — it would abort healthy downloads.** `cmdGet` streams
from `loop()`, and `recordEvent()` blocks `loop()` for `JPEG_BURST_COUNT`(10) ×
`JPEG_BURST_INTERVAL_MS`(1000) + 300 ms warmup + 500 ms tail ≈ **10.8 s** (**F4**, confirmed
against `:181-183`). A `GET` issued while a burst is recording waits that entire window before
its first chunk — so a 10 s timer fires *during normal operation*, converting a rare hang into
a routine failure, and precisely in F4's own scenario ("a moth triggers a burst while the user
is browsing files"). Set to **20 s**, which clears the known blocking window with margin. It
can come down if F4's burst ever moves off `loop()`; the constant says so.

Applied:
- `useTrap` gained `case 'error'` → clears `listing`, sets a new `lastError`, which
  `FilesScreen` renders as a dismissible banner. `list`/`cd` clear it so stale errors don't
  linger.
- `TrapClient.emit` rejects an in-flight download on `error` and **consumes** it, so
  `FilesScreen`'s `catch` reports once instead of the banner and the alert both firing. The
  protocol has no correlation IDs, so an `ERROR:` mid-download is *attributed* to the
  download — it's the only in-flight request that can hang forever. Noted in a comment.
- Watchdog armed before the write lands (a `GET` can be silently dropped by the firmware
  queue on overflow — **F4** — in which case no frame ever arrives and the timer is the only
  thing that ends the wait), re-armed on every `fileStart`/`fileData`.
- `onDisconnected` rejects `dl` (**M10**).
- `failDownload` is the single exit for every failure: clear timer, drop `dl`, reject once.

**Verified on hardware** — the Phase 1 exit test's last row, driven against the real trap:

| Check | Result |
|---|---|
| Nonexistent file → `ERROR:NoSuchFile` | **"Download failed / NoSuchFile"** — not a hung spinner |
| Listing still populates | `events`/`logs`/`daily` returned normally |
| Real download still works | `beam_health.csv` — 600 of 600 bytes, byte-exact |

*(The error was triggered by temporarily repointing the ↻ button at `__nope__.csv`, since the
UI only offers files that exist; reverted immediately after. Not yet shown: error-then-
successful-download **in one session** — the two runs were separated by an app restart, because
Fast Refresh remounts `TrapProvider` and its cleanup calls `client.destroy()`. The un-wedge is
argued from `failDownload` nulling `dl` and `finally` clearing `progress`, not observed.)*

**The fourth part — and it found a CRITICAL bug.** `finishDownload` never compared bytes
received against the size `FILE_START` advertised; `FILE_END` only means the firmware stopped
sending. So a short transfer **resolved as success and wrote a corrupt file**. Adding that
check immediately caught **F23**: `detections.csv` is 3,903 bytes on the card and arrives as
2,866 or 3,416 depending on the attempt. The app had been saving those and reporting
*"Downloaded"*. **See F23 — it is worse than everything M2 describes**, and M2's own fix is
what made it visible.

---

#### M3 · CRITICAL · Android 12+ BLE scan returns zero devices
`mobile/src/ble/permissions.ts:9-18`, `mobile/app.json:26-28`

On API 31+ the app requests only `BLUETOOTH_SCAN` and `BLUETOOTH_CONNECT`, never
`ACCESS_FINE_LOCATION`. But `app.json` declares a **plain** `BLUETOOTH_SCAN` with no
`usesPermissionFlags="neverForLocation"` — *and* declares `ACCESS_FINE_LOCATION`. Android
only exempts an app from FINE_LOCATION when `neverForLocation` is asserted; without it, scan
results are withheld until FINE_LOCATION is granted at runtime, which the app never asks for.

**Failure scenario:** an Android 13 user grants both Bluetooth prompts, `startDeviceScan`
fires zero callbacks, and the list sits on *"Scanning for traps…"* forever. Ordering is
otherwise correct — `ScanScreen.tsx:18` does await permissions before scanning.

**Fix (recommended):** assert `neverForLocation` and drop the location permission entirely —
the app has no reason to want location:

```jsonc
// app.json — plugins
["react-native-ble-plx", {
  "isBackgroundEnabled": true,
  "modes": ["central"],
  "neverForLocation": true,
  "bluetoothAlwaysPermission": "SmartTrap uses Bluetooth to connect to your moth trap."
}]
// and remove ACCESS_FINE_LOCATION + BLUETOOTH_SCAN from android.permissions
```

**Alternative:** keep FINE_LOCATION and request it alongside the BT permissions on API 31+.
Worse UX (a location prompt for a moth trap invites denial), same result.

**Status: FIXED** *(2026-07-16)* — applied as written: `neverForLocation: true` on the plugin,
and **both** `BLUETOOTH_SCAN` and `ACCESS_FINE_LOCATION` removed from `android.permissions`.
`permissions.ts` needed no change — requesting `BLUETOOTH_SCAN`/`BLUETOOTH_CONNECT` on API 31+
and `ACCESS_FINE_LOCATION` below it is exactly right once the manifest is correct.

**"and remove … BLUETOOTH_SCAN from android.permissions" is load-bearing, not tidiness —
and the audit didn't say why.** The plugin's `addScanPermissionToManifest`
(`withBLEAndroidManifest.js:58`) is a **no-op if `BLUETOOTH_SCAN` already exists**:

```js
if (!androidManifest.manifest['uses-permission'].find(item => item.$['android:name'] === '…BLUETOOTH_SCAN')) {
    // only here does it attach usesPermissionFlags="neverForLocation"
}
```

Expo emits `android.permissions` entries as plain `<uses-permission>` elements, so the
plugin finds `BLUETOOTH_SCAN` already present and returns without ever attaching the flag.
**Setting `neverForLocation: true` while leaving the array alone silently does nothing.**

**Verified by counterfactual prebuild**, because "the flag is set" and "the flag reached the
manifest" are different claims — the distinction that made **F7** a no-op:

| `app.json` | Generated manifest |
|---|---|
| `BLUETOOTH_SCAN` listed + `neverForLocation: true` | `<uses-permission android:name="…BLUETOOTH_SCAN"/>` — **flag absent** |
| `BLUETOOTH_SCAN` removed + `neverForLocation: true` | `<uses-permission android:name="…BLUETOOTH_SCAN" android:usesPermissionFlags="neverForLocation" tools:targetApi="31"/>` |

**The half-applied fix is worse than the bug.** `addLocationPermissionToManifest` is a
*separate* function with no such early-return, so it caps location at `maxSdkVersion="30"`
regardless. Set `neverForLocation` without clearing the array and you get `BLUETOOTH_SCAN`
**without** the flag (so Android still demands location for scan results) **and**
`ACCESS_FINE_LOCATION` undeclared on API 31+ (so it can never be granted). Today's bug at
least leaves the user a manual grant in system settings as a workaround; that state leaves
none. Anyone applying only the plugin line from this finding lands there.

**Final manifest** (`expo prebuild -p android`, ble-plx 3.5.1):

```xml
<uses-permission-sdk-23 android:name="android.permission.ACCESS_COARSE_LOCATION" android:maxSdkVersion="30"/>
<uses-permission-sdk-23 android:name="android.permission.ACCESS_FINE_LOCATION" android:maxSdkVersion="30"/>
<uses-permission android:name="android.permission.BLUETOOTH_CONNECT"/>
<uses-permission android:name="android.permission.BLUETOOTH_SCAN" android:usesPermissionFlags="neverForLocation" tools:targetApi="31"/>
```

Location survives only for Android ≤11, which still genuinely requires it to scan — so the
`sdk < 31` branch of `permissions.ts` keeps working. On 12+ location is neither declared nor
requested. Note the installed plugin is **3.5.1**, not the `^3.2.1` in `package.json` — the
`^` floated it, so the verification above is against 3.5.1 specifically.

**VERIFIED ON HARDWARE** *(2026-07-16 — Samsung SM-S134DL, Android 13 / SDK 33, the exact
case this finding describes)*. The app scans and **finds `SmartTrap_001` (E0:72:A1:F9:AC:49,
−34 dBm)**.

The device state is the proof, not the screenshot:

```
requested permissions:  android.permission.BLUETOOTH_CONNECT
                        android.permission.BLUETOOTH_SCAN     ← and nothing else
        BLUETOOTH_SCAN: granted=true, flags=[USER_SET|...]
```

**No location permission is requested, granted, or even listed** — `maxSdkVersion=30` means
Android 13 doesn't consider it declared. The app holds `BLUETOOTH_SCAN` + `BLUETOOTH_CONNECT`
and finds the trap. That is precisely what M3 said was impossible before the fix.

**Why an empty list would have proved nothing, and what actually discriminates.** The
pre-fix failure is *silent*: `GattService` drops results for a client lacking location
permission rather than throwing. So "scanner registered, no `SecurityException`, empty list"
is equally consistent with a fixed app and a broken one — and the fixed app's spinner is
pixel-identical to the bug. The only discriminating evidence is a device *appearing* while
no location permission is held. Until the trap was powered on, this finding was
**unverifiable**, not "probably fine". Worth remembering: the natural test here quietly
proves nothing.

Corroborating, from the same run — our app's scanner is a registered client of the stack:

```
GATT Scanner Map:  app_if: 4, appName: net.insectnet.smarttrap
```

**Not verified:** Android ≤11. The `sdk < 31` branch of `permissions.ts` (and **M8**) is
untested — `maxSdkVersion=30` keeps `ACCESS_FINE_LOCATION` available there by design, but no
Android 11-or-below device has run this build.

---

#### M4 · HIGH · Downloaded files are unreachable on iOS
`mobile/src/screens/FilesScreen.tsx:42-47`

Saves to `FileSystem.documentDirectory`, then alerts the user with a `file://` path.
`app.json` sets neither `UIFileSharingEnabled` nor `LSSupportsOpeningDocumentsInPlace`, and
`expo-sharing` is not a dependency — there is no `Sharing` or `Linking` import anywhere.

The bytes→base64 conversion itself is **correct** (`Buffer.from(Uint8Array).toString('base64')`
+ `EncodingType.Base64`), and `res.name.split('/').pop()` correctly strips the full path the
firmware sends in `FILE_START:<path>:<size>`.

**Failure scenario:** the user downloads `detections.csv`, sees *"Saved to app storage"*, and
has no way to get it off the phone. For a research device whose entire purpose is data
collection, this makes the download feature ornamental.

**Fix:** add `expo-sharing`; call `Sharing.shareAsync(dest)` after the write. Also set
`UIFileSharingEnabled: true` so the Files app can see the folder.

---

#### M5 · HIGH · Downloads silently overwrite each other
`mobile/src/screens/FilesScreen.tsx:44`

Device paths are flattened into a single folder: `/events/20260715/img_001.jpg` and
`/events/20260716/img_001.jpg` both land on `SmartTrap/img_001.jpg`. The second download
destroys the first with no warning. Given the firmware names every burst frame with the
same `_fNN` pattern per event dir, collisions are the norm, not the exception.

**Fix:** mirror the device's subdirectory structure under `documentDirectory`, or prefix the
filename with the event dir.

---

#### M6 · MEDIUM · Unhandled promise rejection on refresh
`mobile/src/screens/DashboardScreen.tsx:21-28`

`onRefresh` has `try`/`finally` with **no `catch`**; `refresh()` throws `'Not connected'`
from `TrapClient.send`. It is wired to both a `RefreshControl` and a `Button`, neither of
which consumes the returned promise. Trap goes out of range → pull to refresh → unhandled
rejection → LogBox redbox in dev, silent failure in production. **Fix:** add a `.catch` that
surfaces the disconnect.

---

#### M7 · MEDIUM · Unguarded await in the scan flow
`mobile/src/screens/ScanScreen.tsx:18`, `:31`

`await ensureBlePermissions()` sits **outside** the `try`, and `begin()` is called floating at
`:31`. If `PermissionsAndroid.requestMultiple` throws — which some OEMs do on an undeclared
permission, exactly the situation **M3** creates — it becomes an unhandled rejection instead
of taking the `setError` path. **Fix:** move it inside the `try`; `void begin().catch(...)`.

**Status: FIXED** *(2026-07-16)* — `ensureBlePermissions()` moved inside the `try`, and the
`useEffect` call site is now `void begin()`. `begin()` no longer rejects (it catches
internally), so `void` alone is sufficient and `.catch()` on top would be dead code — the
audit's suggested `void begin().catch(...)` is belt-and-braces for a promise that can't
reject. `onPress={begin}` is fine unchanged: RN's `Pressable` ignores the returned promise.

**Found while fixing it — the same bug one layer down, and it is the more likely one.**
`TrapClient.startScan` opened with `if (error || !device) return;` (`TrapClient.ts:103`),
**silently discarding every scan error**. That is the actual mechanism behind M3's
*"the list sits on 'Scanning for traps…' forever"*: ble-plx stops the scan on error, so the
callback never fires again, and the UI has no idea. M7's unhandled rejection needs an OEM
that throws; **this path needs nothing** — it swallows the ordinary `BluetoothLE is
powered off` and permission errors on every device.

Fixed alongside: `startScan` takes an optional `onError`, stops the scan, and reports.
The error arrives *after* `startScan()`'s promise has resolved, so it can't be thrown —
it lands in a new `scanError` context field that `ScanScreen` renders. Without this, a
residual Phase 1 scan failure on a real phone would present as an eternal spinner with no
diagnostic, which is precisely the debugging position not to be in at the exit test.

---

#### M8 · MEDIUM · Android ≤11 doesn't check whether location *services* are on
`mobile/src/ble/permissions.ts:21-24`

The permission can be granted while the system location toggle is off, in which case BLE scan
silently returns nothing — same dead-end as M3, different cause. **Fix:** check
`hasServicesEnabledAsync` (expo-location) and prompt the user to enable it.

---

#### M9 · MEDIUM · `expo-dev-client` is missing but the start script requires it
`mobile/package.json:7`

`"start": "expo start --dev-client"` but `expo-dev-client` is not a dependency.
`react-native-ble-plx` cannot run in Expo Go, so a dev build is mandatory — the flag without
the package produces a launcher that won't deep-link back. **Fix:**
`npx expo install expo-dev-client`.

**Status: FIXED** *(2026-07-16)* — `npx expo install expo-dev-client` added
`expo-dev-client@~4.0.29`, the SDK 51-matched version (`expo install` resolves against the
SDK, which is why it was used over `npm install`). `npm run start` now has the package its
`--dev-client` flag has always assumed.

---

#### M10 · LOW · No download timeout; no reject on disconnect
`mobile/src/ble/TrapClient.ts:180-192`

`downloadFile` never times out and `onDisconnected` doesn't reject `this.dl`, so a
mid-transfer drop hangs the promise forever. Folded into the **M2** fix.

---

#### M11 · LOW · WiFi URL is inert; the hotspot is never torn down
`mobile/src/screens/FilesScreen.tsx:124-127`

The screen correctly instructs the user to join the SoftAP **manually in Settings** —
nothing attempts a programmatic join, so there is no iOS `NEHotspotConfiguration`
entitlement problem. Two real gaps: `wifi.url` renders as inert text (no `Linking.openURL`,
so the user retypes `http://192.168.4.1/` by hand), and `wifiOff()` is never called on
unmount or disconnect — leaving the trap's AP up and draining battery after the user tabs
away. **Fix:** make the URL tappable; send `WIFI:OFF` on unmount/disconnect, and add a
firmware-side idle timeout (see Phase 4) as the backstop, since the phone may simply walk
away.

---

#### F23 · CRITICAL · Every BLE download silently loses data — `notify()`'s return is ignored
`SmartTrap_eai6.ino:1105-1112` (`bleSend`) · *found 2026-07-16 by downloading a real file to a
real phone while testing **M2**; **not in the original audit***

**BLE file download does not transfer the file.** It transfers *most* of it, silently, and
the app reported success. Measured against `/logs/detections.csv` (**3,903 bytes on the
card**, per `cmdList`'s `entry.size()`), on a Samsung SM-S134DL / Android 13, bonded, MTU
negotiated:

| Attempt | Bytes received | Verdict |
|---|---|---|
| 1 | **2,866** of 3,903 | app said *"Downloaded — Saved 2866 bytes"* ✅ |
| 2 | **3,416** of 3,903 | app said *"Downloaded"* ✅ |
| `beam_health.csv` (600 B) | **600** of 600 | genuinely exact |

**Two different answers for the same file.** The loss is non-deterministic, so it is a race,
not an off-by-one. Small files are exact, which is why nothing caught it: a 600-byte file is
~2 notifications and never backs the queue up.

**Root cause — the send is fire-and-forget:**

```cpp
void bleSend(const String& line) {
    if (!bleConnected || bleNotifyCh == nullptr) return;
    String out = line + "\n";
    bleNotifyCh->setValue((uint8_t*)out.c_str(), out.length());
    bleNotifyCh->notify();      // ← returns bool. Ignored.
    delay(6);   // pace notifications so the phone's stack keeps up
}
```

`NimBLECharacteristic::notify()` returns `false` when the host can't queue the packet (no
mbuf / TX buffers full). Nothing checks it. `delay(6)` is not flow control — it is a guess
about the peer's connection interval, and when the guess is wrong the chunk is dropped on the
floor. `cmdGet` then sends `FILE_END` as if all was well, because it never learns.

**This is the worst failure mode in the system.** The trap exists to collect data. A download
that fails loudly costs a retry; a download that quietly returns 73% of a CSV — *with every
surviving row perfectly well-formed*, so it passes every eyeball check — is corrupted research
data that looks pristine. The first attempt's 2,866-byte file parsed as clean CSV: 46 valid
rows, correct header, proper CRLF terminator, zero malformed lines. Nothing about it says
"truncated" except comparing the byte count to a number nobody was comparing.

**Detection (done, app side).** `TrapClient.finishDownload` now compares bytes received
against the size `FILE_START` advertised and **rejects rather than saving** on mismatch:
*"Incomplete transfer: got 3416 of 3903 bytes. File not saved."* `FILE_END` only ever meant
"the firmware stopped sending" — it was never evidence of completeness, and nothing checked.
That check is what turned this from invisible into a one-line reproduction. **It converts
silent corruption into a loud failure; it does not fix the transfer.**

**Scope decision — 2026-07-16, by the maintainer:** the **Files tab is removed from the app**
rather than shipping a download button that returns quietly-corrupt CSVs. Bulk offload is
**wired USB** (Settings → USB drive mode) until F23 is fixed. The BLE client layer and the
`LIST`/`GET`/`DELETE`/`WIFI` firmware commands are left intact — the protocol doc still
describes them, and the tab reconnects to them once the transfer is trustworthy. This is a
containment measure, not a fix: **F23 stays open and CRITICAL**, and it now also blocks the
feature's return.

> **This moves the data path onto F8, which is also unfixed and also CRITICAL.** USB Mass
> Storage races with the device's own FATFS writes — the trap keeps detecting while mounted,
> so a burst mid-copy can cross-link clusters or leave the card unmountable. F23 loses *some
> bytes*; **F8 can lose the whole card.** The USB path additionally carries **F12** and
> **F13**, and — worth saying plainly — **has never been tested**. The fallback is currently
> less proven than the thing it replaces.
>
> Mitigations, in order of preference:
> 1. **Fix F8** before relying on USB offload. It is the natural next job.
> 2. **Pull the SD card and use a card reader.** Zero firmware involved — no F8, no F12/F13,
>    no F23. The safest way to get data off the trap today, and it needs no code at all.
> 3. Copy only when the beam isn't being triggered, and eject before unplugging. The app now
>    says this at the point of use, which is a warning, not a fix.

**Fix (firmware, not yet done) — pick one:**
1. **Respect the return value.** `while (!bleNotifyCh->notify()) { delay(2); }` with a retry
   bound, so a full queue causes back-pressure instead of loss. Smallest change that makes
   the transfer correct.
2. **Use the callback.** Send the next chunk from `onStatus`/`onNotify` completion rather
   than on a timer — real flow control, no `delay()` guessing.
3. **Add integrity to the protocol.** `FILE_END:<bytes>:<crc32>` so both ends can agree a
   transfer succeeded. Worth doing regardless of 1/2 — the app currently trusts a size the
   firmware never re-verifies.

Also note this **invalidates the F3 fix's premise**: F3 tunes the chunk *size* for a low-MTU
fallback, but chunks are being lost at the *send* layer irrespective of size. Do F23 first, or
F3's exit test ("download a >100 KB file and byte-compare") cannot pass at any MTU.

**Not yet determined:** whether `notify()` is actually returning `false` (needs a serial
counter on the failure path — the trap was on battery, no serial attached), and whether a
second contributor exists in `TrapClient`'s notify framing, which treats a newline-less
fragment as a complete message and discards the remainder (`TrapClient.ts:154-158`). That
path is unreachable at MTU 517 (a 486-byte `DATA:` line fits one notification) but would bite
at a lower negotiated MTU. **Instrument `bleSend`'s return before choosing a fix** — the
mechanism above is inferred from source plus the drop pattern, not yet observed directly.

---

#### F21 · HIGH · The README's build settings cannot produce a working build
`README.md:134-138` · *found 2026-07-16 by building it*

The setup instructions list Board / USB CDC / PSRAM but **never specify a partition
scheme**, so the board default applies — and the firmware doesn't fit. Following the README
verbatim:

```
Sketch uses 1401554 bytes (106%) of program storage space. Maximum is 1310720 bytes.
Error during build: text section exceeds available space in board
```

Measured across schemes (ESP32S3, PSRAM=opi, CDCOnBoot=cdc):

| Partition scheme | Result |
|---|---|
| board default (what the README implies) | **106% — build fails** |
| `min_spiffs` (1.9 MB APP) | 71% — fits |
| `huge_app` (3 MB APP, no OTA/FS) | 44% — fits, most headroom |
| `max_app_8MB` (XIAO 8 MB target) | 16% — fits |

**Fix:** specify the partition scheme in the README. `huge_app` is the natural pick — the
firmware never touches SPIFFS/LittleFS/FFat (verified: storage is `SD_MMC` only), so a
SPIFFS partition is dead weight, and there is no OTA code to need a second app slot.

Worth noting the README also says "Board: `ESP32S3 Dev Module`" while the hardware is a
XIAO ESP32S3 Sense; `esp32:esp32:XIAO_ESP32S3` is the honest target. Both build and both
boot-loop identically (**F20**), so this is a tidiness issue, not the cause — but the Dev
Module target is why the partition default bites.

---

#### F22 · MEDIUM · Arduino cannot open this sketch from a fresh checkout
repo root · *found 2026-07-16*

Arduino requires the sketch folder to share the `.ino`'s name. This repo is
`SmartTrap_eai6/` containing `SmartTrap_eai6.ino`, so opening it prompts to move the file into a
new `SmartTrap/` folder — i.e. the IDE offers to restructure the user's git checkout.
`arduino-cli` refuses outright:

```
Can't open sketch: main file missing from sketch: .../SmartTrap_eai6/SmartTrap_eai6.ino
```

Upstream doesn't have this problem (`SmartTrap/` + `SmartTrap_eai6.ino` match) — it arrived with
the fork's directory name, and is a symptom of the same partial copy as **D2**.

**Fix options:** (a) move the firmware into a `SmartTrap/` subfolder — matches upstream's
layout, and `SetRTC/` already sets that precedent; (b) rename the checkout directory; or
(c) document the build via `arduino-cli` with an explicit sketch path. (a) is cleanest and
survives cloning under any directory name.

**Status: FIXED** *(2026-07-16, by the maintainer)* — resolved a fourth way: the sketch was
renamed `SmartTrap.ino` → **`SmartTrap_eai6.ino`** to match the existing folder. Arduino IDE
and `arduino-cli` now open the repo directly, which is what matters; builds and flashes no
longer need an out-of-tree copy. Git recorded it as a true rename (`R100`), so history
follows the file. All 31 stale `SmartTrap.ino` references across the audit, README, and
`SetRTC.ino` were updated to match.

**One tradeoff to be aware of, not a defect:** the sketch name now diverges from upstream
(`Team-Insect-Net/SmartTrap` ships `SmartTrap.ino`). Git will not automatically pair the two
files when diffing or merging against upstream — you'll need `--find-renames` (usually
automatic) or an explicit path mapping. If tracking upstream matters later, option (a) above
achieves the same result while keeping the upstream filename. Revisit only if that becomes
painful.

---

### 2.4 Documentation & repository

- **D1 · The repository has no commits.** `git init` has been run; everything is untracked.
  There is no rollback point and no history for a change this large. **This should be fixed
  first** — see Phase 0.
- **D2 · This tree is a partial copy of the upstream repo.** *(Confirmed 2026-07-16 — the
  original finding scoped this to README links and asked for confirmation; both are now
  resolved.)* This is **not** a clone of the v1.9 repo: `origin` here is
  `eai6/SmartTrap.git`, upstream is `Team-Insect-Net/SmartTrap.git`, and this tree has no
  commits. Files were copied by hand and the copy was incomplete. Every referenced-but-absent
  path below **exists upstream** at `/Users/edwardamoah/Documents/GitHub/SmartTrap`, so these
  are recoverable by copy, not rewrites:

  | Missing here | Referenced by | Upstream path |
  |---|---|---|
  | `LICENSE` | `README.md:325`, **and every source header** | present at repo root |
  | `smartTrap_client.png` | `README.md` | present at repo root |
  | `hardware.jpeg` | `README.md` | present at repo root |
  | `docs/SmartTrap_v1.0_Field_Guide.md` | `README.md` | `docs/` |
  | `docs/SmartTrap_v1.0_Firmware_Guide.md` | `README.md` | `docs/` |
  | `docs/SmartTrap_v1.0_Hardware_Guide.md` | `README.md` | `docs/` |
  | `docs/SmartTrap_v1.0_Quick_Reference.md` | `README.md` | `docs/` |
  | `SmartTrap_v1.0_Client.html` | `README.md:218` | present at repo root |
  | `SetRTC/SetRTC.ino` | `SmartTrap_eai6.ino:26-27` (see **D5**) | `SetRTC/SetRTC.ino` |

  Two of these are more than cosmetic. `SetRTC/` has runtime consequences (see **D5**), and
  the **missing `LICENSE` is the most serious item in this section**: every source header
  asserts "Licensed under CC BY-NC-SA 4.0 … Attribution required. Non-commercial use only."
  while the tree carries no license text. Should this repo be pushed public as-is, the code
  is published with a license claim it doesn't substantiate — and absent a LICENSE, the
  default is *no* grant, which contradicts the headers' own terms. Restore it before the
  first push, not before the first release.

  Note the original D2 sweep only checked README links, which is why `SetRTC` was missed; and
  it checked them against the *rendered* prose rather than resolving each path, which is why
  `LICENSE` and `SmartTrap_v1.0_Client.html` were missed. When restoring, resolve every local
  link mechanically and grep **source comments** as well as Markdown.
- **D5 · `SmartTrap_eai6.ino:26-27` promises a sketch this repo doesn't ship.** The v2.0 changelog
  says SETTIME means "no more SetRTC sketch needed for routine time-setting, **though SetRTC
  still works**" — but `SetRTC/` was never copied (see **D2**), so the reference dangles.

  This matters beyond a broken cross-reference, and it compounds **F5**. `SETTIME` is in the
  bonded-link command set, so setting the clock currently requires a working BLE pairing —
  which, per **F1/M1**, does not happen at all today. Once F5 lands and `SETTIME` correctly
  returns `ERROR:NoRTC` on a dead I²C bus, there is **no on-device way left to tell "DS3231
  absent" apart from "DS3231 present but unset"** — that distinction only exists in
  `SetRTC.ino`'s boot output, which prints `lostPower` state and probes the bus directly.
  It is the bench fallback for exactly the failure F5 makes visible.

  The sketch is still v2.0-compatible as written: it probes `0x27`/`0x3F` for the LCD and
  falls back to serial-only when absent, which is the screen-less v2.0 hardware case.
  **Fix:** restore `SetRTC/SetRTC.ino` from upstream, then correct its header comment — it
  currently describes v1.9 behavior ("flash the main SmartTrap firmware, which only READS the
  RTC and never overwrites it"), which is false for v2.0.
- **D3 · Protocol doc §2 documents the broken 23-MTU fallback** (**F3**) as working.
- **D4 · Protocol doc §3 documents a security model the firmware doesn't implement**
  (**F1**) — specifically the claim that read-only commands are allowed pre-bond, which is
  moot when bonding never happens. **FIXED 2026-07-16:** §3 now describes what the code
  actually does — the whole service is bonded, the first write of any kind raises the
  passkey prompt, and a phone identifies the trap from the advertised name rather than a
  pre-bond `STATUS`. The §4 "no bond required" heading was corrected to match, and the
  now-unreachable legacy `AUTH:` path is flagged as dead code pending removal.

---

### 2.5 Hardware assumption to verify on the bench — *not a confirmed defect*

**H1 · IR receiver polarity and AGC.** `IR_BEAM_BROKEN_STATE = LOW` (`:130`) is *internally*
consistent — `FALLING` is the edge into `LOW`, so the ISR fires on entry to the state the
code calls "broken". But `README.md:89` specifies **"38kHz module ×4"**, and standard 38 kHz
demodulators (TSOP-class) are **active-low**: output goes LOW *when carrier is detected* —
i.e. when the beam is **intact**. If those are TSOP parts, the polarity is **inverted**, and
`checkBeamHealth` would push `BEAM:BLOCKED` to the app whenever the beams are healthy.

Two further concerns with the same parts: their outputs are open-drain and wired-OR to LOW if
*any* receiver sees carrier (which changes what a 4-beam parallel array actually reports), and
TSOP AGC **suppresses a continuous carrier** after a few hundred ms — and this design emits a
continuous 38 kHz carrier (`:297-305`).

This cannot be resolved from source. **Action: scope D7 on the bench** with the beams intact
and broken, and confirm the exact receiver part number. If they are TSOP-class, this needs a
pulsed carrier (e.g. 600 µs bursts at ~10 Hz) rather than a continuous one, which is a
meaningful firmware change — do this measurement **before** Phase 3, since the outcome could
add work.

---

## 3. Verified clean — do not chase these

These were checked and are correct. Listed so the remediation doesn't waste time on them:

- **Camera framebuffers — no leak.** Every path returns the fb, including the `!fb` and
  `fb->len == 0` branches (`:653/656`, `:667/673/696`, `:801/802`, `:805/809/829`).
- **File handles — no leak.** All explicitly closed, *and* the early-return paths
  (`cmdList:1056`, `cmdGet:1087`) are safe anyway: `fs::File` holds a
  `shared_ptr<VFSFileImpl>` whose destructor calls `close()`.
- **All `sprintf` buffers are correctly sized.** `getTimestamp` buf[20] needs 16; `getDatePath`
  buf[24] needs 17; `recordEvent` buf[20] needs exactly 20; `frameNum[4]` needs 3; daily
  `path[40]` needs 23; `logDailyPhoto` row[80] needs ~51. No overflow.
- **The ISR is otherwise correct.** `IRAM_ATTR` present; `millis()` is IRAM-safe on ESP32;
  `irTriggered`/`lastIRTime`/`irTransitionCount` are volatile and 32-bit (atomic); only the
  ISR writes the counter. `hasDetected` (**F14**) is the sole gap.
- **The BLE command pipeline design is sound.** The `onWrite` callback only enqueues; all
  work happens in `loop()`; no BLE-stack or FS calls from callback context. Only the
  allocation inside the lock (**F2**) is wrong. **`GETCANCEL` mid-transfer genuinely works**
  — it's set directly from the callback task, not via the queue, which is a nice touch.
- **Init ordering degrades safely.** Every SD/camera use is guarded by `sdOK`/`cameraOK`; a
  failure degrades rather than crashes.
- **`totalBytes()/sectorSize()` (`:409`) is not a bug** — `SD_MMC::numSectors()` is defined as
  exactly that expression.
- **Protocol parity is exact.** Every `slice()` offset in `protocol.ts` matches its firmware
  prefix; `FILE:`/`FILE_START:` use `lastIndexOf(':')`, correctly handling paths containing
  colons. `WIFI:SSID=` parsing matches the firmware's emission.
- **`mem`/`sd` state populates correctly.** `cmdDiag` pushes `MEMORY:` + `SDINFO:` unprompted
  after `DIAG`, so `refresh()` sending only STATUS+DIAG is sufficient.
- **`currentDir` stays in sync.** `cmdList` sets it, so cwd-relative `GET:`/`DELETE:` match
  the UI's displayed path.
- **No navigation library is missing.** `App.tsx` switches tabs by conditional render. Every
  import across all 9 mobile files resolves against `package.json`.
- **No impossible-on-iOS WiFi flow.** The app instructs a manual join; nothing needs
  `NEHotspotConfiguration`.

---

## 4. Remediation plan

Ordered by dependency, not just severity. Each phase ends in a testable state.

### Phase 0 — Establish a baseline *(30 min)*

Nothing else should start until there's a rollback point.

1. Commit the current tree as-is, unmodified: `v2.0-wip: BLE firmware + RN app (pre-audit)`.
2. Commit `backup/SmartTrap_v1.9.ino` alongside it — the last known-good field firmware.
3. Add `docs/SmartTrap_v2.0_Audit.md` (this file).
4. Confirm `mobile/.gitignore` covers `node_modules/`, `ios/`, `android/`, `.expo/`.
5. **D2/D5** — restore the partial copy from upstream (`Team-Insect-Net/SmartTrap`): the
   `SetRTC/` sketch, then the README assets and v1.0 guides per the D2 table. Fix
   `SetRTC.ino`'s v1.9-era header while doing it. Do this **as its own commit, after** step 1,
   so the pre-audit tree stays an honest baseline. `SetRTC/` is a prerequisite for the **F5**
   exit test in Phase 3 — restore it now so the bench check isn't blocked later.
6. Branch: `fix/v2.0-audit`.

### Phase 0.5 — Make the device boot *(NEW — blocks everything)*

*Added 2026-07-16 after flashing hardware. Phases 1–3 below assume a device that boots;
it does not. Nothing downstream is testable until this is done — the Phase 1 exit test
("app scans → finds SmartTrap_001") cannot pass while the trap reboots every 3 seconds.*

| Fix | Where | Note |
|-----|-------|------|
| ~~**F20** — resolve the NimBLE/core incompatibility~~ | ~~`SmartTrap_eai6.ino:67`~~ | **done 2026-07-16** — took option (b): ported to NimBLE 2.x, **F1 folded in**. Guard now requires ≥ 2.3.8. |
| ~~**F21** — README build settings don't produce a working build~~ | ~~`README.md:134-138`~~ | **done 2026-07-16** — partition scheme documented; `huge_app` / `max_app_8MB`. |
| ~~**F22** — sketch folder name ≠ sketch name~~ | ~~repo root~~ | **done 2026-07-16** — renamed to `SmartTrap_eai6.ino`; the repo now builds and flashes in place. |
| ~~**F7**~~ | — | **Do not apply.** Superseded by F20; its guard is a no-op and its direction is backwards. |

**Exit test:** flash, open the serial monitor, and watch it *keep running* — banner, `[RTC]`,
`[SD]`, `[CAM]`, `[MIC]`, then BLE advertising, with no `assert failed` and no `Rebooting...`.
Confirm `SmartTrap_001` is visible from a phone's BLE scanner. That is the real Phase 1
precondition. Until it holds, every finding below is theory.

**PASSED** *(2026-07-16, hardware)* — 30-second soak: 1 boot, 0 asserts, 0 reboots;
`[BLE] Advertising as "SmartTrap_001"`, `>>> System ready`, heartbeat reporting `BLE:adv`.
Run `./tools/trap.sh boot` to reproduce. The remaining half of the exit test — *seeing
`SmartTrap_001` from a phone's scanner* — needs a phone and is untested.

### Phase 1 — Make the app functional *(half a day)*

The "app is dead" trio. After this the happy path works end-to-end.
**Blocked on Phase 0.5** — none of this is reachable while the device boot-loops.

| Fix | Where | Note |
|-----|-------|------|
| ~~**F1** — add `WRITE_ENC` / `READ_ENC`~~ | ~~`SmartTrap_eai6.ino:898-904`~~ | **done 2026-07-16** — folded into the F20 NimBLE 2.x port. Passkey prompt itself still unproven. |
| ~~**M3** — `neverForLocation`, drop `ACCESS_FINE_LOCATION`~~ | ~~`mobile/app.json`~~ | **done 2026-07-16** — verified in the generated manifest, incl. a counterfactual proving the half-fix is a silent no-op. Rebuild, not reload. |
| ~~**M7** — guard the await in the scan flow~~ | ~~`ScanScreen.tsx`~~ | **done 2026-07-16** — pulled forward from Phase 3; it's the same swallowed-error path as M3's spinner. Also un-swallowed `startScan`'s errors. |
| ~~**M9** — add `expo-dev-client`~~ | ~~`mobile/package.json`~~ | **done 2026-07-16** — `expo-dev-client@~4.0.29`. |
| **M2** — handle `case 'error'`, reject `dl`, add watchdog | `useTrap.tsx`, `TrapClient.ts` | **Still open** — the last Phase 1 item. Turns the next failure into a message instead of a spinner. |
| ~~**F7** — pin NimBLE 1.4.x + `#error` guard~~ | — | **Do not apply.** Superseded by F20; direction backwards, guard a no-op. |

**Exit test:** flash → app scans → finds `SmartTrap_001` on **both** an Android 13 device and
an iPhone → pairs with passkey `123456` → Dashboard populates → **Files lists `/logs`** →
download `detections.csv` → contents match the card. Then deliberately request a nonexistent
file and confirm an *error message* appears rather than a hung spinner.

**PARTIALLY PASSED** *(2026-07-16 — Samsung SM-S134DL, Android 13 / SDK 33)*. Debug APK built
(`assembleDebug`, 5m41s) and installed; Metro over `adb reverse`.

| Step | Result |
|---|---|
| App scans → finds `SmartTrap_001` | **PASS** — E0:72:A1:F9:AC:49, −34 dBm, no location permission held (**M3**) |
| Connects & bonds | **PASS** — authenticated LE bond, `sec_flags:0x3088` (**F1**) |
| Files lists the SD root | **PASS** — `events`, `logs`, `daily` returned over the bonded link |
| Pairs *with the passkey prompt* | **NOT OBSERVED** — phone was already bonded; forget the device in Settings to see first-contact |
| Dashboard populates | **NOT CHECKED** this run |
| Download `detections.csv`, byte-compare | **NOT DONE** |
| Nonexistent file → error, not a spinner | **NOT DONE** — blocked on **M2**, still open |
| iPhone, both halves | **NOT DONE** — no iOS device |

The Android happy path to *Files listing* is real. The last two rows are the ones that still
matter: the error path is **M2**, which is the remaining Phase 1 item, and until it lands a
failed download still wedges the UI regardless of everything proven above.

### Phase 2 — Stop corrupting data *(1 day)*

| Fix | Where |
|-----|-------|
| **F8** — make MSC exclusive; disarm IR; gate FS writes | `SmartTrap_eai6.ino:394-423` |
| **F9** — delete `sdMutex`; document the single-task invariant | `:197`, `:516` |
| **F2** — fixed `char` ring buffer; no heap in the critical section | `:927-948` |
| **F3** — fix the chunk floor (**and consider base64**) | `:1095-1097` |
| **F10** — `seek()`-based count recovery | `:526-544` |
| **F13** — honor `offset`; `-1` on partial sector | `:388-399` |
| **F12** — delete the per-sector root probe | `:384-386` |

**Exit test:** mount over USB while forcing detections (break the beam repeatedly) → unmount
→ `fsck`/Disk Utility reports a clean card → reboot → `detectionCount` matches the CSV's last
`detection_num`. Separately: download a >100 KB file over BLE and byte-compare against the
card. Then power-cycle 20× with a 7 MB `detections.csv` present and confirm BLE advertises
within a couple of seconds each time.

### Phase 3 — Field robustness *(half a day)*

**Run the H1 bench check first** — if the receivers are TSOP-class, add pulsed-carrier work
to this phase.

| Fix | Where |
|-----|-------|
| ~~**F5** — don't fake `rtcOK` on `SETTIME`~~ | ~~`:1153-1164`~~ — **done 2026-07-16** |
| ~~**F19** — boot must not mark a `lostPower` clock healthy~~ | ~~`:495-509`~~ — **done 2026-07-16**; `rtc=OK` now means trustworthy on both paths |
| **F14** — `volatile bool hasDetected` | `:172` |
| **F4** — queue depth 16 + `ERROR:Busy` | `:930-933` (folded into F2) |
| **F11** — drop the mic (or enable it); stop reporting `mic=OK` | `:589-608`, `:1027` |
| **M4** — `expo-sharing` + `UIFileSharingEnabled` | `FilesScreen.tsx`, `app.json` |
| **M5** — mirror subdirectories on download | `FilesScreen.tsx:44` |
| **M6**, **M7** — catch the rejections | `DashboardScreen.tsx`, `ScanScreen.tsx` |

**Exit test:** pull the RTC and confirm `SETTIME` returns `ERROR:NoRTC` rather than
poisoning every timestamp — then reseat it and confirm `SETTIME` recovers *without* a reboot
(the fix retries `begin()`). Flash `SetRTC` (restored in Phase 0, per **D5**) and confirm its
boot output distinguishes "RTC not found" from "RTC present, `lostPower` true". That pair is
the check: F5 makes the bad clock *refuse*, SetRTC tells you *why*. If **F19** is applied,
also pull the coin cell and confirm `DIAG` reports `rtc=FAIL` rather than `rtc=OK` alongside
year-2000 timestamps. Download two same-named frames from different event days and confirm
both survive. Trigger a burst while browsing files and confirm the app gets `ERROR:Busy`, not
silence.

### Phase 4 — Power & polish *(half a day)*

- **F15** — `RTC_DATA_ATTR` on the four sleep-crossing variables. **Do this before enabling
  `ENABLE_SCHEDULED_SLEEP`**, which is currently `false` and disables the whole power story
  the README advertises. Enabling sleep is itself a decision worth making explicitly.
- **F18** — `SD_MMC.end()` in `prepareSleep()`.
- **F16** — `pinMode` before `digitalWrite` in `irLedOff()`.
- **F17** — daily-photo retry backoff.
- **F6** — sanitize the HTTP `path` argument.
- **M8** — check location services on Android ≤11.
- **M11** — tappable WiFi URL; `WIFI:OFF` on unmount; **add a firmware-side AP idle timeout**
  (e.g. drop the AP after 5 min with no HTTP request) as the backstop.
- **D2/D3/D4** — reconcile the README's broken links; update protocol doc §2 (chunking) and
  §3 (security) to match the shipped behaviour.

**Exit test:** measure deep-sleep current and compare against the README's 14 µA claim. If it
doesn't match, the power table is fiction and should be corrected rather than the measurement
explained away.

### Phase 5 — Verification before field deployment

1. **48-hour soak** with BLE connected, periodic bursts, and the WiFi AP cycled — watch
   `minHeap` in `DIAG` for a downward trend (BLE + WiFi + camera coexistence is the RAM
   scenario this whole design is betting on, and it has never been proven).
2. **Two-phone pairing test** — confirm bond persistence across app restart and device
   power-cycle on both platforms.
3. **Range test** at the actual deployment geometry.
4. **Fresh-clone build** on a clean machine, following only the README, on both platforms —
   this is what catches the D2/F7 class of problem.

---

## 5. Summary

| Phase | Focus | Findings | Est. |
|-------|-------|----------|------|
| 0 | Baseline & branch | D1 | 30 min |
| 1 | Make the app work | F1, F7, M2, M3, M9 | ½ day |
| 2 | Stop data corruption | F2, F3, F8, F9, F10, F12, F13 | 1 day |
| 3 | Field robustness | F4, F5, F11, F14, M4, M5, M6, M7 | ½ day |
| 4 | Power & polish | F6, F15–F18, M8, M11, D2–D4 | ½ day |
| 5 | Soak & verify | — | 2 days elapsed |

**26 findings: 5 critical, 3 high, 9 medium, 7 low, 1 doc cluster, 1 bench item.**

The design does not need rework. The contract is sound, the radio split is right, the app
mirrors the protocol faithfully, and the BLE pipeline architecture is well thought through.
What it needs is Phase 1 to make it run, Phase 2 to make it safe, and an honest soak test
before anything goes on a pole.

Two items deserve a decision rather than a patch: whether the **microphone** is in scope for
v2.0 (**F11** — dropping it reclaims the RAM that BLE+WiFi coexistence needs), and whether
**scheduled sleep** ships enabled (**F15** — it is `false` today, which quietly invalidates
the README's entire battery-life table).
