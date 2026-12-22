/*
 * cpnav - CarPlay route guidance -> SYNC 3.4 instrument cluster bridge
 * Part of "CarPlay Cluster Directions" by EliAnt (MIT License + non-commercial EULA).
 * Modified for China Mainland (434E) Lincoln MKZ / Ford SYNC 3.4:
 *   - --transport direct-gal|native|gal : bypasses MM_GalService (which exits on 434E) by
 *     sending 0x4007 ("ProjectionManager" -> "VS_CLUSTER_PROXY") or full 0x5002 ("CPNAV");
 *   - --proj-mode aa|clear|off          : 0x4005 projection arbitration + live restore;
 *   - --nav-profile auto|baidu|amap|apple : Baidu Maps primary roundabout compensation +
 *     AMap / Apple Maps support and China right-hand traffic (RHT) default;
 *   - UTF-8 codepoint-safe <=254-byte truncation for VS_ClusterProxyServer UTF-16BE encoder;
 *   - --dump-pps <path>                 : optional raw PPS frame recorder for vehicle tuning.
 */
#include <stdio.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <pthread.h>

#define CPNAV_VERSION "1.1.5-mkz-cn1"

/* Ford message-queue API (plain C exports of libNS_FrameworkUnified.so) */
extern void *McOpenSender(const char *name);
extern int   McSend(void *h, const char *src, unsigned int cmd, unsigned int len, const void *data);
extern int   McClose(void *h);

#define PPS_GUID  "/pps/services/multimedia/ipod-cp/guidance"
#define PPS_MAN   "/pps/services/multimedia/ipod-cp/guidance_maneuver"
#define MSG_LEN   0x118
#define CMD_GAL_NAV 0x3018
#define CMD_PROJ_GAL_NAV 0x4007
#define CLUSTER_UTF8_MAX 254

typedef enum {
    TRANSPORT_GAL = 0,        /* legacy: McOpenSender("GAL Application"), cmd 0x3018 */
    TRANSPORT_DIRECT_GAL = 1, /* 434E bypass: McOpenSender("VS_CLUSTER_PROXY"), src "ProjectionManager", cmd 0x4007 */
    TRANSPORT_NATIVE = 2      /* 100% factory nav: McOpenSender("VS_CLUSTER_PROXY"), src "CPNAV", cmd 0x5002 */
} transport_t;

typedef enum {
    PROJ_AA = 0,              /* 0x4005 DeviceType=1, active=1, sup=0x0e3fa070 */
    PROJ_CLEAR = 1,           /* 0x4005 16 zero bytes (active=0) to unlock CGEA 1.3 CarPlay banner */
    PROJ_OFF = 2              /* do not send 0x4005 */
} proj_mode_t;

typedef enum {
    NAV_PROFILE_APPLE = 0,    /* upstream strict mode: missing roundabout angle -> 0 */
    NAV_PROFILE_BAIDU = 1,    /* Baidu Maps: CP28=+90, CP29=0, CP30=-45, CP31=-90, CP32=-135 */
    NAV_PROFILE_AMAP  = 2,    /* AMap (Gaode): CP28=-90, CP29=exit, CP30=+90 */
    NAV_PROFILE_AUTO  = 3     /* Baidu-primary auto: Chinese description hint -> Baidu CP28..32 */
} nav_profile_t;

/* Static defaults preserve 100% compatibility when tests #include "../src/cpnav.c"
 * without invoking main(). main() switches defaults to China-434E + Baidu-primary. */
static transport_t   g_transport   = TRANSPORT_GAL;
static proj_mode_t   g_proj_mode   = PROJ_AA;
static nav_profile_t g_nav_profile = NAV_PROFILE_APPLE;

static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static uint32_t get32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }

/* ---------- log (shared by both threads; lives in RAM, kept under ~1 MB) ---------- */
static FILE *g_log;
static const char *g_logpath = NULL;
static pthread_mutex_t g_logmu = PTHREAD_MUTEX_INITIALIZER;
static void logf_(const char *fmt, ...) {
    pthread_mutex_lock(&g_logmu);
    if (g_log) {
        time_t t = time(NULL); struct tm tmv; localtime_r(&t, &tmv);
        fprintf(g_log, "[%02d:%02d:%02d] ", tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
        va_list ap; va_start(ap, fmt); vfprintf(g_log, fmt, ap); va_end(ap);
        fputc('\n', g_log); fflush(g_log);
        if (g_logpath && ftell(g_log) >= 500000) {
            char backup[512];
            int n = snprintf(backup, sizeof backup, "%s.1", g_logpath);
            /* Keep the old truncation fallback if rename isn't possible. */
            if (n > 0 && (size_t)n < sizeof backup) rename(g_logpath, backup);
            g_log = freopen(g_logpath, "w", g_log);
        }
    }
    pthread_mutex_unlock(&g_logmu);
}

/* ---------- optional raw PPS dump (--dump-pps <path>) ---------- */
static FILE *g_ppsdump = NULL;
static const char *g_ppsdumppath = NULL;
static pthread_mutex_t g_ppsmu = PTHREAD_MUTEX_INITIALIZER;
static char g_last_guid_raw[4096];

static void dump_pps_raw(const char *tag, const char *raw) {
    if (!g_ppsdump || !raw) return;
    pthread_mutex_lock(&g_ppsmu);
    if (g_ppsdump) {
        time_t t = time(NULL); struct tm tmv; localtime_r(&t, &tmv);
        fprintf(g_ppsdump, "=== [%02d:%02d:%02d] t=%.3f %s ===\n%s",
                tmv.tm_hour, tmv.tm_min, tmv.tm_sec, now_s(), tag, raw);
        size_t len = strlen(raw);
        if (!len || raw[len - 1] != '\n') fputc('\n', g_ppsdump);
        fflush(g_ppsdump);
        if (g_ppsdumppath && ftell(g_ppsdump) >= 4000000) {
            char backup[512];
            int n = snprintf(backup, sizeof backup, "%s.1", g_ppsdumppath);
            if (n > 0 && (size_t)n < sizeof backup) rename(g_ppsdumppath, backup);
            g_ppsdump = freopen(g_ppsdumppath, "w", g_ppsdump);
        }
    }
    pthread_mutex_unlock(&g_ppsmu);
}
static void dump_pps_guid_if_changed(const char *raw) {
    if (!g_ppsdump || !raw) return;
    int changed = 0;
    pthread_mutex_lock(&g_ppsmu);
    if (strcmp(raw, g_last_guid_raw) != 0) {
        snprintf(g_last_guid_raw, sizeof g_last_guid_raw, "%s", raw);
        changed = 1;
    }
    pthread_mutex_unlock(&g_ppsmu);
    if (changed) dump_pps_raw("guidance", raw);
}

/* ---------- UTF-8 codepoint-safe copy (<= 254 bytes for Convert_UTF8_to_UTF16) ----------
 * VS_ClusterProxyServer::SendNavGuidanceNextStreetInfoToCluster (0x128710) scans at most
 * 254 UTF-8 bytes and calls Convert_UTF8_to_UTF16 (0x119460). On any truncated or invalid
 * UTF-8 sequence, 0x119460 aborts early at 0x1194ec without writing a UTF-16BE NUL terminator.
 * This helper cuts strictly on complete UTF-8 codepoint boundaries, drops a trailing half-cut
 * sequence if iOS clipped on a byte limit, and replaces mid-string invalid bytes with ' '. */
static size_t utf8_clean_copy(char *dst, size_t max_bytes, const char *src) {
    if (!dst) return 0;
    if (!src || max_bytes == 0) { dst[0] = '\0'; return 0; }
    const uint8_t *s = (const uint8_t *)src;
    size_t out = 0;
    while (*s && out < max_bytes) {
        uint8_t b0 = s[0];
        if (b0 < 0x80) {
            dst[out++] = (char)b0;
            s += 1;
        } else if (b0 >= 0xC2 && b0 <= 0xDF) {
            if (s[1] == 0) break;
            if ((s[1] & 0xC0) == 0x80) {
                if (out + 2 > max_bytes) break;
                dst[out++] = (char)b0;
                dst[out++] = (char)s[1];
                s += 2;
            } else {
                dst[out++] = ' ';
                s += 1;
            }
        } else if (b0 >= 0xE0 && b0 <= 0xEF) {
            uint8_t b1 = s[1];
            if (b1 == 0) break;
            int c1_ok = ((b1 & 0xC0) == 0x80) &&
                        !(b0 == 0xE0 && b1 < 0xA0) &&
                        !(b0 == 0xED && b1 >= 0xA0);
            if (c1_ok && s[2] == 0) break;
            if (c1_ok && (s[2] & 0xC0) == 0x80) {
                if (out + 3 > max_bytes) break;
                dst[out++] = (char)b0;
                dst[out++] = (char)b1;
                dst[out++] = (char)s[2];
                s += 3;
            } else {
                dst[out++] = ' ';
                s += 1;
            }
        } else if (b0 >= 0xF0 && b0 <= 0xF4) {
            uint8_t b1 = s[1];
            if (b1 == 0) break;
            int c1_ok = ((b1 & 0xC0) == 0x80) &&
                        !(b0 == 0xF0 && b1 < 0x90) &&
                        !(b0 == 0xF4 && b1 >= 0x90);
            if (c1_ok && s[2] == 0) break;
            int c2_ok = c1_ok && ((s[2] & 0xC0) == 0x80);
            if (c2_ok && s[3] == 0) break;
            if (c2_ok && (s[3] & 0xC0) == 0x80) {
                if (out + 4 > max_bytes) break;
                dst[out++] = (char)b0;
                dst[out++] = (char)b1;
                dst[out++] = (char)s[2];
                dst[out++] = (char)s[3];
                s += 4;
            } else {
                dst[out++] = ' ';
                s += 1;
            }
        } else {
            dst[out++] = ' ';
            s += 1;
        }
    }
    dst[out] = '\0';
    return out;
}

static int send_native(uint32_t id, const void *payload, unsigned plen, const char *what);

/* ---------- sending: GAL / Direct-GAL (0x4007) / Native (0x5002) ---------- */
static int send_msg(const uint8_t *buf, const char *what) {
    if (g_transport == TRANSPORT_NATIVE)
        return send_native(get32(buf), buf + 8, MSG_LEN - 8, what);
    int r = -1;
    if (g_transport == TRANSPORT_DIRECT_GAL) {
        void *h = McOpenSender("VS_CLUSTER_PROXY");
        if (!h) { logf_("McOpenSender VS_CLUSTER_PROXY failed (%s)", what); return -1; }
        r = McSend(h, "ProjectionManager", CMD_PROJ_GAL_NAV, MSG_LEN, buf);
        McClose(h);
    } else {
        void *h = McOpenSender("GAL Application");
        if (!h) { logf_("McOpenSender failed (%s)", what); return -1; }
        r = McSend(h, "GalManager", CMD_GAL_NAV, MSG_LEN, buf);
        McClose(h);
    }
    if (r || get32(buf) != 0x5009)
        logf_("sent %s via=%d type=0x%04x rc=%d", what, (int)g_transport, get32(buf), r);
    return r;
}

/* ---------- cluster projection arbitration: projection navigation status (cmd 0x4005) ----------
 * CClusterProxyServer::SendProjMdeNavigationRepeater (0x12b148) sends CAN TP 0xC0 frame 0xA8:
 * while CarPlay is active (DeviceType=0, active=1, sup=0x2000), clusters either show only
 * "Apple CarPlay" or lock out repeater arrows. Two override modes are supported while guiding:
 *   - PROJ_AA    : report Android Auto repeater capability (DeviceType=1, active=1, sup=0x0e3fa070);
 *   - PROJ_CLEAR : report inactive (16 zero bytes, clearing bit 7 of 0xA8) to release CarPlay lock.
 * When guidance ends, SYNC's exact live status is read (read-only) from MM_ProjectionService's
 * gClusterInfo+0x848 and restored, handling mid-guidance iPhone unplugs accurately. */
#include "ps_layout.h"
static int g_proj_aa = 0; static time_t g_proj_last = 0;
static int g_arrive_aa = 0; static time_t g_restore_at = 0;   /* CPNAV_ARRIVE_AA=1: test option */
static uint8_t g_cp_status[16]; static int g_have_cp = 0, g_cp_addr_ok = 0;
static time_t g_cp_try = 0; static int g_cp_quiet = 0;          /* log the first failure per trip only */

static int ps_read(uint8_t b[16]) {
    const char *pid = getenv("CPNAV_PS_PID");
    memset(b, 0, 16);
    if (!pid || !*pid) return -1;
    static int checked = 0;
    static uint32_t address;
    if (!checked) {
        address = ps_address();
        checked = 1;
        logf_("projection status address 0x%x (0 = unverified layout)", address);
    }
    if (!address) return -4;
    char path[64]; snprintf(path, sizeof path, "/proc/%s/as", pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -2;
    int ok = lseek(fd, (off_t)address, SEEK_SET) == (off_t)address && read(fd, b, 16) == 16;
    close(fd);
    return ok ? 0 : -3;
}
static int is_carplay_status(const uint8_t b[16]) {
    uint64_t sup; memcpy(&sup, b + 8, 8);
    return get32(b) == 0 && b[4] == 1 && sup == 0x2000ULL;   /* DeviceType 0 (CarPlay), active */
}
/* Called at the start of a trip and then every 5 s until it succeeds. */
static int check_carplay_status(void) {
    uint8_t b[16]; int r = ps_read(b);
    if (r == 0 && is_carplay_status(b)) {
        memcpy(g_cp_status, b, 16); g_cp_addr_ok = 1;
        logf_("SYNC CarPlay status read: b5=%d b6=%d", b[5], b[6]);
        return 1;
    }
    if (!g_cp_quiet) {
        if (r == -1) logf_("hybrid fix off: no projection service pid");
        else if (r) logf_("hybrid fix off for now: cannot read projection service (%d)", r);
        else logf_("hybrid fix off for now: status %02x%02x%02x%02x %02x %02x %02x is not CarPlay",
                   b[0], b[1], b[2], b[3], b[4], b[5], b[6]);
    }
    g_cp_quiet = 1;
    return 0;
}
static int send_status_4005(const uint8_t m[16], const char *what) {
    void *h = McOpenSender("VS_CLUSTER_PROXY");
    int r = h ? McSend(h, "ProjectionManager", 0x4005, 16, m) : -1;
    if (h) McClose(h);
    const char *steady = (g_proj_mode == PROJ_CLEAR) ? "clear-inactive" : "android-auto";
    if (r || strcmp(what, steady) || !g_proj_aa) logf_("projection nav status -> %s rc=%d", what, r);
    g_proj_last = time(NULL);
    return r;
}
static void proj_aa(void) {
    uint8_t m[16]; memset(m, 0, sizeof m);
    uint64_t sup = 0x0e3fa070ULL;
    put32(m, 1); m[4] = 1; m[5] = 1; memcpy(m + 8, &sup, 8);   /* Android Auto, active */
    if (!send_status_4005(m, "android-auto")) g_proj_aa = 1;
}
static void proj_clear(void) {
    uint8_t m[16]; memset(m, 0, sizeof m);                      /* active = 0: unlock CarPlay banner */
    if (!send_status_4005(m, "clear-inactive")) g_proj_aa = 1;
}
static void proj_override(void) {
    if (g_proj_mode == PROJ_OFF) return;
    if (g_proj_mode == PROJ_CLEAR) proj_clear();
    else proj_aa();
}
static void proj_restore(void) {
    if (!g_proj_aa) return;
    uint8_t b[16];
    int rc = -1;
    if (g_cp_addr_ok && ps_read(b) == 0) {
        char what[64];
        snprintf(what, sizeof what, "SYNC's current (type %u, active %u)", get32(b), b[4]);
        rc = send_status_4005(b, what);
    } else if (g_cp_addr_ok) {
        rc = send_status_4005(g_cp_status, "SYNC's CarPlay (saved copy)");
    }
    if (rc) g_restore_at = time(NULL) + 5;
    else { g_proj_aa = 0; g_restore_at = 0; }
}
static void proj_restore_due(void) {
    if (g_restore_at && time(NULL) >= g_restore_at) { g_restore_at = 0; proj_restore(); }
}
static void proj_keepalive(void) {
    if (g_restore_at || g_proj_mode == PROJ_OFF) return;
    if (g_proj_aa && time(NULL) - g_proj_last >= 5) proj_override();
}

/* ---------- sending: Ford nav's own path ----------
 * cmd 0x5002 straight to the cluster program (attached on NS_ANY_SRC). Message 0x1a88 bytes:
 * u32 id at +0, payload at +8. Used for 0x500f (distance/time to destination), 0x500b
 * (route status), and all guidance subcommands when --transport native is selected. */
#define NAV_LEN 0x1a88
static volatile sig_atomic_t g_alarm = 0;
static time_t g_native_pause_until = 0; static int g_native_timeouts = 0;
static void on_alarm(int sig) { (void)sig; g_alarm = 1; }
static int send_native(uint32_t id, const void *payload, unsigned plen, const char *what) {
    static uint8_t m[NAV_LEN];
    static int n_ok = 0;
    if (g_native_timeouts >= 3) return -1;
    if (g_native_pause_until && time(NULL) < g_native_pause_until) return -1;
    memset(m, 0, sizeof m);
    put32(m, id);
    if (plen > NAV_LEN - 8) plen = NAV_LEN - 8;
    memcpy(m + 8, payload, plen);
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = on_alarm; sigaction(SIGALRM, &sa, NULL);
    g_alarm = 0; alarm(2);
    void *h = McOpenSender("VS_CLUSTER_PROXY");
    int r = -1;
    if (h && !g_alarm) r = McSend(h, "CPNAV", 0x5002, NAV_LEN, m);
    alarm(0);
    if (h) McClose(h);
    if (!h || r || g_alarm) {
        if (g_alarm) g_native_timeouts++;
        g_native_pause_until = time(NULL) + 60;
        logf_("native path paused (%s): open=%s rc=%d timeout=%d%s", what, h ? "ok" : "fail", r, (int)g_alarm,
              g_native_timeouts >= 3 ? " - off until restart" : " - retry in 60 s");
        return -1;
    }
    g_native_pause_until = 0;
    if (n_ok++ % 30 == 0 || (g_transport == TRANSPORT_NATIVE && id != 0x5009 && id != 0x500f))
        logf_("sent %s native id=0x%x rc=%d", what, id, r);
    return 0;
}
static void send_dist_to_dest(uint32_t secs, uint64_t dist_m) {
    uint8_t p[16]; memset(p, 0, sizeof p);
    memcpy(p, &secs, 4); memcpy(p + 8, &dist_m, 8);
    send_native(0x500f, p, sizeof p, "dist-to-dest");
}
static void send_route_ended_native(void) {
    if (g_transport == TRANSPORT_NATIVE) return; /* send_status(0) already emits 0x5002/0x500b(0) */
    /* Ford nav ends a route with ActiveStatus 0 on its own path ("Nav Active route status: 0") */
    uint8_t p[8]; memset(p, 0, sizeof p);
    send_native(0x500b, p, sizeof p, "route-status 0");
}

/* ---------- cluster guidance messages ---------- */
static int send_status(int active) {
    uint8_t m[MSG_LEN]; memset(m, 0, sizeof m);
    put32(m, 0x500B);
    m[8] = active ? 1 : 0;               /* 1 active, 0 inactive (the cluster treats any non-zero as active) */
    int rc = send_msg(m, active ? "status ACTIVE" : "status INACTIVE");
    if (active && rc) return rc;
    if (active) {
        /* check SYNC's status afresh for every trip */
        g_restore_at = 0; g_cp_quiet = 0; g_cp_try = time(NULL);
        if (g_proj_mode != PROJ_OFF) {
            g_have_cp = check_carplay_status();
            if (g_have_cp) proj_override();
        } else {
            g_have_cp = 0;
        }
    } else if (g_proj_aa) {
        if (g_arrive_aa) g_restore_at = time(NULL) + 5;
        else proj_restore();
    }
    return rc;
}

static int send_road(const char *road) {
    uint8_t m[MSG_LEN]; memset(m, 0, sizeof m);
    put32(m, 0x500A);
    utf8_clean_copy((char *)m + 8, CLUSTER_UTF8_MAX, road ? road : "");
    return send_msg(m, "road");
}

/* 0x5007 destination info. Ford nav sends it once, on arrival: name at +8 (char[256]),
 * +0x100 total distance travelled (m), +0x104 total time (s).
 * (0x5008, current street, is never sent: Ford nav always sends it blank, and a non-empty one
 * makes the cluster pop up the text.) */
static void send_dest(const char *name, uint32_t dist_m, uint32_t secs) {
    uint8_t m[MSG_LEN]; memset(m, 0, sizeof m);
    put32(m, 0x5007);
    utf8_clean_copy((char *)m + 8, CLUSTER_UTF8_MAX, name ? name : "");
    memcpy(m + 8 + 0x100, &dist_m, 4);
    memcpy(m + 8 + 0x104, &secs, 4);
    send_msg(m, "destination");
}

typedef struct {
    uint8_t  seg;       /* +0x14: 1 normal, 2 ramp/fork */
    uint8_t  dir;       /* +0x15: direction byte (CCW angle * 256/360) */
    uint32_t code;      /* +0x18: Ford maneuver element */
    uint8_t  exitb;     /* +0x1c: exit direction for ramps/forks */
    uint8_t  kind;      /* +0x1d: 10 ramp, 9 fork */
    uint32_t side;      /* +0x24: 0 right-hand traffic, 1 left-hand traffic */
} sym_t;

/* Close-up (centre) view: Ford nav switches about 30 s before the turn (400 m in town,
 * ~700 m on faster roads). g_speed is estimated from the falling distance; the switch is
 * latched per maneuver so it doesn't flicker if you slow down. */
static double g_speed = 0; static int g_approach = 0;
static uint64_t approach_dist(void) {
    double d = g_speed * 30.0;
    if (d < 400) d = 400;
    if (d > 1000) d = 1000;
    return (uint64_t)d;
}
static int send_symbol(const sym_t *s, uint64_t dist_m, int gunit, double disp, int report) {
    proj_keepalive();
    uint8_t m[MSG_LEN]; memset(m, 0, sizeof m);
    put32(m, 0x5009);
    memcpy(m + 0x08, &dist_m, 8);
    m[0x14] = s->seg; m[0x15] = s->dir;
    memcpy(m + 0x18, &s->code, 4);
    m[0x1c] = s->exitb; m[0x1d] = s->kind;
    memcpy(m + 0x24, &s->side, 4);
    /* units, replicating MM_GalService's conversion */
    long e3 = (long)(disp * 1000.0 + 0.5);
    uint8_t ucode; uint16_t val;
    if (gunit == 6 || gunit == 7) { ucode = 7; val = (uint16_t)(e3 / 5000); if (gunit == 7) val = (uint16_t)(val * 3); }
    else if (gunit == 4 || gunit == 5) { ucode = 3; val = (uint16_t)(e3 / 100); }
    else if (gunit == 2 || gunit == 3) { ucode = 1; val = (uint16_t)(e3 / 100); }
    else {
        if (dist_m < approach_dist()) g_approach = 1;
        ucode = g_approach ? 4 : 5;                 /* Ford nav: 4 = close-up (centre view + name) */
        val = (uint16_t)(e3 / 5000);
    }
    m[0x28] = gunit > 3; m[0x29] = ucode; memcpy(m + 0x2a, &val, 2);
    int rc = send_msg(m, "symbol");
    if (report || rc)
        logf_("symbol t=%.3f code=%u dir=0x%02x side=%u dist=%llum unit=%d disp=%.3f view=%u rc=%d",
              now_s(), s->code, s->dir, s->side, (unsigned long long)dist_m, gunit, disp, ucode, rc);
    return rc;
}

/* ---------- CarPlay maneuver (Baidu / AMap / Apple) -> Ford symbol ---------- */
static uint8_t roundabout_dir(int a, int lht) {   /* Apple: +90 = right; Ford byte: CCW */
    int ccw = -(a % 360); if (ccw < 0) ccw += 360;
    int step = ((ccw + 22) / 45) % 8;              /* Ford cluster accepts 45-degree steps */
    if (step == 4)
        step = ccw > 180 ? 5 : ccw < 180 ? 3 : (lht ? 5 : 3);
    return (uint8_t)(step << 5);
}

/* Extract optional directional hint from Chinese ManeuverDescription when an app
 * omits JunctionElementExitAngle on roundabout maneuvers (CP28..46). */
static int desc_roundabout_angle(const char *desc, int *out_angle) {
    if (!desc || !*desc) return 0;
    if (strstr(desc, "\xe6\x8e\x89\xe5\xa4\xb4") || strstr(desc, "\xe8\xb0\x83\xe5\xa4\xb4")) { *out_angle = 180; return 1; } /* 掉头 / 调头 */
    if (strstr(desc, "\xe5\xb7\xa6\xe5\x90\x8e")) { *out_angle = -135; return 1; } /* 左后 */
    if (strstr(desc, "\xe5\x8f\xb3\xe5\x90\x8e")) { *out_angle = 135;  return 1; } /* 右后 */
    if (strstr(desc, "\xe5\xb7\xa6\xe5\x89\x8d")) { *out_angle = -45;  return 1; } /* 左前 */
    if (strstr(desc, "\xe5\x8f\xb3\xe5\x89\x8d")) { *out_angle = 45;   return 1; } /* 右前 */
    if (strstr(desc, "\xe5\xb7\xa6"))             { *out_angle = -90;  return 1; } /* 左 */
    if (strstr(desc, "\xe5\x8f\xb3"))             { *out_angle = 90;   return 1; } /* 右 */
    if (strstr(desc, "\xe7\x9b\xb4\xe8\xa1\x8c") || strstr(desc, "\xe7\x9b\xb4\xe8\xb5\xb0")) { *out_angle = 0; return 1; }   /* 直行 / 直走 */
    return 0;
}

static uint8_t roundabout_no_angle_dir(int t, int lht, const char *desc) {
    if (g_nav_profile == NAV_PROFILE_APPLE) return 0;
    int hint = 0;
    if (desc_roundabout_angle(desc, &hint)) return roundabout_dir(hint, lht);
    if (g_nav_profile == NAV_PROFILE_AMAP) {
        /* AMap 17.x: CP28=left (-90), CP29=generic departure, CP30=right (+90) */
        if (t == 28) return roundabout_dir(-90, lht);
        if (t == 29) return lht ? 0xE0 : 0x20;
        if (t == 30) return roundabout_dir(90, lht);
        return 0;
    }
    /* NAV_PROFILE_BAIDU and NAV_PROFILE_AUTO (Baidu Maps primary):
     * Baidu 22.x maps Ring_Right* -> CP28 (+90), Forward -> CP29 (0),
     * Forward-Left -> CP30 (-45), Left -> CP31 (-90), Back-Left -> CP32 (-135). */
    switch (t) {
    case 28: return roundabout_dir(90, lht);
    case 29: return roundabout_dir(0, lht);
    case 30: return roundabout_dir(-45, lht);
    case 31: return roundabout_dir(-90, lht);
    case 32: return roundabout_dir(-135, lht);
    default: return 0;
    }
}

static sym_t map_maneuver_ex(int t, int lht, int exit_angle, int have_angle, const char *desc) {
    sym_t s = {1, 0, 0, 0, 0, (uint32_t)(lht ? 1 : 0)};
    switch (t) {
    case 1: case 20: s.code = 6; s.dir = 0x40; break;            /* left */
    case 2: case 21: s.code = 2; s.dir = 0xC0; break;            /* right */
    case 47: s.code = 5; s.dir = 0x60; break;                    /* sharp left */
    case 48: s.code = 3; s.dir = 0xA0; break;                    /* sharp right */
    case 49: s.code = 7; s.dir = 0x20; break;                    /* slight left */
    case 50: s.code = 1; s.dir = 0xF0; break;                    /* slight right */
    case 4: case 18: case 26: s.code = 4; s.dir = 0xFF; break;   /* U-turn */
    case 6: s.code = 20; break;                                  /* enter roundabout */
    case 7: s.code = 20; s.dir = lht ? 0xE0 : 0x20; break;       /* exit roundabout */
    case 19: s.code = 20; s.dir = roundabout_dir(180, lht); break; /* U-turn at roundabout */
    case 8: case 9: case 22: case 23: {                          /* ramps */
        int left = (t == 22) || ((t == 8 || t == 9) && lht);
        s.seg = 2; s.kind = 10; s.code = left ? 12 : 13; s.exitb = left ? 0x20 : 0xE0; break; }
    case 13: case 52: s.seg = 2; s.kind = 9; s.code = 26; s.exitb = 0x40; break; /* keep left */
    case 14: case 53: s.seg = 2; s.kind = 9; s.code = 27; s.exitb = 0xC0; break; /* keep right */
    case 24: s.code = 17; s.dir = 0x40; break;                   /* arrive, left */
    case 25: s.code = 18; s.dir = 0xC0; break;                   /* arrive, right */
    case 10: case 12: case 27: s.code = 19; break;               /* arrive */
    default:
        if (t >= 28 && t <= 46) {                                /* roundabout exit N */
            s.code = 20;
            s.dir = have_angle ? roundabout_dir(exit_angle, lht) : roundabout_no_angle_dir(t, lht, desc);
        } else s.code = 0;                                       /* straight / follow road */
    }
    return s;
}
static sym_t map_maneuver(int t, int lht, int exit_angle, int have_angle) {
    return map_maneuver_ex(t, lht, exit_angle, have_angle, NULL);
}
static int is_arrive_type(int t) { return t == 10 || t == 12 || t == 24 || t == 25 || t == 27; }

/* ---------- PPS helpers ---------- */
#define MAXKV 40
#define MAXVAL 256
typedef struct { char k[48]; char v[MAXVAL]; } kv_t;
typedef struct { int n; kv_t kv[MAXKV]; } obj_t;

static const char *obj_get(const obj_t *o, const char *k) {
    for (int i = 0; i < o->n; i++) if (!strcmp(o->kv[i].k, k)) return o->kv[i].v;
    return NULL;
}
static void obj_set(obj_t *o, const char *k, const char *v) {
    for (int i = 0; i < o->n; i++) if (!strcmp(o->kv[i].k, k)) { snprintf(o->kv[i].v, sizeof o->kv[i].v, "%s", v); return; }
    if (o->n < MAXKV) { snprintf(o->kv[o->n].k, sizeof o->kv[o->n].k, "%s", k); snprintf(o->kv[o->n].v, sizeof o->kv[o->n].v, "%s", v); o->n++; }
}
static void obj_del(obj_t *o, const char *k) {
    for (int i = 0; i < o->n; i++) if (!strcmp(o->kv[i].k, k)) { o->kv[i] = o->kv[--o->n]; return; }
}
/* Apply PPS text ("@obj\nkey:enc:value\n-key\n...") onto o. Both threads call this, so it
 * splits lines itself (strtok keeps hidden state and isn't safe across threads).
 * Returns the number of attributes set or deleted, or -1 if the text says the whole object
 * was deleted ("-@obj", sent to delta readers). */
static int obj_apply(obj_t *o, char *txt) {
    int changes = 0;
    char *line = txt;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        if (line[0] == '-' && line[1] == '@') return -1;
        if (line[0] == '-') { obj_del(o, line + 1); changes++; }
        else if (line[0] != '@' && line[0] != '[' && line[0] != 0) {
            char *c1 = strchr(line, ':');
            char *c2 = c1 ? strchr(c1 + 1, ':') : NULL;
            if (c2) { *c1 = 0; obj_set(o, line, c2 + 1); changes++; }
        }
        line = nl ? nl + 1 : NULL;
    }
    return changes;
}
static int read_obj(const char *path, obj_t *o) {
    int fd = open(path, O_RDONLY); if (fd < 0) return -1;
    char buf[4096]; int n = read(fd, buf, sizeof buf - 1); close(fd);
    if (n <= 0) return -1;
    buf[n] = 0;
    if (g_ppsdump) dump_pps_guid_if_changed(buf);
    o->n = 0; obj_apply(o, buf); return 0;
}
static int geti(const obj_t *o, const char *k, int def) { const char *v = obj_get(o, k); return v ? atoi(v) : def; }
/* Display strings may use a decimal comma ("1,3") depending on the iPhone's region. */
static double getdisp(const char *s) {
    char t[32]; snprintf(t, sizeof t, "%s", s);
    for (char *p = t; *p; p++) if (*p == ',') *p = '.';
    return atof(t);
}
/* JaNeinHub, issue #3: on 21194 and 23188 the list prints only the
 * first decimal digit of each uint16 index. The individual Index is intact.
 * Validate the entire list. A multi-digit token rules out that formatter. */
static int number(const char **pp) {
    const char *p = *pp;
    while (*p == ' ') p++;
    if (*p < '0' || *p > '9') return -1;
    int n = 0;
    do {
        n = n * 10 + *p++ - '0';
        if (n > 65535) return -1;
    } while (*p >= '0' && *p <= '9');
    while (*p == ' ') p++;
    *pp = p;
    return n;
}
static int index_attr(const obj_t *o, const char *key) {
    const char *p = obj_get(o, key);
    if (!p) return -1;
    int n = number(&p);
    return *p ? -1 : n;
}
#define AMBIGUOUS (-2)
static int current_index(const obj_t *g, int *minimum) {
    const char *p = obj_get(g, "RouteGuidanceManeuverCurrentList");
    int count = index_attr(g, "RouteGuidanceManeuverCount");
    int first = -1, full = 0;
    if (!p) return -1;
    while (*p == ' ') p++;
    if (*p++ != '[') return -1;
    for (;;) {
        int n = number(&p);
        if (n < 0 || (count >= 0 && n >= count)) return -1;
        if (first < 0) first = n;
        if (n >= 10) full = 1;
        if (*p != ',') break;
        p++;
    }
    if (*p++ != ']') return -1;
    while (*p == ' ') p++;
    if (*p) return -1;
    if (full || !first) {
        *minimum = first;
        return first;
    }
    /* A missing object isn't evidence against an index. Intersect all prefix
     * ranges with the remaining route, even across ring wrap and skipped turns.
     * Don't assume consecutive list entries, five cached ahead, or a GPS jump. */
    int limit = count < 0 ? 65536 : count, candidate = -1;
    for (int scale = 1; first * scale < limit; scale *= 10) {
        int lo = first * scale, hi = lo + scale;
        if (lo < *minimum) lo = *minimum;
        if (hi > limit) hi = limit;
        if (lo >= hi) continue;
        if (candidate >= 0) return AMBIGUOUS;
        candidate = *minimum = lo;
        if (hi - lo > 1) return AMBIGUOUS;
    }
    return candidate;
}

/* ---------- long routes: follow the current turn (JaNeinHub, issue #3) ----------
 * The truncated list alone cannot tell turn 12 from turn 15. So the bridge
 * follows the route itself: it keeps a range lo..hi of turns the car can be
 * on, moves it forward when a turn is passed and uses the list's digits only
 * to check and narrow it. Guidance is shown only when exactly one turn is
 * left and every list entry agrees with it. Anything uncertain widens the
 * range, so the bridge withholds guidance rather than guess.
 *
 * Signals that a turn may have been passed:
 *   JUMP  distance to the next turn rose by TRK_JUMP m or more from within
 *         TRK_SHORT m of the turn
 *   RISE  a smaller rise (over TRK_JITTER m) from within TRK_NEAR m
 *   NEW   Apple sent a turn with a higher Index than before (it keeps a few
 *         turns ahead; the number ahead is not relied on)
 *   STATE ManeuverState went from prepare/execute (2/3) back to continue (0)
 *   LIST  the list's text changed
 *   GAP   DistanceRemaining minus DistanceToNextManeuver (the length of the
 *         route beyond the next turn) shrank by about the new distance to
 *         the next turn. It stays put when GPS jitter moves both distances,
 *         so it also catches a turn passed with no jump (two turns close
 *         together) and tells a real jump from a jittery one.
 * An update in which both distances moved by the same amount is GPS or car
 * movement along the route, not a turn: a rise then is not a JUMP or RISE.
 * GAP and that check are used only while DistanceRemaining has been seen to
 * follow the route closely (TRK_REM_GOOD).
 * One signal alone only widens the range ("possible turn"). A distance
 * signal plus NEW, STATE, LIST or GAP, or two of those four, within
 * TRK_WINDOW seconds moves it forward. A JUMP that falls straight back is GPS jitter and is
 * undone. Once Apple has sent the route's last turn (no more NEW to come),
 * a JUMP whose distance then keeps falling at a driving pace is enough. */
#define TRK_SHORT 150
#define TRK_JUMP 50
#define TRK_NEAR 60
#define TRK_JITTER 15
#define TRK_WINDOW 6.0
#define TRK_SETTLE 3.0
#define TRK_RACE 0.15
#define TRK_AHEAD 3   /* how far ahead of the tracked turns the list may move */
/* DistanceRemaining is only used once it has tracked DistanceToNextManeuver
 * to within 3 m for this many updates away from turns (it may be rounded,
 * late or missing on some phones or firmware). Kept across routes. */
#define TRK_REM_GOOD 10
static int g_rem_good;
enum { SIG_JUMP = 1, SIG_RISE = 2, SIG_NEW = 4, SIG_STATE = 8, SIG_LIST = 16, SIG_GAP = 32 };
typedef struct {
    int on, lo, hi;               /* the current turn is one of lo..hi */
    int pend, pa, pb, defer;      /* unconfirmed signals; range before them; not widened yet */
    double pend_t; int pend_d0, pend_dprev;
    int credit; double credit_t;  /* a pass moved without NEW may absorb a late one */
    int last_d, last_rem, high, phase, quiet, calm;
    char list[64];
    double start;
} trk_t;
static trk_t g_trk;
static void trk_reset(trk_t *t) {
    memset(t, 0, sizeof *t);
    t->last_d = t->last_rem = t->high = t->phase = -1;
    t->start = -1;
}
static int lead_digit(int x) { while (x >= 10) x /= 10; return x; }
static const char *sig_names(int s) {
    static char b[48];
    snprintf(b, sizeof b, "%s%s%s%s%s%s", s & SIG_JUMP ? "+jump" : "", s & SIG_RISE ? "+rise" : "",
             s & SIG_NEW ? "+new turn" : "", s & SIG_STATE ? "+state" : "", s & SIG_LIST ? "+list" : "",
             s & SIG_GAP ? "+gap" : "");
    return b + (*b == '+');
}
static void trk_commit(trk_t *t, double now, const char *why) {
    if (t->lo < t->pa + 1) t->lo = t->pa + 1;
    if (t->hi < t->pb + 1) t->hi = t->pb + 1;   /* the list may have ruled out a pass not yet made */
    if (!(t->pend & SIG_NEW)) { t->credit = 1; t->credit_t = now; }
    logf_("tracker t=%.3f: turn passed (%s), turn %d..%d", now, why, t->lo, t->hi);
    t->pend = 0; t->defer = 0;
}
static void trk_drop(trk_t *t, double now, const char *why) {
    if (t->defer && t->hi < t->pb + 1) t->hi = t->pb + 1;
    t->defer = 0;
    logf_("tracker t=%.3f: %s (%s), turn %d..%d", now, why, sig_names(t->pend), t->lo, t->hi);
    t->pend = 0;
}
static void trk_signal(trk_t *t, int s, double now, int d, int dprev, int defer) {
    const int dist = SIG_JUMP | SIG_RISE;
    if (s == SIG_NEW && t->credit && now - t->credit_t <= TRK_WINDOW) { t->credit = 0; return; }
    if ((s & SIG_NEW) && t->credit) t->credit = 0;
    if (t->pend && ((t->pend & s) || ((s & dist) && (t->pend & dist))))
        trk_drop(t, now, "two possible turns, range stays wide");
    if (!t->pend) {
        t->pa = t->lo; t->pb = t->hi; t->pend_t = now;
        t->defer = defer;
        if (!defer) t->hi++;
    } else if (t->defer) { t->defer = 0; if (t->hi < t->pb + 1) t->hi = t->pb + 1; }
    t->pend |= s;
    if (s & dist) { t->pend_d0 = d; t->pend_dprev = dprev; }
    int p = t->pend, other = p & (SIG_NEW | SIG_STATE | SIG_LIST | SIG_GAP);
    if (((p & dist) && other) || (other & (other - 1)))
        trk_commit(t, now, sig_names(p));
    else
        logf_("tracker t=%.3f: possible turn (%s, distance %d -> %d), turn %d..%d", now, sig_names(p),
              dprev, d, t->lo, t->hi);
}
static int list_digits(const obj_t *g, int *v, int max) {
    const char *p = obj_get(g, "RouteGuidanceManeuverCurrentList");
    int n = 0;
    if (!p) return -1;
    while (*p == ' ') p++;
    if (*p++ != '[') return -1;
    for (;;) {
        int x = number(&p);
        if (x < 0 || n >= max) return -1;
        v[n++] = x;
        if (*p != ',') break;
        p++;
    }
    return *p == ']' ? n : -1;
}
/* Called on every guidance poll while guidance is wanted. exact is
 * current_index's answer; the tracker's own answer is used only when that is
 * AMBIGUOUS and the route has more than ten turns. */
static int trk_step(trk_t *t, const obj_t *g, int exact, int minimum, int count, int high, int fresh, double now) {
    int d = geti(g, "DistanceToNextManeuver", -1), phase = geti(g, "ManeuverState", -1);
    int rem = geti(g, "DistanceRemaining", -1), rprev = t->last_rem;
    int dprev = t->last_d, moved = d >= 0 && d != t->last_d, news = 0, sig = 0;
    int top = count > 0 ? count - 1 : 65535, last_sent = count > 0 && t->high >= count - 1;
    if (t->start < 0) t->start = now;
    if (high > t->high) {
        if (t->high >= 0 && now - t->start >= TRK_SETTLE) news = high - t->high;
        t->high = high;
    }
    if (moved || rem != t->last_rem) { t->last_d = d; t->last_rem = rem; }
    if (t->credit && now - t->credit_t > TRK_WINDOW) t->credit = 0;
    /* Both distances moved together: the car (or its GPS position) moved
     * along the route, and no turn was passed in this update. */
    int shrink = moved && dprev >= 0 && rem >= 0 && rprev >= 0 ? (rprev - dprev) - (rem - d) : 99999;
    if (shrink != 99999 && dprev > TRK_SHORT) {
        if (shrink >= -3 && shrink <= 3) {
            if (++g_rem_good == TRK_REM_GOOD) logf_("tracker t=%.3f: DistanceRemaining follows the route, used for checks", now);
            if (g_rem_good > 1000) g_rem_good = 1000;
        }
        else {
            if (g_rem_good >= TRK_REM_GOOD) logf_("tracker t=%.3f: DistanceRemaining no longer follows the route, not used", now);
            g_rem_good = 0;
        }
    }
    int reliable = g_rem_good >= TRK_REM_GOOD;
    int quiet = reliable && rem != rprev && shrink >= -3 && shrink <= 3;
    /* a lone JUMP: undo it if the distance falls back, accept it if Apple has
     * no more turns to send and the distance keeps falling at a driving pace */
    if (t->pend == SIG_JUMP && moved) {
        double fall = (double)t->pend_d0 - d, limit = 70.0 * (now - t->pend_t) + 30.0;
        if (d <= t->pend_dprev + TRK_JITTER) {
            if (t->hi > t->pb && t->lo <= t->pb) t->hi = t->pb;
            trk_drop(t, now, "distance fell back, GPS jitter");
        } else if (fall > limit) trk_drop(t, now, "distance fell too fast, range stays wide");
        else if (last_sent && fall > 0 && d >= t->pend_dprev + TRK_JUMP) trk_commit(t, now, "jump, distance kept falling");
        else if (d > t->pend_d0) t->pend_d0 = d;
    }
    if (t->pend && now - t->pend_t > TRK_WINDOW) trk_drop(t, now, "unconfirmed, range stays wide");
    /* everything seen in this poll is one event */
    if (moved && dprev >= 0 && d > dprev && !quiet) {
        if (dprev <= TRK_SHORT && d - dprev >= TRK_JUMP) sig |= SIG_JUMP;
        else if (dprev <= TRK_NEAR && d - dprev > TRK_JITTER) sig |= SIG_RISE;
    }
    if (reliable && dprev <= TRK_SHORT && shrink != 99999 && shrink >= 8 && shrink - d <= 80 && d - shrink <= 80)
        sig |= SIG_GAP;
    if (phase != t->phase) {
        if (phase == 0 && (t->phase == 2 || t->phase == 3)) sig |= SIG_STATE;
        t->phase = phase;
    }
    {
        const char *l = obj_get(g, "RouteGuidanceManeuverCurrentList");
        if (l && strncmp(l, t->list, sizeof t->list - 1)) {
            if (t->list[0]) sig |= SIG_LIST;
            snprintf(t->list, sizeof t->list, "%s", l);
        }
    }
    /* A new turn, state or list change without a distance signal can still
     * pair with the pass in a later distance update (the two PPS objects race,
     * and Apple may send the turn a little early). An update that shows
     * neither a pass nor both distances moving together means that turn was
     * passed unseen: keep the range wide. */
    if (t->pend && !(t->pend & (SIG_JUMP | SIG_RISE)) && moved && !quiet && !(sig & (SIG_JUMP | SIG_RISE | SIG_GAP)))
        trk_drop(t, now, "turn passed without a distance jump, range stays wide");
    /* Without a usable DistanceRemaining, only a near-simultaneous jump may
     * pair with an earlier new turn, state or list change. */
    if (t->pend && !(t->pend & (SIG_JUMP | SIG_RISE)) && (sig & (SIG_JUMP | SIG_RISE)) && !reliable &&
        now - t->pend_t > TRK_RACE)
        trk_drop(t, now, "too long before the jump, range stays wide");
    if (news > 0) { sig |= SIG_NEW; news--; }
    /* A new turn alone, between two updates, when the last update showed
     * both distances moving together: Apple is announcing the next pass. The
     * turn on screen is still Apple's current one until the next update, so
     * the range is widened only if that update doesn't show the pass. */
    if (moved) t->calm = quiet;
    int defer = sig == SIG_NEW && !moved && reliable && t->calm;
    if (sig) trk_signal(t, sig, now, d, dprev, defer);
    for (; news > 0; news--) {               /* more new turns than one pass explains */
        t->hi++;
        logf_("tracker t=%.3f: extra new turn, turn %d..%d", now, t->lo, t->hi);
    }
    if (t->pend && !(t->pend & (SIG_JUMP | SIG_RISE)) && moved && !quiet)
        trk_drop(t, now, "turn passed without a distance jump, range stays wide");
    if (exact >= 0) {
        if (t->on && (exact < t->lo || exact > t->hi) && count > 10)
            logf_("tracker t=%.3f: list says turn %d, tracker had %d..%d", now, exact, t->lo, t->hi);
        t->on = 1; t->lo = t->hi = exact; t->pend = t->defer = 0; t->quiet = 0;
        return exact;
    }
    if (exact != AMBIGUOUS || count <= 10) return exact;   /* short routes: unchanged */
    int v[8], n = list_digits(g, v, 8);
    if (n <= 0) return AMBIGUOUS;
    /* The current turn is one Apple has already sent (it sends turns ahead;
     * one extra allows for a turn that arrives just after its pass). */
    int cap = top;
    if (high >= 0 && high + 1 < cap) cap = high + 1;
    if (!t->on) {
        /* On a route that has just begun (route_fresh) the car is near its
         * start, not anywhere on it: count from the first possible turn. */
        t->on = 1; t->lo = minimum; t->hi = fresh ? minimum : cap; t->pend = t->defer = 0;
        if (fresh) logf_("tracker t=%.3f: new route, counting from turn %d", now, minimum);
    }
    {
        int olo = t->lo, ohi = t->hi;
        if (t->lo < minimum) t->lo = minimum;
        if (t->hi > cap) t->hi = cap;
        while (t->lo <= t->hi && lead_digit(t->lo) != v[0]) t->lo++;
        while (t->hi >= t->lo && lead_digit(t->hi) != v[0]) t->hi--;
        if (t->lo > t->hi) {
            /* The list has moved past the tracked turns (Apple's list can run a
             * turn ahead of its distance). Take the one turn with that digit
             * within TRK_AHEAD turns ahead; if there is none or more than one,
             * start again over every turn Apple has sent. */
            int a = olo < minimum ? minimum : olo, b = ohi + TRK_AHEAD, hit = -1, hits = 0;
            if (b > cap) b = cap;
            for (int k = a; k <= b; k++) if (lead_digit(k) == v[0]) { hit = k; hits++; }
            if (hits == 1) {
                t->lo = t->hi = hit;
                logf_("tracker t=%.3f: list %s moved ahead to turn %d", now,
                      obj_get(g, "RouteGuidanceManeuverCurrentList"), hit);
            } else {
                logf_("tracker t=%.3f: list %s rules out every tracked turn, starting again",
                      now, obj_get(g, "RouteGuidanceManeuverCurrentList"));
                t->lo = minimum; t->hi = cap;
                while (t->lo <= t->hi && lead_digit(t->lo) != v[0]) t->lo++;
                while (t->hi >= t->lo && lead_digit(t->hi) != v[0]) t->hi--;
            }
            t->pend = t->defer = 0; t->credit = 0;
            if (t->lo > t->hi) { t->lo = minimum; t->hi = cap; return AMBIGUOUS; }
        }
    }
    if (t->pend && t->lo > t->pa) {         /* the list already shows the turn was passed */
        if (!(t->pend & SIG_NEW)) { t->credit = 1; t->credit_t = now; }
        t->pend = t->defer = 0;
    }
    if (t->lo != t->hi) return AMBIGUOUS;
    for (int j = 1; j < n; j++) {
        if (t->lo + j > top || lead_digit(t->lo + j) != v[j]) {
            if (!t->quiet) logf_("tracker t=%.3f: list %s disagrees with turn %d, withheld", now,
                                 obj_get(g, "RouteGuidanceManeuverCurrentList"), t->lo);
            t->quiet = 1;
            return AMBIGUOUS;
        }
    }
    t->quiet = 0;
    return t->lo;
}

/* Maneuver cache filled by a PPS delta subscriber thread. Apple numbers the maneuvers of a
 * route from 0 and sends a few ahead; long routes can have hundreds, so this is a ring keyed
 * by index (each entry remembers its full index). */
#define MAXMAN 128
typedef struct {
    int valid; int idx; int type; int side; int angle; int have_angle; int jtype;
    char road[MAXVAL]; char desc[MAXVAL];
    uint64_t serial; double at;
} man_t;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static man_t g_man[MAXMAN];
/* Receipt order (serial) and monotonic receipt time of every maneuver. Entries
 * with serial <= g_route_reset belong to an earlier route. */
static uint64_t g_serial, g_route_reset;
/* The latest turn 0 to arrive, and the reroute watch: for KEEP_S after a
 * route change that kept older turns, the first turn 0 to arrive marks the
 * start of the new route and drops everything that came before it. */
static uint64_t g_zero_serial; static double g_zero_at = -1e9, g_watch_until = -1e9;
#define KEEP_S 5.0
static uint64_t snapshot(void) {
    pthread_mutex_lock(&g_mu);
    uint64_t serial = g_serial;
    pthread_mutex_unlock(&g_mu);
    return serial;
}
static void route_changed_at(const char *why, uint64_t serial) {
    pthread_mutex_lock(&g_mu);
    if (serial > g_route_reset) g_route_reset = serial;
    g_watch_until = -1e9;
    pthread_mutex_unlock(&g_mu);
    logf_("route changed (%s) t=%.3f: maneuvers through #%llu dropped", why, now_s(), (unsigned long long)serial);
}
/* Reroute cut-off. A turn that arrives shortly before the guidance object
 * shows the new count or destination belongs to the new route, and Apple
 * does not send it again. So keep what arrived in the last KEEP_S seconds,
 * as v1.1.3 did, with two guards against the old route's turn at the same
 * index coming back:
 *  1. Apple numbers a new route from 0. A turn 0 that arrived in that
 *     window after the old route had moved past its own turn 0, after an
 *     earlier change of the same reroute, or since the previous poll (the
 *     1.1.4-dev rule) starts the new route: drop everything that arrived
 *     before it. Any other turn 0 from before the change may be the old
 *     route's own and is dropped.
 *     (One reroute can show recalculating first, then a new count: a turn 0
 *     that arrived after the first of those, with the same destination,
 *     counts as the new route's.)
 *  2. If no turn 0 was in the window, the first turn 0 that arrives in the
 *     next KEEP_S seconds drops everything that arrived before it. */
static void route_changed_recent(const char *why, double last_change, int same_trip,
                                 uint64_t progressed, uint64_t previous) {
    double now = now_s();
    int marker = 0;
    pthread_mutex_lock(&g_mu);
    uint64_t cut = g_route_reset;
    for (int i = 0; i < MAXMAN; i++)
        if (g_man[i].serial > cut && g_man[i].at < now - KEEP_S) cut = g_man[i].serial;
    int recent = same_trip && now - last_change < KEEP_S;
    if (g_zero_serial > cut && g_zero_at >= now - KEEP_S) {
        if (g_zero_serial > progressed || g_zero_serial > previous || (recent && g_zero_at >= last_change)) {
            cut = g_zero_serial - 1; marker = 1;
        }
        else if (g_man[0].serial == g_zero_serial) g_man[0].valid = 0;
    }
    g_route_reset = cut;
    g_watch_until = marker ? -1e9 : now + KEEP_S;
    pthread_mutex_unlock(&g_mu);
    logf_("route changed (%s) t=%.3f: kept maneuvers after #%llu%s", why, now, (unsigned long long)cut,
          marker ? " (from the new route's turn 0)" : "");
}
/* A route count that conflicts with even one live cache entry cannot
 * safely rule out longer prefixes. Don't let a stale count select turn 1. */
static int man_lookup(int idx, int count, man_t *out) {
    int ok = 0;
    if (idx < 0) return 0;
    pthread_mutex_lock(&g_mu);
    if (idx > 0 && idx < 10 && count > 0) {
        for (int i = 0; i < MAXMAN; i++) {
            if (g_man[i].serial > g_route_reset && g_man[i].idx >= count) {
                pthread_mutex_unlock(&g_mu);
                return -1;
            }
        }
    }
    const man_t *e = &g_man[idx % MAXMAN];
    if (e->valid && e->idx == idx && e->serial > g_route_reset) { *out = *e; ok = 1; }
    pthread_mutex_unlock(&g_mu);
    return ok;
}
/* Has the current route only just begun? Apple numbers every route from 0 and
 * sends turn 0 when it starts; a turn 0 that arrived after the last route
 * cut-off, less than FRESH_S seconds ago, marks the start. (The reroute guard
 * may have set that turn 0 aside as possibly the old route's: it still dates
 * the start.) */
#define FRESH_S 30.0
static int route_fresh(void) {
    pthread_mutex_lock(&g_mu);
    int fresh = g_zero_serial > g_route_reset && now_s() - g_zero_at < FRESH_S;
    pthread_mutex_unlock(&g_mu);
    return fresh;
}
/* The highest Index Apple has sent for the current route (-1 if none). */
static int man_highest(void) {
    int high = -1;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < MAXMAN; i++)
        if (g_man[i].valid && g_man[i].serial > g_route_reset && g_man[i].idx > high) high = g_man[i].idx;
    pthread_mutex_unlock(&g_mu);
    return high;
}

static void cache_maneuver(const obj_t *cur) {
    int idx = index_attr(cur, "Index");
    if (idx < 0) return;
    man_t m; memset(&m, 0, sizeof m);
    m.idx = idx;
    m.type = index_attr(cur, "ManeuverType");
    m.valid = m.type >= 0;
    m.side = geti(cur, "DrivingSide", 0);   /* default 0 = right-hand traffic (China Mainland) */
    m.jtype = geti(cur, "JunctionType", -1);
    const char *ang = obj_get(cur, "JunctionElementExitAngle");
    m.have_angle = ang != NULL;
    m.angle = ang ? atoi(ang) : 0;
    if (m.angle > 32767) m.angle -= 65536;  /* published as unsigned 16-bit: 65446 = -90 */
    const char *md = obj_get(cur, "ManeuverDescription");
    snprintf(m.desc, sizeof m.desc, "%s", md ? md : "");
    const char *r = obj_get(cur, "AfterManeuverRoadName");
    if (!r || !*r) r = md;
    snprintf(m.road, sizeof m.road, "%s", r ? r : "");
    m.at = now_s();
    int restart = 0;
    pthread_mutex_lock(&g_mu);
    man_t *old = &g_man[idx % MAXMAN];
    int changed = old->serial <= g_route_reset || old->idx != idx || old->type != m.type ||
                  old->side != m.side || old->angle != m.angle || old->have_angle != m.have_angle ||
                  old->jtype != m.jtype || strcmp(old->road, m.road) || strcmp(old->desc, m.desc) ||
                  !old->valid;
    m.serial = ++g_serial;
    *old = m;
    if (idx == 0) {
        g_zero_serial = m.serial; g_zero_at = m.at;
        if (m.at < g_watch_until) {
            g_route_reset = m.serial - 1;
            g_watch_until = -1e9;
            restart = 1;
        }
    }
    pthread_mutex_unlock(&g_mu);
    if (restart) logf_("new route's turn 0 arrived t=%.3f: older maneuvers dropped", m.at);
    if (!changed && !restart) return;
    logf_("maneuver[%d] t=%.3f #%llu type=%d jtype=%d side=%d angle=%s road=%s desc=%s", idx, m.at,
          (unsigned long long)m.serial, m.type, m.jtype, m.side, ang ? ang : "-", m.road, m.desc);
}

static void *man_thread(void *arg) {
    { sigset_t ss; sigemptyset(&ss); sigaddset(&ss, SIGALRM); pthread_sigmask(SIG_BLOCK, &ss, NULL); }
    (void)arg;
    static obj_t cur;
    static char buf[4096];
    for (;;) {
        int fd = open(PPS_MAN "?wait,delta", O_RDONLY);
        if (fd < 0) { sleep(1); continue; }
        cur.n = 0;                                  /* the first read returns the whole object */
        for (;;) {
            int n = read(fd, buf, sizeof buf - 1);
            if (n <= 0) break;
            buf[n] = 0;
            if (g_ppsdump) dump_pps_raw("guidance_maneuver", buf);
            int ch = obj_apply(&cur, buf);
            /* the iPhone driver deleted the object (e.g. iPhone unplugged): this handle would
             * never see the new one, so open it again once it's back */
            if (ch < 0) {
                route_changed_at("maneuver object deleted", snapshot());
                break;
            }
            /* nothing changed: don't re-date the last maneuver (it would get past the
             * route-change cut-off as if it were new) */
            if (ch == 0) continue;
            cache_maneuver(&cur);
        }
        close(fd); sleep(1);
    }
    return NULL;
}

static int apple_units_to_google(int u) {
    switch (u) { case 0: return 2; case 1: return 4; case 2: return 1; case 3: return 7; case 4: return 6; }
    return 1;
}

/* ---------- modes ---------- */
static void run_demo(int secs) {
    /* Parked Chinese UTF-8 + RHT cluster demonstration:
     *   - Short mode (secs < 15, e.g. 3 s slog self-check): right turn onto "人民中路";
     *   - Full mode (secs >= 15, e.g. 25 s or 60 s):
     *       Phase 1 (0 .. 40%): Right turn onto "人民中路 / 世纪大道" (600 -> 100 m, crossing <400 m close-up view)
     *       Phase 2 (40% .. 80%): Baidu Roundabout Left (CP31 -> -90 deg) onto "长安街 / 建国门外大街" (450 -> 50 m)
     *       Phase 3 (80% .. 100%): Arrival at "林肯中心" (0 m flag + DestInfo + clean teardown). */
    logf_("demo for %d s (transport=%d proj=%d profile=%d)", secs,
          (int)g_transport, (int)g_proj_mode, (int)g_nav_profile);
    g_approach = 0;
    send_status(1);
    sym_t right_turn = map_maneuver_ex(2, 0, 90, 1, NULL);
    sym_t rb_left    = {1, roundabout_dir(-90, 0), 20, 0, 0, 0}; /* Baidu CP31 RHT roundabout left */
    sym_t arrive_sym = map_maneuver(12, 0, 0, 0);
    const char *road1 = "\xe4\xba\xba\xe6\xb0\x91\xe4\xb8\xad\xe8\xb7\xaf / \xe4\xb8\x96\xe7\xba\xaa\xe5\xa4\xa7\xe9\x81\x93";         /* 人民中路 / 世纪大道 */
    const char *road2 = "\xe9\x95\xbf\xe5\xae\x89\xe8\xa1\x97 / \xe5\xbb\xba\xe5\x9b\xbd\xe9\x97\xa8\xe5\xa4\x96\xe5\xa4\xa7\xe8\xa1\x97"; /* 长安街 / 建国门外大街 */
    const char *destn = "\xe6\x9e\x97\xe8\x82\xaf\xe4\xb8\xad\xe5\xbf\x83";                                                             /* 林肯中心 */

    time_t start = time(NULL), end = start + secs, last_road = 0;
    int arrived = 0, phase_cur = -1;
    int t1 = (secs >= 15) ? (secs * 2) / 5 : secs;
    int t2 = (secs >= 15) ? (secs * 4) / 5 : secs;

    while (time(NULL) < end) {
        int el = (int)(time(NULL) - start);
        if (el < t1) {
            if (phase_cur != 1) { g_approach = 0; last_road = 0; phase_cur = 1; }
            int span = t1 > 1 ? (t1 - 1) : 1;
            int dist = 600 - (500 * el) / span;
            if (dist < 50) dist = 50;
            dist -= dist % 50;
            if (time(NULL) - last_road >= 4) { send_road(road1); last_road = time(NULL); }
            send_symbol(&right_turn, (uint64_t)dist, 1, (double)dist, 1);
            send_dist_to_dest((uint32_t)(180 - el), (uint64_t)(dist + 600));
        } else if (el < t2) {
            if (phase_cur != 2) { g_approach = 0; last_road = 0; phase_cur = 2; }
            int span = (t2 - t1) > 1 ? (t2 - t1 - 1) : 1;
            int dist = 450 - (400 * (el - t1)) / span;
            if (dist < 50) dist = 50;
            dist -= dist % 50;
            if (time(NULL) - last_road >= 4) { send_road(road2); last_road = time(NULL); }
            send_symbol(&rb_left, (uint64_t)dist, 1, (double)dist, 1);
            send_dist_to_dest((uint32_t)(90 - (el - t1)), (uint64_t)(dist + 100));
        } else if (!arrived) {
            if (phase_cur != 3) { g_approach = 0; phase_cur = 3; }
            send_road(destn);
            send_dist_to_dest(0, 0);
            send_dest(destn, 1800, (uint32_t)secs);
            send_symbol(&arrive_sym, 0, 1, 0, 1);
            arrived = 1; logf_("demo arrived");
        } else {
            send_symbol(&arrive_sym, 0, 1, 0, 0);            /* hold the flag at 0 m, as on a real trip */
        }
        proj_restore_due();
        sleep(1);
    }
    if (arrived) send_route_ended_native();
    send_status(0);
    if (g_restore_at) { g_restore_at = 0; proj_restore(); }
}

static void run_live(int secs) {
    logf_("live mode for %d s (0 = forever)", secs);
    pthread_t th; pthread_create(&th, NULL, man_thread, NULL);
    time_t end = secs ? time(NULL) + secs : 0;
    int active = 0, visible = 0, clearing = 0, minimum = 0;
    uint64_t previous = 0, stopped = 0, progressed = UINT64_MAX;
    double last_change = -1e9;
    trk_reset(&g_trk);
    int cur_idx = -3, road_sent = 0, nc_logged = 0, lht = 0, last_arrive = 0, arrived_close = 0;
    char last_road[MAXVAL] = "", last_list[160] = "", sent_desc[MAXVAL] = "";
    time_t last_sym = 0, last_txt = 0, last_dsec = 0, arrived_at = 0, trip_start = 0;
    uint64_t sent_d = (uint64_t)-1;
    double sent_disp = -1.0;
    int sent_gu = -1, sent_type = -1, sent_idx = -1;
    int sent_side = -1, sent_angle = 0, sent_have = 0, retry = 0;
    double last_sample = -1;
    time_t raw_off_since = 0;
    long trip_dist0 = -1; int arrival_sent = 0;
    static char last_dst_rc[MAXVAL] = ""; int last_cnt = -1, last_state = -1;
    int last_phase = -1;
    int sp_idx = -1; uint64_t sp_d = 0; double sp_t = 0;
    while (!end || time(NULL) < end) {
        proj_restore_due();
        static obj_t g; g.n = 0;
        int ok = read_obj(PPS_GUID, &g) == 0;
        uint64_t before = snapshot();
        int state = ok ? geti(&g, "RouteGuidanceState", 0) : 0;
        time_t tnow = time(NULL);
        const char *change = NULL;
        if (ok) {
            const char *dn = obj_get(&g, "DestinationName");
            int cnt = index_attr(&g, "RouteGuidanceManeuverCount");
            if (dn && strcmp(dn, last_dst_rc)) {
                if (active && last_dst_rc[0]) change = "destination";
                snprintf(last_dst_rc, sizeof last_dst_rc, "%s", dn);
            }
            if (cnt >= 0 && cnt != last_cnt && active && last_cnt > 0) change = "maneuver count";
            if (cnt >= 0) last_cnt = cnt;
        }
        if (state != last_state) {
            logf_("CarPlay guidance state %d -> %d", last_state, state);
            if (active && (state == 3 || state == 5)) change = "recalculating";
            last_state = state;
        }
        int raw_want = ok && state != 0 && state != 2;
        int have_distance = geti(&g, "DistanceToNextManeuver", -1) >= 0;
        if (!raw_want) {
            if (!raw_off_since) { raw_off_since = tnow; stopped = previous; }
        } else if (raw_off_since) {
            route_changed_at("guidance resumed", stopped);
            raw_off_since = 0;
            minimum = 0; trk_reset(&g_trk); progressed = UINT64_MAX;
        }
        /* A definite backward jump can also mark a reroute with unchanged
         * destination and count. A truncated prefix alone cannot prove one. */
        if (!change && raw_want && minimum > 0) {
            int probe = 0;
            int exact = current_index(&g, &probe);
            if (exact >= 0 && exact < minimum) change = "index reset";
        }
        if (change) {
            route_changed_recent(change, last_change, strcmp(change, "destination") != 0, progressed, previous);
            progressed = UINT64_MAX;
            last_change = now_s(); trk_reset(&g_trk);
            minimum = 0; cur_idx = -3; last_arrive = 0; sp_idx = -1; g_speed = 0;
        }
        previous = before;
        int want = raw_want && have_distance;
        /* Apple often never reports Arrived (e.g. stopping in a car park): treat "final maneuver
         * and within 30 m" as arrival too. Once arrived that way, stay arrived until 80 m away,
         * so GPS jitter while parked can't restart the guidance. */
        int rem = ok ? geti(&g, "DistanceRemaining", 99999) : 99999;
        int idx = -1;
        if (want) {
            if (arrived_at && !arrived_close) { minimum = 0; trk_reset(&g_trk); }
            idx = current_index(&g, &minimum);
            int count = index_attr(&g, "RouteGuidanceManeuverCount");
            int tracked = trk_step(&g_trk, &g, idx, minimum, count, man_highest(), route_fresh(), now_s());
            if (idx == AMBIGUOUS && count > 10) idx = tracked;
        }
        int near_end = want && last_arrive && (arrived_close || (idx >= 0 && idx == cur_idx)) &&
                       rem <= (arrived_close ? 80 : 30);
        if (!near_end) arrived_close = 0;
        if (near_end) want = 0;
        if (active && ok && (state == 2 || near_end) && !arrived_at) {
            arrived_at = tnow; arrived_close = near_end; last_sym = 0;
            logf_("arrived (%s)", near_end ? "within 30 m of the destination" : "CarPlay says arrived");
            if (!arrival_sent) {
                const char *dst = obj_get(&g, "DestinationName");
                long trav = trip_dist0 > rem ? trip_dist0 - rem : 0;
                send_dist_to_dest(0, 0);
                send_dest(dst ? dst : "", (uint32_t)trav, (uint32_t)(trip_start ? tnow - trip_start : 0));
                arrival_sent = 1;
            }
        }
        if (want && arrived_at) {                        /* next leg, or driving on */
            arrived_at = 0;
            if (active) {
                /* it started while the destination flag was held, so the trip never went
                 * inactive: start the leg here as a new trip would start, or its arrival would
                 * send no destination details */
                logf_("next leg (destination flag was held)");
                last_arrive = 0; trk_reset(&g_trk);
                cur_idx = -3; road_sent = 0; nc_logged = 0; last_road[0] = 0;
                trip_start = tnow; trip_dist0 = geti(&g, "DistanceRemaining", -1); arrival_sent = 0;
            }
        }
        if (g_proj_mode != PROJ_OFF) {
            if (visible && want && !g_have_cp && tnow - g_cp_try >= 5) {
                /* the check at the start of the trip failed (e.g. the phone was still connecting) */
                g_cp_try = tnow;
                if ((g_have_cp = check_carplay_status())) proj_override();
            }
            if (visible && want && g_have_cp && !g_proj_aa && tnow - g_proj_last >= 5) proj_override(); /* next leg after a stop */
        }
        int now_active = want;
        if (!want && active) {
            if (arrived_at && tnow - arrived_at < 15) {
                /* hold the destination flag at 0 m for 15 s (or until the next leg starts) */
                sym_t f = map_maneuver_ex(12, lht, 0, 0, NULL);
                if (visible && tnow != last_sym && !send_symbol(&f, 0, 1, 0, last_sym == 0))
                    last_sym = tnow;
                now_active = 1;
            } else if (arrived_at) {
                send_route_ended_native();               /* as Ford nav does when the route ends */
                now_active = 0;
            } else if (raw_want || (raw_off_since && tnow - raw_off_since < 10)) {
                now_active = 1;                          /* keep trip bookkeeping through brief drop-outs */
            }
        }
        if (now_active != active) {
            logf_("trip state=%d -> %s", state, now_active ? "ACTIVE" : "INACTIVE");
            active = now_active;
            if (!active) minimum = 0;
            trk_reset(&g_trk); progressed = UINT64_MAX;
            sp_idx = -1; g_speed = 0;
            cur_idx = -3; road_sent = 0; nc_logged = 0; last_road[0] = 0; sent_desc[0] = 0;
            /* (last_arrive is kept while inactive: it holds the arrival until 80 m away) */
            if (active) { trip_start = tnow; trip_dist0 = geti(&g, "DistanceRemaining", -1); arrival_sent = 0; last_arrive = 0; }
        }
        if (!want) idx = -1;
        const char *list = obj_get(&g, "RouteGuidanceManeuverCurrentList");
        if (!list) list = "-";
        if (want && progressed == UINT64_MAX && list[0] == '[' && list[1] >= '1' && list[1] <= '9')
            progressed = before;   /* the route has moved past its turn 0 */
        int phase = geti(&g, "ManeuverState", -1);
        if (want && phase != last_phase) {
            logf_("maneuver state=%d list=%s distance=%d", phase, list, geti(&g, "DistanceToNextManeuver", -1));
            last_phase = phase;
        }
        if (want && strcmp(list, last_list)) {
            snprintf(last_list, sizeof last_list, "%s", list);
            nc_logged = 0;
        }
        man_t m;
        int lookup = man_lookup(idx, index_attr(&g, "RouteGuidanceManeuverCount"), &m);
        int known = lookup > 0;
        if (known && m.serial > previous) previous = m.serial;
        int hold = active && !want && arrived_at;
        if (!hold && (idx != cur_idx || (!known && visible))) {
            cur_idx = idx; g_approach = 0; road_sent = 0; nc_logged = 0;
            sent_idx = -1; sent_desc[0] = 0; retry = 0;
            if (want) last_arrive = 0;
        }
        /* INACTIVE (zero) clears the previous GAL instruction. Never reactivate
         * over a failed clear. A successful McSend is queue acceptance only. */
        if (visible && !known && !hold) {
            send_road("");
            clearing = 1; visible = 0; last_sym = 0;
        }
        if (clearing && !send_status(0)) clearing = 0;
        if (active && want) {
            time_t now = time(NULL);
            if (known && !clearing && !visible && !send_status(1)) visible = 1;
            if (known && visible) {
                uint64_t d = (uint64_t)geti(&g, "DistanceToNextManeuver", 0);
                /* speed: how fast the distance to the turn falls, measured between two of Apple's
                 * distance updates at least 2 s apart (sub-second clock); decays when standing still */
                {
                    double tn = now_s();
                    if (idx != sp_idx || d > sp_d) { sp_idx = idx; sp_d = d; sp_t = tn; }
                    else if (d < sp_d && tn - sp_t >= 2.0) {
                        double v = (double)(sp_d - d) / (tn - sp_t);
                        if (v < 60) g_speed = g_speed ? 0.6 * g_speed + 0.4 * v : v;
                        sp_d = d; sp_t = tn;
                    } else if (d == sp_d && tn - sp_t >= 5.0) {
                        g_speed *= 0.6; sp_t = tn;
                    }
                }
                const char *ds = obj_get(&g, "DistanceToNextManeuverDisplayStr");
                int gu = apple_units_to_google(geti(&g, "DistanceToNextManeuverDisplayUnits", 2));
                double disp = ds ? getdisp(ds) : (double)d;
                lht = (m.side == 1);
                int turn = idx != sent_idx || m.type != sent_type || m.side != sent_side ||
                           m.angle != sent_angle || m.have_angle != sent_have ||
                           strcmp(m.desc, sent_desc) != 0;
                int close = gu == 1 && !g_approach && d < approach_dist();
                int distance = d != sent_d || disp != sent_disp;
                int road = !road_sent || strcmp(m.road, last_road);
                int failed = 0;
                if (road || now - last_txt >= 4) {
                    if (!send_road(m.road)) {
                        snprintf(last_road, sizeof last_road, "%s", m.road);
                        road_sent = 1; last_txt = now;
                    } else if (road) failed = 1;
                    else last_txt = now; /* keep the periodic refresh cadence */
                }
                if (!failed && (turn || distance || gu != sent_gu || close || retry || now != last_sym)) {
                    sym_t s = map_maneuver_ex(m.type, lht, m.angle, m.have_angle, m.desc);
                    double tn = now_s();
                    int report = turn || close || retry || gu != sent_gu ||
                                 (distance && tn - last_sample >= 1.0);
                    if (turn) logf_("current maneuver %d type=%d jtype=%d side=%d angle=%d present=%d sym_code=%u sym_dir=0x%02x",
                                    idx, m.type, m.jtype, m.side, m.angle, m.have_angle, s.code, s.dir);
                    retry = send_symbol(&s, d, gu, disp, report) != 0;
                    if (!retry) {
                        if (report) last_sample = tn;
                        last_sym = now; sent_idx = idx; sent_d = d; sent_disp = disp;
                        sent_gu = gu; sent_type = m.type; sent_side = m.side;
                        sent_angle = m.angle; sent_have = m.have_angle;
                        snprintf(sent_desc, sizeof sent_desc, "%s", m.desc);
                    } else if (turn || road) failed = 1;
                }
                if (failed) {
                    /* Avoid mixing a new name with the previous turn or vice versa. */
                    send_road("");
                    clearing = send_status(0) != 0;
                    visible = 0; sent_idx = -1; road_sent = 0; last_arrive = 0;
                } else last_arrive = is_arrive_type(m.type);
            } else if (!known && !nc_logged) {
                logf_("guidance withheld: %s idx=%d list=%s count=%d minimum=%d tracker=%d..%d",
                      lookup < 0 ? "inconsistent count" : idx == AMBIGUOUS ? "ambiguous" : idx < 0 ? "invalid list" : "missing maneuver",
                      idx, list, index_attr(&g, "RouteGuidanceManeuverCount"), minimum, g_trk.lo, g_trk.hi);
                nc_logged = 1;
            }
            if (now != last_dsec) {                      /* distance/time to destination, every second */
                send_dist_to_dest((uint32_t)geti(&g, "TimeRemainingToDestination", 0),
                                  (uint64_t)geti(&g, "DistanceRemaining", 0));
                last_dsec = now;
            }
        }
        usleep(active ? 100000 : 250000);
    }
    if (visible || clearing) send_status(0);
}

static int parse_transport(const char *s, transport_t *out) {
    if (!s) return -1;
    if (!strcmp(s, "direct-gal")) { *out = TRANSPORT_DIRECT_GAL; return 0; }
    if (!strcmp(s, "native"))     { *out = TRANSPORT_NATIVE;     return 0; }
    if (!strcmp(s, "gal"))        { *out = TRANSPORT_GAL;        return 0; }
    return -1;
}
static int parse_proj_mode(const char *s, proj_mode_t *out) {
    if (!s) return -1;
    if (!strcmp(s, "aa"))    { *out = PROJ_AA;    return 0; }
    if (!strcmp(s, "clear")) { *out = PROJ_CLEAR; return 0; }
    if (!strcmp(s, "off"))   { *out = PROJ_OFF;   return 0; }
    return -1;
}
static int parse_nav_profile(const char *s, nav_profile_t *out) {
    if (!s) return -1;
    if (!strcmp(s, "auto"))  { *out = NAV_PROFILE_AUTO;  return 0; }
    if (!strcmp(s, "baidu")) { *out = NAV_PROFILE_BAIDU; return 0; }
    if (!strcmp(s, "amap"))  { *out = NAV_PROFILE_AMAP;  return 0; }
    if (!strcmp(s, "apple")) { *out = NAV_PROFILE_APPLE; return 0; }
    return -1;
}
static const char *transport_name(transport_t t) {
    return t == TRANSPORT_DIRECT_GAL ? "direct-gal" : t == TRANSPORT_NATIVE ? "native" : "gal";
}
static const char *proj_mode_name(proj_mode_t p) {
    return p == PROJ_CLEAR ? "clear" : p == PROJ_OFF ? "off" : "aa";
}
static const char *nav_profile_name(nav_profile_t p) {
    return p == NAV_PROFILE_BAIDU ? "baidu" : p == NAV_PROFILE_AMAP ? "amap" :
           p == NAV_PROFILE_AUTO ? "auto(baidu-primary)" : "apple";
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <logfile|-> [--transport direct-gal|native|gal] "
                "[--proj-mode aa|clear|off] [--nav-profile auto|baidu|amap|apple] "
                "[--dump-pps <file>] [--demo N] [--run N]\n", argv[0]);
        return 1;
    }
    /* China 434E + Baidu Maps primary runtime defaults */
    g_transport   = TRANSPORT_DIRECT_GAL;
    g_proj_mode   = PROJ_AA;
    g_nav_profile = NAV_PROFILE_AUTO;

    parse_transport(getenv("CPNAV_TRANSPORT"), &g_transport);
    parse_proj_mode(getenv("CPNAV_PROJ_MODE"), &g_proj_mode);
    parse_nav_profile(getenv("CPNAV_NAV_PROFILE"), &g_nav_profile);
    { const char *e = getenv("CPNAV_ARRIVE_AA"); g_arrive_aa = e && *e == '1'; }

    if (strcmp(argv[1], "-")) { g_log = fopen(argv[1], "a"); g_logpath = argv[1]; }

    /* First pass: validate option flags and open optional --dump-pps file before actions */
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--transport") && i + 1 < argc) {
            if (parse_transport(argv[++i], &g_transport) != 0) {
                fprintf(stderr, "invalid --transport: %s\n", argv[i]);
                return 2;
            }
        } else if (!strcmp(argv[i], "--proj-mode") && i + 1 < argc) {
            if (parse_proj_mode(argv[++i], &g_proj_mode) != 0) {
                fprintf(stderr, "invalid --proj-mode: %s\n", argv[i]);
                return 2;
            }
        } else if (!strcmp(argv[i], "--nav-profile") && i + 1 < argc) {
            if (parse_nav_profile(argv[++i], &g_nav_profile) != 0) {
                fprintf(stderr, "invalid --nav-profile: %s\n", argv[i]);
                return 2;
            }
        } else if (!strcmp(argv[i], "--dump-pps") && i + 1 < argc) {
            g_ppsdumppath = argv[++i];
            if (g_ppsdump) fclose(g_ppsdump);
            g_ppsdump = fopen(g_ppsdumppath, "a");
        } else if ((!strcmp(argv[i], "--demo") || !strcmp(argv[i], "--run")) && i + 1 < argc) {
            i++;
        } else {
            fprintf(stderr, "unknown or incomplete option: %s\n", argv[i]);
            return 2;
        }
    }

    logf_("cpnav start (CarPlay cluster bridge " CPNAV_VERSION ") transport=%s proj=%s profile=%s dump_pps=%s",
          transport_name(g_transport), proj_mode_name(g_proj_mode), nav_profile_name(g_nav_profile),
          g_ppsdump ? g_ppsdumppath : "off");

    /* Second pass: execute requested --demo / --run actions in order */
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--demo") && i + 1 < argc) run_demo(atoi(argv[++i]));
        else if (!strcmp(argv[i], "--run") && i + 1 < argc) run_live(atoi(argv[++i]));
        else if ((!strcmp(argv[i], "--transport") || !strcmp(argv[i], "--proj-mode") ||
                  !strcmp(argv[i], "--nav-profile") || !strcmp(argv[i], "--dump-pps")) && i + 1 < argc) i++;
    }
    logf_("cpnav exit");
    if (g_ppsdump) { fclose(g_ppsdump); g_ppsdump = NULL; }
    if (g_log) { fclose(g_log); g_log = NULL; }
    return 0;
}
