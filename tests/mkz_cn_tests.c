/* Host unit & end-to-end simulation tests for 2017 Lincoln MKZ (China 434E):
 *   - direct-gal (0x4007) and native (0x5002) transport packet layouts & offsets
 *   - 0x4005 projection arbitration modes (PROJ_AA, PROJ_CLEAR, PROJ_OFF) + live restore
 *   - UTF-8 codepoint-safe <=254-byte truncation & malformed byte scrubbing
 *   - Baidu Maps primary roundabout compensation, Chinese ManeuverDescription hints,
 *     AMap profile, and Apple Maps exact angle precedence
 *   - --dump-pps raw PPS delta/snapshot recorder
 *   - VS_ClusterProxyServer g_PasLogParams ELF32 .dynsym verifier (synthetic + real 3.4.26057) */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>

static long sim_ms = 0;
static int sim_poll = 0;
static char sim_guidance[2048];
static void (*sim_feed)(int) = NULL;
static uint8_t sim_ps_mem[16];
static int sim_ps_reads = 0;

static time_t mock_time(time_t *out) {
    time_t t = 2000 + sim_ms / 1000;
    if (out) *out = t;
    return t;
}
static int mock_clock(clockid_t id, struct timespec *ts) {
    (void)id;
    ts->tv_sec = sim_ms / 1000;
    ts->tv_nsec = (sim_ms % 1000) * 1000000;
    return 0;
}
static int mock_usleep(unsigned us) {
    sim_ms += us / 1000;
    sim_poll++;
    return 0;
}
static int mock_open(const char *path, int flags, ...) {
    if (!strcmp(path, "/proc/777/as")) {
        assert(flags == O_RDONLY);
        return 77;
    }
    assert(flags == O_RDONLY && strstr(path, "/guidance"));
    if (sim_feed) sim_feed(sim_poll);
    return 42;
}
static off_t mock_lseek(int fd, off_t off, int whence) {
    assert(fd == 77 && off == 0x198ea8 && whence == SEEK_SET);
    return off;
}
static ssize_t mock_read(int fd, void *buf, size_t sz) {
    if (fd == 77) {
        assert(sz == 16);
        sim_ps_reads++;
        memcpy(buf, sim_ps_mem, 16);
        return 16;
    }
    assert(fd == 42);
    size_t len = strlen(sim_guidance);
    assert(len < sz);
    memcpy(buf, sim_guidance, len);
    return (ssize_t)len;
}
static int mock_close(int fd) {
    assert(fd == 42 || fd == 77);
    return 0;
}
static int mock_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg) {
    (void)t; (void)a; (void)fn; (void)arg;
    return 0;
}

#include "../src/ps_layout.h"
#include "../src/vcps_layout.h"
#define ps_address() 0x198ea8U
#define main cpnav_main
#define time mock_time
#define clock_gettime mock_clock
#define usleep mock_usleep
#define open mock_open
#define lseek mock_lseek
#define read mock_read
#define close mock_close
#define pthread_create mock_pthread_create
#include "../src/cpnav.c"
#undef main
#undef time
#undef clock_gettime
#undef usleep
#undef open
#undef lseek
#undef read
#undef close
#undef pthread_create

typedef struct {
    char dst[48];
    char src[48];
    unsigned cmd;
    unsigned len;
    uint32_t subid;
    uint8_t head[280];
} captured_msg_t;

#define MAX_CAP 256
static captured_msg_t g_cap[MAX_CAP];
static int g_ncap = 0;

static void reset_cap(void) {
    memset(g_cap, 0, sizeof g_cap);
    g_ncap = 0;
}
void *McOpenSender(const char *name) { return (void *)name; }
int McClose(void *h) { (void)h; return 0; }
int McSend(void *h, const char *src, unsigned int cmd, unsigned int len, const void *data) {
    assert(h != NULL && src != NULL && data != NULL);
    assert(g_ncap < MAX_CAP);
    captured_msg_t *c = &g_cap[g_ncap++];
    snprintf(c->dst, sizeof c->dst, "%s", (const char *)h);
    snprintf(c->src, sizeof c->src, "%s", src);
    c->cmd = cmd;
    c->len = len;
    c->subid = len >= 4 ? get32((const uint8_t *)data) : 0;
    size_t cp = len < sizeof c->head ? len : sizeof c->head;
    memcpy(c->head, data, cp);
    return 0;
}

/* Independent UTF-8 validator simulating VS_ClusterProxyServer::Convert_UTF8_to_UTF16 */
static int is_strict_valid_utf8(const char *str) {
    const uint8_t *s = (const uint8_t *)str;
    while (*s) {
        uint8_t b0 = s[0];
        if (b0 < 0x80) s += 1;
        else if (b0 >= 0xC2 && b0 <= 0xDF) {
            if ((s[1] & 0xC0) != 0x80) return 0;
            s += 2;
        } else if (b0 >= 0xE0 && b0 <= 0xEF) {
            if ((s[1] & 0xC0) != 0x80 || (s[2] & 0xC0) != 0x80) return 0;
            if (b0 == 0xE0 && s[1] < 0xA0) return 0;
            if (b0 == 0xED && s[1] >= 0xA0) return 0;
            s += 3;
        } else if (b0 >= 0xF0 && b0 <= 0xF4) {
            if ((s[1] & 0xC0) != 0x80 || (s[2] & 0xC0) != 0x80 || (s[3] & 0xC0) != 0x80) return 0;
            if (b0 == 0xF0 && s[1] < 0x90) return 0;
            if (b0 == 0xF4 && s[1] >= 0x90) return 0;
            s += 4;
        } else return 0;
    }
    return 1;
}

static void test_utf8_boundaries(void) {
    char src[400], dst[300];
    /* 1. 85 three-byte Chinese chars = 255 bytes -> must cut at 84 chars (252 bytes <= 254) */
    src[0] = '\0';
    for (int i = 0; i < 85; i++) strcat(src, "\xe4\xb8\xad"); /* 中 */
    assert(strlen(src) == 255);
    size_t n = utf8_clean_copy(dst, CLUSTER_UTF8_MAX, src);
    assert(n == 252 && strlen(dst) == 252 && is_strict_valid_utf8(dst));

    /* 2. 1 ASCII + 85 Chinese chars = 256 bytes -> must cut at 1 + 84*3 = 253 bytes */
    snprintf(src, sizeof src, "G");
    for (int i = 0; i < 85; i++) strcat(src, "\xe8\xb7\xaf"); /* 路 */
    n = utf8_clean_copy(dst, CLUSTER_UTF8_MAX, src);
    assert(n == 253 && is_strict_valid_utf8(dst));

    /* 3. 2 ASCII + 85 Chinese chars = 257 bytes -> must cut at exact 254 bytes */
    snprintf(src, sizeof src, "G4");
    for (int i = 0; i < 85; i++) strcat(src, "\xe8\xb7\xaf");
    n = utf8_clean_copy(dst, CLUSTER_UTF8_MAX, src);
    assert(n == 254 && is_strict_valid_utf8(dst));

    /* 4. iOS byte-clipped trailing half-character ("林肯" + 0xE4 0xB8 + NUL) -> cleanly dropped */
    const uint8_t half_tail[] = {0xe6,0x9e,0x97, 0xe8,0x82,0xaf, 0xe4,0xb8, 0x00};
    n = utf8_clean_copy(dst, CLUSTER_UTF8_MAX, (const char *)half_tail);
    assert(n == 6 && !strcmp(dst, "\xe6\x9e\x97\xe8\x82\xaf") && is_strict_valid_utf8(dst));

    /* 5. Mid-string invalid byte (0xFF) and UTF-16 surrogate (ED A0 80) -> scrubbed to spaces */
    const uint8_t dirty[] = {0xe5,0x8c,0x97, 0xff, 0xed,0xa0,0x80, 0xe4,0xba,0xac, 0x00};
    n = utf8_clean_copy(dst, CLUSTER_UTF8_MAX, (const char *)dirty);
    assert(is_strict_valid_utf8(dst) && strstr(dst, "\xe5\x8c\x97") && strstr(dst, "\xe4\xba\xac"));

    /* 6. 4-byte emoji ("🏠家") preserved when fitting, cleanly omitted on 4-byte boundary */
    const char *home = "\xf0\x9f\x8f\xa0\xe5\xae\xb6";
    n = utf8_clean_copy(dst, CLUSTER_UTF8_MAX, home);
    assert(n == 7 && !strcmp(dst, home) && is_strict_valid_utf8(dst));
    n = utf8_clean_copy(dst, 5, home); /* 4-byte emoji fits, 3-byte 家 does not */
    assert(n == 4 && is_strict_valid_utf8(dst));
    n = utf8_clean_copy(dst, 3, home); /* 4-byte emoji does not fit */
    assert(n == 0 && dst[0] == '\0');
}

static void test_transports_and_proj_modes(void) {
    /* Prepare active CarPlay status in simulated MM_ProjectionService memory */
    memset(sim_ps_mem, 0, sizeof sim_ps_mem);
    sim_ps_mem[4] = 1; sim_ps_mem[5] = 1;
    uint64_t cp_sup = 0x2000ULL;
    memcpy(sim_ps_mem + 8, &cp_sup, 8);
    setenv("CPNAV_PS_PID", "777", 1);

    /* A. TRANSPORT_DIRECT_GAL + PROJ_CLEAR */
    g_transport = TRANSPORT_DIRECT_GAL;
    g_proj_mode = PROJ_CLEAR;
    g_proj_aa = 0; g_have_cp = 0; g_cp_addr_ok = 0; g_approach = 0;
    reset_cap();

    assert(send_status(1) == 0);
    assert(g_ncap == 2);
    /* Msg 0: 0x4007 ActiveStatus=1 straight to VS_CLUSTER_PROXY as ProjectionManager */
    assert(!strcmp(g_cap[0].dst, "VS_CLUSTER_PROXY") && !strcmp(g_cap[0].src, "ProjectionManager"));
    assert(g_cap[0].cmd == 0x4007 && g_cap[0].len == 0x118 && g_cap[0].subid == 0x500B && g_cap[0].head[8] == 1);
    /* Msg 1: 0x4005 PROJ_CLEAR -> 16 zero bytes */
    assert(g_cap[1].cmd == 0x4005 && g_cap[1].len == 16);
    for (int i = 0; i < 16; i++) assert(g_cap[1].head[i] == 0);

    /* Road name + close-up symbol + dest + end */
    assert(send_road("\xe4\xb8\x96\xe7\xba\xaa\xe5\xa4\xa7\xe9\x81\x93") == 0);
    assert(g_cap[2].cmd == 0x4007 && g_cap[2].subid == 0x500A);
    assert(!strcmp((const char *)g_cap[2].head + 8, "\xe4\xb8\x96\xe7\xba\xaa\xe5\xa4\xa7\xe9\x81\x93"));

    sym_t rt = map_maneuver_ex(2, 0, 90, 1, NULL);
    assert(send_symbol(&rt, 500, 1, 500.0, 0) == 0);
    assert(g_cap[3].cmd == 0x4007 && g_cap[3].subid == 0x5009 && g_cap[3].head[0x29] == 5);
    assert(send_symbol(&rt, 250, 1, 250.0, 0) == 0);
    assert(g_cap[4].cmd == 0x4007 && g_cap[4].subid == 0x5009 && g_cap[4].head[0x29] == 4); /* close-up! */

    send_dest("\xe6\x9e\x97\xe8\x82\xaf\xe4\xb8\xad\xe5\xbf\x83", 1234, 567);
    uint32_t dm, sc;
    memcpy(&dm, g_cap[5].head + 0x108, 4);
    memcpy(&sc, g_cap[5].head + 0x10c, 4);
    assert(g_cap[5].cmd == 0x4007 && g_cap[5].subid == 0x5007 && dm == 1234 && sc == 567);

    assert(send_status(0) == 0);
    /* 0x4007 ActiveStatus=0 followed by 0x4005 exact restore of sim_ps_mem */
    assert(g_cap[6].cmd == 0x4007 && g_cap[6].subid == 0x500B && g_cap[6].head[8] == 0);
    assert(g_cap[7].cmd == 0x4005 && !memcmp(g_cap[7].head, sim_ps_mem, 16) && !g_proj_aa);

    /* B. TRANSPORT_NATIVE + PROJ_OFF */
    g_transport = TRANSPORT_NATIVE;
    g_proj_mode = PROJ_OFF;
    int reads_before = sim_ps_reads;
    reset_cap();

    assert(send_status(1) == 0);
    assert(send_road("\xe9\x95\xbf\xe5\xae\x89\xe8\xa1\x97") == 0);
    assert(send_symbol(&rt, 300, 1, 300.0, 0) == 0);
    send_dist_to_dest(180, 2500);
    send_dest("\xe5\x8c\x97\xe4\xba\xac\xe5\x8d\x97\xe7\xab\x99", 5000, 600);
    send_route_ended_native(); /* no-op under TRANSPORT_NATIVE to avoid duplicate 0x500B(0) */
    assert(send_status(0) == 0);

    assert(sim_ps_reads == reads_before); /* PROJ_OFF never touches /proc/<pid>/as */
    assert(g_ncap == 6);
    for (int i = 0; i < g_ncap; i++) {
        assert(!strcmp(g_cap[i].dst, "VS_CLUSTER_PROXY") && !strcmp(g_cap[i].src, "CPNAV"));
        assert(g_cap[i].cmd == 0x5002 && g_cap[i].len == 0x1a88);
    }
    assert(g_cap[0].subid == 0x500B && g_cap[0].head[8] == 1);
    assert(g_cap[1].subid == 0x500A && !strcmp((const char *)g_cap[1].head + 8, "\xe9\x95\xbf\xe5\xae\x89\xe8\xa1\x97"));
    assert(g_cap[2].subid == 0x5009 && get32(g_cap[2].head + 0x18) == 2 && g_cap[2].head[0x15] == 0xC0);
    assert(g_cap[3].subid == 0x500F && get32(g_cap[3].head + 8) == 180);
    assert(g_cap[4].subid == 0x5007 && !strcmp((const char *)g_cap[4].head + 8, "\xe5\x8c\x97\xe4\xba\xac\xe5\x8d\x97\xe7\xab\x99"));
    assert(g_cap[5].subid == 0x500B && g_cap[5].head[8] == 0);
}

static void test_baidu_amap_apple_roundabouts(void) {
    /* 1. NAV_PROFILE_AUTO (Baidu-primary) & NAV_PROFILE_BAIDU in China RHT (lht=0), no exit angle */
    nav_profile_t modes[2] = {NAV_PROFILE_AUTO, NAV_PROFILE_BAIDU};
    for (int k = 0; k < 2; k++) {
        g_nav_profile = modes[k];
        assert(map_maneuver_ex(28, 0, 0, 0, NULL).dir == 0xC0); /* Baidu Ring_Right* -> +90 */
        assert(map_maneuver_ex(29, 0, 0, 0, NULL).dir == 0x00); /* Baidu Forward     -> 0   */
        assert(map_maneuver_ex(30, 0, 0, 0, NULL).dir == 0x20); /* Baidu Fwd-Left    -> -45 */
        assert(map_maneuver_ex(31, 0, 0, 0, NULL).dir == 0x40); /* Baidu Left        -> -90 */
        assert(map_maneuver_ex(32, 0, 0, 0, NULL).dir == 0x60); /* Baidu Back-Left   -> -135*/
        /* Real received angle (Apple Maps / Google Maps) ALWAYS overrides Baidu defaults */
        assert(map_maneuver_ex(28, 0, -90, 1, NULL).dir == 0x40);
        /* Chinese ManeuverDescription directional hint overrides when angle is omitted */
        assert(map_maneuver_ex(29, 0, 0, 0, "\xe6\xb2\xbf\xe7\x8e\xaf\xe5\xb2\x9b\xe5\xb7\xa6\xe8\xbd\xac").dir == 0x40); /* 沿环岛左转 */
        assert(map_maneuver_ex(29, 0, 0, 0, "\xe7\x8e\xaf\xe5\xb2\x9b\xe5\x8f\xb3\xe5\x90\x8e\xe6\x96\xb9").dir == 0xA0); /* 环岛右后方 (+135) */
        assert(map_maneuver_ex(29, 0, 0, 0, "\xe7\x8e\xaf\xe5\xb2\x9b\xe6\x8e\x89\xe5\xa4\xb4").dir == 0x60);             /* 环岛掉头 (180 RHT) */
    }

    /* 2. NAV_PROFILE_AMAP in China RHT (lht=0), no exit angle */
    g_nav_profile = NAV_PROFILE_AMAP;
    assert(map_maneuver_ex(28, 0, 0, 0, NULL).dir == 0x40); /* AMap left (-90) */
    assert(map_maneuver_ex(29, 0, 0, 0, NULL).dir == 0x20); /* AMap generic departure */
    assert(map_maneuver_ex(30, 0, 0, 0, NULL).dir == 0xC0); /* AMap right (+90) */
    assert(map_maneuver_ex(28, 0, 90, 1, NULL).dir == 0xC0); /* Real angle still wins */
}

/* End-to-end live simulation of a Baidu Maps CarPlay trip with >70B Chinese street names
 * (verifying maxamrn>64 buffer pipeline), omitted DrivingSide (RHT=0), CP31 roundabout, and --dump-pps */
static const char *LONG_CN_ROAD =
    "\xe4\xba\xac\xe6\xb8\xaf\xe6\xbe\xb3\xe9\xab\x98\xe9\x80\x9f\xe4\xb8\xbb\xe7\xba\xbf / "
    "\xe7\xbb\x95\xe5\x9f\x8e\xe9\xab\x98\xe9\x80\x9f\xe6\x9e\xa2\xe7\xba\xbd\xe4\xba\x92\xe9\x80\x9a\xe7\xab\x8b\xe4\xba\xa4\xe7\xbb\xbc\xe5\x90\x88\xe5\x87\xba\xe5\x8f\xa3"
    "\xef\xbc\x88\xe5\xbe\x80\xe6\xad\xa6\xe6\xb1\x89\xe5\x8d\x97\xe3\x80\x81\xe9\x95\xbf\xe6\xb2\x99\xe3\x80\x81\xe5\xb9\xbf\xe5\xb7\x9e\xe3\x80\x81"
    "\xe6\xb7\xb1\xe5\x9c\xb3\xe3\x80\x81\xe7\x8f\xa0\xe6\xb5\xb7\xe3\x80\x81\xe6\xb8\xaf\xe7\x8f\xa0\xe6\xbe\xb3\xe5\xa4\xa7\xe6\xa1\xa5\xe5\x8f\x8a"
    "\xe8\x99\xb9\xe6\xa1\xa5\xe5\x9b\xbd\xe9\x99\x85\xe6\x9e\xa2\xe7\xba\xbd\xe8\xbe\x85\xe8\xb7\xaf\xe6\x96\xb9\xe5\x90\x91\xef\xbc\x89";

static void baidu_trip_feed(int poll) {
    if (poll == 0) {
        /* Baidu omits DrivingSide and JunctionElementExitAngle */
        char man0[512];
        snprintf(man0, sizeof man0,
                 "@guidance_maneuver\nIndex:n:0\nManeuverType:n:31\nJunctionType:n:0\n"
                 "AfterManeuverRoadName::%s\nManeuverDescription::\xe8\xbf\x9b\xe5\x85\xa5\xe7\x8e\xaf\xe5\xb2\x9b\n",
                 LONG_CN_ROAD);
        dump_pps_raw("guidance_maneuver", man0);
        obj_t o = {0};
        assert(obj_apply(&o, man0) > 0);
        cache_maneuver(&o);
        snprintf(sim_guidance, sizeof sim_guidance,
                 "@guidance\nRouteGuidanceState:n:1\nRouteGuidanceManeuverCount:n:2\n"
                 "RouteGuidanceManeuverCurrentList:json:[0,1]\nDistanceToNextManeuver:n:320\n"
                 "DistanceRemaining:n:1800\nTimeRemainingToDestination:n:240\n"
                 "DestinationName::\xe4\xb8\x8a\xe6\xb5\xb7\xe8\x99\xb9\xe6\xa1\xa5\xe6\x9e\xa2\xe7\xba\xbd\n");
    } else if (poll == 5) {
        snprintf(sim_guidance, sizeof sim_guidance,
                 "@guidance\nRouteGuidanceState:n:2\nRouteGuidanceManeuverCount:n:2\n"
                 "RouteGuidanceManeuverCurrentList:json:[]\nDistanceToNextManeuver:n:0\n"
                 "DistanceRemaining:n:0\nTimeRemainingToDestination:n:0\n"
                 "DestinationName::\xe4\xb8\x8a\xe6\xb5\xb7\xe8\x99\xb9\xe6\xa1\xa5\xe6\x9e\xa2\xe7\xba\xbd\n");
    }
}

static void test_baidu_live_and_pps_dump(const char *dump_file) {
    assert(strlen(LONG_CN_ROAD) > 165 && strlen(LONG_CN_ROAD) <= CLUSTER_UTF8_MAX);
    unsetenv("CPNAV_PS_PID");
    g_transport = TRANSPORT_DIRECT_GAL;
    g_proj_mode = PROJ_AA;
    g_nav_profile = NAV_PROFILE_AUTO;
    g_ppsdumppath = dump_file;
    g_ppsdump = fopen(dump_file, "w");
    assert(g_ppsdump != NULL);
    g_last_guid_raw[0] = '\0';

    memset(g_man, 0, sizeof g_man);
    g_serial = g_route_reset = g_zero_serial = 0;
    sim_ms = 0; sim_poll = 0;
    sim_feed = baidu_trip_feed;
    reset_cap();

    run_live(2);
    fclose(g_ppsdump); g_ppsdump = NULL;

    int saw_road = 0, saw_rb_left = 0, saw_dest = 0;
    for (int i = 0; i < g_ncap; i++) {
        if (g_cap[i].cmd == 0x4007 && g_cap[i].subid == 0x500A &&
            !strcmp((const char *)g_cap[i].head + 8, LONG_CN_ROAD)) saw_road = 1;
        if (g_cap[i].cmd == 0x4007 && g_cap[i].subid == 0x5009 &&
            get32(g_cap[i].head + 0x18) == 20 && g_cap[i].head[0x15] == 0x40 &&
            g_cap[i].head[0x24] == 0 && g_cap[i].head[0x29] == 4) saw_rb_left = 1;
        if (g_cap[i].cmd == 0x4007 && g_cap[i].subid == 0x5007 &&
            !strcmp((const char *)g_cap[i].head + 8, "\xe4\xb8\x8a\xe6\xb5\xb7\xe8\x99\xb9\xe6\xa1\xa5\xe6\x9e\xa2\xe7\xba\xbd"))
            saw_dest = 1;
    }
    assert(saw_road && saw_rb_left && saw_dest);

    /* Verify raw PPS dump file captured both guidance and guidance_maneuver frames */
    FILE *f = fopen(dump_file, "rb");
    assert(f != NULL);
    char dump_txt[4096];
    size_t nr = fread(dump_txt, 1, sizeof dump_txt - 1, f);
    fclose(f);
    dump_txt[nr] = '\0';
    assert(strstr(dump_txt, "guidance_maneuver") && strstr(dump_txt, "ManeuverType:n:31"));
    assert(strstr(dump_txt, "guidance") && strstr(dump_txt, LONG_CN_ROAD));
}

static void test_vcps_elf_verifier(const char *real_vcps_path) {
    struct {
        Elf32_Ehdr h;
        Elf32_Shdr sh[4];
        Elf32_Sym sym;
        char name[20];
    } x;
    memset(&x, 0, sizeof x);
    uint8_t *p = (uint8_t *)&x;
    memcpy(x.h.e_ident, ELFMAG, SELFMAG);
    x.h.e_ident[EI_CLASS] = ELFCLASS32;
    x.h.e_ident[EI_DATA] = ELFDATA2LSB;
    x.h.e_type = ET_EXEC;
    x.h.e_machine = EM_ARM;
    x.h.e_shoff = (Elf32_Off)((uint8_t *)x.sh - p);
    x.h.e_shnum = 4;
    x.h.e_shentsize = sizeof x.sh[0];
    x.sh[1].sh_type = SHT_DYNSYM;
    x.sh[1].sh_link = 2;
    x.sh[1].sh_offset = (Elf32_Off)((uint8_t *)&x.sym - p);
    x.sh[1].sh_size = x.sh[1].sh_entsize = sizeof x.sym;
    x.sh[2].sh_type = SHT_STRTAB;
    x.sh[2].sh_offset = (Elf32_Off)((uint8_t *)x.name - p);
    x.sh[2].sh_size = sizeof x.name;
    strcpy(x.name, "g_PasLogParams");
    x.sh[3].sh_flags = SHF_ALLOC | SHF_WRITE;
    x.sh[3].sh_addr = 0x17f000;
    x.sh[3].sh_size = 0x4000;
    x.sym.st_value = 0x17f258;
    x.sym.st_size = PASLOG_OBJ_SIZE;
    x.sym.st_info = STT_OBJECT;
    x.sym.st_shndx = 3;

    assert(vcps_paslog_symbol(p, sizeof x) == 0x17f258);
    x.sym.st_size = PASLOG_OBJ_SIZE - 1;
    assert(vcps_paslog_symbol(p, sizeof x) == 0);
    x.sym.st_size = PASLOG_OBJ_SIZE;
    x.h.e_type = ET_DYN;
    assert(vcps_paslog_symbol(p, sizeof x) == 0);

    if (real_vcps_path && *real_vcps_path) {
        assert(vcps_paslog_address(real_vcps_path) == 0x17f258);
    }
}

static void test_cli_defaults_and_flags(void) {
    unsetenv("CPNAV_TRANSPORT");
    unsetenv("CPNAV_PROJ_MODE");
    unsetenv("CPNAV_NAV_PROFILE");
    char *def_argv[] = {"cpnav", "-"};
    assert(cpnav_main(2, def_argv) == 0);
    assert(g_transport == TRANSPORT_DIRECT_GAL);
    assert(g_proj_mode == PROJ_AA);
    assert(g_nav_profile == NAV_PROFILE_AUTO);

    char *opt_argv[] = {"cpnav", "-", "--transport", "native", "--proj-mode", "clear", "--nav-profile", "baidu"};
    assert(cpnav_main(8, opt_argv) == 0);
    assert(g_transport == TRANSPORT_NATIVE);
    assert(g_proj_mode == PROJ_CLEAR);
    assert(g_nav_profile == NAV_PROFILE_BAIDU);

    char *bad_argv[] = {"cpnav", "-", "--transport", "invalid"};
    assert(cpnav_main(4, bad_argv) == 2);
}

int main(int argc, char **argv) {
    assert(argc >= 2);
    test_utf8_boundaries();
    test_transports_and_proj_modes();
    test_baidu_amap_apple_roundabouts();
    test_baidu_live_and_pps_dump(argv[1]);
    test_vcps_elf_verifier(argc >= 3 ? argv[2] : NULL);
    test_cli_defaults_and_flags();
    puts("MKZ China 434E (Baidu primary, UTF-8, dual-channel, ELF safety) tests OK");
    return 0;
}
