// Dirt Town staging3, C490278E, arm64. Call on the game thread, after the site's step.
#pragma once
#include "macloader.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace station {
struct Row { const char *id, *title, *icon; uint64_t kind; };
struct Catalog { const Row *data; size_t count; };
enum class Action { Beside, Station, Return };
struct Order {
    std::string id, attachment;
    bool deliver, tilt = false, station, thumb = true, tailgate = true;
    int machine = -1;  // a catalog request, never machine zero
    bool extra = false;
};
struct Footprint {
    float x0, x1, z0, z1;
    uint64_t reserved;
    void *begin, *end, *capacity;
    ~Footprint() { ::operator delete(begin); }
};
static_assert(sizeof(Row) == 32 && sizeof(Footprint) == 48);
static_assert(offsetof(Order, deliver) == 0x30 && offsetof(Order, machine) == 0x38 && offsetof(Order, extra) == 0x3c);

static Catalog (*catalog)();
static int (*findOwned)(uintptr_t, int, const std::string *);
static void (*order)(uintptr_t, const Order *);
static bool (*bounds)(uintptr_t, size_t, int, Footprint *);
static bool (*fits)(uintptr_t, const Footprint *, float, float, float, int, void *);

static inline bool init() {
    if (ml_game_build() != ML_GAME_C490278E) return false;
    uintptr_t s = ml_slide();
    catalog = (decltype(catalog))(s + 0x1003d0390);
    findOwned = (decltype(findOwned))(s + 0x10090b434);
    order = (decltype(order))(s + 0x10093acec);
    bounds = (decltype(bounds))(s + 0x10092bb28);
    fits = (decltype(fits))(s + 0x100932f5c);
    return !memcmp((void *)catalog, "\xff\x43\x04\xd1\xfc\x6f\x0b\xa9\xfa\x67\x0c\xa9\xf8\x5f\x0d\xa9", 16)
        && !memcmp((void *)findOwned, "\xff\x43\x02\xd1\xe9\x23\x02\x6d\xfc\x6f\x03\xa9\xfa\x67\x04\xa9", 16)
        && !memcmp((void *)order, "\xff\x03\x03\xd1\xf8\x5f\x08\xa9\xf6\x57\x09\xa9\xf4\x4f\x0a\xa9", 16)
        && !memcmp((void *)bounds, "\xfc\x6f\xba\xa9\xfa\x67\x01\xa9\xf8\x5f\x02\xa9\xf6\x57\x03\xa9", 16)
        && !memcmp((void *)fits, "\xff\xc3\x04\xd1\xef\x3b\x09\x6d\xed\x33\x0a\x6d\xeb\x2b\x0b\x6d", 16);
}

static bool solo(uintptr_t site) {
    return site && !*(uint8_t *)(site + 0x14ec0) && *(int *)(site + 0x14834) == 0;
}

static bool busy(uintptr_t site) { return *(uint8_t *)(site + 0x106e0) != 0; }

struct Item { std::string id, title; int kind; };
static std::vector<Item> items() {
    Catalog c = catalog();
    std::vector<Item> result;
    if (!c.data || c.count > 4096) return result;
    for (size_t i = 0; i < c.count; i++) {
        auto &r = c.data[i];
        int kind = r.kind & 0xffff;
        if (!r.id || !*r.id || !r.title || !*r.title || kind < 0x100 || kind > 0x101) continue;
        result.push_back({r.id, r.title, kind});
    }
    return result;
}

static int owned(uintptr_t site, const std::string &id) {
    int i = findOwned(site, 0, &id);
    size_t n;
    uintptr_t *machines = ml_machines(site, &n);
    return i >= 0 && (size_t)i < n && machines[i] && !ml_is_walker(machines[i]) ? i : -1;
}

// Use the game's collision test on the whole machine before moving it. Leave it
// where the station put it when there's no clear ground near the player.
static bool beside(uintptr_t site, size_t i, uintptr_t player) {
    size_t n;
    uintptr_t *machines = ml_machines(site, &n);
    if (i >= n || !machines[i] || machines[i] == player) return false;
    Footprint f{};
    if (!bounds(site, i, 0, &f)) return false;
    float r = std::hypot(std::max(fabsf(f.x0), fabsf(f.x1)), std::max(fabsf(f.z0), fabsf(f.z1)));
    if (!std::isfinite(r) || r <= 0 || r > 100) return false;
    double p[3];
    ml_pose(player, p);
    float yaw = ml_yaw(player);
    for (float distance = r + 2; distance <= r + 20; distance += 2) {
        for (int k = 0; k < 24; ++k) {
            float a = yaw + (k % 2 ? -1 : 1) * ((k + 1) / 2) * (3.14159265f / 12);
            float x = p[0] + distance * sinf(a), z = p[2] + distance * cosf(a);
            if (fits(site, &f, x, z, yaw, 1, nullptr))
                return ml_place(site, machines[i], x, z, yaw) == 0;
        }
    }
    return false;
}

// Only undo a matched pair of changes made inside this one synchronous order.
// Never restore a saved balance across a tick or suppress normal station fees.
static bool refund(double before, double spent, double &balance, double &expenses) {
    double fee = expenses - spent;
    if (!(fee > 0 && fabs((before - balance) - fee) < .00001)) return false;
    balance = before;
    expenses = spent;
    return true;
}

static const char *run(uintptr_t site, const std::string &id, Action action, bool free) {
    if (!solo(site)) return "Single player only";
    uintptr_t player = ml_controlled(site);
    if (!player || !ml_is_walker(player)) return "Step out of your machine first";
    if (busy(site)) return "Another station order is in progress";
    unsigned limits = ml_station_limits();
    if (action == Action::Beside && (limits & ML_STATION_NO_BESIDE))
        return "Remote placement disabled";
    if (action != Action::Return && (limits & ML_STATION_BOARD_DELIVERY))
        return "Order equipment on the station board";
    if (limits & ML_STATION_NO_REFUND) free = false;
    auto list = items();
    auto it = std::find_if(list.begin(), list.end(), [&](const Item &item) { return item.id == id; });
    if (it == list.end()) return "Item no longer available";
    int i = owned(site, id);
    if (action == Action::Station && i >= 0 && (limits & ML_STATION_NO_BESIDE))
        return "Already on site. Drive or tow it back";
    if (action == Action::Return && i < 0) return "None of yours on site";
    if (action == Action::Beside && i >= 0)
        return beside(site, i, player) ? "Moved beside you" : "No clear spot nearby";
    // A second lookup by model can select another copy after a successful
    // return. Track only the original instance across this synchronous call.
    uintptr_t returning = 0;
    if (action == Action::Return) {
        size_t count;
        auto machines = ml_machines(site, &count);
        if (size_t(i) >= count || !machines[i]) return "None of yours on site";
        returning = machines[i];
    }
    Order request{id, {}, action != Action::Return, false, action == Action::Station};
    double &balance = *(double *)(site + 0x10740), &expenses = *(double *)(site + 0x10760);
    double before = balance, spent = expenses;
    order(site, &request);
    if (returning) {
        size_t count;
        auto machines = ml_machines(site, &count);
        for (size_t j = 0; j < count; ++j)
            if (machines[j] == returning)
                return busy(site) ? "Return requested" : "Station declined the return";
        return "Sent back";
    }
    if (free && action != Action::Return && balance < before) {
        if (!refund(before, spent, balance, expenses)) return "Check the station. Fee could not be matched.";
        ml_log("spawner: %s delivery fee refunded", id.c_str());
    }
    i = owned(site, id);
    if (i < 0) return "No delivery yet. Check the station.";
    if (action == Action::Station) return "Requested at the forward station";
    return beside(site, i, player) ? "Delivered beside you" : "No clear spot. Left at delivery point.";
}
}  // namespace station
