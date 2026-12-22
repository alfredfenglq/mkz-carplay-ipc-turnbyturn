/* Drive the live loop through simulated CarPlay routes and score what the
 * cluster shows against the turn Apple is actually on.
 *
 * Apple's side is a model, not a recording: the car drives at 14 m/s, Apple
 * publishes the guidance object once a second, sends the first few turns at
 * the start and one more each time a turn is passed, and Ford's driver
 * prints only the first digit of each list entry (issue #3). Scenarios add
 * the harder cases. Every turn has its own street name, so a street that
 * isn't the current turn's is a wrong arrow.
 *
 * Usage: coverage [-q]   (exit status 1 if any wrong arrow was shown)
 * Build against another cpnav.c with -DCPNAV_SRC='"path/cpnav.c"'. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <string.h>

static long ms;
static void (*feed)(void);
static char guidance[1024];
static time_t test_time(time_t *out) { time_t t = 1000 + ms/1000; if (out) *out = t; return t; }
static int test_clock(clockid_t id, struct timespec *ts) {
    (void)id; ts->tv_sec = 100 + ms/1000; ts->tv_nsec = ms%1000 * 1000000; return 0;
}
static int test_sleep(unsigned us) { ms += us/1000; return 0; }
static int test_open(const char *path, int flags, ...) {
    assert(flags == O_RDONLY && strstr(path, "/guidance"));
    feed();
    return 42;
}
static ssize_t test_read(int fd, void *buf, size_t size) {
    assert(fd == 42 && strlen(guidance) < size);
    strcpy(buf, guidance);
    return strlen(guidance);
}
static int test_close(int fd) { assert(fd == 42); return 0; }
static int test_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg) {
    (void)t; (void)a; (void)fn; (void)arg; return 0;
}
#define main cpnav_main
#define time test_time
#define clock_gettime test_clock
#define usleep test_sleep
#define open test_open
#define read test_read
#define close test_close
#define pthread_create test_create
#ifndef CPNAV_SRC
#define CPNAV_SRC "../src/cpnav.c"
#endif
#include CPNAV_SRC
#undef main
#undef open
#undef read
#undef close
#undef time

/* ---------- what the cluster shows ---------- */
static int on, starts;
static char street[256];
static uint32_t code;
void *McOpenSender(const char *name) { return (void *)name; }
int McClose(void *h) { (void)h; return 0; }
int McSend(void *h, const char *src, unsigned cmd, unsigned len, const void *data) {
    (void)h; (void)src; (void)len;
    const uint8_t *p = data;
    if (cmd != CMD_GAL_NAV) return 0;
    switch (get32(p)) {
    case 0x500b: if (p[8] && !on) starts++; on = p[8]; if (!on) street[0] = 0; break;
    case 0x500a: snprintf(street, sizeof street, "%s", (const char *)p + 8); break;
    case 0x5009: memcpy(&code, p + 0x18, 4); break;
    }
    return 0;
}

/* ---------- the simulated route ---------- */
typedef struct {
    const char *name;
    int n;           /* turns, the last one is the destination */
    int ahead;       /* turns Apple sends beyond the current one */
    int new_ms;      /* when the next turn arrives, relative to passing one (ms) */
    int state;       /* publish ManeuverState */
    int spikes;      /* every Nth update within 150 m of a turn rises 60-140 m for one update */
    int lights;      /* stop 30 m before every Nth turn for 20 s, distance wobbling */
    int wobble;      /* how far the distance wobbles while stopped (m) */
    int missed;      /* every Nth turn is followed 12 m later by another: no distance jump */
    int single;      /* list has one entry when the next turn is over 300 m away */
    int reroute_at;  /* Apple reroutes when this turn becomes current */
    int reroute_n;   /* the new route's turns */
    int turns_first; /* on a reroute, the new turns arrive 0.4 s before the guidance changes */
    int skip0;       /* on a reroute, the new route's turn 0 is where the car is: Apple goes straight to turn 1 */
    int leg2;        /* a second leg with this many turns */
    int late;        /* the bridge sees nothing until this turn is current */
    int known_gap;   /* a combination the bridge is known not to catch: reported, not required */
    int needs_rem;   /* caught only with a usable DistanceRemaining */
} scen_t;
static int rem_mode;  /* DistanceRemaining: 0 exact, 1 rounded to 100 m, 2 not published */

#define MAXT 400
static const scen_t *S;
static int pub_route, route_no, n, cur, published, count_pub, sent, state_pub, legs_left;
static double pos[MAXT], x, stop_until, passed_at[MAXT];
static int type_of[MAXT], stopped_at[MAXT];
static char dest[32];
static long next_update, hold_until, turns_at, arrive_until;
static unsigned rng = 1;
static int rnd(int lo, int hi) { rng = rng * 1103515245u + 12345u; return lo + (int)((rng >> 8) % (unsigned)(hi - lo + 1)); }
static char rname(int r) { return "ARBC"[r]; }

/* per turn and per poll results */
typedef struct { int turns, shown, blank, wrong, polls_ok, polls_blank, polls_wrong, flips; } score_t;
static score_t sc;
static int turn_wrong, turn_state;   /* for the turn being scored: wrong seen, last poll shown */
static int eval_route = -1, eval_idx = -1, eval_ok;

static void new_route(int turns, int start_send) {
    n = turns; cur = 0; published = -1; sent = -1; x = 0; stop_until = 0;
    double p = 0;
    for (int k = 0; k < n; k++) {
        if (S->missed && k > 0 && k % S->missed == 0 && k + 1 < n) p += 12;  /* right after turn k-1 */
        else p += rnd(80, 900);
        pos[k] = p; type_of[k] = k == n - 1 ? 12 : (k % 3 == 0 ? 1 : k % 3 == 1 ? 2 : 49);
        stopped_at[k] = 0; passed_at[k] = -1;
    }
    snprintf(dest, sizeof dest, "Dest %c", rname(route_no));
    if (start_send) {
        while (sent < S->ahead && sent + 1 < n) {
            sent++;
            obj_t o = {0};
            char text[256];
            snprintf(text, sizeof text, "@guidance_maneuver\nIndex:n:%d\nManeuverType:n:%d\n"
                     "DrivingSide:n:0\nAfterManeuverRoadName::%c%d\n", sent, type_of[sent], rname(route_no), sent);
            obj_apply(&o, text); cache_maneuver(&o);
        }
    }
}
static void send_turn(int k) {
    obj_t o = {0};
    char text[256];
    snprintf(text, sizeof text, "@guidance_maneuver\nIndex:n:%d\nManeuverType:n:%d\n"
             "DrivingSide:n:0\nAfterManeuverRoadName::%c%d\n", k, type_of[k], rname(route_no), k);
    obj_apply(&o, text);
    cache_maneuver(&o);
}
static int lead(int v) { while (v >= 10) v /= 10; return v; }
static void publish(void) {
    char list[64];
    /* GPS jitter moves the reported position, so both distances move */
    double gx = x;
    if (cur < n && S->lights && stop_until > ms / 1000.0) gx -= rnd(-S->wobble, S->wobble);
    if (cur < n && S->spikes && pos[cur] - x <= 150 && rnd(1, S->spikes) == 1) gx -= rnd(60, 140);
    if (gx > pos[cur < n ? cur : n - 1]) gx = pos[cur < n ? cur : n - 1];
    int d = cur < n ? (int)(pos[cur] - gx + 0.5) : 0;
    if (d < 0) d = 0;
    if (cur >= n) snprintf(list, sizeof list, "[]");
    else if (cur + 1 < n && !(S->single && pos[cur + 1] - pos[cur] > 300))
        snprintf(list, sizeof list, "[%d,%d]", lead(cur), lead(cur + 1));
    else snprintf(list, sizeof list, "[%d]", lead(cur));
    int phase = d > 400 ? 0 : d > 50 ? 2 : 3;
    state_pub = cur >= n ? 2 : 1;
    int rem = (int)(pos[n - 1] - gx + 0.5);
    if (rem_mode == 1) rem = (rem + 50) / 100 * 100;
    snprintf(guidance, sizeof guidance, "@guidance\nRouteGuidanceState:n:%d\n"
             "RouteGuidanceManeuverCount:n:%d\nRouteGuidanceManeuverCurrentList:json:%s\n"
             "DistanceToNextManeuver:n:%d\n"
             "TimeRemainingToDestination:n:600\nDestinationName::%s\n",
             state_pub, count_pub, list, d, dest);
    if (rem_mode != 2) {
        char extra[48];
        snprintf(extra, sizeof extra, "DistanceRemaining:n:%d\n", rem);
        strcat(guidance, extra);
    }
    if (g_log && published != cur) logf_("SIM t=%.1f Apple on %c%d list=%s d=%d", ms / 1000.0, rname(route_no), cur, list, d);
    if (S->state && cur < n) {
        char extra[48];
        snprintf(extra, sizeof extra, "ManeuverState:n:%d\n", phase);
        strcat(guidance, extra);
    }
    for (int k = published < 0 ? 0 : published; k < cur; k++) passed_at[k] = ms / 1000.0;
    published = cur; pub_route = route_no;
}
static void score_poll(void) {
    /* what was on screen after the previous poll, against what Apple said then */
    if (eval_route < 0 || state_pub != 1) return;
    int d = (int)(pos[eval_idx] - x);
    if (eval_route == route_no && eval_idx == n - 1 && d <= 30) return;      /* the bridge's own arrival rule */
    char want[16];
    snprintf(want, sizeof want, "%c%d", rname(eval_route), eval_idx);
    int ok = on && street[0] && !strcmp(street, want) && code == map_maneuver(type_of[eval_idx], 0, 0, 0).code;
    int wrong = on && street[0] && !ok;
    if (wrong) {
        sc.polls_wrong++; turn_wrong = 1;
        if (g_log) logf_("SIM WRONG: showing %s, Apple is on %s", street, want);
    }
    else if (ok) sc.polls_ok++;
    else sc.polls_blank++;
    turn_state = ok;
    eval_ok = 1;
}
static void close_turn(void) {
    if (eval_route >= 0 && eval_ok) {
        sc.turns++;
        if (turn_wrong) sc.wrong++;
        else if (turn_state) sc.shown++;
        else sc.blank++;
    }
    turn_wrong = turn_state = eval_ok = 0;
}
static void send_due(double now) {
    /* Apple sends the turn `ahead` beyond the current one */
    for (;;) {
        int j = sent + 1, k = j - S->ahead - 1;
        if (j >= n || k < 0) break;
        int due = 0;
        if (k < published && passed_at[k] >= 0) due = now >= passed_at[k] + S->new_ms / 1000.0;
        else if (k == published && S->new_ms < 0 && now >= stop_until) due = (pos[k] - x) / 14.0 <= -S->new_ms / 1000.0;
        if (!due) break;
        sent = j;
        if (cur >= S->late || route_no) send_turn(j);
    }
}
static double last_now;
static void world(void) {
    double now = ms / 1000.0;
    if (now < last_now) last_now = now;
    score_poll();
    if (legs_left < 0) { guidance[0] = 0; last_now = now; return; }
    /* drive */
    if (cur < n) {
        if (S->lights && cur % S->lights == S->lights - 1 && !stopped_at[cur] && pos[cur] - x <= 30) {
            stopped_at[cur] = 1; stop_until = now + 20;
        }
        if (now >= stop_until) x += 14.0 * (now - last_now);
        last_now = now;
        while (cur < n && x >= pos[cur]) cur++;
    }
    send_due(now);
    /* reroute: Apple numbers the new route from 0 */
    if (S->reroute_at && route_no == 0 && cur == S->reroute_at) {
        double base = x;
        route_no = 1;
        new_route(S->reroute_n, 0);
        for (int k = 0; k < n; k++) pos[k] += base;
        if (S->skip0) pos[0] = base;
        x = base;
        if (S->turns_first) {            /* new turns now, guidance 0.4 s later */
            while (sent < S->ahead && sent + 1 < n) send_turn(++sent);
            hold_until = ms + 400;
        } else {                         /* guidance now, new turns 0.4 s later */
            turns_at = ms + 400;
        }
        next_update = ms > hold_until ? ms : hold_until;
    }
    if (turns_at && ms >= turns_at) {
        while (sent < S->ahead && sent + 1 < n) send_turn(++sent);
        turns_at = 0;
    }
    /* destination reached: next leg or end */
    if (cur >= n && !arrive_until) arrive_until = ms + 3000;
    if (arrive_until && ms >= arrive_until) {
        arrive_until = 0;
        if (legs_left > 0) {
            legs_left--; route_no++;
            double base = x;
            new_route(S->leg2, 1);
            for (int k = 0; k < n; k++) pos[k] += base;
            x = base; count_pub = n; next_update = ms;
        } else { legs_left = -1; guidance[0] = 0; close_turn(); eval_route = -1; return; }
    }
    if (ms >= next_update && ms >= hold_until) {
        count_pub = n;
        if (S->late && !route_no && cur >= S->late && published < 0) {
            publish();
            sent = cur + S->ahead < n ? cur + S->ahead : n - 1;
            send_turn(sent);   /* the PPS object still holds the last turn Apple sent */
        } else if (cur >= S->late || route_no) publish();
        else guidance[0] = 0;
        next_update = ms + 1000;
        send_due(now);
    }
    if (guidance[0] && state_pub == 1 && published >= 0 && (published != eval_idx || pub_route != eval_route)) {
        close_turn();
        eval_route = pub_route; eval_idx = published;
    }
}

static score_t simulate(const scen_t *s) {
    S = s; rng = 12345u + (unsigned)s->n * 7u;
    memset(&sc, 0, sizeof sc);
    memset(g_man, 0, sizeof g_man);
#ifdef TRK_REM_GOOD
    g_rem_good = 0;
#endif
#ifdef KEEP_S
    g_route_reset = g_serial; g_zero_serial = 0; g_zero_at = g_watch_until = -1e9;
#endif
    ms = 0; last_now = 0; on = starts = 0; street[0] = 0;
    route_no = 0; hold_until = turns_at = 0; arrive_until = 0; next_update = 0; legs_left = s->leg2 ? 1 : 0;
    eval_route = eval_idx = -1; turn_wrong = turn_state = eval_ok = 0;
    new_route(s->n, s->late == 0);
    count_pub = n;
    if (s->late) sent = s->ahead;   /* Apple's first turns went out before the bridge started */
    feed = world;
    double total = pos[n - 1] / 14.0 + 120 + (s->leg2 ? 2000 : 0) + (s->reroute_n ? 2000 : 0) +
                   (s->lights ? n / s->lights * 20 + 20 : 0);
    run_live((int)total);
    sc.flips = starts > 0 ? starts - 1 : 0;
    return sc;
}

static int failures, quiet;
static const char *only;
static void report(const scen_t *s, int must_be_clean) {
    if (only && !strstr(s->name, only)) return;
    score_t r = simulate(s);
    int polls = r.polls_ok + r.polls_blank + r.polls_wrong;
    if (!quiet)
        printf("%-34s %4d turns  shown %4d  blank %4d  wrong %3d  | time shown %5.1f%%  off/on %4d\n",
               s->name, r.turns, r.shown, r.blank, r.wrong, polls ? 100.0 * r.polls_ok / polls : 0, r.flips);
    if (!quiet && r.polls_wrong) printf("%-34s   wrong arrow on screen for %.1f s in total%s\n", "",
                                         r.polls_wrong / 10.0, s->known_gap || (s->needs_rem && rem_mode) ? " (known limit, not counted)" : "");
    if (must_be_clean && !s->known_gap && !(s->needs_rem && rem_mode) && (r.wrong || r.polls_wrong)) failures++;
}

int main(int argc, char **argv) {
    quiet = argc > 1 && !strcmp(argv[1], "-q");
    if (argc > 1 && !quiet) only = argv[1];
    const char *rm = getenv("COVERAGE_REMAINING");
    rem_mode = rm && !strcmp(rm, "coarse") ? 1 : rm && !strcmp(rm, "none") ? 2 : 0;
    unsetenv("CPNAV_PS_PID");
    g_log = NULL;
    const char *logpath = getenv("COVERAGE_LOG");
    if (logpath) { g_log = fopen(logpath, "w"); g_logpath = logpath; }
    static const int lengths[] = {8, 10, 12, 16, 20, 25, 30, 40, 60, 100};
    char names[10][40];
    if (!quiet) printf("Coverage (list = first digits of [i, i+1], 4 turns sent ahead, no ManeuverState, "
                       "DistanceRemaining %s)\n", rem_mode == 1 ? "rounded to 100 m" : rem_mode == 2 ? "missing" : "exact");
    for (int i = 0; i < 10; i++) {
        snprintf(names[i], sizeof names[i], "%d-turn route", lengths[i]);
        scen_t s = {0};
        s.name = names[i]; s.n = lengths[i]; s.ahead = 4;
        report(&s, 1);
    }
    if (!quiet) puts("Harder cases");
    const scen_t hard[] = {
        {.name = "missed distance jump (every 7th)", .n = 40, .ahead = 4, .missed = 7},
        {.name = "missed jump after the last turn sent", .n = 40, .ahead = 4, .missed = 37, .needs_rem = 1},
        {.name = "missed jump, new turn 0.8 s late", .n = 40, .ahead = 4, .missed = 7, .new_ms = 800, .needs_rem = 1},
        {.name = "GPS spikes near turns", .n = 40, .ahead = 4, .spikes = 3},
        {.name = "stops at lights, +/-12 m wobble", .n = 40, .ahead = 4, .lights = 4, .wobble = 12},
        {.name = "stops at lights, +/-30 m wobble", .n = 40, .ahead = 4, .lights = 4, .wobble = 30},
        {.name = "list [1,1] for turns 10-12", .n = 13, .ahead = 4},
        {.name = "reroute at 25, guidance first", .n = 40, .ahead = 4, .reroute_at = 25, .reroute_n = 30},
        {.name = "reroute at 25, turns first", .n = 40, .ahead = 4, .reroute_at = 25, .reroute_n = 30, .turns_first = 1},
        /* the Ford Everest log (2026-12-20): a reroute to a 41-turn route whose turn 0 was
         * already behind the car; Apple's list went straight to [1] */
        {.name = "reroute to 41 turns, past turn 0", .n = 26, .ahead = 4, .reroute_at = 8, .reroute_n = 41, .skip0 = 1},
        {.name = "same, turns first", .n = 26, .ahead = 4, .reroute_at = 8, .reroute_n = 41, .skip0 = 1, .turns_first = 1},
        {.name = "two legs, 15 + 20 turns", .n = 15, .ahead = 4, .leg2 = 20},
        {.name = "1 turn sent ahead", .n = 40, .ahead = 1},
        {.name = "no turns sent ahead", .n = 40, .ahead = 0},
        {.name = "new turn 0.5 s before the pass", .n = 40, .ahead = 4, .new_ms = -500},
        {.name = "new turn 1.5 s after the pass", .n = 40, .ahead = 4, .new_ms = 1500},
        {.name = "one-entry list when next is far", .n = 40, .ahead = 4, .single = 1},
        {.name = "ManeuverState published", .n = 40, .ahead = 4, .state = 1},
        {.name = "bridge starts at turn 13", .n = 40, .ahead = 4, .late = 13},
        {.name = "everything at once", .n = 100, .ahead = 2, .spikes = 4, .lights = 5,
         .wobble = 20, .missed = 9, .single = 1, .state = 1},
        {.name = "2 turns in 1 update + new turn late", .n = 100, .ahead = 2, .new_ms = 800, .spikes = 4,
         .lights = 5, .wobble = 20, .missed = 9, .single = 1, .known_gap = 1},
    };
    for (size_t i = 0; i < sizeof hard / sizeof hard[0]; i++) report(&hard[i], 1);
    if (g_log) fclose(g_log);
    if (failures) printf("WRONG ARROWS in %d scenario(s)\n", failures);
    else if (!quiet) puts("no wrong arrows");
    return failures ? 1 : 0;
}
