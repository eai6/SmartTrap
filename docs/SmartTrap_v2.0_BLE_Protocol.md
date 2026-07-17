# SmartTrap v2.0 — BLE + WiFi Protocol Contract

This is the wire contract between the **SmartTrap firmware** (ESP32‑S3) and the
**React Native mobile app**. Both sides must agree on this document.

v2.0 removes the physical **button** and **LCD**. Everything the button and LCD
used to do is now done over Bluetooth Low Energy from the phone:

| Old (v1.x)                         | New (v2.0)                                  |
| ---------------------------------- | ------------------------------------------- |
| LCD shows time / count / warnings  | App **Dashboard** (live over BLE notify)    |
| Button → USB drive mode at boot    | App **Files** screen (BLE download / WiFi)  |
| Button short‑press → LCD backlight | *(removed — no screen)*                     |
| Button long‑press → BLE toggle     | BLE is always advertising                   |
| Button wake from deep sleep        | RTC **timer** wake only                     |

---

## 1. Transport overview

Two radios, used for different jobs:

- **BLE (always on):** control, live status, detection counts, reading small
  files (CSV logs), configuration (set RTC, reset). This is the primary
  "human interface" that replaces the button + LCD.
- **WiFi SoftAP (on demand):** raised only when the user asks to bulk‑download
  images. A moth event is a 10‑frame JPEG burst (~300–500 KB); that is painfully
  slow over BLE, so the device stands up a tiny HTTP file server and the phone
  pulls images at WiFi speed. Torn down when done to save power.

BLE stack on the device is **NimBLE‑Arduino**, chosen over the default Bluedroid
stack because it uses far less RAM — that is what makes BLE coexist with the
camera framebuffers (the reason BLE was removed back in v1.5).

---

## 2. GATT profile

Custom "Nordic‑UART‑like" service. UUIDs are unchanged from the v1.0 web client
so older tooling keeps working.

```
Service   4fafc201-1fb5-459e-8fcc-c5c9c331914b   "SmartTrap"

  NOTIFY  beb5483e-36e1-4688-b7f5-ea07361b26a8   device → phone   (notify)
  CMD     beb5483e-36e1-4688-b7f5-ea07361b26a9   phone → device   (write / write-no-resp)
```

- **CMD** — the phone writes UTF‑8 command lines here (see §4).
- **NOTIFY** — the device streams UTF‑8 response lines and file chunks here.
  The phone must subscribe (enable notifications / CCCD) right after connecting.

**Advertising:** device advertises the service UUID and a name of the form
`SmartTrap_XXX` (from `DEVICE_NAME`). The app filters on the service UUID and/or
the `SmartTrap` name prefix.

**MTU:** the app requests an MTU of **517** on connect. The device honours the
negotiated MTU for notify payloads. Larger MTU ≈ faster file reads. If
negotiation fails the app falls back to 23‑byte (20‑byte payload) chunks.

---

## 3. Security

- The link is **encrypted via BLE bonding** (NimBLE `setSecurityAuth(bond, mitm,
  sc)`), with a static **6‑digit passkey** shown in the trap's documentation /
  set in firmware (`BLE_PASSKEY`, default `123456`).
- First connection: the phone is prompted to pair and enter the passkey. The OS
  stores the bond; later connections are silent.
- **Every command requires a bonded link — including `STATUS`, `DIAG`,
  `DETECTIONS`, and `PING`.** The CMD characteristic is declared `WRITE_ENC` and the
  NOTIFY characteristic `READ_ENC`, so the *first write of any kind* returns
  Insufficient Authentication, which is what makes the phone show the passkey prompt.
  There is no pre‑bond command surface.
- A phone identifies the trap **before** pairing from the advertised device name
  (`SmartTrap_001`) and service UUID — it does not need `STATUS` for that.
- The legacy plaintext `AUTH:<password>` command still exists in the firmware, but it
  is now unreachable in practice: you cannot write `AUTH:` without already having an
  encrypted link, which is the thing `AUTH:` was there to substitute for. Treat it as
  dead code pending removal.

> **Changed 2026-07-16.** This section previously said read‑only commands were
> "allowed pre‑bond so a phone can identify the trap before pairing". That described
> an intent the firmware never implemented — and worse, *nothing* triggered pairing at
> all, so the bonded commands were simply unreachable and the app hung on the first
> tap of Files (audit **F1**/**M1**/**D4**). The `_ENC` flags fix that; the cost is
> that the pre‑bond read surface is gone. If it is ever genuinely needed, add a second
> *unencrypted* characteristic for it rather than removing these flags — dropping them
> disables pairing entirely and returns you to the original bug.

---

## 4. Command reference (phone → device, written to CMD)

All commands are UTF‑8 text, one command per write, no trailing newline required.

### Read‑only (non‑destructive — but still requires a bonded link, see §3)

| Command       | Purpose                                            |
| ------------- | -------------------------------------------------- |
| `STATUS`      | Device identity, time, schedule, mode, det count   |
| `DIAG`        | Component health, memory, storage                  |
| `DETECTIONS`  | Current detection count only                       |
| `PING`        | Liveness; device replies `PONG`                    |

### Authenticated (bonded link required)

| Command                         | Purpose                                     |
| ------------------------------- | ------------------------------------------- |
| `LIST:<path>`                   | List a directory (defaults to CWD)          |
| `CD:<dir>` / `CD:..`            | Change working directory                    |
| `GET:<name>`                    | Download a file over BLE (hex‑chunked)      |
| `GETCANCEL`                     | Abort an in‑progress `GET`                  |
| `DELETE:<name>`                 | Delete a file                               |
| `RESET`                         | Delete `/events` + `/logs`, count → 0       |
| `SETTIME:YYYY-MM-DD HH:MM:SS`   | Set the DS3231 RTC. `OK:SETTIME`, or `ERROR:BadTimeFormat` (unparseable / out of range) / `ERROR:NoRTC` (chip absent or write didn't stick — the clock is **not** set; do not trust timestamps) |
| `WIFI:ON` / `WIFI:OFF`          | Raise / drop the image‑download WiFi hotspot|
| `USB`                           | Start USB Mass Storage (wired offload)      |

---

## 5. Response reference (device → phone, streamed on NOTIFY)

Each response is a UTF‑8 line. Structured lines are `PREFIX:key=val,key=val`.

### STATUS
```
STATUS:name=SmartTrap_001,v=2.0,uptime=3h12m,time=2026-07-16 21:04:33,
       sched=20:00-06:00,active=YES,det=142,rec=0,cool=0
```
`rec` is `1` while a JPEG burst is capturing. `cool` is **seconds remaining** in the
post-detection cooldown (`0` when not cooling down).

**While `rec=1` or `cool>0` the trap is blind** — the ISR drops beam breaks without
counting them, so no detection can occur and none is recorded. Both are carried on `STATUS`
so an app that connects mid-cooldown, with no `REC:START`/`EVENT` to learn from, does not
mistake a busy trap for an idle one. Total blind time per moth is the burst (~11 s) plus the
remainder of `POST_DETECTION_COOLDOWN_MS` (15 s), measured from the moment of detection.

### DIAG
```
DIAG:cam=OK,mic=OK,sd=OK,rtc=OK,ble=OK,ir=CLEAR
MEMORY:heap=182KB,psram=3901KB,minHeap=140KB
SDINFO:total=29.7GB,used=1.2GB,free=28.5GB,pct=4
```
`ir` is `CLEAR` (beam intact) or `BLOCKED`.

`rtc=OK` means **the time is trustworthy**, not merely that the DS3231 answered. A chip
that responds but lost power (dead coin cell, reading 2000-01-01) reports `rtc=FAIL` — the
clock is present but its time is fiction, and the device says so rather than timestamping
detections with it. `rtc=FAIL` is the cue to send `SETTIME`; the device recovers as soon as
you do. While it is `FAIL`, `STATUS` reports `time=unknown` and events are filed under
`/events/unknown` rather than a made-up date.

### DETECTIONS
```
DETECTIONS:142
```

### CONFIG / SET — runtime settings *(bonded link required)*
Settings live in the trap's NVS and survive reboots. `CONFIG` reads them:
```
CONFIG:name=SmartTrap_001,burst=10,cool=15,coolmin=15,passkey=123456,burstms=1000
```
`SET:<key>=<value>` writes one key. The trap replies `OK:SET:<key>` (plus `:REBOOT` when
the change needs a restart), optionally a `NOTE:`, then **echoes the effective `CONFIG`** —
so the app never has to guess what actually took:
```
SET:burst=30
  → OK:SET:burst
    NOTE:cooldown raised to 35s to cover the burst
    CONFIG:name=SmartTrap_001,burst=30,cool=35,coolmin=35,passkey=123456,burstms=1000
```

| Key | Range | Effect |
|---|---|---|
| `burst` | 1–60 frames | Images per detection. Duration = `burst × burstms + 300ms` warmup. |
| `cool` | 1–3600 s, **≥ `coolmin`** | Post-detection blind window, timed from detection. |
| `name` | 1–20 chars | BLE advertised name + WiFi SSID. **Needs reboot.** |
| `passkey` | exactly 6 digits | BLE pairing passkey. **Needs reboot.** |

**`cool` and `burst` are coupled, and the firmware enforces it.** The cooldown must exceed
the burst duration or the window expires *inside* the capture and stops suppressing anything
— every break the instant a burst ends would count, which is the double-counting the cooldown
exists to prevent. `coolmin` is the floor implied by the current `burst` (burst duration + 4 s).
Raising `burst` **auto-raises `cool`** to the new floor and says so via `NOTE:`; lowering
`cool` below the floor is **rejected** with `ERROR:CooldownTooShort:<floor>` rather than
clamped, because a clamp turns a typo into a setting you didn't ask for.

Rejections change nothing: `ERROR:BurstRange`, `ERROR:CooldownRange`,
`ERROR:CooldownTooShort:<floor>`, `ERROR:NameLength`, `ERROR:PasskeyFormat`,
`ERROR:UnknownKey`, `ERROR:BadSet`.

**Changing `passkey` does not break existing bonds** — a bond keys on the LTK, not the
passkey, so paired phones keep working and only *new* pairings need the new code. Lose it and
unpair every phone, and the trap needs re-flashing.

### REBOOT *(bonded link required)*
```
REBOOT  →  OK:REBOOT
```
Restarts the trap. Needed to apply `name`/`passkey`, both of which are baked in at
`NimBLEDevice::init()`.

### Live detection push (unsolicited)
A detection pushes **two** lines, ~11 seconds apart — the burst blocks `loop()` for its whole
duration, and without the first line the app would look idle through the most interesting
11 seconds of the night.

**1. Burst started** — sent immediately on detection, carrying the new count:
```
REC:START:143
```

**2. Burst finished** — sent when the frames are on the card:
```
EVENT:det=143,time=2026-07-16 21:05:10,frames=10,dir=/events/20260716,cool=4
```
`cool` is the cooldown **remaining at the instant this was sent**, not the total. The burst
has already consumed most of the window (cooldown is timed from detection, not from the end
of the burst), so an app that counts the full `POST_DETECTION_COOLDOWN_MS` down from
receiving `EVENT` would overstate the blind time by ~11 s. Count down from `cool`.

The app increments the counter and can badge a "new capture available".

### Beam health push (unsolicited)
```
BEAM:BLOCKED   |   BEAM:RESTORED
```

### Directory listing (`LIST` / `CD`)
```
PATH:/logs
DIR:<name>            (one line per subdirectory)
FILE:<name>:<bytes>   (one line per file)
LIST_END
```

### File download (`GET`) — BLE path
```
FILE_START:<name>:<sizeBytes>
DATA:<hex>            (repeated; each chunk fits the negotiated MTU)
DATA:<hex>
...
FILE_END
```
`GETCANCEL` → device replies `CANCELLED` and stops.
Each `DATA:` payload is lowercase hex of raw file bytes. The app concatenates
decoded bytes until it has `sizeBytes`, then saves the file.

### WiFi handoff (`WIFI:ON`)
```
WIFI:SSID=SmartTrap_001,PASS=trap12345,IP=192.168.4.1,URL=http://192.168.4.1/
```
`WIFI:OFF` → `WIFI:DOWN`.

While the hotspot is up the device serves a minimal HTTP API (see §6). The phone
joins the SSID and pulls images fast, then sends `WIFI:OFF`.

### Acks / errors
```
OK:<context>            e.g. OK:SETTIME
RESET:OK
DELETED:<name>
PONG
ERROR:<reason>          e.g. ERROR:AuthRequired, ERROR:NoSuchFile, ERROR:NoRTC
```

`ERROR:` is terminal for the command that provoked it — the device sends nothing
further for that request. A client that ignores `ERROR:` frames will wait forever
on a reply that is never coming (see audit **M2**).

---

## 6. WiFi HTTP API (only while hotspot is up)

Served at `http://192.168.4.1/`.

| Method & path            | Returns                                             |
| ------------------------ | --------------------------------------------------- |
| `GET /api/list?path=/`   | JSON: `{path, dirs:[...], files:[{name,size}]}`     |
| `GET /file?path=/e/x.jpg`| Raw file bytes (image/jpeg, text/csv, …)            |
| `GET /api/events`        | JSON summary of recent event folders + frame counts |

The app uses `/api/list` + `/file` to batch‑download a whole event folder of
JPEGs, showing a progress bar. This is the "fast lane"; BLE `GET` remains the
"no‑WiFi" fallback for small files.

---

## 7. App state machine (summary)

```
DISCONNECTED ──scan/connect──▶ CONNECTING ──bond+subscribe──▶ READY
   ▲                                                            │
   └───────────────── disconnect / timeout ─────────────────────┘

READY:
  • poll STATUS/DIAG on an interval (default 30s)
  • receive EVENT:/BEAM: pushes live
  • GET small files over BLE
  • WIFI:ON → JOINING_WIFI → download images over HTTP → WIFI:OFF → READY
```

---

## 8. Versioning

`STATUS.v` carries the firmware version. The app treats `v >= 2.0` as
"button‑less / BLE‑native". If it sees `v < 2.0` it warns that the trap runs
legacy firmware and only status is guaranteed.
