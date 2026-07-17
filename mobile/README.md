# SmartTrap Mobile App

React Native (Expo) companion app for the **SmartTrap v2.0** moth trap. It
replaces the removed on-device **button** and **LCD** — everything you used to do
by pressing the button or reading the screen now happens over Bluetooth from your
phone (iOS + Android).

## What it does

- **Scan & connect** to nearby traps over BLE (bonded / encrypted link).
- **Dashboard** — live moth count, device time, active/sleep mode, component
  health (camera, mic, SD, RTC, BLE, IR beam), storage, and memory. Receives
  live `EVENT:` pushes when a moth is detected.
- **Settings** — sync the RTC to phone time, start USB drive mode for wired data
  offload, and reset the device data.

> ### Data offload is wired USB, not Bluetooth
>
> **The Files tab is removed** pending audit finding **F23**. BLE download silently
> loses chunks: `bleSend` ignores `notify()`'s return value, so `/logs/detections.csv`
> (3,903 bytes on the card) came back as 2,866 bytes on one attempt and 3,416 on the
> next — and the app called both a success. The truncated file still parsed as clean
> CSV, so nothing looked wrong. A download button that returns quietly-corrupt data is
> worse than no download button.
>
> Until F23 is fixed, get data off with **Settings → Start USB drive mode** and copy
> over the cable, or read the SD card directly in a card reader.
>
> Note **F8** is also open: the trap keeps recording while mounted over USB, so copy
> when the beam isn't being triggered. Pulling the card and using a reader avoids that
> race entirely and is the safest option today.

The wire protocol is documented in
[`../docs/SmartTrap_v2.0_BLE_Protocol.md`](../docs/SmartTrap_v2.0_BLE_Protocol.md).

## Tech

- Expo (bare-workflow via `expo prebuild` / dev client — BLE needs native code)
- [`react-native-ble-plx`](https://github.com/dotintent/react-native-ble-plx) for BLE
- TypeScript

## Project layout

```
mobile/
  App.tsx                 app shell + bottom tabs
  src/
    ble/
      protocol.ts         UUIDs, command builders, notify-line parser
      TrapClient.ts       react-native-ble-plx wrapper + file reassembly
      useTrap.tsx         React context: connection state + actions
      permissions.ts      Android 12+ BLE runtime permissions
    screens/
      ScanScreen.tsx      discover & connect
      DashboardScreen.tsx live status + count
                          (FilesScreen.tsx removed — see F23 above;
                           restore: git show 6c7461e:mobile/src/screens/FilesScreen.tsx)
      SettingsScreen.tsx  clock sync, USB, reset
    components/ui.tsx     shared UI primitives
    theme.ts              colors
```

## Getting started

> Requires Node 18+, and Xcode (iOS) / Android Studio (Android). BLE does **not**
> work in Expo Go — you must build a **dev client**.

```bash
cd mobile
npm install

# generate native projects (ios/ and android/)
npx expo prebuild

# run on a device (BLE needs a real device, not a simulator)
npm run android      # or: npm run ios
```

For distributable builds, use EAS Build (`npx eas build -p android` / `-p ios`).

## Pairing

On first connect the phone prompts to pair; enter the trap's 6-digit passkey
(firmware `BLE_PASSKEY`, default `123456`). The bond is remembered for later
silent reconnects.

## Notes / next steps

- The WiFi fast-download path currently surfaces the hotspot credentials and URL
  for the user to join manually and browse `http://192.168.4.1/`. A future
  iteration can auto-join (Android `WifiNetworkSpecifier`) and pull
  `/api/list` + `/file` in-app to batch whole event folders.
- Image thumbnails/gallery for downloaded bursts is a natural next screen.
