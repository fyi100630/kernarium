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

## Importer

`firmarium/importer` is a C++20 library and the `firmarium-import` CLI
(`firmarium-fs` inspects ext4 and EROFS images with the same readers). It
unwraps, in any nesting: ZIP (recovery and OTA packages, factory image ZIPs),
tar and Odin `.tar.md5`, gzip, xz, bzip2, lz4 and zstd streams, Android sparse
images, super images (slot 0's LP metadata), full A/B `payload.bin`, and block
OTAs (`*.transfer.list` with `*.new.dat[.br]`). Incremental OTAs are refused.
It reads ext4 and EROFS (LZ4, MicroLZMA, DEFLATE and zstd pclusters) for
`build.prop` and init rc files, and boot images for their ramdisk rc files.

Standalone build and tests (Linux):

```sh
cmake -S firmarium/importer -B build -G Ninja && cmake --build build && ctest --test-dir build
```

## Guest Bundle

A directory the importer creates (it refuses an existing one and removes its
own partial output on failure):

- `bundle.json`, schema 1:
  - `source`: the firmware file's name, size and the formats unwrapped;
  - `android`: release, SDK, fingerprint, brand/manufacturer/model/device,
    security patch, ABIs, Treble, dynamic partitions, system-as-root;
  - `path`: `suggested` (`T`, `L`, `unsupported` or `unknown`) and `reasons`;
  - `partitions`: name, file, bytes, SHA-256 and file system (`ext4`,
    `erofs`, `boot-image` or `none`) of each image placed; a system-as-root
    `system` also has `carries`, the partitions it holds inside itself (a
    GSI's `/system/system_ext` and `/system/product`);
  - `skipped_partitions`: partitions the firmware has that a guest does not
    use (modem, bootloader, userdata and the like);
  - `start_plan`: the init services (argv, classes, user, oneshot, disabled,
    declaring file) and `on` triggers of the system, vendor, odm, system_ext
    and product rc files and the boot ramdisks;
  - `notes`: partitions whose contents could not be read.
- `partitions/<name>.img`: raw (unsparsed) images of `system`, `system_ext`,
  `product`, `vendor`, `odm`, the `*_dlkm` partitions, `boot`, `init_boot`,
  `vendor_boot` and `recovery`, whichever the firmware has.

The suggested path is `T` for a Treble arm64 system of API 36 or later (it
runs on the Andarium vendor), `L` for every other ARM system, `unsupported`
for a non-ARM one.

## Path T release

A Path T release is an Andarium release directory whose system disk takes
`system`, and `system_ext` and `product` where the bundle has them, from a
Guest Bundle, and keeps the base release's `init_boot`, `recovery`, `vendor`
and `odm`. Its manifest says `acceptance: unsigned-proof`, so only a developer
build stages it, on a fresh guest instance. An ext4 partition gets an ext4
line after its EROFS line in `init_boot`'s first-stage fstab. A partition the
bundle lacks and its system `carries` loses its fstab line instead, so the
system's own copy is used, and its slot holds an empty EROFS. A release with
a changed `init_boot` carries no Magisk root files.

Two implementations write the same bytes, which
`firmarium/importer/tests/test_path_t.py` checks:
`firmarium/tools/path-t-release.py` (build hosts, with
`android/lineage-24/tools/ubd-disk.py`) and `firmarium::assemblePathT`
(`include/firmarium/path_t.hpp`, the C function
`firmarium_assemble_path_t` and the `firmarium-path-t` CLI) for the device,
which takes the geometry and GUIDs from the base release's layout.

## In the application

Andarium's Welcome screen (a virtual machine not yet set up) offers Import
Android firmware (`Shared/FirmwareImport.swift`): the file, a copy from Files,
goes through `firmarium_import` and `firmarium_assemble_path_t` on the system
the application carries (`Live/FirmwareImporter.swift`), into
`firmarium-system/` of that virtual machine's guest folder. From the next
launch that folder is the virtual machine's system (`AppEntry.makeModel`). A
harness launch names the file in `FIRMARIUM_IMPORT_FIRMWARE` instead of the
picker.

The application target links the importer through
`Andarium/Config/Firmarium.xcconfig`; before Xcode builds it,
`firmarium/ci/build-importer-apple.sh ios` (or `ios-simulator`) builds the
library from the verified `ios-importer` prefix.

## CI

`.github/workflows/linux-ci.yml` runs the repository's privacy and licence
checks; `.github/workflows/ipa.yml` builds the sideload IPA
(`firmarium/ci/package-ipa.sh`) from the accepted upstream prebuilts
(`firmarium/ci/upstream-prebuilts.tsv`).
`.github/workflows/guest-boot.yml` boots, in the iOS Simulator, the base
release, the base's own partitions imported in the application as a firmware
ZIP (`FirmwareImportUITests`), and an ext4 Path T release; `ipa.yml` also builds a Debug
IPA that stages the round-trip release.
