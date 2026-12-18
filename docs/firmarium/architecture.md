# Firmarium architecture

Firmarium turns a user's Android firmware file into a guest that boots on the
Kernarium runtime inside an Andarium-derived iOS app.

```text
iOS app (Andarium-derived UI: firmware library, import, per-firmware VM)
 ├─ importer (C++20; Linux CLI firmarium-import + library for the app)
 │    firmware file → format detection → streaming unpack → Guest Bundle
 ├─ Kernarium runtime (UML kernel, interpreter/JIT, KosmicKrisp/Zink)
 └─ guest compatibility layer
      ├─ Path T (Treble): imported system/system_ext/product + Andarium vendor
      └─ Path L (legacy): the firmware's own userspace + shims
```

## Guest Bundle

Defined in Phase 1. It will hold the partition images, a `build.prop` summary
(Android version, SDK, ABI, Treble), the suggested path (T or L) and, for
Path L, the start plan parsed from the init rc files.

## CI

`.github/workflows/linux-ci.yml` runs the repository's privacy and licence
checks; `.github/workflows/ipa.yml` builds the sideload IPA
(`firmarium/ci/package-ipa.sh`) from the accepted upstream prebuilts
(`firmarium/ci/upstream-prebuilts.tsv`).
