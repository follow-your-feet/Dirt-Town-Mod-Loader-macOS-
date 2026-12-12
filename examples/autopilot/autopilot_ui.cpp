// The autopilot's keys, its status line, the network tool's hint and the stakes drawn over the world, with Dear ImGui
// at the end of each of the game's frames. With the tool out, the stake (or else stretch) nearest the crosshair, the
// screen's middle, is the one aimed at.
#include "imgui.h"
#include <math.h>
#include <stdio.h>

extern "C" {
typedef struct { float x, y, z; int type; } Node;
typedef struct { int a, b; unsigned char g[2]; char owner[16]; } Link;
typedef struct { float x, z; int node, rev; } Way;
extern Node ap_nodes[];
extern int ap_nn;
extern Link ap_links[];
extern int ap_nl;
extern Way ap_path[];
extern int ap_np;
extern volatile int ap_recording, ap_driving, ap_show, ap_tool, ap_foot, ap_cmd;
extern volatile int ap_sel_node, ap_sel_link, ap_chain, ap_choice;
extern char ap_status[256];
int ml_to_screen(const double world[3], float out[2]);
void autopilot_ui_frame(void);
}

#define POLE 2.2   // metres: a stake's height
static const ImU32 BALL[3] = {IM_COL32(245, 245, 240, 255), IM_COL32(90, 220, 90, 255), IM_COL32(240, 80, 60, 255)};
static const char *TYPE[3] = {"", "LOAD", "TIP"};
static const ImU32 ROAD = IM_COL32(60, 205, 235, 230), BACK = IM_COL32(255, 160, 40, 235), OWN = IM_COL32(190, 120, 255, 235);

static bool screen(float x, double y, float z, ImVec2 &out) {
    double w[3] = {x, y, z};
    float s[2];
    if (!ml_to_screen(w, s)) return false;
    out = ImVec2(s[0], s[1]);
    return true;
}

static void draw(ImDrawList *dl) {
    ImVec2 mid(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f), a, b;
    float best = 30 * 30;   // px: this close to the crosshair is aimed at
    int sel_node = -1, sel_link = -1;
    for (int i = 0; i < ap_nl; i++) {
        const Link &l = ap_links[i];
        const Node &na = ap_nodes[l.a], &nb = ap_nodes[l.b];
        if (!screen(na.x, na.y + 0.4, na.z, a) || !screen(nb.x, nb.y + 0.4, nb.z, b)) continue;
        bool back = l.g[0] == 2 || l.g[1] == 2;
        dl->AddLine(a, b, back ? BACK : l.owner[0] ? OWN : ROAD, l.owner[0] ? 2.5f : 3.5f);
        ImVec2 m((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
        if (back) {   // an arrow the way it is backed up
            ImVec2 d = l.g[0] == 2 ? ImVec2(b.x - a.x, b.y - a.y) : ImVec2(a.x - b.x, a.y - b.y);
            float len = sqrtf(d.x * d.x + d.y * d.y);
            if (len > 20) {
                d = ImVec2(d.x / len * 9, d.y / len * 9);
                dl->AddTriangleFilled(ImVec2(m.x + d.x, m.y + d.y), ImVec2(m.x - d.x - d.y * 0.7f, m.y - d.y + d.x * 0.7f),
                                      ImVec2(m.x - d.x + d.y * 0.7f, m.y - d.y - d.x * 0.7f), BACK);
            }
        }
        if (l.owner[0]) dl->AddText(ImVec2(m.x + 6, m.y + 4), OWN, l.owner);
        float dx = m.x - mid.x, dy = m.y - mid.y;
        if (dx * dx + dy * dy < best) best = dx * dx + dy * dy, sel_link = i;
    }
    if (ap_driving)   // the planned way, on top
        for (int i = 1; i < ap_np; i++)
            if (screen(ap_path[i - 1].x, ap_nodes[ap_path[i - 1].node].y + 0.5, ap_path[i - 1].z, a) &&
                screen(ap_path[i].x, ap_nodes[ap_path[i].node].y + 0.5, ap_path[i].z, b))
                dl->AddLine(a, b, IM_COL32(120, 255, 120, 200), 5);
    best = 30 * 30;   // a stake before a stretch
    for (int i = 0; i < ap_nn; i++) {
        const Node &n = ap_nodes[i];
        if (!screen(n.x, n.y, n.z, a) || !screen(n.x, n.y + POLE, n.z, b)) continue;
        dl->AddLine(a, b, IM_COL32(250, 250, 245, 230), 2);
        dl->AddCircleFilled(b, n.type ? 8 : 6, BALL[n.type]);
        dl->AddCircle(b, n.type ? 8 : 6, IM_COL32(40, 40, 40, 160), 0, 1);
        if (n.type) dl->AddText(ImVec2(b.x + 11, b.y - 8), IM_COL32(255, 255, 255, 255), TYPE[n.type]);
        float dx = b.x - mid.x, dy = b.y - mid.y;
        if (dx * dx + dy * dy < best) best = dx * dx + dy * dy, sel_node = i;
    }
    if (ap_choice > 0 && ap_choice <= ap_nn) {   // the stake the job in a machine goes to
        const Node &n = ap_nodes[ap_choice - 1];
        if (screen(n.x, n.y + POLE, n.z, b)) dl->AddCircle(b, 16, IM_COL32(255, 220, 40, 255), 0, 3);
    }
    if (!ap_tool) {
        ap_sel_node = ap_sel_link = -1;
        return;
    }
    ap_sel_node = sel_node, ap_sel_link = sel_node >= 0 ? -1 : sel_link;
    if (ap_chain >= 0 && ap_chain < ap_nn) {   // the next stake joins the last one: a line to the crosshair
        const Node &n = ap_nodes[ap_chain];
        if (screen(n.x, n.y + 0.4, n.z, a)) dl->AddLine(a, mid, IM_COL32(255, 255, 255, 120), 2);
    }
    const char *hint = 0;
    if (sel_node >= 0) {
        const Node &n = ap_nodes[sel_node];
        if (screen(n.x, n.y + POLE, n.z, b)) dl->AddCircle(b, 14, IM_COL32(255, 255, 255, 255), 0, 3), a = b;
        hint = "click: join  F12: road/load/tip  shift F12: remove  F5: send the machine here";
    } else if (ap_sel_link >= 0) {
        const Link &l = ap_links[ap_sel_link];
        const Node &na = ap_nodes[l.a], &nb = ap_nodes[l.b];
        if (screen((na.x + nb.x) * 0.5f, (na.y + nb.y) * 0.5 + 0.4, (na.z + nb.z) * 0.5f, b))
            dl->AddCircle(b, 12, IM_COL32(255, 255, 255, 255), 0, 3), a = b;
        hint = "F12: forward / backed up one way / the other  shift F12: remove";
    }
    if (hint) dl->AddText(ImVec2(a.x + 18, a.y + 6), IM_COL32(255, 255, 255, 255), hint);
}

static void label(ImDrawList *dl, const char *text, float y, ImU32 color) {
    ImGuiIO &io = ImGui::GetIO();
    ImVec2 size = ImGui::CalcTextSize(text), pos(io.DisplaySize.x * 0.5f - size.x * 0.5f, y);
    dl->AddRectFilled(ImVec2(pos.x - 8, pos.y - 4), ImVec2(pos.x + size.x + 8, pos.y + size.y + 4), 0x73100e0c, 6);
    dl->AddText(pos, color, text);
}

void autopilot_ui_frame(void) {
    ImGuiIO &io = ImGui::GetIO();
    // Keys the game leaves free: 0, F4 to F6, F12 (the game has F7 to F9, macOS F10 and F11). ponytail: fixed keys;
    // the controls window could rebind them, as the shovel's
    if (!io.WantTextInput) {
        bool shift = io.KeyShift;
        if (ImGui::IsKeyPressed(ImGuiKey_F4, false)) ap_cmd = shift ? 6 : 1;
        if (ImGui::IsKeyPressed(ImGuiKey_F5, false)) ap_cmd = 2;
        if (ImGui::IsKeyPressed(ImGuiKey_F6, false)) {
            if (shift) ap_show = !ap_show;
            else ap_cmd = 3;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F12, false)) ap_cmd = ap_tool ? (shift ? 5 : 4) : ap_foot ? 0 : shift ? 8 : 7;
        if (ImGui::IsKeyPressed(ImGuiKey_0, false) && ap_foot) ap_tool = !ap_tool, ap_chain = -1;
        for (int k = ImGuiKey_1; k <= ImGuiKey_9; k++)   // the game's tools and the shovel put it away
            if (ImGui::IsKeyPressed((ImGuiKey)k, false)) ap_tool = 0;
    }
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    if (ap_show || ap_tool || ap_recording) draw(dl);
    else ap_sel_node = ap_sel_link = -1;
    if (ap_tool)
        label(dl, "NETWORK TOOL   click: stake   shift click: new chain   F12 / shift F12 on a stake or stretch   0: put away",
              io.DisplaySize.y - 140, IM_COL32(255, 255, 255, 255));
    if (!ap_recording && !ap_driving && !ap_status[0]) return;
    char line[300];
    snprintf(line, sizeof line, "%s%s", ap_recording ? "REC  " : ap_driving ? "AUTOPILOT  " : "", ap_status);
    label(dl, line, 40, ap_recording ? IM_COL32(255, 70, 70, 255) : IM_COL32(255, 255, 255, 255));
}
