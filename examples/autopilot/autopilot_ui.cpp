// The autopilot's keys, its status line and the route drawn over the world, with Dear ImGui at the end of each of the
// game's frames. The point nearest the crosshair (the screen's middle) is the selected one.
#include "imgui.h"
#include <math.h>
#include <stdio.h>

extern "C" {
typedef struct { float x, y, z, v; int stop; } Pt;
extern Pt g_route[];
extern int g_n;
extern volatile int ap_recording, ap_driving, ap_show, ap_loop, ap_cmd, ap_sel;
extern char ap_status[256];
int ml_to_screen(const double world[3], float out[2]);
void autopilot_ui_frame(void);
}

static const ImU32 STOP_COLOR[3] = {0xffffd040, 0xff40c0ff, 0xff4080ff};   // ABGR: route cyan-ish, load amber, unload
static const char *STOP_NAME[3] = {"", "load", "unload"};

static void draw_route(ImDrawList *dl) {
    ImVec2 mid(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f);
    float best = 30 * 30;   // px: a point this close to the crosshair is selected
    int sel = -1;
    ImVec2 prev;
    int have_prev = 0;
    for (int i = 0; i < g_n; i++) {
        double w[3] = {g_route[i].x, g_route[i].y + 0.3, g_route[i].z};
        float s[2];
        if (!ml_to_screen(w, s)) { have_prev = 0; continue; }
        ImVec2 p(s[0], s[1]);
        if (have_prev) dl->AddLine(prev, p, 0xb0ffd040, 3);
        prev = p, have_prev = 1;
        int st = g_route[i].stop;
        dl->AddCircleFilled(p, st ? 9 : 4, STOP_COLOR[st]);
        if (st) dl->AddText(ImVec2(p.x + 12, p.y - 8), 0xffffffff, STOP_NAME[st]);
        float dx = p.x - mid.x, dy = p.y - mid.y;
        if (dx * dx + dy * dy < best) best = dx * dx + dy * dy, sel = i;
    }
    ap_sel = sel;
    double w[3] = {sel >= 0 ? g_route[sel].x : 0.0, sel >= 0 ? g_route[sel].y + 0.3 : 0.0, sel >= 0 ? g_route[sel].z : 0.0};
    float s[2];
    if (sel >= 0 && ml_to_screen(w, s)) {
        dl->AddCircle(ImVec2(s[0], s[1]), 14, 0xffffffff, 0, 3);
        char t[96];
        snprintf(t, sizeof t, "%d  %.1f m/s%s%s  F12 stop, shift F12 remove", sel, g_route[sel].v,
                 g_route[sel].stop ? "  " : "", STOP_NAME[g_route[sel].stop]);
        dl->AddText(ImVec2(s[0] + 18, s[1] + 6), 0xffffffff, t);
    }
}

void autopilot_ui_frame(void) {
    ImGuiIO &io = ImGui::GetIO();
    // Keys the game leaves free (F7 replays, F8 marks, F9 records a take). ponytail: fixed keys; the loader's settings
    // could let players rebind them, as for the shovel
    if (!io.WantTextInput) {
        bool shift = io.KeyShift;
        if (ImGui::IsKeyPressed(ImGuiKey_F4, false)) ap_cmd = 1;
        if (ImGui::IsKeyPressed(ImGuiKey_F5, false)) {
            if (shift) {
                ap_loop = !ap_loop;
                snprintf(ap_status, sizeof ap_status, "loop %s", ap_loop ? "on" : "off");
            } else ap_cmd = 2;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F6, false)) {
            if (shift) ap_show = !ap_show;   // F10 and F11 belong to macOS
            else ap_cmd = 3;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F12, false)) ap_cmd = shift ? 5 : 4;
    }
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    if (ap_show && g_n) draw_route(dl);
    else ap_sel = -1;
    if (!ap_recording && !ap_driving && !ap_status[0]) return;
    char line[300];
    snprintf(line, sizeof line, "%s%s%s", ap_recording ? "REC  " : ap_driving ? "AUTOPILOT  " : "", ap_loop ? "" : "[once]  ",
             ap_status);
    ImVec2 size = ImGui::CalcTextSize(line), pos(io.DisplaySize.x * 0.5f - size.x * 0.5f, 40);
    dl->AddRectFilled(ImVec2(pos.x - 8, pos.y - 4), ImVec2(pos.x + size.x + 8, pos.y + size.y + 4), 0x73100e0c, 6);
    dl->AddText(pos, ap_recording ? 0xff4040ff : 0xffffffff, line);
}
