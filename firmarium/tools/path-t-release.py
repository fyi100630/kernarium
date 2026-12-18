#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build a Path T release: an imported system on the Andarium vendor.

From a Guest Bundle (firmarium-import) and an installed Andarium release,
write a release directory the launchers boot (tools/boot_android.py
--release DIR on macOS, Andarium/scripts/stage-system-image.py --release DIR
--unsigned-proof for a developer build of the app). Its system disk keeps the
base release's init_boot, recovery, vendor and odm partitions and takes system,
and system_ext and product where the bundle has them, from the bundle. A
partition the bundle lacks comes from the base release (--missing andarium)
or is an empty EROFS file system (--missing empty, for a GSI that carries them
inside system).

The disk is assembled by android/lineage-24/tools/ubd-disk.py with the
release's own disk policy. The release manifest says it is an unsigned proof
and names the imported build; the rest of the base release (kernel, boot
command line, support files, root files) is copied unchanged.

The base fstab mounts system, system_ext and product as EROFS only, so an
ext4 partition is refused unless --allow-ext4 is given.
"""

from __future__ import annotations

import argparse
import copy
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
UBD_DISK = ROOT / "android/lineage-24/tools/ubd-disk.py"
DISK_POLICY = ROOT / "android/lineage-24/support/image/disk-policy.json"
BASE_PARTITIONS = ("init_boot", "recovery", "system", "system_ext", "product", "vendor", "odm")
FROM_BUNDLE = ("system", "system_ext", "product")
RELEASE_ID = re.compile(r"^[a-z0-9][a-z0-9._-]{0,63}$")
EROFS_MAGIC = 0xE0F5E1E2


class ReleaseError(RuntimeError):
    pass


def empty_erofs(path: Path) -> None:
    """An EROFS image holding only an empty root directory: block 0 carries
    the superblock at 1024 and, from byte 2048, the root's compact inode with
    its two dirents inline."""
    block = bytearray(4096)
    root_nid = 64  # 64 * 32 = byte 2048, metadata block 0
    names = b"..."  # "." then ".."
    dirents = struct.pack("<QHBB", root_nid, 24, 2, 0) + struct.pack("<QHBB", root_nid, 25, 2, 0) + names
    # erofs_super_block: magic, checksum, feature_compat, blkszbits,
    # sb_extslots, root nid, inos, epoch, fixed_nsec, blocks, meta_blkaddr,
    # xattr_blkaddr, uuid, volume name, feature_incompat, compression
    # algorithms, extra devices, devt_slotoff, dirblkbits, xattr prefix
    # count and start, packed nid, then reserved fields (144 bytes).
    superblock = struct.pack(
        "<IIIBBHQQIIII16s16sIHHHBBIQB3sIQQQQ",
        EROFS_MAGIC, 0, 0, 12, 0, root_nid, 1, 0, 0, 1, 0, 0,
        b"\0" * 16, b"firmarium-empty".ljust(16, b"\0"),
        0, 0, 0, 0, 0, 0, 0, 0, 0, b"\0\0\0", 0, 0, 0, 0, 0,
    )
    assert len(superblock) == 144
    block[1024:1024 + len(superblock)] = superblock
    # i_format: compact (bit 0 clear), FLAT_INLINE (2) in bits 1-3.
    inode = struct.pack("<HHHHIIIIHHI", 2 << 1, 0, 0o40755, 2, len(dirents), 0, 0, 1, 0, 0, 0)
    block[2048:2048 + 32] = inode
    block[2080:2080 + len(dirents)] = dirents
    path.write_bytes(bytes(block))


def filesystem_of(path: Path) -> str:
    with path.open("rb") as f:
        f.seek(1024)
        head = f.read(64)
    if len(head) < 64:
        return "none"
    if struct.unpack_from("<I", head, 0)[0] == EROFS_MAGIC:
        return "erofs"
    if struct.unpack_from("<H", head, 56)[0] == 0xEF53:
        return "ext4"
    return "none"


def copy_range(source: Path, offset: int, size: int, destination: Path) -> None:
    with source.open("rb") as src, destination.open("xb") as dst:
        src.seek(offset)
        left = size
        while left:
            chunk = src.read(min(left, 1 << 20))
            if not chunk:
                raise ReleaseError(f"{source.name} ends inside a partition")
            dst.write(chunk)
            left -= len(chunk)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def build_number(fingerprint: str) -> int:
    """The numeric incremental of a fingerprint (brand/product/device:release/
    id/INCREMENTAL:type/tags), or 1 when it is not a number."""
    match = re.search(r"/([0-9]{1,10}):[^/]*/[^/]*$", fingerprint)
    return int(match.group(1)) if match and int(match.group(1)) > 0 else 1


def load_json(path: Path, label: str) -> dict:
    try:
        value = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise ReleaseError(f"cannot read {label} {path}: {error}") from error
    if not isinstance(value, dict):
        raise ReleaseError(f"{label} {path} is not an object")
    return value


def build(args: argparse.Namespace) -> Path:
    bundle = args.bundle.resolve()
    base = args.base.resolve()
    output = args.output.resolve()
    manifest = load_json(bundle / "bundle.json", "bundle manifest")
    base_manifest = load_json(base / "release-manifest.json", "release manifest")
    layout = load_json(base / "guest/partition-layout.json", "partition layout")
    if output.exists():
        raise ReleaseError(f"output already exists: {output}")
    suggested = manifest.get("path", {}).get("suggested")
    if suggested != "T" and not args.force:
        raise ReleaseError(f"the bundle suggests path {suggested!r}, not T (--force overrides)")
    bundle_parts = {p["name"]: p for p in manifest.get("partitions", [])}
    if "system" not in bundle_parts:
        raise ReleaseError("the bundle has no system partition")
    base_parts = {p["name"]: p for p in layout["system_disk"]["partitions"]}
    missing = [n for n in BASE_PARTITIONS if n not in base_parts]
    if missing:
        raise ReleaseError(f"the base release lacks {', '.join(missing)}")

    work = output.parent / f".{output.name}.work"
    shutil.rmtree(work, ignore_errors=True)
    images = work / "images"
    images.mkdir(parents=True)
    chosen: dict[str, str] = {}
    overrides: list[str] = []
    try:
        disk = base / "guest/system.img"
        for name in BASE_PARTITIONS:
            part = base_parts[name]
            copy_range(disk, part["start_bytes"], part["image_bytes"], images / f"{name}.img")
            chosen[name] = "base"
        for name in FROM_BUNDLE:
            if name in bundle_parts:
                source = (bundle / bundle_parts[name]["file"]).resolve()
                fs = filesystem_of(source)
                if fs == "ext4" and not args.allow_ext4:
                    raise ReleaseError(
                        f"the bundle's {name} is ext4; the base fstab mounts {name} as EROFS only "
                        "(--allow-ext4 builds the disk anyway)")
                if fs not in ("erofs", "ext4"):
                    raise ReleaseError(f"the bundle's {name} holds no file system")
                overrides.append(f"{name}={source}")
                chosen[name] = f"bundle ({fs})"
            elif name != "system" and args.missing == "empty":
                target = work / f"empty-{name}.img"
                empty_erofs(target)
                overrides.append(f"{name}={target}")
                chosen[name] = "empty"
        guest = work / "guest"
        command = [sys.executable, "-B", str(UBD_DISK), "assemble", "--policy", str(DISK_POLICY),
                   "--images-dir", str(images), "--output-dir", str(guest)]
        for value in overrides:
            command += ["--image", value]
        result = subprocess.run(command, capture_output=True, text=True, timeout=1800)
        if result.returncode != 0:
            raise ReleaseError(f"ubd-disk.py assemble failed: {result.stderr.strip() or result.stdout.strip()}")

        staged = work / "release"
        shutil.copytree(base, staged, ignore=shutil.ignore_patterns("guest", "release-manifest.json"),
                        copy_function=shutil.copy2)
        (staged / "guest").mkdir()
        os.replace(guest / "system.img", staged / "guest/system.img")
        os.replace(guest / "partition-layout.json", staged / "guest/partition-layout.json")

        android = manifest.get("android", {})
        system_sha = bundle_parts["system"]["sha256"]
        release_id = args.release_id or f"unsigned-proof-firmarium-{system_sha[:12]}"
        if not RELEASE_ID.fullmatch(release_id) or not release_id.startswith("unsigned-proof-"):
            raise ReleaseError(f"release ID {release_id!r} must match {RELEASE_ID.pattern} and start unsigned-proof-")
        out = copy.deepcopy(base_manifest)
        out["acceptance"] = "unsigned-proof"
        out["release_id"] = release_id
        out["directory_name"] = output.name
        fingerprint = android.get("fingerprint") or "unknown"
        out_android = out.setdefault("android", {})
        out_android.update({
            "fingerprint": fingerprint,
            "build_number": build_number(fingerprint),
            "security_patch": android.get("security_patch") or out_android.get("security_patch", ""),
            "signed": False,
        })
        if android.get("sdk"):
            out_android["sdk"] = android["sdk"]
        for key in ("build_id", "product"):
            out_android.pop(key, None)
        out.setdefault("producer", {})["firmarium_path_t"] = {
            "base_release_id": base_manifest.get("release_id"),
            "bundle_source": manifest.get("source", {}).get("name"),
            "partitions": chosen,
        }
        sizes = {
            "guest/system.img": (staged / "guest/system.img").stat().st_size,
            "guest/partition-layout.json": (staged / "guest/partition-layout.json").stat().st_size,
        }
        for item in out.get("inventory", []):
            if item.get("path") in sizes:
                item["size"] = sizes[item["path"]]
                item.pop("sha256", None)
        (staged / "release-manifest.json").write_text(json.dumps(out, indent=2) + "\n", encoding="utf-8")
        summary = {
            "release_id": release_id,
            "base_release_id": base_manifest.get("release_id"),
            "android": {k: android.get(k) for k in ("release", "sdk", "fingerprint", "model")},
            "partitions": chosen,
            "system_disk_sha256": load_json(staged / "guest/partition-layout.json", "layout")["system_disk"]["sha256"],
        }
        (staged / "firmarium-path-t.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
        os.replace(staged, output)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    return output


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bundle", type=Path, required=True, help="Guest Bundle directory")
    parser.add_argument("--base", type=Path, required=True, help="installed Andarium release directory")
    parser.add_argument("--output", type=Path, required=True, help="release directory to create")
    parser.add_argument("--missing", choices=("andarium", "empty"), default="andarium",
                        help="system_ext or product the bundle lacks: the base's, or an empty EROFS")
    parser.add_argument("--release-id", help="the proof's release ID (default: from the system's SHA-256)")
    parser.add_argument("--allow-ext4", action="store_true", help="accept ext4 system partitions")
    parser.add_argument("--force", action="store_true", help="build even when the bundle does not suggest T")
    parser.add_argument("--empty-erofs", type=Path, help=argparse.SUPPRESS)
    args = parser.parse_args()
    try:
        if args.empty_erofs:
            empty_erofs(args.empty_erofs)
            return 0
        print(build(args))
    except (ReleaseError, OSError) as error:
        print(f"path-t-release.py: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
