# Android 14 — golden

Status: **image published** (Step 1, 26 Dec 2026) · **data template pending** (Step 2).

## Recipe (must stay exactly as built)

- Golden image: `zelodroid/redroid:14-p6` from the Phase 6 lab pipeline
  (`infra/images/redroid-patched/build.sh --android 14 --tag zelodroid/redroid:14-p6
  --with-gapps --with-sensors`, `.github/workflows/phase6-modules.yml`), built from
  lab commit `a3f87b2` (branch `phase10-production`).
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
| Image digest ref | `ghcr.io/zelodroid/zelodroid-android-images@sha256:ce541e158b638890662bbcd39487334bd346cc0beb9caf2f47d11cc45bc3c57d` |
| Image ID | `sha256:143e15f29325cc08cf29080319e83de0acc9ab6ec120eea048639d8a18a8354c` |
| Template release | `android-14-golden-v1` — pending (Step 2) |
| Template asset | `zelodroid-data-template-android-14.tar` — pending |
| Template SHA-256 | pending |
| Template bytes | pending |
| Built | 2026-12-26 — publish run 51982087395 (cache miss, build 45 s, image tar.zst 862,794,417 bytes) |
| Lab evidence | run 51982087395, artifact `golden-image-evidence-51982087395` |

## Verification evidence (run 51982087395, 2026-12-26)

- Runner arch: `arm64`; lab commit `a3f87b2dcfa2dcc6710441ff80b695300a473812`
- Boot of the pushed digest on the runner: `redroid_boot=ok`
- `adb shell getprop ro.build.version.release` → `14` (SDK `34`)
- Magisk payload present: `/system/etc/init/magisk/` (`magisk.apk`, `magisk`, `busybox`, …)
- Anonymous pull by digest and by tag: HTTP 200 (package public)
- Software acceptance on a real GitHub device (Step 5) — pending
