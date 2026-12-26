# Android 14 — golden

Status: **pending publish** (fills in at Step 1 and Step 2 of
`PLAN-GOLDEN-ANDROID-14.md`).

## Recipe (must stay exactly as built)

- Golden image: `zelodroid/redroid:14-p6` from the Phase 6 lab pipeline
  (`infra/images/redroid-patched/build.sh --android 14 --tag zelodroid/redroid:14-p6
  --with-gapps --with-sensors`, `.github/workflows/phase6-modules.yml`).
- Base: `redroid/redroid@sha256:d9ef29d08c5e7ff6d4771a9894d4df47725d9a733dc251c47bc40782cc86359a`
- Magisk: ayasa520 fork v31.1, sha256 `9d514204826bbe3765e6dbe1e958a9db97cb5c10a439b18125e63450ddf2cc3c`
- Modules: pins in `infra/modules/modules.lock.json` (LiteGapps, Zygisk-Next, Vector,
  Shamiko, DeviceSpoofLab, TrickyStore, PlayIntegrityFork, Hide My Applist, ZeloSensor)
- Template: sanitized `/data` after the module stack (no `zelodroid_identity`,
  no `sms.conf` / `location.conf` / `proxy.conf`; marker list in the publish evidence).

## Published

| Item | Value |
|---|---|
| Image tag | `ghcr.io/zelodroid/zelodroid-android-images:android-14-golden-v1` |
| Image digest ref | `ghcr.io/zelodroid/zelodroid-android-images@sha256:<digest>` |
| Image ID | `sha256:<docker image id>` |
| Template release | `android-14-golden-v1` |
| Template asset | `zelodroid-data-template-android-14.tar` |
| Template SHA-256 | `<64hex>` |
| Template bytes | `<bytes>` |
| Built | `<date>` |
| Lab evidence | `<run id / artifact names>` |

## Verification evidence

- `adb shell getprop ro.build.version.release` → `14`
- Magisk + `/data/adb/modules` list
- Fresh-volume template boot check
- Software acceptance on a real GitHub device (Step 5)
