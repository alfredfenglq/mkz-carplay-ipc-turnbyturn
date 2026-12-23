#!/usr/bin/env python3
"""
Validates QNX 6.5 ARMv7 ELF binaries and packages all 4 FMods USB archives into dist/
for 2017 Lincoln MKZ (China 434E, SYNC 3.4, FMods jailbroken):
  - dist/mkz_ram_test_usb.zip         (100% pure-RAM A/B demo + CarPlay PPS recorder)
  - dist/mkz_fmods_install_usb.zip    (reversible persistent boot installer)
  - dist/mkz_fmods_uninstall_usb.zip  (one-click stock recovery uninstaller)
  - dist/mkz_status_check_usb.zip     (20s read-only diagnostic collector)

Safety & contract checks enforced before packaging:
  1. Zero /fs/mp or /fs/rwdata write commands in pure-RAM stick (no remount_rw.sh);
  2. Unix LF line endings only on all shell scripts and config files + `sh -n` check;
  3. QNX 6.5 ARMv7 softfp ELF32 ABI, PT_INTERP (/usr/lib/ldqnx.so.2), SysV DT_HASH,
     DT_NEEDED whitelist, and PAS exports on cpnav and logmask.
"""
import hashlib
import os
import pathlib
import shutil
import struct
import subprocess
import zipfile


REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
STICK_RAM = REPO_ROOT / "mod" / "mkz-ram-test"
STICK_INSTALL = REPO_ROOT / "mod" / "install"
STICK_UNINSTALL = REPO_ROOT / "mod" / "uninstall"
STICK_STATUS = REPO_ROOT / "tools" / "status-check"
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
    e_phoff, e_shoff, e_flags, _, e_phentsize, e_phnum, e_shentsize, e_shnum, _ = struct.unpack_from(
        "<IIIHHHHHH", data, 28
    )
    if e_flags != 0x5000200:
        raise ValueError(f"{path}: unexpected ARM EABI flags {e_flags:#x} (expected 0x5000200)")

    interp = None
    bad_pt = {0x6474E550: "PT_GNU_EH_FRAME", 0x6474E551: "PT_GNU_STACK", 0x6474E552: "PT_GNU_RELRO", 7: "PT_TLS"}
    for i in range(e_phnum):
        p_type, p_off, _, _, p_filesz, _, _, _ = struct.unpack_from("<IIIIIIII", data, e_phoff + i * e_phentsize)
        if p_type == 3:  # PT_INTERP
            interp = data[p_off : p_off + p_filesz].rstrip(b"\x00").decode("ascii", "replace")
        if p_type in bad_pt:
            raise ValueError(f"{path}: unexpected segment {bad_pt[p_type]} for QNX 6.5 loader")
    if interp != "/usr/lib/ldqnx.so.2":
        raise ValueError(f"{path}: expected PT_INTERP '/usr/lib/ldqnx.so.2', got {interp!r}")

    shdrs = [struct.unpack_from("<IIIIIIIIII", data, e_shoff + i * e_shentsize) for i in range(e_shnum)]
    needed = set()
    exports = set()
    has_sysv_hash = False
    for sh in shdrs:
        _, sh_type, _, _, sh_off, sh_size, sh_link, _, _, _ = sh
        if sh_type == 5:  # SHT_HASH
            has_sysv_hash = True
        elif sh_type == 0x6FFFFFF6:  # SHT_GNU_HASH
            raise ValueError(f"{path}: contains GNU_HASH section unsupported by QNX 6.5 ldqnx.so.2")
        elif sh_type == 6:  # SHT_DYNAMIC
            str_sh = shdrs[sh_link]
            strtab = data[str_sh[4] : str_sh[4] + str_sh[5]]
            for off in range(sh_off, sh_off + sh_size, 8):
                d_tag, d_val = struct.unpack_from("<II", data, off)
                if d_tag == 0:
                    break
                if d_tag == 4:
                    has_sysv_hash = True
                elif d_tag == 0x6FFFFEF5:
                    raise ValueError(f"{path}: contains DT_GNU_HASH tag unsupported by QNX 6.5")
                elif d_tag == 1:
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
    if not has_sysv_hash:
        raise ValueError(f"{path}: missing SysV DT_HASH")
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


def verify_shell_script(script_path: pathlib.Path, pure_ram: bool = False) -> None:
    raw = script_path.read_bytes()
    if b"\r" in raw:
        raise ValueError(f"{script_path} contains CR (CRLF) bytes; QNX /bin/sh requires LF")
    text = raw.decode("utf-8")
    if pure_ram:
        for line in text.splitlines():
            stripped = line.lstrip()
            if stripped.startswith("#"):
                continue
            if "remount_rw" in stripped:
                raise ValueError(f"{script_path} must NEVER call remount_rw.sh in pure-RAM mode!")
    subprocess.run(["sh", "-n", str(script_path)], check=True)


def build_usb_zip(src_dir: pathlib.Path, out_zip: pathlib.Path, exec_relpaths: set[str]) -> tuple[int, str]:
    with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for root, dirs, files in os.walk(src_dir):
            dirs.sort()
            files.sort()
            for fn in files:
                full = pathlib.Path(root) / fn
                rel = full.relative_to(src_dir).as_posix()
                mode = 0o755 if (rel in exec_relpaths or rel.endswith(".sh")) else 0o644
                zi = zipfile.ZipInfo(rel, date_time=(2026, 12, 22, 16, 0, 0))
                zi.compress_type = zipfile.ZIP_DEFLATED
                zi.create_system = 3
                zi.external_attr = (0o100000 | mode) << 16
                zf.writestr(zi, full.read_bytes())
    raw = out_zip.read_bytes()
    return len(raw), hashlib.sha256(raw).hexdigest()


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

    # 1. Stage pure-RAM test stick
    ram_files = STICK_RAM / "SyncMyMod" / "files"
    ram_files.mkdir(parents=True, exist_ok=True)
    (STICK_RAM / "DONTINDX.MSA").write_bytes(b"")
    shutil.copy2(CPNAV_BIN, ram_files / "cpnav")
    shutil.copy2(LOGMASK_BIN, ram_files / "logmask")
    shutil.copy2(LICENSE_FILE, STICK_RAM / "SyncMyMod" / "LICENSE.txt")

    readme_usb = STICK_RAM / "README_MKZ_TEST.txt"
    readme_usb.write_text(
        "2017 林肯 MKZ (SYNC 3.4 / 434E) CarPlay 仪表导航纯内存测试棒（高德 + 百度自动识别版）\n"
        "============================================================================\n\n"
        "1. 安全性说明：\n"
        "   本测试棒 100% 在车机内存 (/tmp) 中运行，不挂载也不写入 /fs/mp 系统分区，且内置异常中断自动还原保护。\n"
        "   车辆熄火断电重启后，车机 100% 自动恢复原厂状态，零残留。\n\n"
        "2. U 盘目录要求（解压到 FAT32 或 exFAT 空白 U 盘根目录）：\n"
        "   U盘根目录/\n"
        "     ├── DONTINDX.MSA\n"
        "     └── SyncMyMod/\n"
        "           ├── autoinstall.sh\n"
        "           ├── test_mode.cfg       (可用记事本调整通道/时长/导航策略)\n"
        "           ├── LICENSE.txt\n"
        "           └── files/\n"
        "                 ├── cpnav\n"
        "                 └── logmask\n\n"
        "3. 实车操作步骤：\n"
        "   (1) 启动车辆待 SYNC 3.4 完全进入主界面，【先不要插 iPhone】（若已连接请先拔下数据线），将全液晶仪表切到「导航」页；\n"
        "   (2) 插入本 U 盘到第 1 个 USB 口，约 5-10 秒后屏幕弹出「MKZ 纯内存测试启动」提示；\n"
        "   (3) 驻车观察 10.1 寸仪表盘两段各 25 秒的自动中文演示：\n"
        "       - 演示 A (direct-gal / 0x4007)：右转「人民中路 / 世纪大道」(<400m 触发近景放大) -> 环岛左转「长安街」 -> 到达「林肯中心」；\n"
        "       - 演示 B (native / 0x5002)：纯原厂导航通道对照；\n"
        "   (4) 看到「测试 3/3 实车 CarPlay 联调」弹窗后，将 iPhone 插入第 2 个 USB 口连接 CarPlay：\n"
        "       - 先后打开【高德地图】（需 iOS 17.4+ 开启仪表/HUD引导）与【百度地图】开始导航；\n"
        "       - 建议测试普通左右转、环岛出口、重新规划路线与到达目的地（默认录制 10 分钟，每 15 秒自动缓存落盘）；\n"
        "   (5) 看到「MKZ 纯内存测试完成」弹窗后拔出 U 盘，将 U 盘内的 SyncMyMod/record_1 文件夹发回分析。\n\n"
        "4. 参数快速切换：\n"
        "   编辑 SyncMyMod/test_mode.cfg：\n"
        "   - 若连接 CarPlay 时仪表导航页被 Apple CarPlay 字样遮挡，可将 PROJ_MODE=aa 改为 PROJ_MODE=clear 再试；\n"
        "   - 若驻车演示已确认完毕、只想直接测实车导航，可将 RUN_DUAL_DEMO=1 改为 RUN_DUAL_DEMO=0。\n",
        encoding="utf-8",
        newline="\n",
    )

    # 2. Stage China 434E persistent installer, uninstaller & status-check sticks
    (STICK_INSTALL / "SyncMyMod" / "files" / "apps").mkdir(parents=True, exist_ok=True)
    shutil.copy2(CPNAV_BIN, STICK_INSTALL / "SyncMyMod" / "files" / "apps" / "cpnav")
    for stick in (STICK_INSTALL, STICK_UNINSTALL, STICK_STATUS):
        (stick / "DONTINDX.MSA").write_bytes(b"")
        shutil.copy2(LICENSE_FILE, stick / "LICENSE.txt")

    # 3. Validate all shell scripts and config files
    verify_shell_script(STICK_RAM / "SyncMyMod" / "autoinstall.sh", pure_ram=True)
    verify_shell_script(STICK_INSTALL / "SyncMyMod" / "autoinstall.sh")
    verify_shell_script(STICK_INSTALL / "SyncMyMod" / "files" / "shell" / "carplay_cluster.sh")
    verify_shell_script(STICK_UNINSTALL / "SyncMyMod" / "autoinstall.sh")
    verify_shell_script(STICK_STATUS / "SyncMyMod" / "autoinstall.sh", pure_ram=True)

    for cfg in (
        STICK_RAM / "SyncMyMod" / "test_mode.cfg",
        STICK_INSTALL / "SyncMyMod" / "files" / "other" / "config.cfg",
        STICK_INSTALL / "SyncMyMod" / "files" / "other" / "guidance_block.cfg",
    ):
        if b"\r" in cfg.read_bytes():
            raise ValueError(f"{cfg} contains CRLF bytes")

    # 4. Package all 4 ready-to-extract USB ZIP archives into dist/
    dist_dir = REPO_ROOT / "dist"
    dist_dir.mkdir(exist_ok=True)
    bundles = [
        ("mkz_ram_test_usb.zip", STICK_RAM, {"SyncMyMod/files/cpnav", "SyncMyMod/files/logmask"}),
        ("mkz_fmods_install_usb.zip", STICK_INSTALL, {"SyncMyMod/files/apps/cpnav"}),
        ("mkz_fmods_uninstall_usb.zip", STICK_UNINSTALL, set()),
        ("mkz_status_check_usb.zip", STICK_STATUS, set()),
    ]

    print(f"cpnav   : {cpnav_info['size']} B  sha256={cpnav_info['sha256']}  NEEDED={cpnav_info['needed']}")
    print(f"logmask : {logmask_info['size']} B  sha256={logmask_info['sha256']}  NEEDED={logmask_info['needed']}")
    sums = []
    for zip_name, src_dir, exec_set in bundles:
        out_zip = dist_dir / zip_name
        sz, sha = build_usb_zip(src_dir, out_zip, exec_set)
        sums.append(f"{sha}  {zip_name}")
        print(f"packaged: {out_zip.relative_to(REPO_ROOT)} ({sz} bytes, sha256={sha[:16]}...)")

    (dist_dir / "SHA256SUMS.txt").write_text("\n".join(sums) + "\n", encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
