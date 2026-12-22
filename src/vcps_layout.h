#ifndef CPNAV_VCPS_LAYOUT_H
#define CPNAV_VCPS_LAYOUT_H
/* Read-only ELF32 .dynsym resolver for g_PasLogParams in VS_ClusterProxyServer.
 * Ensures logmask never writes a hardcoded address into an unverified process:
 * every Ford PAS binary exports g_PasLogParams as a writable STT_OBJECT of
 * exact size 12120 bytes (method byte at +0, 64-byte zone mask at +0x2f14). */
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __QNXNTO__
#include <sys/elf.h>
#else
#include <elf.h>
#endif

#define VCPS_PATH       "/fs/mp/apps/VS_ClusterProxyServer"
#define PASLOG_OBJ_SIZE 12120U
#define PASLOG_MASK_OFF 0x2f14U
#define PASLOG_MASK_LEN 64U

static int vcps_range(size_t len, size_t pos, size_t size) {
    return pos <= len && size <= len - pos;
}

static uint32_t vcps_paslog_symbol(const uint8_t *data, size_t len) {
    Elf32_Ehdr h;
    if (!data || len < sizeof h) return 0;
    memcpy(&h, data, sizeof h);
    if (memcmp(h.e_ident, ELFMAG, SELFMAG) || h.e_ident[EI_CLASS] != ELFCLASS32 ||
        h.e_ident[EI_DATA] != ELFDATA2LSB || h.e_type != ET_EXEC || h.e_machine != EM_ARM ||
        h.e_shentsize != sizeof(Elf32_Shdr) ||
        !vcps_range(len, h.e_shoff, (size_t)h.e_shnum * sizeof(Elf32_Shdr))) return 0;
    const uint8_t *sections = data + h.e_shoff;
    uint32_t found = 0;
    for (unsigned i = 0; i < h.e_shnum; i++) {
        Elf32_Shdr tab, str;
        memcpy(&tab, sections + i * sizeof tab, sizeof tab);
        if (tab.sh_type != SHT_DYNSYM) continue;
        if (tab.sh_link >= h.e_shnum || tab.sh_entsize != sizeof(Elf32_Sym) ||
            tab.sh_size % sizeof(Elf32_Sym) || !vcps_range(len, tab.sh_offset, tab.sh_size)) return 0;
        memcpy(&str, sections + tab.sh_link * sizeof str, sizeof str);
        if (str.sh_type != SHT_STRTAB || !vcps_range(len, str.sh_offset, str.sh_size)) return 0;
        for (size_t j = 0; j < tab.sh_size; j += sizeof(Elf32_Sym)) {
            Elf32_Sym sym;
            memcpy(&sym, data + tab.sh_offset + j, sizeof sym);
            if (!vcps_range(str.sh_size, sym.st_name, sizeof "g_PasLogParams") ||
                memcmp(data + str.sh_offset + sym.st_name, "g_PasLogParams", sizeof "g_PasLogParams")) continue;
            if (found || !sym.st_value || ELF32_ST_TYPE(sym.st_info) != STT_OBJECT ||
                !sym.st_shndx || sym.st_shndx >= h.e_shnum ||
                sym.st_size != PASLOG_OBJ_SIZE ||
                PASLOG_MASK_OFF + PASLOG_MASK_LEN > sym.st_size) return 0;
            Elf32_Shdr obj;
            memcpy(&obj, sections + sym.st_shndx * sizeof obj, sizeof obj);
            if ((obj.sh_flags & (SHF_WRITE | SHF_ALLOC)) != (SHF_WRITE | SHF_ALLOC) ||
                sym.st_value < obj.sh_addr ||
                !vcps_range(obj.sh_size, sym.st_value - obj.sh_addr, sym.st_size)) return 0;
            found = sym.st_value;
        }
    }
    return found;
}

static uint32_t vcps_paslog_address(const char *elf_path) {
    FILE *f = fopen(elf_path ? elf_path : VCPS_PATH, "rb");
    if (!f) return 0;
    long size = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
    uint32_t addr = 0;
    if (size > 0 && size <= 4 * 1024 * 1024) {
        size_t len = (size_t)size;
        uint8_t *data = malloc(len);
        if (data && !fseek(f, 0, SEEK_SET) && fread(data, 1, len, f) == len)
            addr = vcps_paslog_symbol(data, len);
        free(data);
    }
    fclose(f);
    return addr;
}
#endif
