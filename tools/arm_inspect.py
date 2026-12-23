#!/usr/bin/env python3
"""
ARMv7/Thumb2 ELF32 static analyzer powered by preinstalled libLLVM-18/20 C API.
Resolves .symtab/.dynsym symbols, C++ demangled names, .rel.plt/.plt stubs,
PIC/GOT loads, PC-relative literal loads, and target C strings automatically.
"""
import argparse
import ctypes
import glob
import re
import struct
import subprocess
import sys
from pathlib import Path


def load_llvm():
    candidates = (
        glob.glob("/usr/lib/llvm-18/lib/libLLVM*.so*")
        + glob.glob("/usr/lib/x86_64-linux-gnu/libLLVM*.so*")
    )
    if not candidates:
        raise RuntimeError("libLLVM shared library not found")
    llvm = ctypes.CDLL(candidates[0])
    for fn in (
        "LLVMInitializeARMTargetInfo",
        "LLVMInitializeARMTargetMC",
        "LLVMInitializeARMDisassembler",
    ):
        getattr(llvm, fn)()
    llvm.LLVMCreateDisasm.argtypes = [
        ctypes.c_char_p,
        ctypes.c_void_p,
        ctypes.c_int,
        ctypes.c_void_p,
        ctypes.c_void_p,
    ]
    llvm.LLVMCreateDisasm.restype = ctypes.c_void_p
    llvm.LLVMDisasmInstruction.argtypes = [
        ctypes.c_void_p,
        ctypes.POINTER(ctypes.c_ubyte),
        ctypes.c_uint64,
        ctypes.c_uint64,
        ctypes.c_char_p,
        ctypes.c_size_t,
    ]
    llvm.LLVMDisasmInstruction.restype = ctypes.c_size_t
    return llvm


def demangle_batch(names: list[str]) -> dict[str, str]:
    if not names:
        return {}
    try:
        p = subprocess.run(
            ["c++filt"],
            input="\n".join(names),
            capture_output=True,
            text=True,
            check=True,
        )
        out = p.stdout.splitlines()
        return {raw: dem for raw, dem in zip(names, out)}
    except Exception:
        return {n: n for n in names}


class Elf32Arm:
    def __init__(self, path: Path):
        self.path = path
        self.data = path.read_bytes()
        if self.data[:4] != b"\x7fELF" or self.data[4] != 1 or self.data[5] != 1:
            raise ValueError(f"{path} is not a 32-bit little-endian ELF")
        (
            self.e_type,
            self.e_machine,
            _,
            self.e_entry,
            self.e_phoff,
            self.e_shoff,
            _,
            _,
            self.e_phentsize,
            self.e_phnum,
            self.e_shentsize,
            self.e_shnum,
            self.e_shstrndx,
        ) = struct.unpack_from("<HHIIIIIHHHHHH", self.data, 16)

        self.sections = []
        shstr_off, shstr_sz = struct.unpack_from(
            "<II", self.data, self.e_shoff + self.e_shstrndx * self.e_shentsize + 16
        )
        shstr = self.data[shstr_off : shstr_off + shstr_sz]
        for i in range(self.e_shnum):
            base = self.e_shoff + i * self.e_shentsize
            (
                sh_name,
                sh_type,
                sh_flags,
                sh_addr,
                sh_offset,
                sh_size,
                sh_link,
                sh_info,
                sh_addralign,
                sh_entsize,
            ) = struct.unpack_from("<10I", self.data, base)
            end = shstr.find(b"\0", sh_name)
            name = shstr[sh_name:end].decode("latin1") if end != -1 else ""
            self.sections.append(
                {
                    "idx": i,
                    "name": name,
                    "type": sh_type,
                    "flags": sh_flags,
                    "addr": sh_addr,
                    "offset": sh_offset,
                    "size": sh_size,
                    "link": sh_link,
                    "entsize": sh_entsize,
                }
            )

        self.segments = []
        for i in range(self.e_phnum):
            base = self.e_phoff + i * self.e_phentsize
            p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align = (
                struct.unpack_from("<8I", self.data, base)
            )
            if p_type == 1:  # PT_LOAD
                self.segments.append((p_vaddr, p_memsz, p_offset, p_filesz))

        self.addr_to_sym: dict[int, str] = {}
        self.sym_to_addr: dict[str, tuple[int, int, bool]] = {}
        self.all_symbols: list[tuple[int, int, str, str]] = []
        self._load_symbols()
        self._load_plt()

    def vaddr_to_offset(self, vaddr: int) -> int | None:
        for pv, pm, po, pf in self.segments:
            if pv <= vaddr < pv + pf:
                return po + (vaddr - pv)
        for s in self.sections:
            if s["addr"] and s["type"] != 8:
                if s["addr"] <= vaddr < s["addr"] + s["size"]:
                    return s["offset"] + (vaddr - s["addr"])
        return None

    def read_vaddr(self, vaddr: int, size: int) -> bytes | None:
        off = self.vaddr_to_offset(vaddr)
        if off is None or off + size > len(self.data):
            return None
        return self.data[off : off + size]

    def read_u32(self, vaddr: int) -> int | None:
        b = self.read_vaddr(vaddr, 4)
        return struct.unpack("<I", b)[0] if b else None

    def read_cstring(self, vaddr: int, max_len: int = 120) -> str | None:
        b = self.read_vaddr(vaddr, max_len)
        if not b:
            return None
        end = b.find(b"\0")
        if end <= 0:
            return None
        chunk = b[:end]
        if len(chunk) < 2:
            return None
        try:
            s = chunk.decode("utf-8")
            if all(c.isprintable() or c in "\t\r\n" for c in s):
                return s
        except UnicodeDecodeError:
            pass
        return None

    def _parse_symtab_section(self, sec):
        str_sec = self.sections[sec["link"]]
        strtab = self.data[str_sec["offset"] : str_sec["offset"] + str_sec["size"]]
        out = []
        ent = sec["entsize"] or 16
        for pos in range(sec["offset"], sec["offset"] + sec["size"], ent):
            st_name, st_value, st_size, st_info, st_other, st_shndx = struct.unpack_from(
                "<IIIBBH", self.data, pos
            )
            end = strtab.find(b"\0", st_name)
            name = strtab[st_name:end].decode("latin1") if end != -1 else ""
            out.append((name, st_value, st_size, st_info, st_shndx))
        return out

    def _load_symbols(self):
        raw_entries = []
        dynsym_list = []
        for s in self.sections:
            if s["type"] in (2, 11):
                parsed = self._parse_symtab_section(s)
                if s["type"] == 11:
                    dynsym_list = parsed
                raw_entries.extend(parsed)
        self._dynsym = dynsym_list

        names = list({e[0] for e in raw_entries if e[0] and not e[0].startswith("$")})
        dem_map = demangle_batch(names)

        for name, val, sz, info, shndx in raw_entries:
            if not name or name.startswith("$") or shndx == 0 or val == 0:
                continue
            stt = info & 0xF
            is_thumb = bool(val & 1) and stt == 2
            addr = val & ~1 if stt == 2 else val
            dem = dem_map.get(name, name)
            self.addr_to_sym[addr] = dem
            self.sym_to_addr[name] = (addr, sz, is_thumb)
            self.sym_to_addr[dem] = (addr, sz, is_thumb)
            self.all_symbols.append((addr, sz, name, dem))

    def _load_got_relocs(self) -> dict[int, str]:
        got_map = {}
        raw_names = [e[0] for e in getattr(self, "_dynsym", [])]
        dem_map = demangle_batch([n for n in raw_names if n])
        for s in self.sections:
            if s["type"] == 9:
                for pos in range(s["offset"], s["offset"] + s["size"], 8):
                    r_offset, r_info = struct.unpack_from("<II", self.data, pos)
                    sym_idx = r_info >> 8
                    if sym_idx and sym_idx < len(self._dynsym):
                        raw = self._dynsym[sym_idx][0]
                        if raw:
                            got_map[r_offset] = dem_map.get(raw, raw)
        return got_map

    def _load_plt(self):
        got_to_name = self._load_got_relocs()
        plt_sec = next((s for s in self.sections if s["name"] == ".plt"), None)
        if not plt_sec or not got_to_name:
            return
        p_off = plt_sec["offset"]
        p_addr = plt_sec["addr"]
        p_end = p_off + plt_sec["size"]
        pos = p_off
        while pos + 12 <= p_end:
            w0, w1, w2 = struct.unpack_from("<3I", self.data, pos)
            if (w0 & 0xFFFFF000) == 0xE28FC000 and (w1 & 0xFFFFF000) == 0xE28CC000 and (w2 & 0xFFFFF000) == 0xE5BCF000:
                def dec_rot(w):
                    rot = ((w >> 8) & 0xF) * 2
                    imm = w & 0xFF
                    return ((imm >> rot) | (imm << (32 - rot))) & 0xFFFFFFFF if rot else imm

                pc_val = (p_addr + (pos - p_off)) + 8
                ip_val = (pc_val + dec_rot(w0) + dec_rot(w1)) & 0xFFFFFFFF
                got_addr = (ip_val + (w2 & 0xFFF)) & 0xFFFFFFFF
                if got_addr in got_to_name:
                    stub_addr = p_addr + (pos - p_off)
                    self.addr_to_sym[stub_addr] = got_to_name[got_addr] + "@plt"
                pos += 12
            else:
                pos += 4


class ArmDisassembler:
    def __init__(self, elf: Elf32Arm):
        self.elf = elf
        self.got_map = elf._load_got_relocs()
        self.llvm = load_llvm()
        self.ctx_arm = self.llvm.LLVMCreateDisasm(b"armv7a-unknown-linux-gnueabi", None, 0, None, None)
        self.ctx_thumb = self.llvm.LLVMCreateDisasm(b"thumbv7a-unknown-linux-gnueabi", None, 0, None, None)

    def disasm_range(self, start: int, length: int, thumb: bool = False) -> list[str]:
        raw = self.elf.read_vaddr(start, length)
        if not raw:
            return [f"Cannot read vaddr {start:#x} (len {length})"]
        ctx = self.ctx_thumb if thumb else self.ctx_arm
        out_buf = ctypes.create_string_buffer(256)
        arr_type = ctypes.c_ubyte * len(raw)
        arr = arr_type.from_buffer_copy(raw)
        lines = []
        pos = 0
        reg_low: dict[str, int] = {}
        reg_val: dict[str, int] = {}
        while pos < len(raw):
            addr = start + pos
            if addr in self.elf.addr_to_sym:
                lines.append(f"\n<{self.elf.addr_to_sym[addr]}>:")
            ptr = ctypes.cast(ctypes.addressof(arr) + pos, ctypes.POINTER(ctypes.c_ubyte))
            rem = len(raw) - pos
            step = self.llvm.LLVMDisasmInstruction(ctx, ptr, rem, addr, out_buf, 256)
            if step == 0:
                if not thumb and rem >= 4:
                    val, = struct.unpack_from("<I", raw, pos)
                    note = self._annotate_addr(val)
                    lines.append(f"  {addr:08x}:  {val:08x}    .word {val:#010x}{note}")
                    pos += 4
                else:
                    val, = struct.unpack_from("<H", raw, pos) if rem >= 2 else (raw[pos],)
                    lines.append(f"  {addr:08x}:  {val:04x}        .short {val:#06x}")
                    pos += 2 if rem >= 2 else 1
                continue

            text = out_buf.value.decode("latin1").strip().replace("\t", " ")
            hex_bytes = raw[pos : pos + step].hex()
            comment = self._annotate_insn(addr, text, thumb, reg_low, reg_val)
            lines.append(f"  {addr:08x}:  {hex_bytes:<8s}  {text}{comment}")
            pos += step
        return lines

    def _annotate_addr(self, val: int) -> str:
        notes = []
        if val in self.got_map:
            notes.append(f"GOT<{self.got_map[val]}>")
        sym = self.elf.addr_to_sym.get(val) or self.elf.addr_to_sym.get(val & ~1)
        if sym:
            notes.append(f"<{sym}>")
        s = self.elf.read_cstring(val)
        if s:
            notes.append(repr(s))
        return ("  ; " + " ".join(notes)) if notes else ""

    def _annotate_insn(self, addr: int, text: str, thumb: bool, reg_low: dict[str, int], reg_val: dict[str, int]) -> str:
        m_br = re.match(r"^(b(?:l|x|eq|ne|cs|hs|cc|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le)?(?:\.[wn])?)\s+#(-?(?:0x[0-9a-fA-F]+|\d+))$", text)
        if m_br:
            raw4 = self.elf.read_u32(addr) if not thumb else None
            if raw4 is not None and ((raw4 >> 25) & 0x7) == 0b101:
                imm24 = raw4 & 0xFFFFFF
                if imm24 & 0x800000:
                    imm24 -= 0x1000000
                target = (addr + 8 + (imm24 << 2)) & 0xFFFFFFFF
                sym = self.elf.addr_to_sym.get(target)
                return f"  ; -> {target:#x}" + (f" <{sym}>" if sym else "")

        m_ldr = re.match(r"^ldr\s+(\w+),\s*\[pc(?:,\s*#(-?(?:0x[0-9a-fA-F]+|\d+)))?\]$", text)
        if m_ldr:
            reg = m_ldr.group(1)
            imm = int(m_ldr.group(2), 0) if m_ldr.group(2) else 0
            pc_base = ((addr + 4) & ~3) if thumb else (addr + 8)
            lit_addr = (pc_base + imm) & 0xFFFFFFFF
            val = self.elf.read_u32(lit_addr)
            if val is not None:
                reg_val[reg] = val
                extra = self._annotate_addr(val)
                return f"  ; [{lit_addr:#x}] = {val:#x}{extra}"

        m_add = re.match(r"^add\s+(\w+),\s*(\w+),\s*(\w+)$", text)
        if m_add:
            rd, rn, rm = m_add.group(1), m_add.group(2), m_add.group(3)
            pc_val = (addr + 4) if thumb else (addr + 8)
            if rn == "pc" and rm in reg_val:
                full = (pc_val + reg_val[rm]) & 0xFFFFFFFF
                reg_val[rd] = full
                return f"  ; {rd} = {full:#x}{self._annotate_addr(full)}"
            if rm == "pc" and rn in reg_val:
                full = (pc_val + reg_val[rn]) & 0xFFFFFFFF
                reg_val[rd] = full
                return f"  ; {rd} = {full:#x}{self._annotate_addr(full)}"
            if rn in reg_val and rm in reg_val:
                full = (reg_val[rn] + reg_val[rm]) & 0xFFFFFFFF
                reg_val[rd] = full
                return f"  ; {rd} = {full:#x}{self._annotate_addr(full)}"

        m_got = re.match(r"^ldr\s+(\w+),\s*\[(\w+),\s*(\w+)\]$", text)
        if m_got:
            rd, rn, rm = m_got.group(1), m_got.group(2), m_got.group(3)
            if rn in reg_val and rm in reg_val:
                slot = (reg_val[rn] + reg_val[rm]) & 0xFFFFFFFF
                ptr = self.elf.read_u32(slot)
                note = self._annotate_addr(slot)
                if ptr:
                    reg_val[rd] = ptr
                    pnote = self._annotate_addr(ptr)
                    return f"  ; [{slot:#x}] -> {ptr:#x}{note}{pnote}"
                reg_val.pop(rd, None)
                return f"  ; [{slot:#x}]{note}"

        m_movw = re.match(r"^movw\s+(\w+),\s*#(0x[0-9a-fA-F]+|\d+)$", text)
        if m_movw:
            r = m_movw.group(1)
            v = int(m_movw.group(2), 0) & 0xFFFF
            reg_low[r] = v
            reg_val[r] = v
        m_movt = re.match(r"^movt\s+(\w+),\s*#(0x[0-9a-fA-F]+|\d+)$", text)
        if m_movt:
            r = m_movt.group(1)
            hi = int(m_movt.group(2), 0) & 0xFFFF
            if r in reg_low:
                full = (hi << 16) | reg_low[r]
                reg_val[r] = full
                return f"  ; {r} = {full:#x}{self._annotate_addr(full)}"
        return ""


def cmd_symbols(elf: Elf32Arm, pattern: str):
    rx = re.compile(pattern, re.IGNORECASE)
    seen = set()
    for addr, sz, raw, dem in sorted(elf.all_symbols):
        if (addr, raw) in seen:
            continue
        if rx.search(raw) or rx.search(dem):
            seen.add((addr, raw))
            print(f"{addr:08x}  {sz:6d}  {dem}")


def cmd_disasm(elf: Elf32Arm, target: str, length: int | None, thumb: bool):
    dis = ArmDisassembler(elf)
    if target.startswith("0x") or target.isdigit():
        addr = int(target, 0)
        sz = length or 256
        is_thumb = thumb or bool(addr & 1)
        addr &= ~1
    else:
        if target in elf.sym_to_addr:
            addr, sz, is_thumb = elf.sym_to_addr[target]
        else:
            matches = [
                (a, s, dem, raw)
                for a, s, raw, dem in elf.all_symbols
                if target.lower() in raw.lower() or target.lower() in dem.lower()
            ]
            if not matches:
                sys.exit(f"Symbol not found: {target}")
            addr, sz, dem, raw = matches[0]
            is_thumb = elf.sym_to_addr.get(raw, (addr, sz, False))[2]
            if len(matches) > 1:
                print(f"; Matched {len(matches)} symbols, showing first: {dem} @ {addr:#x}")
        if length:
            sz = length
        elif not sz:
            sz = 256
    for line in dis.disasm_range(addr, sz, is_thumb or thumb):
        print(line)


def cmd_strings(elf: Elf32Arm, pattern: str):
    rx = re.compile(pattern.encode("utf-8"), re.IGNORECASE)
    for s in elf.sections:
        if not s["addr"] or s["type"] == 8:
            continue
        chunk = elf.data[s["offset"] : s["offset"] + s["size"]]
        for m in re.finditer(rb"[\x20-\x7e]{4,}", chunk):
            val = m.group(0)
            if rx.search(val):
                vaddr = s["addr"] + m.start()
                print(f"  {vaddr:08x} ({s['name']}): {val.decode('latin1')}")


def main():
    ap = argparse.ArgumentParser(description="ARMv7 ELF32 analyzer using LLVM")
    ap.add_argument("binary", help="Path to ELF binary")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_sym = sub.add_parser("symbols")
    p_sym.add_argument("pattern", nargs="?", default=".*")

    p_dis = sub.add_parser("disasm")
    p_dis.add_argument("target", help="Address (0x...) or symbol name/substring")
    p_dis.add_argument("-l", "--len", type=lambda x: int(x, 0), default=None)
    p_dis.add_argument("--thumb", action="store_true")

    p_str = sub.add_parser("strings")
    p_str.add_argument("pattern")

    args = ap.parse_args()
    elf = Elf32Arm(Path(args.binary))
    if args.cmd == "symbols":
        cmd_symbols(elf, args.pattern)
    elif args.cmd == "disasm":
        cmd_disasm(elf, args.target, args.len, args.thumb)
    elif args.cmd == "strings":
        cmd_strings(elf, args.pattern)


if __name__ == "__main__":
    main()
