# Firmarium notices

Firmarium is a modified fork of [Kernarium](https://github.com/imxieyi/Kernarium)
by Yi Xie. Kernarium is GPL-2.0-or-later except where a file's SPDX header
says otherwise ([`LICENSES/README.md`](LICENSES/README.md)); every file keeps
its own header.

## Sources

| Source | Licence | Use in Firmarium |
| --- | --- | --- |
| [imxieyi/Kernarium](https://github.com/imxieyi/Kernarium) | GPL-2.0-or-later; Android overlay, sepolicy, sensors and test apps Apache-2.0 | the fork base: runtime, kernel series, Andarium app |
| Kernarium release `andarium-1.3` prebuilts (Android kernel bundle, LineageOS 24 release, AOT artifact) | as published upstream with their own notices | downloaded by CI and embedded in the IPA unchanged; pinned in `firmarium/ci/upstream-prebuilts.tsv` |
| [somerandomusernam2/AEmulator-Plus](https://github.com/somerandomusernam2/AEmulator-Plus) (from uxazu/AEmulator and drel4/AEmulator-Sunset) | GPL-3.0 | reference only so far; no code or binary copied. Its inherited prebuilt engines have unverified provenance and are never used |

## Firmarium's own changes

- `AGENTS.md` fork overrides, `.claude/settings.json`, `.gitignore` entries.
- `.github/workflows/` and `firmarium/ci/`: CI and the sideload IPA packaging
  (written for Firmarium, GPL-2.0-or-later).
- `docs/firmarium/`: Firmarium documentation and notes.

Code derived from AEmulator Plus, when it appears, is GPL-3.0-or-later, listed
here file by file with what was rewritten. No vendor firmware is distributed
in this repository, its CI artifacts or its IPA.
