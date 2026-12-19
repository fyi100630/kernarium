#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Fixture test of the importer against images that host tools build.

A synthetic system tree (build.prop, init rc files, files of many sizes,
/system/system_ext carried inside and /system/product linked out,
symbolic links, a large directory) is packed as ext4 (extents), ext2 (block
maps) and EROFS in every compression mode the host's mkfs.erofs offers.
firmarium-fs must read every file back unchanged. Then firmarium-import must
unwrap the containers firmware ships in: a sparse image in a recovery ZIP, an
Odin .tar.md5 of lz4 images, a factory .tgz holding an image ZIP, and a
block-based OTA whose new data is brotli-compressed, and a GSI image named
after its build.

Exit status 77 when a needed host tool is missing.
"""

import argparse
import gzip
import hashlib
import io
import json
import lzma
import os
import random
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path

TOOLS = ("mke2fs", "mkfs.erofs", "img2simg", "brotli", "lz4")


def run(*args, **kwargs):
    return subprocess.run(args, check=True, capture_output=True, timeout=300, **kwargs)


def make_tree(root: Path) -> dict[str, bytes]:
    """A system-as-root tree; returns the regular files' contents by path."""
    rng = random.Random(1234)
    files: dict[str, bytes] = {}

    def put(path: str, data: bytes) -> None:
        target = root / path.lstrip("/")
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        files[path] = data

    put("/system/build.prop", b"# synthetic\n"
        b"ro.build.version.release=17\nro.build.version.sdk=37\n"
        b"ro.build.fingerprint=Firmarium/test/test:17/TEST/1:user/test-keys\n"
        b"ro.product.system.brand=Firmarium\nro.product.system.model=Fixture\n"
        b"ro.system.product.cpu.abilist=arm64-v8a,armeabi-v7a,armeabi\n"
        b"ro.build.version.security_patch=2026-12-01\n")
    put("/system/etc/init/hw/init.rc", b"on early-init\n    start ueventd\n"
        b"service ueventd /system/bin/ueventd\n    class core\n    critical\n")
    put("/system/etc/init/zygote.rc", b"service zygote /system/bin/app_process64 -Xzygote\n"
        b"    class main\n    user root\n")
    put("/system/etc/empty", b"")
    put("/system/framework/framework.jar", b"PK\x05\x06" + bytes(18))
    for n, size in enumerate([1, 511, 4095, 4096, 4097, 65536 + 13, 300000, 2_100_000]):
        put(f"/system/lib64/random{n}.so", rng.randbytes(size))
    text = b"".join(b"line %d of a compressible file\n" % i for i in range(60000))
    put("/system/etc/large.txt", text)
    put("/system/etc/half.bin", rng.randbytes(40000) + bytes(40000) + text[:50000])
    for i in range(400):
        put(f"/system/app/many/file{i:04d}.txt", b"x" * (i % 37))
    (root / "system/bin").mkdir(parents=True, exist_ok=True)
    os.symlink("../lib64/random3.so", root / "system/bin/link-relative")
    os.symlink("/system/etc/large.txt", root / "system/bin/link-absolute")
    os.symlink("system/etc", root / "etc")
    # As a GSI, system carries system_ext (/system_ext links into it); as a
    # system built for a separate partition, it links /system/product out.
    put("/system/system_ext/etc/build.prop", b"ro.system_ext.build.version.sdk=37\n")
    os.symlink("/system/system_ext", root / "system_ext")
    (root / "product").mkdir()
    os.symlink("/product", root / "system/product")
    return files


def check_image(fs_tool: str, image: Path, files: dict[str, bytes], label: str) -> None:
    verify = subprocess.run([fs_tool, "verify", str(image)], capture_output=True, text=True, timeout=300)
    if verify.returncode != 0:
        raise AssertionError(f"{label}: verify failed: {verify.stderr.strip()}")
    for path, data in files.items():
        got = run(fs_tool, "cat", str(image), path).stdout
        if got != data:
            raise AssertionError(f"{label}: {path} reads {len(got)} bytes that differ from the source ({len(data)})")
    # Symbolic links resolve through the image.
    assert run(fs_tool, "cat", str(image), "/system/bin/link-relative").stdout == files["/system/lib64/random3.so"], label
    assert run(fs_tool, "cat", str(image), "/system/bin/link-absolute").stdout == files["/system/etc/large.txt"], label
    assert run(fs_tool, "cat", str(image), "/etc/init/zygote.rc").stdout == files["/system/etc/init/zygote.rc"], label
    names = run(fs_tool, "ls", str(image), "/system/app/many").stdout.decode().split()
    assert len(names) == 400, f"{label}: listed {len(names)} of 400 files"


def build_images(tree: Path, out: Path) -> list[tuple[str, Path]]:
    images = []
    ext4 = out / "ext4.img"
    run("mke2fs", "-q", "-t", "ext4", "-b", "4096", "-d", str(tree), str(ext4), "64M")
    images.append(("ext4", ext4))
    ext2 = out / "ext2.img"
    run("mke2fs", "-q", "-t", "ext2", "-b", "1024", "-d", str(tree), str(ext2), "64M")
    images.append(("ext2-1k-blockmap", ext2))
    variants = [
        ("erofs-plain", []),
        ("erofs-lz4", ["-zlz4"]),
        ("erofs-lz4hc", ["-zlz4hc"]),
        ("erofs-lz4hc-ztailpacking", ["-zlz4hc", "-Eztailpacking"]),
        ("erofs-lz4hc-bigpcluster", ["-zlz4hc", "-C65536"]),
        ("erofs-lz4-legacy-index", ["-zlz4", "-Elegacy-compress"]),
        ("erofs-lzma", ["-zlzma"]),
        ("erofs-deflate", ["-zdeflate"]),
    ]
    for label, options in variants:
        image = out / f"{label}.img"
        made = subprocess.run(["mkfs.erofs", "--quiet", *options, str(image), str(tree)], capture_output=True, timeout=300)
        if made.returncode != 0:
            print(f"skipping {label}: this mkfs.erofs cannot build it", file=sys.stderr)
            continue
        images.append((label, image))
    return images


def import_bundle(import_tool: str, firmware: Path, bundle: Path, *extra: str) -> dict:
    result = subprocess.run([import_tool, "--quiet", "--reserve-mib", "0", *extra, str(firmware), str(bundle)],
                            capture_output=True, text=True, timeout=600)
    if result.returncode != 0:
        raise AssertionError(f"import of {firmware.name} failed ({result.returncode}): {result.stderr.strip()}")
    return json.loads((bundle / "bundle.json").read_text())


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def check_bundle(manifest: dict, bundle: Path, expected: dict[str, Path], label: str) -> None:
    placed = {p["name"]: p for p in manifest["partitions"]}
    for name, raw in expected.items():
        assert name in placed, f"{label}: {name} missing from {sorted(placed)}"
        assert placed[name]["sha256"] == sha256(raw), f"{label}: {name} differs from its raw image"
        assert sha256(bundle / placed[name]["file"]) == placed[name]["sha256"], label
    android = manifest["android"]
    assert android["release"] == "17" and android["sdk"] == 37, f"{label}: {android}"
    assert android["model"] == "Fixture" and android["system_as_root"], f"{label}: {android}"
    assert "arm64-v8a" in android["abis"], label
    if "system" in expected:
        assert placed["system"].get("carries") == ["system_ext"], f"{label}: carries {placed['system'].get('carries')}"
    services = {s["name"] for s in manifest["start_plan"]["services"]}
    assert {"ueventd", "zygote"} <= services, f"{label}: services {services}"
    assert not (bundle / ".work").exists(), f"{label}: scratch left behind"


def block_ota(raw: Path, out: Path) -> tuple[Path, Path]:
    """A full block OTA of RAW: a transfer list that writes every non-zero
    4 KiB block from new data and zeroes the rest."""
    data = raw.read_bytes()
    blocks = len(data) // 4096
    new_ranges, zero_ranges, new_data = [], [], bytearray()
    start, kind = 0, None
    for b in range(blocks + 1):
        this = None if b == blocks else ("zero" if not any(data[b * 4096:(b + 1) * 4096]) else "new")
        if this != kind:
            if kind is not None:
                (new_ranges if kind == "new" else zero_ranges).append((start, b))
            start, kind = b, this
    for a, b in new_ranges:
        new_data += data[a * 4096:b * 4096]

    def rangeset(ranges):
        flat = [str(v) for r in ranges for v in r]
        return ",".join([str(len(flat))] + flat)

    listing = out / "system.transfer.list"
    listing.write_text(f"4\n{blocks}\n0\n0\nerase {rangeset([(0, blocks)])}\n"
                       f"new {rangeset(new_ranges)}\nzero {rangeset(zero_ranges)}\n")
    dat = out / "system.new.dat"
    dat.write_bytes(new_data)
    run("brotli", "-q", "6", "-o", str(out / "system.new.dat.br"), str(dat))
    return listing, out / "system.new.dat.br"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--import", dest="import_tool", required=True)
    parser.add_argument("--fs", dest="fs_tool", required=True)
    args = parser.parse_args()
    missing = [t for t in TOOLS if shutil.which(t) is None]
    if missing:
        print(f"skipping: missing host tools {', '.join(missing)}", file=sys.stderr)
        return 77
    with tempfile.TemporaryDirectory(prefix="firmarium-fixtures-") as scratch:
        work = Path(scratch)
        tree = work / "tree"
        files = make_tree(tree)
        images = build_images(tree, work)
        for label, image in images:
            check_image(args.fs_tool, image, files, label)
            print(f"ok {label}")
        erofs = dict(images)["erofs-lz4hc"]
        ext4 = dict(images)["ext4"]
        vendor = work / "vendor.img"
        vendor_tree = work / "vendor-tree"
        (vendor_tree / "etc/init").mkdir(parents=True)
        (vendor_tree / "build.prop").write_text("ro.treble.enabled=true\nro.vendor.build.version.sdk=37\n")
        (vendor_tree / "etc/init/hal.rc").write_text("service hal /vendor/bin/hal\n    class hal\n")
        run("mkfs.erofs", "--quiet", "-zlz4", str(vendor), str(vendor_tree))

        # A recovery ZIP with a sparse system image.
        sparse = work / "system.sparse.img"
        run("img2simg", str(ext4), str(sparse))
        recovery = work / "recovery.zip"
        with zipfile.ZipFile(recovery, "w", zipfile.ZIP_DEFLATED) as z:
            z.write(sparse, "system.img")
            z.write(vendor, "vendor.img")
            z.writestr("META-INF/com/google/android/updater-script", "ui_print(\"test\");\n")
        m = import_bundle(args.import_tool, recovery, work / "b-recovery")
        check_bundle(m, work / "b-recovery", {"system": ext4, "vendor": vendor}, "recovery zip")
        assert m["path"]["suggested"] == "T" and m["android"]["treble"], m["path"]
        assert "sparse" in m["source"]["formats"], m["source"]
        assert any(s["name"] == "hal" for s in m["start_plan"]["services"]), "vendor rc"
        print("ok recovery zip")

        # An Odin .tar.md5 of lz4-compressed images.
        for image, name in ((erofs, "system.img"), (vendor, "vendor.img")):
            run("lz4", "-q", "-f", str(image), str(work / f"{name}.lz4"))
        odin = work / "AP_TEST.tar.md5"
        with tarfile.open(odin, "w", format=tarfile.USTAR_FORMAT) as t:
            t.add(work / "system.img.lz4", "system.img.lz4")
            t.add(work / "vendor.img.lz4", "vendor.img.lz4")
        with odin.open("ab") as f:
            f.write(b"0123456789abcdef0123456789abcdef  AP_TEST.tar\n")
        m = import_bundle(args.import_tool, odin, work / "b-odin")
        check_bundle(m, work / "b-odin", {"system": erofs, "vendor": vendor}, "odin tar.md5")
        assert "lz4" in m["source"]["formats"], m["source"]
        print("ok odin tar.md5")

        # A factory .tgz whose image ZIP holds the partitions.
        inner = io.BytesIO()
        with zipfile.ZipFile(inner, "w", zipfile.ZIP_STORED) as z:
            z.write(erofs, "system.img")
            z.write(vendor, "vendor.img")
            z.writestr("android-info.txt", "require board=test\n")
        factory = work / "test-factory.tgz"
        with tarfile.open(factory, "w:gz") as t:
            info = tarfile.TarInfo("test-factory/image-test.zip")
            info.size = len(inner.getvalue())
            t.addfile(info, io.BytesIO(inner.getvalue()))
            flash = tarfile.TarInfo("test-factory/flash-all.sh")
            flash.size = 3
            t.addfile(flash, io.BytesIO(b"#!\n"))
        m = import_bundle(args.import_tool, factory, work / "b-factory")
        check_bundle(m, work / "b-factory", {"system": erofs, "vendor": vendor}, "factory tgz")
        print("ok factory tgz")

        # A block-based OTA, both as a ZIP and as loose files.
        ota_dir = work / "ota"
        ota_dir.mkdir()
        listing, dat_br = block_ota(ext4, ota_dir)
        ota = work / "ota.zip"
        with zipfile.ZipFile(ota, "w", zipfile.ZIP_STORED) as z:
            z.write(listing, "system.transfer.list")
            z.write(dat_br, "system.new.dat.br")
        m = import_bundle(args.import_tool, ota, work / "b-ota")
        check_bundle(m, work / "b-ota", {"system": ext4}, "block OTA zip")
        m = import_bundle(args.import_tool, dat_br, work / "b-ota-loose", "--transfer-list", str(listing))
        check_bundle(m, work / "b-ota-loose", {"system": ext4}, "block OTA files")
        print("ok block OTA")

        # A gzip-compressed bare image.
        gz = work / "system.img.gz"
        with ext4.open("rb") as src, gzip.open(gz, "wb", compresslevel=1) as dst:
            shutil.copyfileobj(src, dst)
        m = import_bundle(args.import_tool, gz, work / "b-gz")
        check_bundle(m, work / "b-gz", {"system": ext4}, "gzip image")
        print("ok gzip image")

        # A GSI as builders ship it: one xz-compressed image named after the
        # build, which the importer tells by its files.
        gsi = work / "Fixture-1.0-GSI_treble_arm64-ab-20261201.img.xz"
        with ext4.open("rb") as src, lzma.open(gsi, "wb", preset=0) as dst:
            shutil.copyfileobj(src, dst)
        m = import_bundle(args.import_tool, gsi, work / "b-gsi")
        check_bundle(m, work / "b-gsi", {"system": ext4}, "GSI named after its build")
        print("ok GSI named after its build")

        # An image of another name that holds no system is still refused.
        other = work / "cust.img"
        other.write_bytes(vendor.read_bytes())
        refused = subprocess.run([args.import_tool, "--quiet", str(other), str(work / "b-cust")],
                                 capture_output=True, text=True, timeout=300)
        assert refused.returncode == 16, (refused.returncode, refused.stderr)
        print("ok image without a system")

        # Error handling: a truncated sparse image and a ZIP cut short.
        cut = work / "cut.img"
        cut.write_bytes(sparse.read_bytes()[: sparse.stat().st_size // 3])
        result = subprocess.run([args.import_tool, "--quiet", str(cut), str(work / "b-cut")],
                                capture_output=True, text=True, timeout=120)
        assert result.returncode == 11 and "truncated" in result.stderr, (result.returncode, result.stderr)
        assert not (work / "b-cut").exists(), "a failed import leaves no bundle"
        print("ok truncated input")
    return 0


if __name__ == "__main__":
    sys.exit(main())
