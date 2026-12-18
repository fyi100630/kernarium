#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Fixture test of firmarium/tools/path-t-release.py.

A synthetic base release (small EROFS images for every system-disk
partition, assembled by ubd-disk.py with the release disk policy) and a
synthetic Guest Bundle go through path-t-release.py: the system disk must
take the bundle's system and the base's vendor, verify against the policy,
and carry an unsigned-proof manifest; an ext4 system, a bundle without
system and an existing output are refused; --missing empty puts an empty
EROFS where the bundle has no product.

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


def partition_bytes(disk: Path, layout: Path, name: str) -> bytes:
    part = next(p for p in json.loads(layout.read_text())["system_disk"]["partitions"] if p["name"] == name)
    with disk.open("rb") as f:
        f.seek(part["start_bytes"])
        return f.read(part["image_bytes"])


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fs", dest="fs_tool", required=True)
    args = parser.parse_args()
    if not shutil.which("mkfs.erofs") or not shutil.which("mke2fs"):
        print("skipping: mkfs.erofs or mke2fs is missing", file=sys.stderr)
        return 77
    with tempfile.TemporaryDirectory(prefix="firmarium-path-t-") as scratch:
        work = Path(scratch)
        images = work / "base-images"
        images.mkdir()
        for name in NAMES:
            if name in ("init_boot", "recovery"):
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
        product = work / "product-extracted.img"
        product.write_bytes(partition_bytes(empty_out / "guest/system.img",
                                            empty_out / "guest/partition-layout.json", "product"))
        listing = run(args.fs_tool, "ls", product, "/")
        assert listing.returncode == 0 and listing.stdout.strip() == "", (listing.returncode, listing.stdout)
        print("ok empty product")

        ext4_bundle = work / "bundle-ext4"
        shutil.copytree(bundle, ext4_bundle)
        (ext4_bundle / "partitions/system.img").unlink()
        made = run("mke2fs", "-q", "-t", "ext4", ext4_bundle / "partitions/system.img", "8M")
        assert made.returncode == 0, made.stderr
        refused = run(sys.executable, "-B", TOOL, "--bundle", ext4_bundle, "--base", base, "--output", work / "r3")
        assert refused.returncode == 1 and "EROFS only" in refused.stderr, refused.stderr
        assert not (work / "r3").exists()
        refused = run(sys.executable, "-B", TOOL, "--bundle", bundle, "--base", base, "--output", out)
        assert refused.returncode == 1 and "already exists" in refused.stderr, refused.stderr
        manifest["path"]["suggested"] = "L"
        (bundle / "bundle.json").write_text(json.dumps(manifest))
        refused = run(sys.executable, "-B", TOOL, "--bundle", bundle, "--base", base, "--output", work / "r4")
        assert refused.returncode == 1 and "not T" in refused.stderr, refused.stderr
        print("ok refusals")
    return 0


if __name__ == "__main__":
    sys.exit(main())
