// The loader's own page in the game's main menu: a "MAC MODS" button next to the game's menu bar opens a list of
// the loader's mods, each switched on or off (a mod folder starting with _ is off), and the mods folder.
// Changes count from the next start of the game: overrides and code mods are read at start.
#include <dirent.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "imgui.h"
#include "imgui_internal.h"
#include <algorithm>
extern "C" {
#include "loader.h"
}

static char g_mods[1024];
static bool g_open, g_restart, g_de;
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

// The game's menu bar (Settings, Mods, Quit) is drawn into the "start screen" window: a strip of paper (a gradient,
// a faint dark edge) bottom left, with buttons framed in dark ink. Our button carries the strip on, measured off the
// game's own: the frames' edges, the gap between buttons, the strip's padding, the labels' height and insets.
// ponytail: found by colour; look again if the menu is restyled
struct Bar {
    ImVec2 lo, hi;           // the strip's paper
    float top, bottom;       // the frames' outer edges (y)
    float last, gap, core;   // the last frame's right edge, the gap before it, its line's solid core
    float text_top, text_h, inset_l, inset_r;   // the labels
    ImU32 top_col, bottom_col, ink;
};

static bool menu_bar(Bar *b) {
    ImGuiWindow *w = ImGui::FindWindowByName("start screen");
    if (!w || !w->Active) return false;
    ImVec2 d = ImGui::GetIO().DisplaySize, white = w->DrawList->_Data->TexUvWhitePixel;
    auto in = [&](const ImDrawVert &v) { return v.pos.y > d.y * 0.86f && v.pos.x < d.x * 0.45f && v.pos.x > d.x * 0.06f; };
    auto ink = [](ImU32 c) { return c >> 24 == 255 && (c & 0xff) < 80 && (c >> 8 & 0xff) < 80 && (c >> 16 & 0xff) < 80; };
    // the frames (solid ink) and the labels (ink from the font)
    float xs[64];
    int n = 0;
    ImVec2 lo = d, hi(0, 0), tlo = d, thi(0, 0);
    for (const ImDrawVert &v : w->DrawList->VtxBuffer) {
        if (!in(v) || !ink(v.col)) continue;
        b->ink = v.col;
        if (v.uv.x != white.x || v.uv.y != white.y) {
            tlo = ImMin(tlo, v.pos), thi = ImMax(thi, v.pos);
            continue;
        }
        lo = ImMin(lo, v.pos), hi = ImMax(hi, v.pos);
        int k = 0;
        while (k < n && xs[k] != v.pos.x) k++;
        if (k == n && n < 64) xs[n++] = v.pos.x;
    }
    if (n < 12 || thi.x <= tlo.x) return false;
    // each frame edge: the two x's of its line's solid core (the fringes round it are transparent)
    std::sort(xs, xs + n);
    b->top = lo.y, b->bottom = hi.y, b->last = xs[n - 1];
    b->core = xs[n - 1] - xs[n - 2], b->gap = xs[n - 4] - xs[n - 5];
    b->text_top = tlo.y, b->text_h = thi.y - tlo.y;
    // the last label's insets
    float tmin = d.x, tmax = 0;
    for (const ImDrawVert &v : w->DrawList->VtxBuffer)
        if (in(v) && ink(v.col) && (v.uv.x != white.x || v.uv.y != white.y) && v.pos.x > xs[n - 4])
            tmin = ImMin(tmin, v.pos.x), tmax = ImMax(tmax, v.pos.x);
    b->inset_l = tmin - xs[n - 4], b->inset_r = b->last - tmax;
    // the paper round them (right of the first frame: the name tag left of it is paper too, and tilted)
    b->lo = d, b->hi = ImVec2(0, 0);
    for (const ImDrawVert &v : w->DrawList->VtxBuffer) {
        ImU32 c = v.col;
        int r = c & 0xff, g = c >> 8 & 0xff, bl = c >> 16 & 0xff;
        if (!in(v) || v.pos.x < lo.x - (hi.y - lo.y) * 0.5f || c >> 24 != 255 || r <= 215 || g <= 205 || bl <= 170 ||
            bl >= 235)
            continue;
        if (v.pos.y < b->lo.y) b->top_col = c;
        if (v.pos.y > b->hi.y) b->bottom_col = c;
        b->lo = ImMin(b->lo, v.pos), b->hi = ImMax(b->hi, v.pos);
    }
    b->lo.x = ImMax(b->lo.x, lo.x - (b->top - b->lo.y));   // where the strip starts, as far out as it is above
    return b->hi.x > b->last && b->lo.y < b->top;
}

static void button(void) {
    Bar b;
    if (!menu_bar(&b)) return;
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    const char *label = tr("MAC MODS", "MAC-MODS");
    ImFont *font = g_bold ? g_bold : ImGui::GetFont();
    // the size whose round capitals are as tall as the game's labels' (MODS: an O's box, overshoot and padding
    // included, so measured at that size)
    const ImFontGlyph *e = font->GetFontBaked(100)->FindGlyph('O');
    float fs = b.text_h * 100 / (e->Y1 - e->Y0);
    e = font->GetFontBaked(fs)->FindGlyph('O');
    fs *= b.text_h / (e->Y1 - e->Y0);
    e = font->GetFontBaked(fs)->FindGlyph('O');
    // the label's ink, from its first glyph's left edge to its last one's right edge
    ImFontBaked *baked = font->GetFontBaked(fs);
    const ImFontGlyph *m = baked->FindGlyph((ImWchar)label[0]), *z = baked->FindGlyph((ImWchar)label[strlen(label) - 1]);
    float tw = font->CalcTextSizeA(fs, FLT_MAX, 0, label).x - m->X0 - (z->AdvanceX - z->X1);
    ImVec2 ba(b.last + b.gap, b.top), bz(ba.x + b.inset_l + tw + b.inset_r, b.bottom);
    float pad = b.lo.x < b.hi.x ? b.top - b.lo.y : 0;   // the strip's padding round the frames, as above them
    ImVec2 sa(b.hi.x - 1, b.lo.y), sz(bz.x + pad, b.hi.y);
    dl->AddRect(ImVec2(sa.x, sa.y - 0.5f), ImVec2(sz.x + 0.5f, sz.y + 0.5f), IM_COL32(0, 0, 0, 0x3c), 0.0f, 1.0f);   // the edge
    dl->AddRectFilled(ImVec2(sa.x, sa.y), ImVec2(sz.x, sa.y + 1), b.top_col);   // over the edge's left end
    dl->AddRectFilledMultiColor(sa, sz, b.top_col, b.top_col, b.bottom_col, b.bottom_col);
    bool hover = ImGui::IsMouseHoveringRect(ba, bz, false) && !g_open && ImGui::GetFrameCount() > 120;   // not a click left over from the start
    // the frame: a line as thick as the game's (ImGui: solid core = thickness - 1, its path 0.5 inside the rect)
    float h = b.core * 0.5f;
    if (hover) dl->AddRectFilled(ba, bz, b.ink);
    dl->AddRect(ImVec2(ba.x + h - 0.5f, ba.y + h - 0.5f), ImVec2(bz.x - h + 0.49f, bz.y - h + 0.49f), b.ink, 0.0f,
                b.core + 1);
    dl->AddText(font, fs, ImVec2(ba.x + b.inset_l - m->X0, b.text_top - e->Y0),
                hover ? b.top_col : b.ink, label);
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
    ImGui::Text("%s %s, %s %s %s", tr("Loader", "Loader"), ML_VERSION, tr("built", "gebaut"), __DATE__, __TIME__);
    ImGui::TextUnformatted(tr("Mods of the macOS mod loader. The game's own mods are under MODS.",
                              "Mods des Mac-Modloaders. Die Mods des Spiels findest du unter MODS."));
    ImGui::TextUnformatted(tr("New mod: put its folder into the mods folder. Code mods switch at once.",
                              "Neuer Mod: seinen Ordner in den Mods-Ordner legen. Code-Mods schalten sofort."));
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
        bool code = exists(names[i], name, lib), data = exists(names[i], name, "override") ||
                                                    exists(names[i], name, "assets/game");   // an official mod a code mod writes
        ImGui::PushID(i);
        if (ImGui::Checkbox(name, &on)) {
            char from[1400], to[1400];
            snprintf(from, sizeof from, "%s/%s", g_mods, names[i]);
            snprintf(to, sizeof to, "%s/%s%s", g_mods, on ? "" : "_", name);
            if (rename(from, to) == 0) {
                ml_log("menu: mod %s %s", name, on ? "on" : "off");
                // code now; data (and code that could not start now) from the next start
                if ((code && !ml_switch_mod(name, on)) || data) g_restart = true;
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
    if (g_restart) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(185, 40, 30, 255));
        ImGui::TextUnformatted(tr("Data mods count from the next start.", "Daten-Mods gelten ab dem n\xc3\xa4" "chsten Start."));
        ImGui::PopStyleColor();
        if (ImGui::Button(tr("RESTART THE GAME", "SPIEL NEU STARTEN"))) ml_restart();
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
