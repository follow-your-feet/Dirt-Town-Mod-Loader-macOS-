// Machines of the running site, for mods: the build's offsets and vtable slots live here, not in each mod.
// Dirt Town 0.2.x beta and staging3; docs/REVERSE_ENGINEERING.md, "Machines".
#include "loader.h"
#include <math.h>
#include <string.h>

#define MACHINES ML_GAME_VALUE(0x14140, 0x143b0, 0x14480, 0x14760)     // site: std::vector<Machine*> (0.2.0: 0x147c0)
#define CONTROLLED ML_GAME_VALUE(0x144e4, 0x14774, 0x14844, 0x14b24)   // site: int, index of the local player's machine; on foot their walker (0.2.0: 0x14b74)
#define SLOT_POSE ML_GAME_VALUE(0xe0, 0xf0, 0xf0, 0xf0)       // double x, y, z through x8 (0.2.0: 0xb8)
#define SLOT_FORWARD ML_GAME_VALUE(0x120, 0x130, 0x130, 0x130)   // float x, y, z in x0/x1 (0.2.0: 0xf8)
#define GROUND ML_GAME_VALUE(0x10088e278, 0x1008df07c, 0x1008e85c8, 0x1008bc700)   // float ground(Site*, float x, float z): the height the game stands machines on
#define PLACE ML_GAME_VALUE(0x100a34000, 0x100a92904, 0x100a9e834, 0x100a63d44)    // void place(Site*, size_t machine, u64 0, float x, float z, float yaw): summon, bring
static const uint8_t GROUND_CODE[16] = {0x08, 0x14, 0x40, 0x91, 0x09, 0x28, 0x6a, 0xb9,
                                        0x23, 0x01, 0x22, 0x1e, 0x02, 0xb4, 0x77, 0xbd};
static const uint8_t STAGING_GROUND_CODE[16] = {0x08, 0x14, 0x40, 0x91, 0x09, 0x30, 0x6a, 0xb9,
                                                0x23, 0x01, 0x22, 0x1e, 0x02, 0xbc, 0x77, 0xbd};
static const uint8_t B358_GROUND_CODE[16] = {0x08, 0x14, 0x40, 0x91, 0x09, 0x58, 0x6a, 0xb9,
                                             0x23, 0x01, 0x22, 0x1e, 0x02, 0xfc, 0x77, 0xbd};
static const uint8_t CF5E_GROUND_CODE[16] = {0x08, 0x14, 0x40, 0x91, 0x09, 0x10, 0x6a, 0xb9,
                                            0x23, 0x01, 0x22, 0x1e, 0x02, 0xa4, 0x77, 0xbd};
static const uint8_t PLACE_CODE[16] = {0xe9, 0x23, 0xbc, 0x6d, 0xf6, 0x57, 0x01, 0xa9,
                                       0xf4, 0x4f, 0x02, 0xa9, 0xfd, 0x7b, 0x03, 0xa9};

uintptr_t *ml_machines(uintptr_t site, size_t *n) {
    *n = ml_vec_n(site + MACHINES, sizeof(uintptr_t));
    return *(uintptr_t **)(site + MACHINES);
}

uintptr_t ml_controlled(uintptr_t site) {
    size_t n;
    uintptr_t *b = ml_machines(site, &n);
    int i = *(int *)(site + CONTROLLED);
    return i >= 0 && (size_t)i < n ? b[i] : 0;
}

typedef struct { double x, y, z; uint64_t pad; } Pose;   // not all doubles: returned through x8, as the game does
typedef struct { uint64_t lo, hi; } Fwd;

void ml_pose(uintptr_t m, double out[3]) {
    Pose p = ((Pose(*)(uintptr_t))(*(void ***)m)[SLOT_POSE / 8])(m);
    out[0] = p.x, out[1] = p.y, out[2] = p.z;
}

void ml_forward(uintptr_t m, float out[3]) {
    Fwd f = ((Fwd(*)(uintptr_t))(*(void ***)m)[SLOT_FORWARD / 8])(m);
    memcpy(out, &f, 12);
}

float ml_yaw(uintptr_t m) {
    float v[3];
    ml_forward(m, v);
    return atan2f(v[0], v[2]);
}

int ml_is_walker(uintptr_t m) { return memcmp((char *)m + 8, "walker", 6) == 0; }

static int build_ok(uintptr_t at, const uint8_t code[16], int *checked) {
    if (!*checked) {
        *checked = memcmp((void *)(at + ml_slide()), code, 16) ? -1 : 1;
        if (*checked < 0) ml_log("machine: %lx is not this game build's", (unsigned long)at);
    }
    return *checked > 0;
}

float ml_ground(uintptr_t site, float x, float z) {
    static int checked;
    if (!site || !build_ok(GROUND, ML_GAME_VALUE(GROUND_CODE, STAGING_GROUND_CODE, B358_GROUND_CODE, CF5E_GROUND_CODE), &checked)) return NAN;
    return ((float (*)(uintptr_t, float, float))(GROUND + ml_slide()))(site, x, z);
}

int ml_place(uintptr_t site, uintptr_t m, float x, float z, float yaw) {
    static int checked;
    size_t n;
    if (!site || !m) return -1;
    uintptr_t *b = ml_machines(site, &n);
    if (m == ml_controlled(site) || !build_ok(PLACE, PLACE_CODE, &checked)) return -1;
    for (size_t i = 0; i < n; i++)
        if (b[i] == m) {
            ((void (*)(uintptr_t, size_t, uint64_t, float, float, float))(PLACE + ml_slide()))(site, i, 0, x, z, yaw);
            return 0;
        }
    return -1;
}
