#ifndef CPNAV_PS_LAYOUT_H
#define CPNAV_PS_LAYOUT_H
/* Read-only MM_ProjectionService layout check. An exported symbol identifies
 * the object, not the field. Only accept the two SendNaviStatus layouts
 * documented in NOTES.md and JaNeinHub's issue #2. */
#ifdef __QNXNTO__
#include <sys/elf.h>
#else
#include <elf.h>
#endif

#define PS_PATH "/fs/mp/apps/MM_ProjectionService"
#define PS_OFFSET 0x848

/* POSIX cksum, for comparison with install_log.txt. A build identifier,
 * not an authenticity check. Only run once, on a recognised file size. */
static uint32_t ps_crc_byte(uint32_t crc, uint8_t b) {
    crc ^= (uint32_t)b << 24;
    for (int i = 0; i < 8; i++)
        crc = (crc << 1) ^ ((crc >> 31) ? 0x04c11db7U : 0);
    return crc;
}
static uint32_t ps_cksum(const uint8_t *data, size_t len) {
    uint32_t crc = 0;
    for (size_t i = 0; i < len; i++) crc = ps_crc_byte(crc, data[i]);
    for (; len; len >>= 8) crc = ps_crc_byte(crc, (uint8_t)len);
    return ~crc;
}
static uint32_t ps_expected(size_t size, uint32_t crc) {
    /* SYNC 3.4.26057 (NU5T-14G381-AE): gClusterInfo=0x198620, +0x848=0x198ea8 */
    if (size == 610796 && crc == 1049643778) return 0x198620;
    /* SYNC 3.4.21194 / 3.4.23188:      gClusterInfo=0x198570, +0x848=0x198db8 */
    if (size == 610620 && crc == 281817400) return 0x198570;
    return 0;
}
static int ps_range(size_t len, size_t pos, size_t size) {
    return pos <= len && size <= len - pos;
}
static uint32_t ps_symbol(const uint8_t *data, size_t len) {
    Elf32_Ehdr h;
    if (len < sizeof h) return 0;
    memcpy(&h, data, sizeof h);
    if (memcmp(h.e_ident, ELFMAG, SELFMAG) || h.e_ident[EI_CLASS] != ELFCLASS32 ||
        h.e_ident[EI_DATA] != ELFDATA2LSB || h.e_type != ET_EXEC || h.e_machine != EM_ARM ||
        h.e_shentsize != sizeof(Elf32_Shdr) ||
        !ps_range(len, h.e_shoff, h.e_shnum * sizeof(Elf32_Shdr))) return 0;
    const uint8_t *sections = data + h.e_shoff;
    uint32_t found = 0;
    for (unsigned i = 0; i < h.e_shnum; i++) {
        Elf32_Shdr tab, str;
        memcpy(&tab, sections + i * sizeof tab, sizeof tab);
        if (tab.sh_type != SHT_DYNSYM) continue;
        if (tab.sh_link >= h.e_shnum || tab.sh_entsize != sizeof(Elf32_Sym) ||
            tab.sh_size % sizeof(Elf32_Sym) || !ps_range(len, tab.sh_offset, tab.sh_size)) return 0;
        memcpy(&str, sections + tab.sh_link * sizeof str, sizeof str);
        if (str.sh_type != SHT_STRTAB || !ps_range(len, str.sh_offset, str.sh_size)) return 0;
        for (size_t j = 0; j < tab.sh_size; j += sizeof(Elf32_Sym)) {
            Elf32_Sym sym;
            memcpy(&sym, data + tab.sh_offset + j, sizeof sym);
            if (!ps_range(str.sh_size, sym.st_name, sizeof "gClusterInfo") ||
                memcmp(data + str.sh_offset + sym.st_name, "gClusterInfo", sizeof "gClusterInfo")) continue;
            if (found || !sym.st_value || ELF32_ST_TYPE(sym.st_info) != STT_OBJECT ||
                !sym.st_shndx || sym.st_shndx >= h.e_shnum || sym.st_size < PS_OFFSET + 16) return 0;
            Elf32_Shdr obj;
            memcpy(&obj, sections + sym.st_shndx * sizeof obj, sizeof obj);
            if ((obj.sh_flags & (SHF_WRITE | SHF_ALLOC)) != (SHF_WRITE | SHF_ALLOC) ||
                sym.st_value < obj.sh_addr ||
                !ps_range(obj.sh_size, sym.st_value - obj.sh_addr, sym.st_size)) return 0;
            found = sym.st_value;
        }
    }
    return found;
}
static uint32_t ps_address(void) {
    FILE *f = fopen(PS_PATH, "rb");
    if (!f) return 0;
    long size = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
    uint32_t addr = 0;
    if (size == 610796 || size == 610620) {
        size_t len = (size_t)size;
        uint8_t *data = malloc(len);
        if (data && !fseek(f, 0, SEEK_SET) && fread(data, 1, len, f) == len) {
            uint32_t expected = ps_expected(len, ps_cksum(data, len));
            if (expected && ps_symbol(data, len) == expected) addr = expected + PS_OFFSET;
        }
        free(data);
    }
    fclose(f);
    return addr;
}
#endif
