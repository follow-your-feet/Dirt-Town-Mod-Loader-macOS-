// Exercise the station requests without a game or save.
#include "../examples/spawner/station.h"
#include <cassert>
#include <cstdio>

using namespace station;
static uintptr_t machines[] = {100, 0};
static bool clearGround = true;
static int orders, moves;
static unsigned limits;
unsigned ml_station_limits() { return limits; }
static double &cash(uintptr_t s) { return *(double *)(s + 0x10740); }
static double &spent(uintptr_t s) { return *(double *)(s + 0x10760); }

void ml_log(const char *, ...) {}
static uint32_t build;
uint32_t ml_game_build() { return build; }
uintptr_t ml_slide() { assert(false && "unsupported build tried to access the game"); return 0; }
uintptr_t ml_controlled(uintptr_t) { return machines[0]; }
int ml_is_walker(uintptr_t m) { return m == 100; }
uintptr_t *ml_machines(uintptr_t, size_t *n) { *n = 2; return machines; }
void ml_pose(uintptr_t, double p[3]) { p[0] = p[1] = p[2] = 0; }
float ml_yaw(uintptr_t) { return 0; }
int ml_place(uintptr_t, uintptr_t m, float x, float z, float) {
    assert(m == 200 && hypotf(x, z) >= 7);
    ++moves;
    return 0;
}

int main() {
    for (auto id : {0u, ML_GAME_D2C66119, ML_GAME_35805539}) {
        build = id;
        assert(!station::init());
    }
    alignas(16) static unsigned char site[0x16000];
    uintptr_t s = (uintptr_t)site;
    catalog = [] {
        static Row rows[] = {{"rig","Test machine","",0x100}, {"tool","Bucket","",0x101},
                             {"trailer","Not available","",0x102}, {nullptr,nullptr,nullptr,0}};
        return Catalog{rows, 4};
    };
    findOwned = [](uintptr_t, int, const std::string *) { return machines[1] ? 1 : -1; };
    order = [](uintptr_t s, const Order *o) {
        assert(o->machine == -1 && !o->extra && o->id == "rig" && o->attachment.empty());
        if (!orders) assert(!o->station);
        ++orders;
        if (o->deliver && !machines[1]) { cash(s) -= 200; spent(s) += 200; }
        machines[1] = o->deliver ? 200 : 0;
    };
    bounds = [](uintptr_t, size_t, int, Footprint *f) { f->x1 = 3; f->z1 = 4; return true; };
    fits = [](uintptr_t, const Footprint *, float, float, float, int, void *) { return clearGround; };
    assert(items().size() == 2);
    auto bring = [&] { run(s, "rig", Action::Beside, true); };
    run(s, "unknown", Action::Beside, true);
    run(s, "rig", Action::Return, false);
    site[0x14ec0] = 1; bring(); site[0x14ec0] = 0;
    site[0x14834] = 1; bring(); site[0x14834] = 0;
    site[0x106e0] = 1; bring(); site[0x106e0] = 0;
    machines[0] = 999; bring(); machines[0] = 100;
    assert(!moves && !orders);
    cash(s) = 325.5;
    bring();
    assert(orders == 1 && moves == 1 && cash(s) == 325.5 && spent(s) == 0);
    bring();
    assert(orders == 1 && moves == 2);
    clearGround = false;
    bring();
    assert(moves == 2);
    run(s, "rig", Action::Return, true);
    assert(!machines[1]);
    run(s, "rig", Action::Station, false);
    assert(orders == 3 && moves == 2 && cash(s) == 125.5 && spent(s) == 200);
    assert(!refund(400, 0, cash(s), spent(s)) && cash(s) == 125.5);
    limits = ML_STATION_NO_BESIDE | ML_STATION_NO_REFUND;
    bring();
    run(s, "rig", Action::Station, true);
    assert(orders == 3 && moves == 2);
    run(s, "rig", Action::Return, true);
    bring();
    assert(orders == 4 && moves == 2 && !machines[1]);
    limits |= ML_STATION_BOARD_DELIVERY;
    run(s, "rig", Action::Station, true);
    assert(orders == 4 && !machines[1]);
    limits = ML_STATION_NO_REFUND;
    run(s, "rig", Action::Station, true);
    assert(orders == 5 && cash(s) == -74.5 && spent(s) == 400);
    limits = 0;
    order = [](uintptr_t, const Order *) {}; // rejected, same instance
    assert(!strcmp(run(s, "rig", Action::Return, true), "Station declined the return"));
    order = [](uintptr_t, const Order *) { machines[1] = 300; }; // second copy in the same slot
    assert(!strcmp(run(s, "rig", Action::Return, true), "Sent back"));
    order = [](uintptr_t, const Order *) { site[0x106e0] = 1; };
    assert(!strcmp(run(s, "rig", Action::Return, true), "Return requested"));
    puts("spawner checks passed");
}
