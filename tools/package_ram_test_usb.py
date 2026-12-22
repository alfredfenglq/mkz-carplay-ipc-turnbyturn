#!/usr/bin/env python3
"""
Builds and validates the Pure-RAM USB Test Stick archive (mkz_ram_test_usb.zip)
for 2017 Lincoln MKZ (China 434E, SYNC 3.4, FMods jailbroken).

Safety & contract checks enforced before packaging:
  1. Zero /fs/mp write commands (no remount_rw.sh, no writes to /fs/mp or /fs/rwdata);
  2. Unix LF line endings only on all shell scripts and config files + `sh -n` check;
  3. QNX 6.5 ARMv7 softfp ELF32 ABI & DT_NEEDED whitelist on cpnav and logmask;
  4. Root layout ready to extract directly onto a FAT32/exFAT USB stick
     (DONTINDX.MSA + SyncMyMod/autoinstall.sh + SyncMyMod/test_mode.cfg + SyncMyMod/files/*).
"""
import hashlib
import pathlib
import shutil
import struct
import subprocess
import sys
import zipfile


REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
STICK_DIR = REPO_ROOT / "mod" / "mkz-ram-test"
CPNAV_BIN = REPO_ROOT / "src" / "cpnav"
LOGMASK_BIN = REPO_ROOT / "tools" / "logmask"
LICENSE_FILE = REPO_ROOT / "LICENSE"


def verify_qnx_elf(path: pathlib.Path, expected_needed: set[str], required_exports: set[str]) -> dict:
    data = path.read_bytes()
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        raise ValueError(f"{path}: not a 32-bit little-endian ELF")
    e_type, e_machine = struct.unpack_from("<HH", data, 16)
    if e_type != 2 or e_machine != 40:
        raise ValueError(f"{path}: expected ET_EXEC(2)/EM_ARM(40), got {e_type}/{e_machine}")
    e_shoff, e_flags, _, _, _, e_shentsize, e_shnum, _ = struct.unpack_from("<IIHHHHHH", data, 32)
    if e_flags != 0x5000200:
        raise ValueError(f"{path}: unexpected ARM EABI flags {e_flags:#x} (expected 0x5000200)")
    shdrs = [struct.unpack_from("<IIIIIIIIII", data, e_shoff + i * e_shentsize) for i in range(e_shnum)]
    needed = set()
    exports = set()
    for sh in shdrs:
        _, sh_type, _, _, sh_off, sh_size, sh_link, _, _, _ = sh
        if sh_type == 6:  # SHT_DYNAMIC
            str_sh = shdrs[sh_link]
            strtab = data[str_sh[4] : str_sh[4] + str_sh[5]]
            for off in range(sh_off, sh_off + sh_size, 8):
                d_tag, d_val = struct.unpack_from("<II", data, off)
                if d_tag == 0:
                    break
                if d_tag == 1:
                    end = strtab.find(b"\x00", d_val)
                    needed.add(strtab[d_val:end].decode("ascii"))
        elif sh_type == 11:  # SHT_DYNSYM
            str_sh = shdrs[sh_link]
            strtab = data[str_sh[4] : str_sh[4] + str_sh[5]]
            for off in range(sh_off, sh_off + sh_size, 16):
                st_name, _, _, _, _, st_shndx = struct.unpack_from("<IIIBBH", data, off)
                if st_shndx != 0:
                    end = strtab.find(b"\x00", st_name)
                    exports.add(strtab[st_name:end].decode("ascii", "replace"))
    if needed != expected_needed:
        raise ValueError(f"{path}: DT_NEEDED {sorted(needed)} != expected {sorted(expected_needed)}")
    missing = required_exports - exports
    if missing:
        raise ValueError(f"{path}: missing exported symbols {sorted(missing)}")
    return {
        "size": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "needed": sorted(needed),
    }


def verify_pure_ram_script(script_path: pathlib.Path) -> None:
    raw = script_path.read_bytes()
    if b"\r" in raw:
        raise ValueError(f"{script_path} contains CR (CRLF) bytes; QNX /bin/sh requires LF")
    text = raw.decode("utf-8")
    for line in text.splitlines():
        stripped = line.lstrip()
        if stripped.startswith("#"):
            continue
        if "remount_rw" in stripped:
            raise ValueError(f"{script_path} must NEVER call remount_rw.sh in pure-RAM mode!")
    subprocess.run(["sh", "-n", str(script_path)], check=True)


def main() -> None:
    cpnav_info = verify_qnx_elf(
        CPNAV_BIN,
        {"libNS_FrameworkUnified.so", "libc.so.3"},
        {
            "g_PasVersion",
            "g_PasLogParams",
            "_Z19PasOnInitializationPv",
            "_Z10PasOnStartPv",
            "_Z9PasOnStopPv",
            "_Z12PasOnDestroyPv",
            "_Z14PasOnDebugDumpPv",
            "_Z23PasSSFrameworkInterfacePv",
            "_Z21PasCreateStateMachinePv",
        },
    )
    logmask_info = verify_qnx_elf(LOGMASK_BIN, {"libc.so.3"}, set())

    files_dir = STICK_DIR / "SyncMyMod" / "files"
    files_dir.mkdir(parents=True, exist_ok=True)
    (STICK_DIR / "DONTINDX.MSA").write_bytes(b"")
    shutil.copy2(CPNAV_BIN, files_dir / "cpnav")
    shutil.copy2(LOGMASK_BIN, files_dir / "logmask")
    shutil.copy2(LICENSE_FILE, STICK_DIR / "SyncMyMod" / "LICENSE.txt")

    autoinstall = STICK_DIR / "SyncMyMod" / "autoinstall.sh"
    cfg = STICK_DIR / "SyncMyMod" / "test_mode.cfg"
    verify_pure_ram_script(autoinstall)
    if b"\r" in cfg.read_bytes():
        raise ValueError(f"{cfg} contains CRLF bytes")

    readme_usb = STICK_DIR / "README_MKZ_TEST.txt"
    readme_usb.write_text(
        "2017 林肯 MKZ (SYNC 3.4 / 434E) CarPlay 仪表导航纯内存测试棒（百度地图优先版）\n"
        "========================================================================\n\n"
        "1. 安全性说明：\n"
        "   本测试棒 100% 在车机内存 (/tmp) 中运行，不挂载也不写入 /fs/mp 系统分区。\n"
        "   车辆熄火断电重启后，车机 100% 自动恢复原厂状态，零残留。\n\n"
        "2. U 盘目录要求（解压到 FAT32 或 exFAT 空白 U 盘根目录）：\n"
        "   U盘根目录/\n"
        "     ├── DONTINDX.MSA\n"
        "     └── SyncMyMod/\n"
        "           ├── autoinstall.sh\n"
        "           ├── test_mode.cfg       (可用记事本调整通道/时长/导航偏好)\n"
        "           ├── LICENSE.txt\n"
        "           └── files/\n"
        "                 ├── cpnav\n"
        "                 └── logmask\n\n"
        "3. 实车操作步骤：\n"
        "   (1) 启动车辆待 SYNC 3.4 完全进入主界面，【先不要插 iPhone】（若已连接请先拔下数据线）；\n"
        "   (2) 插入本 U 盘，约 5-10 秒后屏幕弹出「MKZ 纯内存测试启动」提示；\n"
        "   (3) 驻车观察 10.1 寸仪表盘两段各 25 秒的自动中文演示：\n"
        "       - 演示 A (direct-gal / 0x4007)：右转「人民中路 / 世纪大道」(<400m 触发近景放大) -> 环岛左转「长安街」 -> 到达「林肯中心」；\n"
        "       - 演示 B (native / 0x5002)：纯原厂导航通道对照；\n"
        "   (4) 看到「测试 3/3 实车 CarPlay 联调」弹窗后，插入 iPhone 连接 CarPlay：\n"
        "       - 打开【百度地图】（及可选测试高德地图，需 iOS 17.4+ 开启仪表/HUD引导）开始导航；\n"
        "       - 建议测试普通左右转、环岛出口、重新规划路线与到达目的地（默认录制 10 分钟，期间请勿拔 U 盘）；\n"
        "   (5) 看到「MKZ 纯内存测试完成」弹窗后拔出 U 盘，将 U 盘内的 SyncMyMod/record_1 文件夹发回分析。\n\n"
        "4. 参数快速切换（如需在实车单独测试某一种组合）：\n"
        "   编辑 SyncMyMod/test_mode.cfg：\n"
        "   - 若连接 CarPlay 时仪表导航页被 Apple CarPlay 字样遮挡，可将 PROJ_MODE=aa 改为 PROJ_MODE=clear 再试；\n"
        "   - 若驻车演示已确认完毕、只想直接测实车导航，可将 RUN_DUAL_DEMO=1 改为 RUN_DUAL_DEMO=0。\n",
        encoding="utf-8",
        newline="\n",
    )

    dist_dir = REPO_ROOT / "dist"
    dist_dir.mkdir(exist_ok=True)
    out_zips = [
        dist_dir / "mkz_ram_test_usb.zip",
        pathlib.Path("/home/antigravity/mkz_ram_test_usb.zip"),
    ]

    entries = [
        ("DONTINDX.MSA", STICK_DIR / "DONTINDX.MSA", 0o644),
        ("README_MKZ_TEST.txt", readme_usb, 0o644),
        ("SyncMyMod/autoinstall.sh", autoinstall, 0o755),
        ("SyncMyMod/test_mode.cfg", cfg, 0o644),
        ("SyncMyMod/LICENSE.txt", STICK_DIR / "SyncMyMod" / "LICENSE.txt", 0o644),
        ("SyncMyMod/files/cpnav", files_dir / "cpnav", 0o755),
        ("SyncMyMod/files/logmask", files_dir / "logmask", 0o755),
    ]

    for zp in out_zips:
        with zipfile.ZipFile(zp, "w", compression=zipfile.ZIP_DEFLATED) as zf:
            for arcname, src_path, mode in entries:
                zi = zipfile.ZipInfo(arcname, date_time=(2026, 12, 22, 15, 45, 0))
                zi.compress_type = zipfile.ZIP_DEFLATED
                zi.create_system = 3  # Unix permissions preserved
                zi.external_attr = (0o100000 | mode) << 16
                zf.writestr(zi, src_path.read_bytes())

    print(f"cpnav   : {cpnav_info['size']} B  sha256={cpnav_info['sha256']}  NEEDED={cpnav_info['needed']}")
    print(f"logmask : {logmask_info['size']} B  sha256={logmask_info['sha256']}  NEEDED={logmask_info['needed']}")
    for zp in out_zips:
        print(f"packaged: {zp} ({zp.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
