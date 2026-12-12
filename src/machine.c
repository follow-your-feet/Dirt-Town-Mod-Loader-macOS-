// Machines of the running site, for mods: the build's offsets and vtable slots live here, not in each mod.
// Dirt Town 0.2.x beta (UUID D1551B69); docs/REVERSE_ENGINEERING.md, "Machines".
#include "loader.h"
#include <math.h>
#include <string.h>

#define MACHINES 0x14140     // site: std::vector<Machine*> (0.2.0: 0x147c0)
#define CONTROLLED 0x144e4   // site: int, index of the local player's machine; on foot their walker (0.2.0: 0x14b74)
#define SLOT_POSE 0xe0       // double x, y, z through x8 (0.2.0: 0xb8)
#define SLOT_FORWARD 0x120   // float x, y, z in x0/x1 (0.2.0: 0xf8)

uintptr_t *ml_machines(uintptr_t site, size_t *n) {
    uintptr_t *b = *(uintptr_t **)(site + MACHINES), *e = *(uintptr_t **)(site + MACHINES + 8);
    *n = b && e > b ? (size_t)(e - b) : 0;
    return b;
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

float ml_yaw(uintptr_t m) {
    Fwd f = ((Fwd(*)(uintptr_t))(*(void ***)m)[SLOT_FORWARD / 8])(m);
    float v[4];
    memcpy(v, &f, 16);
    return atan2f(v[0], v[2]);
}

int ml_is_walker(uintptr_t m) { return memcmp((char *)m + 8, "walker", 6) == 0; }
