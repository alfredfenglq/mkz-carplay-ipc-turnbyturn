/* logmask: turn VS_ClusterProxyServer's NS log zones on/off in RAM by writing its
 * g_PasLogParams control mask (16 words at +0x2f14) through /proc/<pid>/as, after
 * dynamically verifying g_PasLogParams (STT_OBJECT, size 12120) from the on-car
 * /fs/mp/apps/VS_ClusterProxyServer ELF .dynsym table.
 *
 * usage: logmask <pid> on <savefile>      - saves current mask, sets all zones + slog
 *        logmask <pid> restore <savefile>
 *        logmask <pid> show                                                        */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include "../src/vcps_layout.h"

#define MASK_LEN PASLOG_MASK_LEN

static int rw(int fd, uint32_t mask_addr, int wr, uint8_t *b) {
    if (lseek(fd, (off_t)mask_addr, SEEK_SET) != (off_t)mask_addr) return -1;
    return (wr ? write(fd, b, MASK_LEN) : read(fd, b, MASK_LEN)) == MASK_LEN ? 0 : -1;
}
static int rwb(int fd, uint32_t meth_addr, int wr, uint8_t *b) {
    if (lseek(fd, (off_t)meth_addr, SEEK_SET) != (off_t)meth_addr) return -1;
    return (wr ? write(fd, b, 1) : read(fd, b, 1)) == 1 ? 0 : -1;
}
static void dump(const char *t, const uint8_t *b) {
    printf("%s:", t);
    for (unsigned i = 0; i < MASK_LEN; i += 4) {
        uint32_t w;
        memcpy(&w, b + i, 4);
        printf(" %08x", w);
    }
    printf("\n");
}
int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <pid> show|on <savefile>|restore <savefile>\n", argv[0]);
        return 2;
    }
    const char *bin = getenv("LOGMASK_ELF");
    uint32_t meth_addr = vcps_paslog_address(bin ? bin : VCPS_PATH);
    if (!meth_addr) {
        fprintf(stderr, "logmask: refused (could not verify g_PasLogParams in %s)\n",
                bin ? bin : VCPS_PATH);
        return 1;
    }
    uint32_t mask_addr = meth_addr + PASLOG_MASK_OFF;
    printf("verified g_PasLogParams=0x%x mask=0x%x\n", meth_addr, mask_addr);

    char p[64];
    snprintf(p, sizeof p, "/proc/%s/as", argv[1]);
    int fd = open(p, !strcmp(argv[2], "show") ? O_RDONLY : O_RDWR);
    if (fd < 0) { perror(p); return 1; }
    uint8_t cur[MASK_LEN];
    if (rw(fd, mask_addr, 0, cur)) { perror("read"); close(fd); return 1; }
    uint8_t meth;
    if (rwb(fd, meth_addr, 0, &meth)) { perror("read method"); close(fd); return 1; }
    dump("current", cur);
    printf("method: %02x\n", meth);
    if (!strcmp(argv[2], "show")) { close(fd); return 0; }
    if (argc < 4) { close(fd); return 2; }
    if (!strcmp(argv[2], "on")) {
        FILE *f = fopen(argv[3], "rb");
        if (!f) {                              /* save original only once */
            f = fopen(argv[3], "wb");
            if (!f) { perror("save"); close(fd); return 1; }
            fwrite(cur, 1, MASK_LEN, f);
            fwrite(&meth, 1, 1, f);
            fclose(f);
        } else fclose(f);
        uint8_t on[MASK_LEN];
        memset(on, 0xff, sizeof on);
        if (rw(fd, mask_addr, 1, on)) { perror("write"); close(fd); return 1; }
        uint8_t m2 = meth | 4;                 /* also copy every line into the system log */
        if (rwb(fd, meth_addr, 1, &m2)) { perror("write method"); close(fd); return 1; }
    } else if (!strcmp(argv[2], "restore")) {
        uint8_t old[MASK_LEN + 1];
        FILE *f = fopen(argv[3], "rb");
        if (!f || fread(old, 1, MASK_LEN + 1, f) != MASK_LEN + 1) {
            if (f) fclose(f);
            close(fd);
            fprintf(stderr, "no save file\n");
            return 1;
        }
        fclose(f);
        if (rw(fd, mask_addr, 1, old)) { perror("write"); close(fd); return 1; }
        if (rwb(fd, meth_addr, 1, old + MASK_LEN)) { perror("write method"); close(fd); return 1; }
    } else {
        close(fd);
        return 2;
    }
    if (rw(fd, mask_addr, 0, cur) || rwb(fd, meth_addr, 0, &meth)) {
        perror("reread");
        close(fd);
        return 1;
    }
    close(fd);
    dump("now", cur);
    printf("method: %02x\n", meth);
    return 0;
}
