/* Host unit & end-to-end simulation tests for 2017 Lincoln MKZ (China 434E):
 *   - direct-gal (0x4007) and native (0x5002, exact 32B symbol slice + non-timeout retry)
 *   - 0x4005 projection arbitration modes (PROJ_AA, PROJ_CLEAR, PROJ_OFF) + live restore
 *   - UTF-8 codepoint-safe <=254-byte truncation, PPS ingestion safety & malformed byte scrubbing
 *   - Auto-distinction between AMap (JunctionType=0 on CP28..30) and Baidu Maps (CP28..32),
 *     Chinese ManeuverDescription hints, and Apple Maps exact angle precedence
 *   - --dump-pps raw PPS delta/snapshot recorder & CLI aliases (--nav-profile / --nav-app)
 *   - VS_ClusterProxyServer g_PasLogParams ELF32 .dynsym verifier + IEEE-754 64-bit builtins */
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

#define __floatundidf rt_floatundidf
#define __floatdidf   rt_floatdidf
#define __fixunsdfdi  rt_fixunsdfdi
#define __fixdfdi     rt_fixdfdi
#include "../src/rt_builtins.c"
#undef __floatundidf
#undef __floatdidf
#undef __fixunsdfdi
#undef __fixdfdi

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
static int g_fail_next_cmd = 0;

static void reset_cap(void) {
    memset(g_cap, 0, sizeof g_cap);
    g_ncap = 0;
    g_fail_next_cmd = 0;
    g_native_pause_until = 0;
    g_native_timeouts = 0;
}
void *McOpenSender(const char *name) { return (void *)name; }
int McClose(void *h) { (void)h; return 0; }
int McSend(void *h, const char *src, unsigned int cmd, unsigned int len, const void *data) {
    assert(h != NULL && src != NULL && data != NULL);
    if (g_fail_next_cmd && (int)cmd == g_fail_next_cmd) {
        g_fail_next_cmd = 0;
        return -5;
    }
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
    src[0] = '\0';
    for (int i = 0; i < 85; i++) strcat(src, "\xe4\xb8\xad"); /* 85 * 3 = 255 bytes */
    assert(strlen(src) == 255);
    size_t n = utf8_clean_copy(dst, CLUSTER_UTF8_MAX, src);
    assert(n == 252 && strlen(dst) == 252 && is_strict_valid_utf8(dst));

    /* Verify PPS obj_set also protects 255-byte kv_t storage on overlong Chinese values */
    char over300[400];
    over300[0] = 'A'; over300[1] = '\0';
    for (int i = 0; i < 95; i++) strcat(over300, "\xe8\xb7\xaf"); /* 1 + 285 = 286 bytes */
    obj_t o = {0};
    obj_set(&o, "AfterManeuverRoadName", over300);
    const char *stored = obj_get(&o, "AfterManeuverRoadName");
    assert(stored && is_strict_valid_utf8(stored) && strlen(stored) == 253);

    snprintf(src, sizeof src, "G");
    for (int i = 0; i < 85; i++) strcat(src, "\xe8\xb7\xaf");
    n = utf8_clean_copy(dst, CLUSTER_UTF8_MAX, src);
    assert(n == 253 && is_strict_valid_utf8(dst));

    snprintf(src, sizeof src, "G4");
    for (int i = 0; i < 85; i++) strcat(src, "\xe8\xb7\xaf");
    n = utf8_clean_copy(dst, CLUSTER_UTF8_MAX, src);
    assert(n == 254 && is_strict_valid_utf8(dst));

    const uint8_t half_tail[] = {0xe6,0x9e,0x97, 0xe8,0x82,0xaf, 0xe4,0xb8, 0x00};
    n = utf8_clean_copy(dst, CLUSTER_UTF8_MAX, (const char *)half_tail);
    assert(n == 6 && !strcmp(dst, "\xe6\x9e\x97\xe8\x82\xaf") && is_strict_valid_utf8(dst));

    const uint8_t dirty[] = {0xe5,0x8c,0x97, 0xff, 0xed,0xa0,0x80, 0xe4,0xba,0xac, 0x00};
    n = utf8_clean_copy(dst, CLUSTER_UTF8_MAX, (const char *)dirty);
    assert(is_strict_valid_utf8(dst) && strstr(dst, "\xe5\x8c\x97") && strstr(dst, "\xe4\xba\xac"));

    const char *home = "\xf0\x9f\x8f\xa0\xe5\xae\xb6";
    n = utf8_clean_copy(dst, CLUSTER_UTF8_MAX, home);
    assert(n == 7 && !strcmp(dst, home) && is_strict_valid_utf8(dst));
    n = utf8_clean_copy(dst, 5, home);
    assert(n == 4 && is_strict_valid_utf8(dst));
    n = utf8_clean_copy(dst, 3, home);
    assert(n == 0 && dst[0] == '\0');
}

static void test_transports_and_proj_modes(void) {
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
    assert(!strcmp(g_cap[0].dst, "VS_CLUSTER_PROXY") && !strcmp(g_cap[0].src, "ProjectionManager"));
    assert(g_cap[0].cmd == 0x4007 && g_cap[0].len == 0x118 && g_cap[0].subid == 0x500B && g_cap[0].head[8] == 1);
    assert(g_cap[1].cmd == 0x4005 && g_cap[1].len == 16);
    for (int i = 0; i < 16; i++) assert(g_cap[1].head[i] == 0);

    assert(send_road("\xe4\xb8\x96\xe7\xba\xaa\xe5\xa4\xa7\xe9\x81\x93") == 0);
    assert(g_cap[2].cmd == 0x4007 && g_cap[2].subid == 0x500A);
    assert(!strcmp((const char *)g_cap[2].head + 8, "\xe4\xb8\x96\xe7\xba\xaa\xe5\xa4\xa7\xe9\x81\x93"));

    sym_t rt = map_maneuver_ex(2, 0, 90, 1, NULL);
    assert(send_symbol(&rt, 500, 1, 500.0, 0) == 0);
    assert(g_cap[3].cmd == 0x4007 && g_cap[3].subid == 0x5009 && g_cap[3].head[0x29] == 5);
    assert(send_symbol(&rt, 250, 1, 250.0, 0) == 0);
    assert(g_cap[4].cmd == 0x4007 && g_cap[4].subid == 0x5009 && g_cap[4].head[0x29] == 4);

    send_dest("\xe6\x9e\x97\xe8\x82\xaf\xe4\xb8\xad\xe5\xbf\x83", 1234, 567);
    uint32_t dm, sc;
    memcpy(&dm, g_cap[5].head + 0x108, 4);
    memcpy(&sc, g_cap[5].head + 0x10c, 4);
    assert(g_cap[5].cmd == 0x4007 && g_cap[5].subid == 0x5007 && dm == 1234 && sc == 567);

    assert(send_status(0) == 0);
    assert(g_cap[6].cmd == 0x4007 && g_cap[6].subid == 0x500B && g_cap[6].head[8] == 0);
    assert(g_cap[7].cmd == 0x4005 && !memcmp(g_cap[7].head, sim_ps_mem, 16) && !g_proj_aa);

    /* B. TRANSPORT_NATIVE + PROJ_OFF (exact 32B symbol slice + non-timeout immediate retry) */
    g_transport = TRANSPORT_NATIVE;
    g_proj_mode = PROJ_OFF;
    int reads_before = sim_ps_reads;
    reset_cap();

    assert(send_status(1) == 0);
    assert(send_road("\xe9\x95\xbf\xe5\xae\x89\xe8\xa1\x97") == 0);
    assert(send_symbol(&rt, 300, 1, 300.0, 0) == 0);
    send_dist_to_dest(180, 2500);
    send_dest("\xe5\x8c\x97\xe4\xba\xac\xe5\x8d\x97\xe7\xab\x99", 5000, 600);
    /* Transient non-timeout error must not pause native primary transport for 60 s */
    g_fail_next_cmd = 0x5002;
    assert(send_road("\xe9\x87\x8d\xe8\xaf\x95") == -1 && g_native_pause_until == 0);
    assert(send_road("\xe9\x87\x8d\xe8\xaf\x95") == 0);
    send_route_ended_native();
    assert(send_status(0) == 0);

    assert(sim_ps_reads == reads_before);
    assert(g_ncap == 7);
    for (int i = 0; i < g_ncap; i++) {
        assert(!strcmp(g_cap[i].dst, "VS_CLUSTER_PROXY") && !strcmp(g_cap[i].src, "CPNAV"));
        assert(g_cap[i].cmd == 0x5002 && g_cap[i].len == 0x1a88);
    }
    assert(g_cap[0].subid == 0x500B && g_cap[0].head[8] == 1);
    assert(g_cap[1].subid == 0x500A && !strcmp((const char *)g_cap[1].head + 8, "\xe9\x95\xbf\xe5\xae\x89\xe8\xa1\x97"));
    /* Verify 0x5009 strictly zeroes +0x28..+0x2b GAL unit tail bytes */
    assert(g_cap[2].subid == 0x5009 && get32(g_cap[2].head + 0x18) == 2 && g_cap[2].head[0x15] == 0xC0);
    assert(g_cap[2].head[0x28] == 0 && g_cap[2].head[0x29] == 0 && g_cap[2].head[0x2a] == 0);
    assert(g_cap[3].subid == 0x500F && get32(g_cap[3].head + 8) == 180);
    assert(g_cap[4].subid == 0x5007 && !strcmp((const char *)g_cap[4].head + 8, "\xe5\x8c\x97\xe4\xba\xac\xe5\x8d\x97\xe7\xab\x99"));
    assert(g_cap[5].subid == 0x500A && !strcmp((const char *)g_cap[5].head + 8, "\xe9\x87\x8d\xe8\xaf\x95"));
    assert(g_cap[6].subid == 0x500B && g_cap[6].head[8] == 0);
}

static void test_amap_baidu_apple_roundabouts(void) {
    /* 1. NAV_PROFILE_AUTO automatically distinguishes AMap vs Baidu via JunctionType! */
    g_nav_profile = NAV_PROFILE_AUTO;

    /* AMap signature: explicit JunctionType=0 on CP28/29/30 -> left / exit / right */
    assert(map_maneuver_full(28, 0, 0, 0, 0, 1, NULL).dir == 0x40); /* AMap CP28 = left (-90) */
    assert(map_maneuver_full(29, 0, 0, 0, 0, 1, NULL).dir == 0x20); /* AMap CP29 = departure  */
    assert(map_maneuver_full(30, 0, 0, 0, 0, 1, NULL).dir == 0xC0); /* AMap CP30 = right (+90)*/

    /* Baidu signature: JunctionType=1 or omitted JunctionType -> CP28..32 (+90/0/-45/-90/-135) */
    assert(map_maneuver_full(28, 0, 0, 0, 1, 1, NULL).dir == 0xC0);
    assert(map_maneuver_full(29, 0, 0, 0, 1, 1, NULL).dir == 0x00);
    assert(map_maneuver_full(30, 0, 0, 0, 1, 1, NULL).dir == 0x20);
    assert(map_maneuver_full(31, 0, 0, 0, 1, 1, NULL).dir == 0x40);
    assert(map_maneuver_full(32, 0, 0, 0, 1, 1, NULL).dir == 0x60);
    /* CP31/32 even with JunctionType=0 still resolve to Baidu (AMap never emits CP31/32) */
    assert(map_maneuver_full(31, 0, 0, 0, 0, 1, NULL).dir == 0x40);
    assert(map_maneuver_full(32, 0, 0, 0, 0, 1, NULL).dir == 0x60);
    /* Omitted JunctionType in AUTO falls back to Baidu */
    assert(map_maneuver_ex(28, 0, 0, 0, NULL).dir == 0xC0);

    /* Chinese ManeuverDescription directional hint overrides when angle is omitted */
    assert(map_maneuver_full(29, 0, 0, 0, 1, 1, "\xe6\xb2\xbf\xe7\x8e\xaf\xe5\xb2\x9b\xe5\xb7\xa6\xe8\xbd\xac").dir == 0x40);
    assert(map_maneuver_full(29, 0, 0, 0, 1, 1, "\xe7\x8e\xaf\xe5\xb2\x9b\xe5\x8f\xb3\xe5\x90\x8e\xe6\x96\xb9").dir == 0xA0);
    assert(map_maneuver_full(29, 0, 0, 0, 0, 1, "\xe7\x8e\xaf\xe5\xb2\x9b\xe6\x8e\x89\xe5\xa4\xb4").dir == 0x60);

    /* Real received angle (Apple Maps / Google Maps) ALWAYS wins */
    assert(map_maneuver_full(28, 0, 90, 1, 0, 1, NULL).dir == 0xC0);
    assert(map_maneuver_full(28, 0, -90, 1, 1, 1, NULL).dir == 0x40);

    /* 2. Explicit NAV_PROFILE_BAIDU & NAV_PROFILE_AMAP overrides */
    g_nav_profile = NAV_PROFILE_BAIDU;
    assert(map_maneuver_full(28, 0, 0, 0, 0, 1, NULL).dir == 0xC0);
    g_nav_profile = NAV_PROFILE_AMAP;
    assert(map_maneuver_full(28, 0, 0, 0, 1, 1, NULL).dir == 0x40);
    assert(map_maneuver_full(30, 0, 0, 0, 1, 1, NULL).dir == 0xC0);
}

static const char *LONG_CN_ROAD =
    "\xe4\xba\xac\xe6\xb8\xaf\xe6\xbe\xb3\xe9\xab\x98\xe9\x80\x9f\xe4\xb8\xbb\xe7\xba\xbf / "
    "\xe7\xbb\x95\xe5\x9f\x8e\xe9\xab\x98\xe9\x80\x9f\xe6\x9e\xa2\xe7\xba\xbd\xe4\xba\x92\xe9\x80\x9a\xe7\xab\x8b\xe4\xba\xa4\xe7\xbb\xbc\xe5\x90\x88\xe5\x87\xba\xe5\x8f\xa3"
    "\xef\xbc\x88\xe5\xbe\x80\xe6\xad\xa6\xe6\xb1\x89\xe5\x8d\x97\xe3\x80\x81\xe9\x95\xbf\xe6\xb2\x99\xe3\x80\x81\xe5\xb9\xbf\xe5\xb7\x9e\xe3\x80\x81"
    "\xe6\xb7\xb1\xe5\x9c\xb3\xe3\x80\x81\xe7\x8f\xa0\xe6\xb5\xb7\xe3\x80\x81\xe6\xb8\xaf\xe7\x8f\xa0\xe6\xbe\xb3\xe5\xa4\xa7\xe6\xa1\xa5\xe5\x8f\x8a"
    "\xe8\x99\xb9\xe6\xa1\xa5\xe5\x9b\xbd\xe9\x99\x85\xe6\x9e\xa2\xe7\xba\xbd\xe8\xbe\x85\xe8\xb7\xaf\xe6\x96\xb9\xe5\x90\x91\xef\xbc\x89";

static void dual_app_trip_feed(int poll) {
    if (poll == 0) {
        /* Turn 0: AMap CP28 + JunctionType=0 -> must automatically render Left (0x40)! */
        char man0[512];
        snprintf(man0, sizeof man0,
                 "@guidance_maneuver\nIndex:n:0\nManeuverType:n:28\nJunctionType:n:0\n"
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

static void test_live_and_pps_dump(const char *dump_file) {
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
    sim_feed = dual_app_trip_feed;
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

    FILE *f = fopen(dump_file, "rb");
    assert(f != NULL);
    char dump_txt[4096];
    size_t nr = fread(dump_txt, 1, sizeof dump_txt - 1, f);
    fclose(f);
    dump_txt[nr] = '\0';
    assert(strstr(dump_txt, "guidance_maneuver") && strstr(dump_txt, "ManeuverType:n:28"));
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
    unsetenv("CPNAV_NAV_APP");
    char *def_argv[] = {"cpnav", "-"};
    assert(cpnav_main(2, def_argv) == 0);
    assert(g_transport == TRANSPORT_DIRECT_GAL);
    assert(g_proj_mode == PROJ_AA);
    assert(g_nav_profile == NAV_PROFILE_AUTO);

    char *opt_argv[] = {"cpnav", "-", "--transport", "stock-gal", "--proj-mode", "clear", "--nav-app", "amap"};
    assert(cpnav_main(8, opt_argv) == 0);
    assert(g_transport == TRANSPORT_GAL);
    assert(g_proj_mode == PROJ_CLEAR);
    assert(g_nav_profile == NAV_PROFILE_AMAP);

    char *bad_argv[] = {"cpnav", "-", "--transport", "invalid"};
    assert(cpnav_main(4, bad_argv) == 2);
}

static void test_rt_builtins(void) {
    const uint64_t uvals[] = {
        0ULL, 1ULL, 42ULL, 400ULL, 1000ULL, 0xFFFFFFFFULL,
        (1ULL << 52), (1ULL << 53) - 1, (1ULL << 53), (1ULL << 53) + 2,
        (1ULL << 53) + 3, (1ULL << 60) + 12345ULL, (1ULL << 63), UINT64_MAX
    };
    for (size_t i = 0; i < sizeof uvals / sizeof uvals[0]; i++) {
        double expected = (double)uvals[i];
        double got = rt_floatundidf(uvals[i]);
        assert(memcmp(&expected, &got, sizeof(double)) == 0);
    }
    const int64_t svals[] = { 0LL, 1LL, -1LL, -400LL, 123456789012345LL, -123456789012345LL, INT64_MAX };
    for (size_t i = 0; i < sizeof svals / sizeof svals[0]; i++) {
        double expected = (double)svals[i];
        double got = rt_floatdidf(svals[i]);
        assert(memcmp(&expected, &got, sizeof(double)) == 0);
    }
    const double dvals[] = { 0.0, 0.9, 1.0, 399.99, 400.0, 1000.5, 4294967296.0, 9007199254740991.0, 1e18 };
    for (size_t i = 0; i < sizeof dvals / sizeof dvals[0]; i++) {
        assert(rt_fixunsdfdi(dvals[i]) == (uint64_t)dvals[i]);
        assert(rt_fixdfdi(dvals[i]) == (int64_t)dvals[i]);
        assert(rt_fixdfdi(-dvals[i]) == (int64_t)(-dvals[i]));
    }
    assert(rt_fixunsdfdi(-5.0) == 0ULL);
}

int main(int argc, char **argv) {
    assert(argc >= 2);
    test_utf8_boundaries();
    test_transports_and_proj_modes();
    test_amap_baidu_apple_roundabouts();
    test_live_and_pps_dump(argv[1]);
    test_vcps_elf_verifier(argc >= 3 ? argv[2] : NULL);
    test_cli_defaults_and_flags();
    test_rt_builtins();
    puts("MKZ China 434E (AMap+Baidu auto, UTF-8, dual-channel, ELF safety, builtins) tests OK");
    return 0;
}
