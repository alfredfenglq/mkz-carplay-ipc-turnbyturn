#!/usr/bin/env python3
"""End-to-end unit tests for tools/extract_sync3_apps.py."""
import io
import json
import os
import struct
import subprocess
import sys
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import extract_sync3_apps as ex


def _make_ptr_block(bs: int, ptrs: list[int]) -> bytes:
    n = bs // 4
    padded = list(ptrs) + [ex.QNX6_NONE] * (n - len(ptrs))
    return struct.pack(f"<{n}I", *padded[:n])


def _make_dirent(ino: int, name: bytes, long_idx: int | None = None) -> bytes:
    if long_idx is None:
        assert len(name) <= 27
        return struct.pack("<IB", ino, len(name)) + name + bytes(27 - len(name))
    return struct.pack("<IB3xI16x", ino, 0xFF, long_idx)


def _make_root_node(size: int, ptrs: list[int], levels: int) -> bytes:
    padded = list(ptrs) + [ex.QNX6_NONE] * (16 - len(ptrs))
    return struct.pack("<Q16IB7x", size, *padded[:16], levels)


def build_synthetic_qnx6_image(path: Path):
    """Build a valid QNX6 image with subdirectories, symlinks, long filenames, and indirect blocks."""
    bs = 4096
    nb = 128
    blocks = {}
    next_blk = [0]

    def alloc(data: bytes = b"") -> int:
        b = next_blk[0]
        next_blk[0] += 1
        assert len(data) <= bs
        blocks[b] = data + bytes(bs - len(data))
        return b

    # Longname table: block 0 holds "very_long_baidu_carlife_service_config.cfg"
    long_name = b"very_long_baidu_carlife_service_config.cfg"
    long_blk = alloc(struct.pack("<H", len(long_name)) + long_name)

    # Large file (> 16 direct blocks = > 64 KiB) to test level=1 indirect pointers
    cluster_proxy_data = b"\x7fELF" + bytes((i * 31) & 0xFF for i in range(70000))
    cp_data_blks = []
    for off in range(0, len(cluster_proxy_data), bs):
        cp_data_blks.append(alloc(cluster_proxy_data[off : off + bs]))
    cp_ind_blk = alloc(_make_ptr_block(bs, cp_data_blks))

    proj_data = b"\x7fELF" + b"MM_ProjectionService_dummy"
    proj_blk = alloc(proj_data)

    gal_data = b"\x7fELF" + b"MM_GalService_dummy"
    gal_blk = alloc(gal_data)

    cfg_data = b"[accessory]\nname=SYNC\n"
    cfg_blk = alloc(cfg_data)

    carlife_data = b"carlife=enabled\n"
    carlife_blk = alloc(carlife_data)

    ns_real_data = b"\x7fELF" + b"libNS_FrameworkUnified_real"
    ns_real_blk = alloc(ns_real_data)

    ns_link_target = b"libNS_FrameworkUnified.so.1"
    ns_link_blk = alloc(ns_link_target)

    # Directories
    # inodes:
    # 1: /
    # 2: /apps
    # 3: /apps/VS_ClusterProxyServer
    # 4: /apps/MM_ProjectionService
    # 5: /apps/MM_GalService
    # 6: /apps/lib
    # 7: /apps/lib/libNS_FrameworkUnified.so.1
    # 8: /apps/lib/libNS_FrameworkUnified.so (symlink)
    # 9: /etc
    # 10: /etc/mm
    # 11: /etc/mm/iap2_device_static.cfg
    # 12: /etc/mm/very_long_baidu_carlife_service_config.cfg (longname idx 0)

    root_dir_blk = alloc(
        _make_dirent(1, b".")
        + _make_dirent(1, b"..")
        + _make_dirent(2, b"apps")
        + _make_dirent(9, b"etc")
    )
    apps_dir_blk = alloc(
        _make_dirent(2, b".")
        + _make_dirent(1, b"..")
        + _make_dirent(3, b"VS_ClusterProxyServer")
        + _make_dirent(4, b"MM_ProjectionService")
        + _make_dirent(5, b"MM_GalService")
        + _make_dirent(6, b"lib")
    )
    apps_lib_dir_blk = alloc(
        _make_dirent(6, b".")
        + _make_dirent(2, b"..")
        + _make_dirent(7, b"libNS_FrameworkUnified.so.1")
        + _make_dirent(8, b"libNS_FrameworkUnified.so")
    )
    etc_dir_blk = alloc(
        _make_dirent(9, b".")
        + _make_dirent(1, b"..")
        + _make_dirent(10, b"mm")
    )
    etc_mm_dir_blk = alloc(
        _make_dirent(10, b".")
        + _make_dirent(9, b"..")
        + _make_dirent(11, b"iap2_device_static.cfg")
        + _make_dirent(12, b"", long_idx=0)
    )

    def make_inode(size: int, mode: int, ptrs: list[int], levels: int = 0) -> bytes:
        padded = list(ptrs) + [ex.QNX6_NONE] * (16 - len(ptrs))
        return (
            struct.pack("<QIIIIIIHH", size, 0, 0, 0, 0, 0, 0, mode, 0)
            + struct.pack("<16I", *padded[:16])
            + bytes([levels, 1])
            + bytes(26)
        )

    inodes = [
        make_inode(bs, ex.S_IFDIR | 0o755, [root_dir_blk]),
        make_inode(bs, ex.S_IFDIR | 0o755, [apps_dir_blk]),
        make_inode(len(cluster_proxy_data), ex.S_IFREG | 0o755, [cp_ind_blk], levels=1),
        make_inode(len(proj_data), ex.S_IFREG | 0o755, [proj_blk]),
        make_inode(len(gal_data), ex.S_IFREG | 0o755, [gal_blk]),
        make_inode(bs, ex.S_IFDIR | 0o755, [apps_lib_dir_blk]),
        make_inode(len(ns_real_data), ex.S_IFREG | 0o755, [ns_real_blk]),
        make_inode(len(ns_link_target), ex.S_IFLNK | 0o777, [ns_link_blk]),
        make_inode(bs, ex.S_IFDIR | 0o755, [etc_dir_blk]),
        make_inode(bs, ex.S_IFDIR | 0o755, [etc_mm_dir_blk]),
        make_inode(len(cfg_data), ex.S_IFREG | 0o644, [cfg_blk]),
        make_inode(len(carlife_data), ex.S_IFREG | 0o644, [carlife_blk]),
    ]
    inode_blk = alloc(b"".join(inodes))

    def make_sb(serial: int) -> bytes:
        sb = struct.pack(
            "<IIQIIIHH16sIIIIII",
            ex.QNX6_MAGIC,
            0,
            serial,
            0,
            0,
            0x100,
            4,
            3,
            b"\x00" * 16,
            bs,
            len(inodes),
            0,
            nb,
            0,
            4,
        )
        sb += _make_root_node(bs, [inode_blk], 0)
        sb += _make_root_node(0, [], 0)
        sb += _make_root_node(bs, [long_blk], 0)
        sb += _make_root_node(0, [], 0)
        return sb + bytes(512 - len(sb))

    total_size = 0x3000 + nb * bs + 0x1000
    buf = bytearray(total_size)
    buf[0x2000 : 0x2000 + 512] = make_sb(serial=1)
    for b, data in blocks.items():
        pos = 0x3000 + b * bs
        buf[pos : pos + bs] = data
    buf[0x3000 + nb * bs : 0x3000 + nb * bs + 512] = make_sb(serial=2)
    path.write_bytes(buf)
    return {
        "cluster_proxy": cluster_proxy_data,
        "proj": proj_data,
        "gal": gal_data,
        "cfg": cfg_data,
        "carlife": carlife_data,
        "ns_real": ns_real_data,
    }


class TestExtractSync3Apps(unittest.TestCase):
    def test_posix_cksum(self):
        # Standard POSIX test vector (also verified in sync3-carplay-cluster/tests/projection.c)
        self.assertEqual(ex.posix_cksum(b"123456789"), 930766865)

    def test_nested_syn3updater_package(self):
        with tempfile.TemporaryDirectory() as td:
            td = Path(td)
            img = td / "apps.img"
            expected = build_synthetic_qnx6_image(img)

            # Wrap apps.img -> apps.tar.gz -> NU5T-14G381-AD.tar.gz (exact Syn3 Updater layout)
            inner_buf = io.BytesIO()
            with tarfile.open(fileobj=inner_buf, mode="w:gz") as tf:
                tf.add(img, arcname="./apps.img")
            inner_bytes = inner_buf.getvalue()

            outer_pkg = td / "SyncMyRide" / "NU5T-14G381-AD_1689612345000.TAR.GZ"
            outer_pkg.parent.mkdir(parents=True)
            with tarfile.open(outer_pkg, "w:gz") as tf:
                info = tarfile.TarInfo("apps.tar.gz")
                info.size = len(inner_bytes)
                tf.addfile(info, io.BytesIO(inner_bytes))

            out_dir = td / "out"
            zip_out = td / "bundle.zip"
            proc = subprocess.run(
                [sys.executable, str(ROOT / "tools" / "extract_sync3_apps.py"), str(outer_pkg.parent), "-o", str(out_dir), "-z", str(zip_out)],
                capture_output=True,
                text=True,
                check=True,
            )
            self.assertIn("DONE!", proc.stdout)

            # Verify multi-block indirect file, regular files, long filename, and symlink resolution
            self.assertEqual((out_dir / "apps/VS_ClusterProxyServer").read_bytes(), expected["cluster_proxy"])
            self.assertEqual((out_dir / "apps/MM_ProjectionService").read_bytes(), expected["proj"])
            self.assertEqual((out_dir / "apps/MM_GalService").read_bytes(), expected["gal"])
            self.assertEqual((out_dir / "etc/mm/iap2_device_static.cfg").read_bytes(), expected["cfg"])
            self.assertEqual((out_dir / "etc/mm/very_long_baidu_carlife_service_config.cfg").read_bytes(), expected["carlife"])
            self.assertEqual((out_dir / "apps/lib/libNS_FrameworkUnified.so").read_bytes(), expected["ns_real"])

            manifest = json.loads((out_dir / "manifest.json").read_text(encoding="utf-8"))
            self.assertEqual(
                manifest["extracted"]["apps/VS_ClusterProxyServer"]["cksum"],
                ex.posix_cksum(expected["cluster_proxy"]),
            )
            self.assertTrue(manifest["extracted"]["apps/VS_ClusterProxyServer"]["elf"])

            # Verify compact ZIP contains everything
            with zipfile.ZipFile(zip_out, "r") as zf:
                znames = set(zf.namelist())
                self.assertIn("apps/VS_ClusterProxyServer", znames)
                self.assertIn("etc/mm/very_long_baidu_carlife_service_config.cfg", znames)
                self.assertIn("manifest.json", znames)
                self.assertIn("filelist.txt", znames)
                self.assertIn("fingerprints.txt", znames)


if __name__ == "__main__":
    unittest.main()
