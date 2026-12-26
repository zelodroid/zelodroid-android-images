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
| 14 | golden | `ghcr.io/zelodroid/zelodroid-android-images@sha256:ce541e158b638890662bbcd39487334bd346cc0beb9caf2f47d11cc45bc3c57d` — published (tag `android-14-golden-v1`) | `android-14-golden-v1` — *pending* |

(Tags and the catalog are filled by the publish pipeline; software always pins the
digest and the SHA-256, never a tag.)
