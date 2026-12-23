#!/usr/bin/env python3
"""
Zero-dependency offline extractor for Ford SYNC 3.4 APPS firmware packages
downloaded via CyanLabs Syn3 Updater (e.g. NU5T-14G381-AD.tar.gz, NU5T-14G381-AE.tar.gz).

Supports:
  - Outer SYNC 3 APPS package (*.tar.gz containing apps.tar.gz -> apps.img)
  - Inner apps.tar.gz containing apps.img
  - Raw apps.img (QNX6 filesystem image)
  - A directory containing SyncMyRide/ or a 14G381 APPS .tar.gz

Extracts key binaries/configs for offline CarPlay-to-IPC navigation research,
records exact file sizes & QNX-compatible POSIX cksum values, and bundles them
into a small ZIP file (~3-8 MB) for easy sharing/analysis.

Works on Windows, macOS, and Linux using Python 3 standard library only.
"""
import argparse
import hashlib
import json
import mmap
import os
import shutil
import struct
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path

QNX6_MAGIC = 0x68191122
QNX6_NONE = 0xFFFFFFFF
S_IFMT = 0o170000
S_IFDIR = 0o040000
S_IFREG = 0o100000
S_IFLNK = 0o120000

# Exact files to extract from apps.img (relative to QNX6 root, i.e. /fs/mp on SYNC 3)
TARGET_FILES = [
    "apps/VS_ClusterProxyServer",
    "apps/MM_ProjectionService",
    "apps/MM_GalService",
    "lib/dll/ipod-drvr-iap2.so",
    "etc/mm/iap2_device_static.cfg",
    "etc/system/config/ss_launch_config.cfg",
    "Version.inf",
    "etc/version.inf",
]

# Optional search patterns for additional useful libraries/configs (basename substring, case-insensitive)
OPTIONAL_SEARCH_DIRS = [
    "apps",
    "apps/lib",
    "usr/lib",
    "lib",
    "lib/dll",
    "etc/mm",
    "etc/system/config",
    "scripts",
]

OPTIONAL_BASENAMES = {
    "libNS_FrameworkUnified.so",
    "libMM_ProjectionClient.so",
    "startup_gf.sh",
    "iap2.cfg",
}

OPTIONAL_KEYWORDS = ("carlife", "projection", "clusterproxy")

# Directories whose file listings we save to filelist.txt (no file contents copied)
LIST_DIRS = [
    "",
    "apps",
    "apps/lib",
    "etc/mm",
    "etc/system/config",
    "lib/dll",
    "scripts",
    "scripts/launch",
]


def posix_cksum(data: bytes) -> int:
    """POSIX 1003.2 cksum (matches QNX `cksum` and sync3-carplay-cluster ps_layout.h)."""
    crc = 0
    for b in data:
        crc ^= b << 24
        for _ in range(8):
            crc = ((crc << 1) ^ (0x04C11DB7 if (crc & 0x80000000) else 0)) & 0xFFFFFFFF
    length = len(data)
    while length:
        b = length & 0xFF
        crc ^= b << 24
        for _ in range(8):
            crc = ((crc << 1) ^ (0x04C11DB7 if (crc & 0x80000000) else 0)) & 0xFFFFFFFF
        length >>= 8
    return (~crc) & 0xFFFFFFFF


class QNX6Volume:
    """Minimal read-only QNX6 filesystem reader (supports short & long names, indirect blocks)."""

    def __init__(self, f, offset: int = 0):
        self._f = f
        self.offset = offset
        self.map = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        first = self._parse_superblock(offset + 0x2000)
        if first is None:
            self.map.close()
            raise ValueError(f"No valid QNX6 superblock found at offset {offset:#x} (+0x2000)")
        self.bs = first["bs"]
        self.nb = first["nb"]
        second_pos = offset + 0x3000 + self.nb * self.bs
        second = self._parse_superblock(second_pos)
        candidates = [sb for sb in (first, second) if sb is not None]
        sb = max(candidates, key=lambda x: x["serial"])
        self.serial = sb["serial"]
        self.inode_blocks = self._resolve_tree(*sb["inodes"])
        self.long_blocks = self._resolve_tree(*sb["longnames"])

    def close(self):
        if self.map is not None:
            self.map.close()
            self.map = None

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, tb):
        self.close()

    def _parse_superblock(self, pos: int):
        if pos < 0 or pos + 512 > len(self.map):
            return None
        magic, = struct.unpack_from("<I", self.map, pos)
        if magic != QNX6_MAGIC:
            return None
        serial, = struct.unpack_from("<Q", self.map, pos + 8)
        bs, = struct.unpack_from("<I", self.map, pos + 48)
        nb, = struct.unpack_from("<I", self.map, pos + 60)
        if bs not in (512, 1024, 2048, 4096) or nb == 0:
            return None
        roots = []
        for k in range(4):
            base = pos + 72 + 80 * k
            size, = struct.unpack_from("<Q", self.map, base)
            ptrs = struct.unpack_from("<16I", self.map, base + 8)
            levels = self.map[base + 72]
            roots.append((size, ptrs, levels))
        return {
            "serial": serial,
            "bs": bs,
            "nb": nb,
            "inodes": roots[0],
            "bitmap": roots[1],
            "longnames": roots[2],
        }

    def read_block(self, blk: int) -> bytes:
        pos = self.offset + 0x3000 + blk * self.bs
        if pos < 0 or pos + self.bs > len(self.map):
            raise ValueError(f"Block {blk} out of image bounds (pos={pos:#x})")
        return self.map[pos : pos + self.bs]

    def _resolve_tree(self, size: int, pointers, levels: int):
        if size == 0:
            return []
        count = (size + self.bs - 1) // self.bs
        ptrs_per_blk = self.bs // 4
        level = list(pointers)
        for _ in range(levels):
            nxt = []
            for p in level:
                if len(nxt) >= count:
                    break
                if p == QNX6_NONE:
                    nxt.extend([QNX6_NONE] * ptrs_per_blk)
                else:
                    nxt.extend(struct.unpack(f"<{ptrs_per_blk}I", self.read_block(p)))
            level = nxt
        return [None if p == QNX6_NONE else p for p in level[:count]]

    def stat(self, ino: int):
        if ino < 1:
            raise KeyError(f"Invalid inode {ino}")
        pos = (ino - 1) * 128
        blk_idx = pos // self.bs
        blk_off = pos % self.bs
        raw = self.read_block(self.inode_blocks[blk_idx])[blk_off : blk_off + 128]
        size, = struct.unpack_from("<Q", raw, 0)
        mode, = struct.unpack_from("<H", raw, 32)
        ptrs = struct.unpack_from("<16I", raw, 36)
        levels = raw[100]
        return size, mode, ptrs, levels

    def read_inode(self, ino: int) -> bytes:
        size, _, ptrs, levels = self.stat(ino)
        blocks = self._resolve_tree(size, ptrs, levels)
        zero = bytes(self.bs)
        parts = [self.read_block(b) if b is not None else zero for b in blocks]
        return b"".join(parts)[:size]

    def list_dir(self, ino: int):
        data = self.read_inode(ino)
        entries = []
        for pos in range(0, len(data), 32):
            if pos + 32 > len(data):
                break
            child, length = struct.unpack_from("<IB", data, pos)
            if child == 0:
                continue
            if length <= 27:
                raw_name = data[pos + 5 : pos + 5 + length]
            else:
                index, = struct.unpack_from("<I", data, pos + 8)
                if index >= len(self.long_blocks) or self.long_blocks[index] is None:
                    continue
                lb = self.read_block(self.long_blocks[index])
                lname_len, = struct.unpack_from("<H", lb, 0)
                raw_name = lb[2 : 2 + lname_len]
            name = raw_name.decode("utf-8", errors="surrogateescape")
            if name not in (".", ".."):
                entries.append((name, child))
        return entries

    def lookup(self, rel_path: str):
        parts = [p for p in rel_path.strip("/").split("/") if p]
        ino = 1
        for part in parts:
            _, mode, _, _ = self.stat(ino)
            if (mode & S_IFMT) != S_IFDIR:
                return None
            found = None
            for name, child in self.list_dir(ino):
                if name == part:
                    found = child
                    break
            if found is None:
                return None
            ino = found
        return ino


def find_input_file(path: Path) -> Path:
    if path.is_file():
        return path
    if path.is_dir():
        # Prefer 14G381 APPS packages
        candidates = []
        for f in sorted(path.rglob("*")):
            if not f.is_file():
                continue
            u = f.name.upper()
            if "14G381" in u and (u.endswith(".TAR.GZ") or u.endswith(".TGZ")):
                candidates.append(f)
        if candidates:
            return candidates[0]
        for name in ("apps.img", "apps.tar.gz"):
            found = list(path.rglob(name))
            if found:
                return found[0]
    raise FileNotFoundError(f"Could not locate SYNC 3 APPS package or apps.img in: {path}")


def copy_stream_with_progress(src, dst, total_size: int, label: str):
    done = 0
    chunk_size = 4 * 1024 * 1024
    last_pct = -1
    while True:
        chunk = src.read(chunk_size)
        if not chunk:
            break
        dst.write(chunk)
        done += len(chunk)
        if total_size > 0:
            pct = min(100, done * 100 // total_size)
            if pct != last_pct:
                print(f"\r  Extracting {label}: {pct:3d}% ({done // (1024*1024)}/{total_size // (1024*1024)} MiB)", end="", flush=True)
                last_pct = pct
    print()


def materialize_apps_img(input_path: Path, work_dir: Path) -> tuple[Path, bool]:
    """Return (path_to_apps_img, is_temp). Handles raw apps.img, apps.tar.gz, or outer 14G381.tar.gz."""
    # Check if already raw QNX6 image
    with open(input_path, "rb") as f:
        f.seek(0x2000)
        if f.read(4) == struct.pack("<I", QNX6_MAGIC):
            print(f"[1/3] Input is a raw QNX6 image: {input_path}")
            return input_path, False

    print(f"[1/3] Opening archive: {input_path}")
    out_img = work_dir / "apps.img"
    with tarfile.open(input_path, "r:*") as outer:
        members = outer.getmembers()
        names = {m.name.lstrip("./"): m for m in members}

        if "apps.img" in names:
            m = names["apps.img"]
            src = outer.extractfile(m)
            with open(out_img, "wb") as dst:
                copy_stream_with_progress(src, dst, m.size, "apps.img")
            return out_img, True

        if "apps.tar.gz" in names:
            m_inner = names["apps.tar.gz"]
            print(f"  Found nested apps.tar.gz ({m_inner.size // (1024*1024)} MiB), streaming apps.img...")
            inner_stream = outer.extractfile(m_inner)
            with tarfile.open(fileobj=inner_stream, mode="r|gz") as inner:
                for m in inner:
                    if m.name.lstrip("./") == "apps.img":
                        src = inner.extractfile(m)
                        with open(out_img, "wb") as dst:
                            copy_stream_with_progress(src, dst, m.size, "apps.img")
                        return out_img, True
            raise RuntimeError("apps.tar.gz did not contain apps.img")

    raise RuntimeError(
        f"Unrecognized package layout in {input_path.name}. Expected apps.img or apps.tar.gz inside."
    )


def extract_bundle(apps_img: Path, out_dir: Path, zip_path: Path, source_name: str):
    print(f"[2/3] Mounting QNX6 filesystem read-only: {apps_img}")
    out_dir.mkdir(parents=True, exist_ok=True)
    extracted_files = {}
    missing_targets = []
    dir_listings = {}

    with open(apps_img, "rb") as fh, QNX6Volume(fh, 0) as vol:
        print(f"  QNX6 block_size={vol.bs}, blocks={vol.nb}, superblock_serial={vol.serial}")

        # 1. Collect directory listings
        for d in LIST_DIRS:
            ino = 1 if d == "" else vol.lookup(d)
            if ino is None:
                continue
            _, mode, _, _ = vol.stat(ino)
            if (mode & S_IFMT) != S_IFDIR:
                continue
            rows = []
            for name, child in sorted(vol.list_dir(ino), key=lambda x: x[0]):
                csize, cmode, _, _ = vol.stat(child)
                kind = cmode & S_IFMT
                tag = "d" if kind == S_IFDIR else ("l" if kind == S_IFLNK else "-")
                extra = ""
                if kind == S_IFLNK:
                    try:
                        extra = " -> " + vol.read_inode(child).decode("utf-8", errors="replace")
                    except Exception:
                        pass
                rows.append(f"{tag} {csize:10d}  {name}{extra}")
            dir_listings["/" + d] = rows

        # 2. Build final extraction list (explicit targets + optional matches)
        to_extract = list(TARGET_FILES)
        seen = set(to_extract)
        for d in OPTIONAL_SEARCH_DIRS:
            ino = vol.lookup(d)
            if ino is None:
                continue
            _, mode, _, _ = vol.stat(ino)
            if (mode & S_IFMT) != S_IFDIR:
                continue
            for name, child in vol.list_dir(ino):
                rel = f"{d}/{name}"
                if rel in seen:
                    continue
                _, cmode, _, _ = vol.stat(child)
                if (cmode & S_IFMT) not in (S_IFREG, S_IFLNK):
                    continue
                low = name.lower()
                if name in OPTIONAL_BASENAMES or any(kw in low for kw in OPTIONAL_KEYWORDS):
                    to_extract.append(rel)
                    seen.add(rel)

        # 3. Extract files & compute fingerprints
        for rel in to_extract:
            ino = vol.lookup(rel)
            if ino is None:
                if rel in TARGET_FILES:
                    missing_targets.append(rel)
                continue
            size, mode, _, _ = vol.stat(ino)
            kind = mode & S_IFMT
            if kind == S_IFLNK:
                target = vol.read_inode(ino).decode("utf-8", errors="replace")
                print(f"  [symlink] {rel} -> {target}")
                # Try resolving relative symlink inside image
                resolved = os.path.normpath(os.path.join(os.path.dirname(rel), target)).replace("\\", "/")
                if resolved.startswith("/"):
                    resolved = resolved.lstrip("/")
                ino = vol.lookup(resolved)
                if ino is None:
                    continue
                size, mode, _, _ = vol.stat(ino)
                if (mode & S_IFMT) != S_IFREG:
                    continue
            elif kind != S_IFREG:
                continue

            data = vol.read_inode(ino)
            dest = out_dir / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(data)

            ck = posix_cksum(data)
            sha = hashlib.sha256(data).hexdigest()
            is_elf = data[:4] == b"\x7fELF"
            extracted_files[rel] = {
                "size": len(data),
                "cksum": ck,
                "sha256": sha,
                "elf": is_elf,
            }
            print(f"  [extracted] {rel:45s} size={len(data):8d}  cksum={ck}")

    # 4. Write metadata files
    filelist_path = out_dir / "filelist.txt"
    with open(filelist_path, "w", encoding="utf-8") as f:
        for d, rows in dir_listings.items():
            f.write(f"=== {d} ===\n")
            for r in rows:
                f.write(r + "\n")
            f.write("\n")

    fingerprints_path = out_dir / "fingerprints.txt"
    with open(fingerprints_path, "w", encoding="utf-8") as f:
        f.write(f"source: {source_name}\n\n")
        for rel, meta in extracted_files.items():
            f.write(f"/fs/mp/{rel}: size {meta['size']} cksum {meta['cksum']} sha256 {meta['sha256']}\n")
        if missing_targets:
            f.write("\nmissing_targets:\n")
            for m in missing_targets:
                f.write(f"  {m}\n")

    manifest = {
        "source": source_name,
        "extracted": extracted_files,
        "missing_targets": missing_targets,
    }
    (out_dir / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")

    # 5. Create compact ZIP bundle for easy upload
    print(f"[3/3] Creating compact bundle: {zip_path}")
    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for p in sorted(out_dir.rglob("*")):
            if p.is_file():
                zf.write(p, p.relative_to(out_dir).as_posix())

    zsize = zip_path.stat().st_size
    print(f"\nDONE! Extracted {len(extracted_files)} files into {out_dir}")
    print(f"Upload-ready bundle: {zip_path} ({zsize / (1024*1024):.2f} MiB)")


def main():
    ap = argparse.ArgumentParser(
        description="Extract core SYNC 3.4 binaries/configs from a Syn3 Updater APPS package (QNX6)."
    )
    ap.add_argument(
        "input",
        help="Path to NU5T-14G381-xx.tar.gz, apps.tar.gz, apps.img, or SyncMyRide folder",
    )
    ap.add_argument(
        "-o",
        "--out",
        default="sync3_extracted",
        help="Output directory (default: ./sync3_extracted)",
    )
    ap.add_argument(
        "-z",
        "--zip",
        default="sync3_mkz_bundle.zip",
        help="Output compact ZIP bundle path (default: ./sync3_mkz_bundle.zip)",
    )
    ap.add_argument(
        "--keep-img",
        action="store_true",
        help="Keep intermediate apps.img instead of deleting it after extraction",
    )
    args = ap.parse_args()

    src = find_input_file(Path(args.input).expanduser().resolve())
    out_dir = Path(args.out).expanduser().resolve()
    zip_path = Path(args.zip).expanduser().resolve()

    tmp_dir = Path(tempfile.mkdtemp(prefix="sync3_unpack_"))
    try:
        apps_img, is_temp = materialize_apps_img(src, tmp_dir)
        extract_bundle(apps_img, out_dir, zip_path, src.name)
        if args.keep_img and is_temp:
            kept = out_dir.parent / "apps.img"
            shutil.move(str(apps_img), str(kept))
            print(f"Kept apps.img at: {kept}")
    finally:
        shutil.rmtree(tmp_dir, ignore_errors=True)


if __name__ == "__main__":
    main()
