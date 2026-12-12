// World to screen, for mods that draw over the game (ImGui). The game's main loop keeps its view (position, yaw, pitch,
// fov, roll) in its own frame, as it keeps the site: at a fixed distance below the site. The loader builds the game's
// camera from it (0x10065dce0, as the game does for its labels) and projects with the game's own function
// (0x100069348). Dirt Town 0.2.x beta (UUID D1551B69).
#include "loader.h"
#include <string.h>

#define VIEW_BELOW_SITE 0xed80   // View: double x, y, z, pad; float yaw, pitch, fov (deg), roll
#define BUILD 0x10065dce0        // Camera build(const View *, float width, float height), returned through x8
#define PROJECT 0x100069348      // bool project(const Camera *, const double world[3], float screen[2])

typedef struct { uint8_t b[0x50]; } Camera;   // +0 double x, y, z; +0x20 forward; +0x30 up; +0x40 fov, width, height

static Camera (*g_build)(const void *view, float w, float h);
static int (*g_project)(const Camera *, const double *, float *);
uintptr_t ml_site_now;   // set by each site step
int ml_site_age;         // frames since the last site step
float ml_disp_w, ml_disp_h;

int ml_to_screen(const double world[3], float out[2]) {
    if (!g_project || !ml_site_now || ml_site_age > 30 || ml_disp_w < 64) return 0;
    Camera c = g_build((void *)(ml_site_now - VIEW_BELOW_SITE), ml_disp_w, ml_disp_h);
    return g_project(&c, world, out);
}

void ml_camera_init(void) {
    static const uint8_t build_code[16] = {0xff, 0x83, 0x01, 0xd1, 0xeb, 0x2b, 0x02, 0x6d,
                                           0xe9, 0x23, 0x03, 0x6d, 0xf4, 0x4f, 0x04, 0xa9};
    static const uint8_t project_code[16] = {0x04, 0x80, 0x40, 0xad, 0x21, 0x08, 0x40, 0xad,
                                             0x03, 0x00, 0xc0, 0x3d, 0x21, 0xd4, 0xe3, 0x4e};
    uintptr_t s = ml_slide();
    if (memcmp((void *)(BUILD + s), build_code, 16) || memcmp((void *)(PROJECT + s), project_code, 16)) {
        ml_log("camera: not this game build, no world to screen");
        return;
    }
    g_build = (Camera(*)(const void *, float, float))(BUILD + s);
    g_project = (int (*)(const Camera *, const double *, float *))(PROJECT + s);
}
