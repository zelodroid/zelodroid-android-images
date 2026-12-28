# ZeloDroid Check (testing only)

Verification app for the 0.6.0 phone identity. It reads the phone the way any
app sees it and reports what a normal app, a tracker or an ad SDK would
conclude. It is a test tool: never part of the phone image or the data
template, and installed on a test device only (the app's Install with the
custom APK, or `adb install -r -g zelodroid-check-0.6.0.apk`).

## What it shows

- **My phone** — brand, manufacturer, model, device/product/board/hardware,
  fingerprint, build id, incremental, Android release/SDK, security patch,
  serial, android_id, IMEI, MEID, phone number, Wi-Fi / eth0 / Bluetooth MACs,
  screen, RAM, locale, time zone, device name.
- **Network** — active transports (wifi / cellular / ethernet / vpn),
  interfaces, Wi-Fi state, SIM state, SIM/network operator (MCC+MNC), data
  network type, system proxy (Java property and `settings global http_proxy`).
- **GPU** — EGL vendor / renderer / version strings.
- **GMS** — Play services version (+ code, apk path), Play Store, GSF,
  advertising ID and limit-ad-tracking flag (`com.google.android.gms.permission.AD_ID`).
- **Apps** — System 8 (Settings, Phone/Dialer, Contacts, Messages, Camera,
  Clock, Calculator, Files) and Google 10 (Play Store, Google, Chrome, Gmail,
  YouTube, Maps, Drive, Photos, Calendar, Meet) from the 0.6.0 apps set, plus
  the installed package list.
- **Detection suites** — the three lab suites, ported 1:1:
  - `detect` (27 checks) — the lighter ad / anti-fraud SDK view;
  - `strongdetect` (36 checks, severity high/medium/low) — adds JNI libc and
    raw-syscall reads, keystore attestation, Widevine, debugger/VPN probes;
  - `adsprobe` (18 checks, severity) — advertising ID, Play services,
    installer, fingerprint, WebView UA, locale, screen, sensors.

Every flagged check carries a verdict (`Disposition.java`):

- `identity` — the system-wide identity stack owns it (profile props, staging,
  modules, image apps); on a correctly staged device it is green.
- `harness-limit` — accepted platform limit of the container (R14 accepted
  list: overlay/cgroup, uname mismatch, camera, ro.hardware, keystore Software,
  Widevine, adb/developer settings). The Check app itself is installed over
  adb, so its installer is null by design.
- `fix-needed` — known gap that still needs the root/hook hiding stage.

## Report

The app writes `check-report.json` to its files dir
(`/data/user/0/com.zelodroid.check/files/check-report.json`), its external
files dir, and tries `/data/local/tmp/zelodroid-check/`. The screen shows the
readable report; the Share button shares the JSON.

## Build

Built in the lab repository `zelodroid/zelodroid-android-images` by the
`build-check-app.yml` workflow (ubuntu-24.04, Java 17, Android SDK 35,
NDK 27.0.12077973, Gradle 8.9, `gradle :app:assembleRelease`; the release is
signed with the auto-generated debug key because this is a testing tool).
The APK is attached to the release `check-app-0.6.0` as
`zelodroid-check-0.6.0.apk`.
