/* No Ford image or process memory needed. Simulate the service read and
 * exercise the ELF checks independently on a small, synthetic ARM file. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
static uint8_t status[16], sent[16];
static int reads, sends, fail, unreadable;
static int test_open(const char *path, int flags, ...) {
    assert(!strcmp(path, "/proc/123/as") && flags == O_RDONLY);
    return unreadable ? -1 : 45;
}
static off_t test_seek(int fd, off_t offset, int whence) {
    assert(fd == 45 && offset == 0x198db8 && whence == SEEK_SET);
    return offset;
}
static ssize_t test_read(int fd, void *p, size_t n) {
    assert(fd == 45 && n == 16);
    reads++;
    memcpy(p, status, 16);
    return 16;
}
static int test_close(int fd) { assert(fd == 45); return 0; }
#include "../src/ps_layout.h"
#define ps_address() 0x198db8
#define open test_open
#define read test_read
#define lseek test_seek
#define close test_close
#define main cpnav_main
#include "../src/cpnav.c"
#undef main
void *McOpenSender(const char *n) { return (void *)n; }
int McClose(void *h) { (void)h; return 0; }
int McSend(void *h, const char *src, unsigned cmd, unsigned len, const void *p) {
    (void)h; (void)src;
    if (cmd == CMD_GAL_NAV) return 0;
    assert(cmd == 0x4005 && len == 16);
    sends++;
    memcpy(sent, p, 16);
    return fail;
}
static void layout(void) {
    struct {
        Elf32_Ehdr h;
        Elf32_Shdr sh[4];
        Elf32_Sym sym;
        char name[16];
    } x = {0};
    uint8_t *p = (uint8_t *)&x;
    memcpy(x.h.e_ident, ELFMAG, SELFMAG);
    x.h.e_ident[EI_CLASS] = ELFCLASS32;
    x.h.e_ident[EI_DATA] = ELFDATA2LSB;
    x.h.e_type = ET_EXEC; x.h.e_machine = EM_ARM;
    x.h.e_shoff = (uint8_t *)x.sh - p; x.h.e_shnum = 4; x.h.e_shentsize = sizeof x.sh[0];
    x.sh[1].sh_type = SHT_DYNSYM; x.sh[1].sh_link = 2;
    x.sh[1].sh_offset = (uint8_t *)&x.sym - p;
    x.sh[1].sh_size = x.sh[1].sh_entsize = sizeof x.sym;
    x.sh[2].sh_type = SHT_STRTAB; x.sh[2].sh_size = sizeof x.name;
    x.sh[2].sh_offset = (uint8_t *)x.name - p;
    strcpy(x.name, "gClusterInfo");
    x.sh[3].sh_flags = SHF_ALLOC | SHF_WRITE; x.sh[3].sh_size = 0x1000;
    x.sh[3].sh_addr = 0x198500;
    x.sym.st_value = 0x198570; x.sym.st_info = STT_OBJECT; x.sym.st_size = 0x900; x.sym.st_shndx = 3;
    assert(ps_symbol(p, sizeof x) == 0x198570);
    x.sym.st_value = 0x198620;
    assert(ps_symbol(p, sizeof x) == 0x198620);
    for (size_t n = 0; n < sizeof x; n++) assert(!ps_symbol(p, n));
    x.h.e_type = ET_DYN; assert(!ps_symbol(p, sizeof x)); x.h.e_type = ET_EXEC;
    x.sym.st_size = 0x848; assert(!ps_symbol(p, sizeof x)); x.sym.st_size = 0x900;
    x.sh[1].sh_link = 4; assert(!ps_symbol(p, sizeof x)); x.sh[1].sh_link = 2;
    x.sym.st_name = UINT32_MAX; assert(!ps_symbol(p, sizeof x));
    assert(ps_expected(610796,1049643778) == 0x198620);
    assert(ps_expected(610620,281817400) == 0x198570);
    assert(!ps_expected(610620,1049643778));
    assert(ps_cksum((const uint8_t *)"123456789",9) == 930766865);
}
int main(void) {
    layout();
    unsetenv("CPNAV_PS_PID");
    send_status(1); assert(!reads && !sends);
    setenv("CPNAV_PS_PID","123",1);
    send_status(1); assert(reads == 1 && !sends);
    status[4] = 1; status[5] = 1; status[9] = 0x20;
    send_status(1); assert(g_proj_aa && sends == 1 && get32(sent) == 1);
    memset(status,0,16);
    fail = 1; send_status(0); assert(g_proj_aa && g_restore_at);
    fail = 0; g_restore_at = time(NULL); proj_restore_due();
    assert(!g_proj_aa && !memcmp(sent,status,16) && sends == 3);
    status[4] = 1; status[9] = 0x20;
    send_status(1); unreadable = 1; send_status(0);
    assert(!g_proj_aa && !memcmp(sent,status,16));
    unreadable = 0; send_status(1);
    g_proj_aa = 0; g_have_cp = 0; g_cp_addr_ok = 0; /* simulate lost process state */
    int prior = sends;
    proj_restore(); assert(sends == prior); /* known limitation */
    puts("projection and synthetic ELF OK");
}
