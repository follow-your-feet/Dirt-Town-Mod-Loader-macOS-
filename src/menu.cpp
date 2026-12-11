// The loader's own page in the game's main menu: a "MAC MODS" button next to the game's menu bar opens a list of
// the loader's mods, each switched on or off (a mod folder starting with _ is off), and the mods folder.
// Changes count from the next start of the game: overrides and code mods are read at start.
#include <dirent.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "imgui.h"
#include "imgui_internal.h"
extern "C" {
#include "loader.h"
}

static char g_mods[1024];
static bool g_open, g_changed, g_de;
static ImFont *g_bold;

static const char *tr(const char *en, const char *de) { return g_de ? de : en; }

extern "C" void ml_menu_init(const char *mods, int german) {
    snprintf(g_mods, sizeof g_mods, "%s", mods);
    g_de = german;
}

static bool exists(const char *dir, const char *name, const char *tail) {
    char p[1400];
    struct stat st;
    snprintf(p, sizeof p, "%s/%s/%s", g_mods, dir, tail);
    (void)name;
    return stat(p, &st) == 0;
}

static void open_folder(void) {
    char *argv[] = {(char *)"/usr/bin/open", g_mods, NULL};
    pid_t pid;
    posix_spawn(&pid, argv[0], NULL, NULL, argv, NULL);
}

// The game's menu bar (Settings, Mods, Quit) is drawn into the "start screen" window: its paper strip is the
// light opaque colour bottom left. ponytail: found by colour; look again if the menu is restyled
static bool menu_bar(ImVec2 *lo, ImVec2 *hi, ImU32 *paper) {
    ImGuiWindow *w = ImGui::FindWindowByName("start screen");
    if (!w || !w->Active) return false;
    ImVec2 d = ImGui::GetIO().DisplaySize;
    *lo = d, *hi = ImVec2(0, 0);
    for (const ImDrawVert &v : w->DrawList->VtxBuffer) {
        ImU32 c = v.col;
        int r = c & 0xff, g = c >> 8 & 0xff, b = c >> 16 & 0xff, a = c >> 24;
        if (a == 255 && r > 215 && g > 205 && b > 170 && b < 235 && v.pos.y > d.y * 0.86f && v.pos.x < d.x * 0.45f &&
            v.pos.x > d.x * 0.06f)
            *lo = ImMin(*lo, v.pos), *hi = ImMax(*hi, v.pos), *paper = c;
    }
    return hi->x > lo->x && hi->y - lo->y > d.y * 0.02f;
}

static void button(void) {
    ImVec2 lo, hi;
    ImU32 paper = IM_COL32(236, 228, 205, 255);
    if (!menu_bar(&lo, &hi, &paper)) return;
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    float h = hi.y - lo.y, fs = h * 0.34f, pad = h * 0.2f;
    const ImU32 ink = IM_COL32(35, 30, 25, 255);
    const char *label = tr("MAC MODS", "MAC-MODS");
    ImFont *font = g_bold ? g_bold : ImGui::GetFont();
    float tw = font->CalcTextSizeA(fs, FLT_MAX, 0, label).x;
    ImVec2 a(hi.x + h * 0.25f, lo.y), z(a.x + tw + h * 0.9f + pad * 2, hi.y);   // a strip of its own beside it
    dl->AddRectFilled(ImVec2(a.x + 3, a.y + 4), ImVec2(z.x + 3, z.y + 4), IM_COL32(0, 0, 0, 60));
    dl->AddRectFilled(a, z, paper);
    ImVec2 ba(a.x + pad, a.y + h * 0.24f), bz(z.x - pad, z.y - h * 0.24f);
    bool hover = ImGui::IsMouseHoveringRect(ba, bz, false) && !g_open && ImGui::GetFrameCount() > 120;   // not a click left over from the start
    if (hover) dl->AddRectFilled(ba, bz, ink);
    dl->AddRect(ba, bz, ink, 0, 0, ImMax(2.0f, h * 0.045f));
    dl->AddText(font, fs, ImVec2((ba.x + bz.x - tw) / 2, (ba.y + bz.y - fs) / 2), hover ? paper : ink, label);
    if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) g_open = true;
}

static void page(void) {
    if (!g_open) return;
    ImVec2 d = ImGui::GetIO().DisplaySize;
    const ImU32 paper = IM_COL32(242, 233, 204, 255), ink = IM_COL32(35, 30, 25, 255), dim = IM_COL32(110, 100, 85, 255);
    float fs = d.y * 0.02f;
    ImGui::SetNextWindowPos(ImVec2(d.x / 2, d.y / 2), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(d.y * 0.6f, 0), ImVec2(d.x * 0.9f, d.y * 0.9f));
    ImGui::SetNextWindowFocus();
    ImGui::PushStyleColor(ImGuiCol_WindowBg, paper);
    ImGui::PushStyleColor(ImGuiCol_Text, ink);
    ImGui::PushStyleColor(ImGuiCol_Border, ink);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(255, 250, 235, 255));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(255, 255, 255, 255));
    ImGui::PushStyleColor(ImGuiCol_CheckMark, ink);
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(35, 30, 25, 40));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(35, 30, 25, 80));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(fs * 1.5f, fs * 1.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(fs * 0.6f, fs * 0.5f));
    ImGui::Begin("##macmods", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                           ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove);
    ImGui::PushFont(g_bold, fs * 1.6f);
    ImGui::TextUnformatted(tr("MAC MODS", "MAC-MODS"));
    ImGui::PopFont();
    ImGui::PushFont(nullptr, fs);
    ImGui::PushStyleColor(ImGuiCol_Text, dim);
    ImGui::TextUnformatted(tr("Mods of the macOS mod loader. The game's own mods are under MODS.",
                              "Mods des Mac-Modloaders. Die Mods des Spiels findest du unter MODS."));
    ImGui::TextUnformatted(tr("New mod: put its folder into the mods folder.",
                              "Neuer Mod: seinen Ordner in den Mods-Ordner legen."));
    ImGui::PopStyleColor();
    ImGui::Spacing();
    ImGui::Separator();
    DIR *dir = opendir(g_mods);
    struct dirent *e;
    char names[64][256];
    int n = 0;
    while (dir && (e = readdir(dir)) && n < 64)
        if (e->d_name[0] != '.' && e->d_type == DT_DIR) snprintf(names[n++], sizeof names[0], "%s", e->d_name);
    if (dir) closedir(dir);
    qsort(names, (size_t)n, sizeof names[0], [](const void *a, const void *b) {
        const char *x = (const char *)a, *y = (const char *)b;
        return strcasecmp(x + (*x == '_'), y + (*y == '_'));
    });
    if (!n) ImGui::TextDisabled("%s", tr("No mods yet.", "Noch keine Mods."));
    for (int i = 0; i < n; i++) {
        const char *name = names[i] + (names[i][0] == '_');
        bool on = names[i][0] != '_';
        char lib[300];
        snprintf(lib, sizeof lib, "%s.dylib", name);
        bool code = exists(names[i], name, lib), data = exists(names[i], name, "override");
        ImGui::PushID(i);
        if (ImGui::Checkbox(name, &on)) {
            char from[1400], to[1400];
            snprintf(from, sizeof from, "%s/%s", g_mods, names[i]);
            snprintf(to, sizeof to, "%s/%s%s", g_mods, on ? "" : "_", name);
            if (rename(from, to) == 0) {
                g_changed = true;
                ml_log("menu: mod %s %s", name, on ? "on" : "off");
            }
        }
        ImGui::SameLine(d.y * 0.4f);
        ImGui::TextColored(ImColor(dim), "%s", code && data ? tr("code + data", "Code + Daten")
                                  : code       ? tr("code", "Code")
                                  : data       ? tr("data", "Daten")
                                               : tr("empty", "leer"));
        ImGui::PopID();
    }
    ImGui::Separator();
    if (g_changed) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(185, 40, 30, 255));
        ImGui::TextUnformatted(tr("Restart the game to apply.", "Starte das Spiel neu, damit es gilt."));
        ImGui::PopStyleColor();
    }
    ImGui::PushStyleColor(ImGuiCol_Text, dim);
    ImGui::TextUnformatted(g_mods);
    ImGui::PopStyleColor();
    if (ImGui::Button(tr("OPEN FOLDER", "ORDNER \xc3\x96" "FFNEN"))) open_folder();
    ImGui::SameLine();
    if (ImGui::Button(tr("CLOSE", "SCHLIESSEN")) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) g_open = false;
    ImGui::PopFont();
    ImGui::End();
    ImGui::PopStyleVar(6);
    ImGui::PopStyleColor(9);
}

extern "C" void ml_menu_frame(void) {
    static bool fonts;
    if (!fonts) {   // the game's bold face for titles and buttons, if it has one
        fonts = true;
        for (ImFont *f : ImGui::GetIO().Fonts->Fonts) {
            ml_log("ui: font '%s'", f->GetDebugName());
            if (!g_bold && strstr(f->GetDebugName(), "Bold")) g_bold = f;
        }
    }
    if (!ImGui::FindWindowByName("start screen") || !ImGui::FindWindowByName("start screen")->Active) {
        g_open = false;
        return;
    }
    button();
    page();
}
