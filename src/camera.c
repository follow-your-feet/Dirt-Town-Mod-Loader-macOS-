// World to screen, for mods that draw over the game (ImGui). The game's main loop keeps its view (position, yaw, pitch,
// fov, roll) in its own frame, as it keeps the site: at a fixed distance below the site. The loader builds the game's
// camera from it and projects with the game's own function, as it does for its labels.
#include "loader.h"
#include <math.h>
#include <string.h>

#define VIEW_BELOW_SITE 0xed80   // View: double x, y, z, pad; float yaw, pitch, fov (deg), roll
#define BUILD ML_GAME_VALUE(0x10065dd84, 0x1006acae0, 0x1006b4fbc, 0x10069af4c)        // Camera build(const View *, float width, float height), returned through x8
#define PROJECT ML_GAME_VALUE(0x100069348, 0x10006a4ec, 0x10006c67c, 0x10006b9c8)      // bool project(const Camera *, const double world[3], float screen[2])

// +0 double x, y, z; +0x20 float forward; +0x30 right; +0x40 fov (deg), width, height. project: depth along forward,
// x = (1 + right.d / (depth tan(fov / 2) width / height)) width / 2, y = (1 - up.d / (depth tan(fov / 2))) height / 2.
typedef struct { uint8_t b[0x50]; } Camera;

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

int ml_screen_ray(const float screen[2], double origin[3], double dir[3]) {
    if (!g_project || !ml_site_now || ml_site_age > 30 || ml_disp_w < 64) return 0;
    Camera c = g_build((void *)(ml_site_now - VIEW_BELOW_SITE), ml_disp_w, ml_disp_h);
    float f[3], r[3], fov, w, h;
    memcpy(origin, c.b, 24), memcpy(f, c.b + 0x20, 12), memcpy(r, c.b + 0x30, 12);
    memcpy(&fov, c.b + 0x40, 4), memcpy(&w, c.b + 0x44, 4), memcpy(&h, c.b + 0x48, 4);
    double t = tan(fov * M_PI / 360), nx = screen[0] / (w / 2) - 1, ny = 1 - screen[1] / (h / 2);
    double u[3] = {f[1] * r[2] - f[2] * r[1], f[2] * r[0] - f[0] * r[2], f[0] * r[1] - f[1] * r[0]};
    for (int flip = 0; flip < 2; flip++) {   // up is forward x right or right x forward: the one that projects back
        double len = 0, p[3];
        float back[2];
        for (int i = 0; i < 3; i++) dir[i] = f[i] + r[i] * nx * t * w / h + (flip ? -u[i] : u[i]) * ny * t;
        for (int i = 0; i < 3; i++) len += dir[i] * dir[i];
        for (int i = 0; i < 3; i++) dir[i] /= sqrt(len), p[i] = origin[i] + dir[i] * 10;
        if (g_project(&c, p, back) && fabsf(back[0] - screen[0]) < 2 && fabsf(back[1] - screen[1]) < 2) return 1;
    }
    return 0;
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
