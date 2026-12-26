# Organization — how this repository is kept

This repo hosts **two kinds of artifacts** and nothing else:

| Kind | Where it lives | Pinned by |
|---|---|---|
| Golden Android image | GitHub Container Registry package `ghcr.io/zelodroid/zelodroid-android-images` | `@sha256:` digest |
| Golden data template | GitHub Releases (assets) | SHA-256 in `SHA256SUMS` |
| Docs + index | This git repo (small text files only) | — |

Anything that is not an artifact (code, scripts, images, secrets) does not belong here.

## 1. Principles

1. **Immutable.** A published tag or release is never overwritten or re-tagged.
   Any change (new build, fix) is a new `vN+1`.
2. **Pinned consumption.** Software and the control plane always use the **digest**
   (image) and the **SHA-256** (template). Tags and URLs are for humans only.
3. **Public and anonymous.** Anyone can pull/download without a token. Therefore:
   no secrets, no keys (keybox material never enters this repo), no per-device
   identity, no customer data. Templates are always **sanitized** (no
   `zelodroid_identity`, no `sms.conf` / `location.conf` / `proxy.conf`).
4. **One naming pattern for every Android version.** `14` today; `11, 12, 13, 15, 16,
   17, …` use the same pattern with only the number changed.
5. **Lowercase** everywhere in image references (GHCR requires it even if the GitHub
   account shows capitals).

## 2. Naming rules

```
android-<ver>-<variant>-v<n>
```

- `<ver>` — Android version, digits: `14`, `15`, …
- `<variant>` — profile variant: `golden` (the Phase 6 profile). A future variant gets
  its own lowercase word; the rules do not change.
- `v<n>` — build number of that version+variant: `v1`, `v2`, …

The same string is used for the **image tag** and the **release tag**, so one name
finds everything:

| Thing | Pattern | Android 14, v1 example |
|---|---|---|
| Image tag (pull / human) | `ghcr.io/zelodroid/zelodroid-android-images:android-<ver>-<variant>-v<n>` | `…:android-14-golden-v1` |
| Image reference (config) | `ghcr.io/zelodroid/zelodroid-android-images@sha256:<64hex>` | `…@sha256:<digest>` |
| Release tag | `android-<ver>-<variant>-v<n>` | `android-14-golden-v1` |
| Template asset | `zelodroid-data-template-android-<ver>.tar` | `zelodroid-data-template-android-14.tar` |
| Checksums asset | `SHA256SUMS` | lists the template's SHA-256 + file name |
| Template URL | `https://github.com/zelodroid/zelodroid-android-images/releases/download/android-<ver>-<variant>-v<n>/zelodroid-data-template-android-<ver>.tar` | `…/releases/download/android-14-golden-v1/zelodroid-data-template-android-14.tar` |

Optional moving alias `ghcr.io/zelodroid/zelodroid-android-images:android-<ver>-<variant>`
(latest `vN`) is allowed for humans; **never** used in configuration.

Everything above matches the software's existing checks:

- image: `^[a-z0-9][a-z0-9./:_-]*@sha256:[a-f0-9]{64}$`
- template URL: `^https://[A-Za-z0-9.-]+(:[0-9]{1,5})?(/[A-Za-z0-9._~/-]*)?$`
- template SHA-256: 64 lowercase hex

## 3. Repository layout (text docs only)

```
zelodroid-android-images/
├─ README.md                 — what this is + current artifacts table
├─ ORGANIZATION.md           — this file
├─ catalog.json              — machine-readable index of published artifacts
└─ versions/
   ├─ android-14.md          — notes for Android 14 (recipe commit, module pins, digests)
   ├─ android-15.md          — (when added)
   └─ …
```

The actual bytes live in **Packages** (image) and **Releases** (template) — never in git.

### catalog.json

One entry per published version+variant. Values are copied from the publish run's
evidence, never typed from memory:

```json
{
  "schema": 1,
  "updated": "YYYY-MM-DD",
  "artifacts": [
    {
      "android_version": 14,
      "variant": "golden",
      "build": "v1",
      "image_tag": "ghcr.io/zelodroid/zelodroid-android-images:android-14-golden-v1",
      "image_ref": "ghcr.io/zelodroid/zelodroid-android-images@sha256:<digest>",
      "image_id": "sha256:<docker image id>",
      "template_url": "https://github.com/zelodroid/zelodroid-android-images/releases/download/android-14-golden-v1/zelodroid-data-template-android-14.tar",
      "template_sha256": "<64hex>",
      "template_bytes": 0,
      "source": "phase6 golden recipe (zelodroid/redroid:14-p6)",
      "built": "YYYY-MM-DD"
    }
  ]
}
```

`catalog.json` is informational today (the software is configured with the three
environment values below). It must never disagree with them.

## 4. How the software consumes the artifacts

On the control plane (launcher `start-zelodroid-api.ps1`, see the product's
`docs/phase-10/PRODUCTION-ENV.md`):

| Setting | Value |
|---|---|
| `ZELODROID_DEVICE_IMAGE` | `ghcr.io/zelodroid/zelodroid-android-images@sha256:<digest>` |
| `ZELODROID_DEVICE_TEMPLATE_URL` | the release asset URL from the table above |
| `ZELODROID_DEVICE_TEMPLATE_SHA256` | the template's SHA-256 |

The server writes these into the customer's session workflow (`@@IMAGE@@`,
`@@TEMPLATE_URL@@`, `@@TEMPLATE_SHA256@@`); the runner pulls the image from the
registry, downloads and verifies the template, then boots the device.

## 5. Adding the next Android version (runbook)

Example: Android 15.

1. **Lab recipe.** Build with the Phase 6 recipe
   `infra/images/redroid-patched/build.sh --android 15 --tag zelodroid/redroid:15-golden --with-gapps --with-sensors`.
   Note: `build.sh` pins a base digest per Android version and `modules.lock.json`
   pins a LiteGapps asset per version — a version not listed there needs its pins
   added first (Phase 6 files: only with the owner's permission).
2. **Publish image.** Push to
   `ghcr.io/zelodroid/zelodroid-android-images:android-15-golden-v1`; record the
   pushed `RepoDigest` (`@sha256:…`) and the image ID from evidence.
3. **Build + publish template.** Same module sequence and sanitization as the
   previous version; record `sha256sum` and bytes; create release
   `android-15-golden-v1` with `zelodroid-data-template-android-15.tar` and
   `SHA256SUMS`.
4. **Docs.** Add `versions/android-15.md`; add the entry to `catalog.json`.
5. **Software.** Set the three environment values to the new version (a software
   release / owner-approved live change — never a silent switch). The old version's
   tag and release stay forever.

Fixing something in an existing version: build **v2** (`android-14-golden-v2`), never
replace v1.

## 6. Rebuild / verify checks (anyone can run)

```bash
# image pullable anonymously by digest
docker pull ghcr.io/zelodroid/zelodroid-android-images@sha256:<digest>

# template downloadable anonymously and matches its checksum
curl -fL -o t.tar https://github.com/zelodroid/zelodroid-android-images/releases/download/android-14-golden-v1/zelodroid-data-template-android-14.tar
sha256sum t.tar   # must equal SHA256SUMS / catalog.json / the control plane env
```

## 7. Governance

- The GitHub account that owns this repo owns the packages and releases. Keeping the
  repo on the owner's personal account lets the owner switch it (and the packages) to
  private later; a private package then needs a pull credential in the runner
  workflow (future change).
- Nothing is ever deleted from a published release. Superseded entries stay in
  `catalog.json` with their original pins.
