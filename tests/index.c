/* Compile with src/stub/ns.c. Exercise the PPS parser and production cache. */
#include <assert.h>
#define main cpnav_main
#include "../src/cpnav.c"
#undef main

static int resolve(int *floor, int count, const char *list) {
    obj_t g = {0};
    char text[300];
    snprintf(text, sizeof text, "@guidance\nRouteGuidanceManeuverCount:n:%d\n"
             "RouteGuidanceManeuverCurrentList:json:%s\n", count, list);
    assert(obj_apply(&g, text) == 2);
    return current_index(&g, floor);
}
int main(void) {
    int floor = 0;
    char list[40];
    man_t m;
    for (int i = 0; i < 300; i++) {
        obj_t o = {0};
        snprintf(list, sizeof list, "[%d,%d]", i, i+1);
        assert(resolve(&floor, 301, list) == (i && i < 9 ? AMBIGUOUS : i));
        snprintf(list, sizeof list, "%d", i);
        obj_set(&o, "Index", list);
        obj_set(&o, "ManeuverType", "30");
        obj_set(&o, "JunctionElementExitAngle", "65438");
        cache_maneuver(&o);
        assert(man_lookup(i, 301, &m) && m.angle == -98 && !man_lookup(i-MAXMAN, 301, &m));
    }
    obj_t stale = {0};
    obj_set(&stale, "Index", "1"); obj_set(&stale, "ManeuverType", "2");
    cache_maneuver(&stale);
    assert(man_lookup(1, 5, &m) < 0);
    assert(man_lookup(1, 301, &m) == 1);
    route_changed_at("test", snapshot());
    assert(!man_lookup(299, 301, &m));
    floor = 0;
    for (int i = 0; i < 10; i++) {
        snprintf(list, sizeof list, "[%d]", i);
        assert(resolve(&floor, 10, list) == i);
    }
    assert(resolve(&floor, 11, "[9,1]") == 9);
    assert(resolve(&floor, 11, "[1]") == 10);
    floor = 0;
    assert(resolve(&floor, 40, "[9,1]") == 9);
    assert(resolve(&floor, 40, "[1,1]") == AMBIGUOUS && floor == 10);
    assert(resolve(&floor, 40, "[2]") == AMBIGUOUS && floor == 20);
    assert(resolve(&floor, 40, "[23]") == 23);
    floor = 19;
    assert(resolve(&floor, 21, "[2]") == 20);
    floor = 99;
    assert(resolve(&floor, 101, "[1]") == 100);
    assert(resolve(&floor, 120, "[1]") == AMBIGUOUS);
    floor = 0;
    assert(resolve(&floor, -1, "[1]") == AMBIGUOUS);
    assert(resolve(&floor, -1, "[123]") == 123);
    assert(resolve(&floor, 3, "[]") == -1);
    assert(resolve(&floor, 3, "[3]") == -1);
    assert(resolve(&floor, 3, "[1,]") == -1);
    assert(resolve(&floor, 3, "[1") == -1);
    assert(resolve(&floor, 3, "[99999999999999]") == -1);
    puts("index and cache OK");
}
