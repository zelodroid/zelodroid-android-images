# Android 14 — golden

Status: **published** — image `android-14-golden-v3`; data template release
`android-14-golden-v2` (26 Dec 2026).

## Recipe (must stay exactly as built)

- Golden image: `zelodroid/redroid:14-p6` from the Phase 6 lab pipeline
  (`infra/images/redroid-patched/build.sh --android 14 --tag zelodroid/redroid:14-p6
  --with-gapps --with-sensors`, `.github/workflows/phase6-modules.yml`), built from
  lab commit `a3f87b2` (branch `phase10-production`).
- Boot fix applied in the publish pipeline only (lab repository untouched): the lab
  overlay marked `boringssl_self_test32_vendor` `disabled`, but the rc starts it with
  `exec_start`, which ignores `disabled`. On runner kernels without 32-bit compat the
  exec fails (`Exec format error`) and the service's `reboot_on_failure` shuts the
  container down. The publish workflow adds one `sed` line to the cloned build script
  that drops the 32-bit `exec_start` line; the 64-bit self-test is untouched.
- Base: `redroid/redroid@sha256:d9ef29d08c5e7ff6d4771a9894d4df47725d9a733dc251c47bc40782cc86359a`
- Magisk: ayasa520 fork v31.1, sha256 `9d514204826bbe3765e6dbe1e958a9db97cb5c10a439b18125e63450ddf2cc3c`
- Modules: pins in `infra/modules/modules.lock.json` (LiteGapps, Zygisk-Next, Vector,
  Shamiko, DeviceSpoofLab, TrickyStore, PlayIntegrityFork, Hide My Applist, ZeloSensor)
- Template: module stack installed with `install.sh --no-instruments` (Phase 6 W-09
  production image: probe, detector, strong detector and ads probe left out), then
  sanitized — `/data/adb/modules/zelodroid_identity`, `/data/adb/zelodroid/sms.conf`,
  mocklocation `location.conf` and `/data/local/tmp/zelodroid-*` markers removed.

## Published (current: v3 image + v2 template)

| Item | Value |
|---|---|
| Image tag | `ghcr.io/zelodroid/zelodroid-android-images:android-14-golden-v3` |
| Image digest ref | `ghcr.io/zelodroid/zelodroid-android-images@sha256:1734269fd01ea0e0888b8d57a4c9c624de8ec4dbcbe5f6f9e63d30ed29d7bd1b` |
| Image ID | `sha256:0c3dcb866f5468e276acb08cb4ad179d05b709efb7aa97787a8fc6e0d35f831d` |
| Template release | `android-14-golden-v2` (unchanged, pairs with v3) |
| Template asset | `zelodroid-data-template-android-14.tar` — 958,645,760 bytes |
| Template SHA-256 | `a37887fdc4e39ddf716f7fda9b80ffd02945abe6e04676ca39b5323d8d71b268` |
| Template URL | `https://github.com/zelodroid/zelodroid-android-images/releases/download/android-14-golden-v2/zelodroid-data-template-android-14.tar` |
| Built | 2026-12-27 — image v3 run 52009716461 (boot ok, Android 14, Magisk present) |
| Evidence | run 52009716461 artifact `golden-image-evidence-52009716461` |

Boot fix v3 (supersedes v2, both applied to the cloned lab build script at build time):
- vendor `/vendor/etc/init/boringssl_self_test.rc`: drop `exec_start boringssl_self_test32_vendor`;
- system `/system/etc/init/hw/init.rc` overlay: drop `exec_start boringssl_self_test32`
  and `exec_start boringssl_self_test_apex32` (the base image runs its own 32-bit
  BoringSSL self-tests on `ro.product.cpu.abilist32=*`; on kernels without 32-bit
  compat the exec fails and `reboot_on_failure` shuts the container down, Exit 129).

### Superseded — v2

- `android-14-golden-v2` — `ghcr.io/zelodroid/zelodroid-android-images@sha256:c8bc5ebd906cdf0392f9f415d94c8b62994540829c785cb978553d97c30786a4`
  (image ID `sha256:d6c8bb66…`), run 51990180149. Fixed only the vendor 32-bit self-test;
  the system `init.rc` 32-bit self-tests still killed boots on runners without 32-bit
  compat. Kept (immutable), do not use. Its template release is reused by v3.

### Superseded — v1

- `android-14-golden-v1` — `ghcr.io/zelodroid/zelodroid-android-images@sha256:ce541e158b638890662bbcd39487334bd346cc0beb9caf2f47d11cc45bc3c57d`
  (image ID `sha256:143e15f2…`), run 51982087395. Kept (immutable), **do not use**: the
  32-bit BoringSSL self-test still ran on runners without 32-bit compat and killed the
  boot intermittently (boot fix above).

## Verification evidence

- Image boot (run 51991125494): `redroid_boot=ok` first attempt;
  `ro.build.version.release` = `14` (SDK 34); `magisk_apk=present`
- Template run 51991358668: module verify 49 checks, 47 passed, **0 hard**, 2 optional
  (`shamiko:status`, `layer7:step_counter` — the known Phase 6 owner-accepted gaps)
- Sanitized: `sanitize=ok`; fresh-volume boot: `template_boot=ok`, release `14`,
  modules present (zygisksu, zygisk_vector, zygisk-assistant, zygisk_shamiko,
  devicespooflab, tricky_store, playintegrityfix/fork, zelodroid_selinux, zelodroid_gpu,
  zelodroid_hide, zelodroid_nfc, zelodroid_procfilter, zelodroid_telephony,
  zn_magisk_compat, …); `sms_absent`, `loc_absent`, no `zelodroid_identity`
- Anonymous download by release URL: SHA-256 matches the asset digest
  (`download_sha256=ok`); anonymous pull of the v2 image manifest: HTTP 200
- Software acceptance on a real GitHub device (Step 5 of the plan) — pending
