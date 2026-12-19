#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Fixture test of firmarium/tools/path-t-release.py.

A synthetic base release (small EROFS images for every system-disk
partition, assembled by ubd-disk.py with the release disk policy) and a
synthetic Guest Bundle go through path-t-release.py: the system disk must
take the bundle's system and the base's vendor, verify against the policy,
and carry an unsigned-proof manifest; an ext4 system, a bundle without
system and an existing output are refused; --missing empty puts an empty
EROFS where the bundle has no product; an ext4 system gets init_boot's
first-stage fstab an ext4 entry after its EROFS one, and no root files; a
system that carries system_ext and product (a GSI) gets their fstab lines
taken out and empty slots.
Every release is assembled again by firmarium-path-t, the native assembler
the application runs, which must write the same files byte for byte (but
the manifest's directory_name) and refuse what the tool refuses.

Exit status 77 when mkfs.erofs or mke2fs is missing.
"""

import argparse
import hashlib
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
TOOL = ROOT / "firmarium/tools/path-t-release.py"
UBD_DISK = ROOT / "android/lineage-24/tools/ubd-disk.py"
POLICY = ROOT / "android/lineage-24/support/image/disk-policy.json"
NAMES = ("init_boot", "recovery", "system", "system_ext", "product", "vendor", "odm")


def run(*args):
    return subprocess.run([str(a) for a in args], capture_output=True, text=True, timeout=600)


def erofs(path: Path, files: dict[str, str]) -> None:
    tree = path.with_suffix(".tree")
    for name, text in files.items():
        target = tree / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text)
    result = run("mkfs.erofs", "--quiet", "-zlz4", path, tree)
    assert result.returncode == 0, result.stderr


FSTAB = ("/dev/block/by-name/system /system erofs ro wait,first_stage_mount\n"
         "/dev/block/by-name/system_ext /system_ext erofs ro wait,first_stage_mount\n"
         "/dev/block/by-name/product /product erofs ro wait,first_stage_mount\n"
         "/dev/block/by-name/vendor /vendor erofs ro wait,first_stage_mount\n")


def cpio(files: dict[str, bytes]) -> bytes:
    out = bytearray()
    for name, data in list(files.items()) + [("TRAILER!!!", b"")]:
        mode = 0o100644 if name != "TRAILER!!!" else 0
        out += b"070701" + b"".join(b"%08X" % v for v in (1, mode, 0, 0, 1, 0, len(data), 0, 0, 0, 0,
                                                          len(name) + 1, 0))
        out += name.encode() + b"\0"
        out += bytes(-len(out) % 4)
        out += data
        out += bytes(-len(out) % 4)
    return bytes(out)


def boot_v4(ramdisk: bytes) -> bytes:
    header = bytearray(4096)
    header[0:8] = b"ANDROID!"
    header[12:16] = len(ramdisk).to_bytes(4, "little")
    header[40:44] = (4).to_bytes(4, "little")
    return bytes(header) + ramdisk + bytes(-len(ramdisk) % 4096)


def ramdisk_file(image: bytes, name: str) -> bytes:
    size = int.from_bytes(image[12:16], "little")
    rd = image[4096:4096 + size]
    at = 0
    while at + 110 <= len(rd):
        fs, ns = int(rd[at + 54:at + 62], 16), int(rd[at + 94:at + 102], 16)
        entry = rd[at + 110:at + 110 + ns - 1].decode()
        data_at = (at + 110 + ns + 3) & ~3
        if entry == name:
            return rd[data_at:data_at + fs]
        at = (data_at + fs + 3) & ~3
    raise AssertionError(f"{name} is not in the ramdisk")


def partition_bytes(disk: Path, layout: Path, name: str) -> bytes:
    part = next(p for p in json.loads(layout.read_text())["system_disk"]["partitions"] if p["name"] == name)
    with disk.open("rb") as f:
        f.seek(part["start_bytes"])
        return f.read(part["image_bytes"])


def tree(root: Path) -> dict[str, bytes]:
    return {str(p.relative_to(root)): p.read_bytes() for p in sorted(root.rglob("*")) if p.is_file()}


def same_as_native(native_tool: str, tool_args: list, out: Path) -> None:
    """firmarium-path-t with TOOL_ARGS (the --output of OUT, renamed) writes
    the release path-t-release.py wrote at OUT."""
    native_out = out.with_name(out.name + "-native")
    args = [native_out if a == out else a for a in tool_args]
    result = run(native_tool, "--quiet", *args)
    assert result.returncode == 0, result.stderr
    expected, got = tree(out), tree(native_out)
    manifest = "release-manifest.json"
    expected[manifest] = expected[manifest].replace(f'"directory_name": "{out.name}"'.encode(),
                                                    f'"directory_name": "{native_out.name}"'.encode())
    assert expected.keys() == got.keys(), (sorted(expected), sorted(got))
    for name in expected:
        assert expected[name] == got[name], f"firmarium-path-t wrote another {name}"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fs", dest="fs_tool", required=True)
    parser.add_argument("--path-t", dest="native_tool", required=True)
    args = parser.parse_args()
    if not shutil.which("mkfs.erofs") or not shutil.which("mke2fs"):
        print("skipping: mkfs.erofs or mke2fs is missing", file=sys.stderr)
        return 77
    with tempfile.TemporaryDirectory(prefix="firmarium-path-t-") as scratch:
        work = Path(scratch)
        images = work / "base-images"
        images.mkdir()
        for name in NAMES:
            if name == "init_boot":
                (images / "init_boot.img").write_bytes(boot_v4(cpio({
                    "init": b"\x7fELF", "first_stage_ramdisk/system/etc/fstab.uml": FSTAB.encode()})))
            elif name == "recovery":
                (images / f"{name}.img").write_bytes(b"ANDROID!" + bytes(4088) + name.encode() * 100)
            else:
                erofs(images / f"{name}.img", {"build.prop": f"ro.base.partition={name}\n"})
        base = work / "base"
        assembled = run(sys.executable, "-B", UBD_DISK, "assemble", "--policy", POLICY,
                        "--images-dir", images, "--output-dir", base / "guest")
        assert assembled.returncode == 0, assembled.stderr
        (base / "boot").mkdir()
        (base / "boot/kernel-command-line.txt").write_text("init=/init\n")
        (base / "kernel").mkdir()
        (base / "kernel/vmlinux").write_bytes(b"\x7fELF")
        (base / "release-manifest.json").write_text(json.dumps({
            "acceptance": "accepted",
            "release_id": "20260101-base-r1",
            "directory_name": "base",
            "android": {"fingerprint": "Base/base/base:17/B/1:user/release-keys", "build_number": 1,
                        "security_patch": "2026-01-01", "build_id": "B"},
            "producer": {},
            "inventory": [{"path": "guest/system.img", "role": "system-disk", "size": 1}],
        }))

        bundle = work / "bundle"
        (bundle / "partitions").mkdir(parents=True)
        erofs(bundle / "partitions/system.img", {"system/build.prop": "ro.imported=yes\n"})
        system_sha = hashlib.sha256((bundle / "partitions/system.img").read_bytes()).hexdigest()
        manifest = {
            "schema": 1,
            "source": {"name": "gsi.img"},
            "android": {"release": "17", "sdk": 37, "fingerprint": "Gsi/gsi/gsi:17/G/12345:user/test-keys",
                        "security_patch": "2026-12-01", "model": "GSI"},
            "path": {"suggested": "T"},
            "partitions": [{"name": "system", "file": "partitions/system.img", "sha256": system_sha}],
        }
        (bundle / "bundle.json").write_text(json.dumps(manifest))

        out = work / "release-andarium"
        result = run(sys.executable, "-B", TOOL, "--bundle", bundle, "--base", base, "--output", out)
        assert result.returncode == 0, result.stderr
        same_as_native(args.native_tool, ["--bundle", bundle, "--base", base, "--output", out], out)
        disk, layout = out / "guest/system.img", out / "guest/partition-layout.json"
        verified = run(sys.executable, "-B", UBD_DISK, "verify", "--layout", layout, "--disk", disk, "--hash",
                       "--policy", POLICY)
        assert verified.returncode == 0, verified.stderr
        assert partition_bytes(disk, layout, "system") == (bundle / "partitions/system.img").read_bytes()
        assert partition_bytes(disk, layout, "vendor") == (images / "vendor.img").read_bytes()
        assert partition_bytes(disk, layout, "product") == (images / "product.img").read_bytes()
        release = json.loads((out / "release-manifest.json").read_text())
        assert release["acceptance"] == "unsigned-proof", release
        assert release["release_id"] == f"unsigned-proof-firmarium-{system_sha[:12]}", release
        assert release["android"]["build_number"] == 12345 and release["android"]["signed"] is False, release
        assert "build_id" not in release["android"], release
        assert (out / "kernel/vmlinux").read_bytes() == b"\x7fELF"
        summary = json.loads((out / "firmarium-path-t.json").read_text())
        assert summary["partitions"]["system"] == "bundle (erofs)" and summary["partitions"]["vendor"] == "base"
        print("ok andarium fallback")

        empty_out = work / "release-empty"
        result = run(sys.executable, "-B", TOOL, "--bundle", bundle, "--base", base, "--output", empty_out,
                     "--missing", "empty")
        assert result.returncode == 0, result.stderr
        same_as_native(args.native_tool, ["--bundle", bundle, "--base", base, "--output", empty_out,
                                          "--missing", "empty"], empty_out)
        product = work / "product-extracted.img"
        product.write_bytes(partition_bytes(empty_out / "guest/system.img",
                                            empty_out / "guest/partition-layout.json", "product"))
        listing = run(args.fs_tool, "ls", product, "/")
        assert listing.returncode == 0 and listing.stdout.strip() == "", (listing.returncode, listing.stdout)
        print("ok empty product")

        (base / "root").mkdir()
        (base / "root/init_boot-magisk.img").write_bytes(b"magisk")
        ext4_bundle = work / "bundle-ext4"
        shutil.copytree(bundle, ext4_bundle)
        (ext4_bundle / "partitions/system.img").unlink()
        made = run("mke2fs", "-q", "-t", "ext4", ext4_bundle / "partitions/system.img", "8M")
        assert made.returncode == 0, made.stderr
        ext4_out = work / "release-ext4"
        result = run(sys.executable, "-B", TOOL, "--bundle", ext4_bundle, "--base", base, "--output", ext4_out)
        assert result.returncode == 0, result.stderr
        same_as_native(args.native_tool, ["--bundle", ext4_bundle, "--base", base, "--output", ext4_out],
                       ext4_out)
        init_boot = partition_bytes(ext4_out / "guest/system.img", ext4_out / "guest/partition-layout.json",
                                    "init_boot")
        fstab = ramdisk_file(init_boot, "first_stage_ramdisk/system/etc/fstab.uml").decode().splitlines()
        assert fstab[:2] == ["/dev/block/by-name/system /system erofs ro wait,first_stage_mount",
                             "/dev/block/by-name/system /system ext4 ro wait,first_stage_mount"], fstab
        assert not any("vendor ext4" in line for line in fstab), fstab
        assert ramdisk_file(init_boot, "init") == b"\x7fELF"
        assert not (ext4_out / "root").exists(), "an ext4 release carries no Magisk root files"
        assert "root" not in json.loads((ext4_out / "release-manifest.json").read_text())
        print("ok ext4 system")

        # A GSI: its system carries system_ext and product. Neither is mounted
        # (init_boot's fstab loses their lines) and their slots are empty.
        gsi_bundle = work / "bundle-gsi"
        shutil.copytree(bundle, gsi_bundle)
        gsi = json.loads((gsi_bundle / "bundle.json").read_text())
        gsi["partitions"][0]["carries"] = ["system_ext", "product"]
        (gsi_bundle / "bundle.json").write_text(json.dumps(gsi))
        gsi_out = work / "release-gsi"
        result = run(sys.executable, "-B", TOOL, "--bundle", gsi_bundle, "--base", base, "--output", gsi_out)
        assert result.returncode == 0, result.stderr
        same_as_native(args.native_tool, ["--bundle", gsi_bundle, "--base", base, "--output", gsi_out], gsi_out)
        disk, layout = gsi_out / "guest/system.img", gsi_out / "guest/partition-layout.json"
        fstab = ramdisk_file(partition_bytes(disk, layout, "init_boot"),
                             "first_stage_ramdisk/system/etc/fstab.uml").decode().splitlines()
        assert fstab == ["/dev/block/by-name/system /system erofs ro wait,first_stage_mount",
                         "/dev/block/by-name/vendor /vendor erofs ro wait,first_stage_mount"], fstab
        for name in ("system_ext", "product"):
            slot = work / f"gsi-{name}.img"
            slot.write_bytes(partition_bytes(disk, layout, name))
            assert len(slot.read_bytes()) == 4096, name
            listing = run(args.fs_tool, "ls", slot, "/")
            assert listing.returncode == 0 and listing.stdout.strip() == "", (name, listing.stdout)
        summary = json.loads((gsi_out / "firmarium-path-t.json").read_text())
        assert summary["partitions"]["product"] == "inside system", summary
        assert summary["partitions"]["init_boot"] == "base, fstab without system_ext, product", summary
        assert not (gsi_out / "root").exists()
        print("ok GSI carrying system_ext and product")
        refused = run(sys.executable, "-B", TOOL, "--bundle", bundle, "--base", base, "--output", out)
        assert refused.returncode == 1 and "already exists" in refused.stderr, refused.stderr
        refused = run(args.native_tool, "--bundle", bundle, "--base", base, "--output", out)
        assert refused.returncode == 10 and "already exists" in refused.stderr, refused.stderr
        manifest["path"]["suggested"] = "L"
        (bundle / "bundle.json").write_text(json.dumps(manifest))
        refused = run(sys.executable, "-B", TOOL, "--bundle", bundle, "--base", base, "--output", work / "r4")
        assert refused.returncode == 1 and "not T" in refused.stderr, refused.stderr
        refused = run(args.native_tool, "--bundle", bundle, "--base", base, "--output", work / "r5")
        assert refused.returncode == 14 and "not T" in refused.stderr, refused.stderr
        assert not (work / "r5").exists() and not (work / ".r5.work").exists()
        print("ok refusals")
    return 0


if __name__ == "__main__":
    sys.exit(main())
