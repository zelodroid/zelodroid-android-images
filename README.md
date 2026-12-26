# zelodroid-android-images

Public hosting for ZeloDroid Android device artifacts.

- **Container image** (`ghcr.io`): the golden Android image, pinned by `@sha256:` digest
- **Release assets**: the sanitized Android data template (plain `.tar`), pinned by SHA-256
- **Docs**: [ORGANIZATION.md](ORGANIZATION.md) — naming, paths, and how a new Android
  version is added · [catalog.json](catalog.json) — machine-readable index of what is
  published · [versions/](versions/) — per-version notes and pins

No secrets, tokens, or personal data live in this repository.

## Current artifacts

| Android | Variant | Image (ghcr.io) | Template release |
|---|---|---|---|
| 14 | golden | `ghcr.io/zelodroid/zelodroid-android-images@sha256:c8bc5ebd906cdf0392f9f415d94c8b62994540829c785cb978553d97c30786a4` (tag `android-14-golden-v2`) | `android-14-golden-v2` — `zelodroid-data-template-android-14.tar`, 958,645,760 bytes, sha256 `a37887fdc4e39ddf716f7fda9b80ffd02945abe6e04676ca39b5323d8d71b268` |

`android-14-golden-v1` (digest `ce541e15…`) is **superseded** — intermittent boot defect
on runners without 32-bit compat; see [versions/android-14.md](versions/android-14.md).

(Tags and the catalog are filled by the publish pipeline; software always pins the
digest and the SHA-256, never a tag.)
