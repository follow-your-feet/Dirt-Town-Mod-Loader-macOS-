// The shovel's keys, its slot next to the game's tool belt, the aim mark, and its row in the game's controls
// settings. Drawn with Dear ImGui at the end of each of the game's frames (ml_on_frame).
#include "imgui.h"
#include "imgui_internal.h"
#include <CoreFoundation/CoreFoundation.h>
#include <stdio.h>
#include <string.h>
#include "shovel.h"

static ImGuiKey g_key = ImGuiKey_9;
static bool g_listening;   // the controls row waits for a key
static int g_ignore_1;     // frames to ignore "1": ml_tool_away pressed it, not the player
static bool g_de;

static const char *tr(const char *en, const char *de) { return g_de ? de : en; }

static void load(void) {
    CFArrayRef langs = CFLocaleCopyPreferredLanguages();
    char lang[16] = "";
    if (langs && CFArrayGetCount(langs) > 0)
        CFStringGetCString((CFStringRef)CFArrayGetValueAtIndex(langs, 0), lang, sizeof lang, kCFStringEncodingUTF8);
    if (langs) CFRelease(langs);
    g_de = strncmp(lang, "de", 2) == 0;

    char conf[1100];
    snprintf(conf, sizeof conf, "%s/shovel.toml", shovel_dir);
    FILE *f = fopen(conf, "r");
    char line[256], name[64];
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, " key = \"%63[^\"]\"", name) == 1)
            for (int k = ImGuiKey_Keyboard_BEGIN; k < ImGuiKey_Keyboard_END; k++)
                if (strcmp(ImGui::GetKeyName((ImGuiKey)k), name) == 0) g_key = (ImGuiKey)k;
    if (f) fclose(f);
    ml_log("shovel: %s takes it up, left click digs, right click lays, the wheel sizes it", ImGui::GetKeyName(g_key));
}

static void save(void) {
    char conf[1100];
    snprintf(conf, sizeof conf, "%s/shovel.toml", shovel_dir);
    FILE *f = fopen(conf, "w");
    if (!f) return;
    fprintf(f, "# The shovel mod. key: a Dear ImGui key name, as the controls settings show it.\n");
    fprintf(f, "key = \"%s\"\n", ImGui::GetKeyName(g_key));
    fclose(f);
}

static void keys(void) {
    ImGuiIO &io = ImGui::GetIO();
    if (g_listening || io.WantTextInput) return;
    if (g_ignore_1 > 0) g_ignore_1--;
    if (ImGui::IsKeyPressed(g_key, false) && shovel_foot && !shovel_on) {
        shovel_on = 1;
        g_ignore_1 = 30;
        ml_tool_away();
        ml_log("shovel: taken up");
    }
    for (int k = ImGuiKey_1; k <= ImGuiKey_8; k++)
        if (k != g_key && shovel_on && ImGui::IsKeyPressed((ImGuiKey)k, false) && !(k == ImGuiKey_1 && g_ignore_1)) {
            shovel_on = 0;
            ml_log("shovel: put away");
        }
}

// The icon (assets/shovel_full.png in the mod's folder) in slot 9 of the belt, drawn by the loader.
static void *g_icon;

static void hud(void) {
    static bool loaded;
    if (!loaded) {
        loaded = true;
        char path[1200];
        snprintf(path, sizeof path, "%s/assets/shovel_full.png", shovel_dir);
        g_icon = ml_icon(path);
    }
    MlBelt b;
    if (!shovel_foot || !ml_belt(&b)) return;   // no belt: in a menu or a machine
    ml_belt_slot(ImGui::GetKeyName(g_key), g_icon, shovel_on);
    if (!shovel_on) return;
    ml_hint(tr("Dig", "Graben"), "LMB");
    ml_hint(tr("Lay soil", "Erde aufschütten"), "RMB");
    ml_hint(tr("Size", "Größe"), tr("Wheel", "Mausrad"));
    ml_hint(ml_tr("No tool"), "1");
    // The aim mark, as the spray can's; it grows with the shovel's radius (0.45 m: the spray can's size).
    // ponytail: a fixed scale, not the disc's true size on screen (that would need the camera's projection)
    ImVec2 d = ImGui::GetIO().DisplaySize;
    ImGui::GetForegroundDrawList()->AddCircle(ImVec2(d.x / 2, d.y / 2), d.y * 0.006f * shovel_radius / 0.45f,
                                              IM_COL32(255, 255, 255, 230), 0, 2.0f);
}

// The game draws its controls window itself, it is no Dear ImGui list, so no row can be added to it: the shovel's
// key goes into the free space of its header, between "Shown" and the buttons, drawn like the game's key fields.
// Click it, press a key. ponytail: placed by fractions of the window's width, measured on a 16:9 display; measure
// the header's boxes in the window's draw list if it lands off on other displays
static void controls_field(void) {
    ImGuiWindow *list = ImGui::FindWindowByName("controls");
    if (!list || !list->Active || list->Hidden) {
        g_listening = false;
        return;
    }
    float w = list->Size.x, fs = w * 0.0145f;
    ImVec2 o = list->Pos;
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *font = ImGui::GetFont();
    const ImU32 ink = IM_COL32(30, 26, 20, 255), line = IM_COL32(110, 100, 85, 255), red = IM_COL32(185, 40, 30, 255);
    const char *label = tr("SHOVEL", "SCHAUFEL");
    float cy = o.y + w * 0.0827f;
    ImVec2 at(o.x + w * 0.275f, cy - fs * 0.5f);
    dl->AddText(font, fs, at, ink, label);
    float fx = at.x + font->CalcTextSizeA(fs, FLT_MAX, 0, label).x + w * 0.012f;
    ImVec2 lo(fx, cy - fs * 0.75f), hi(fx + w * 0.085f, cy + fs * 0.75f);
    bool hover = ImGui::IsMouseHoveringRect(lo, hi, false);
    if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) g_listening = true;
    const char *shown = g_listening ? tr("press a key", "Taste dr\xc3\xbc" "cken") : ImGui::GetKeyName(g_key);
    dl->AddText(font, fs, ImVec2(fx + fs * 0.3f, cy - fs * 0.5f), hover || g_listening ? red : ink, shown);
    dl->AddLine(ImVec2(lo.x, hi.y), hi, line, ImMax(1.0f, w / 800.0f));
    if (!g_listening) return;
    for (int k = ImGuiKey_Keyboard_BEGIN; k < ImGuiKey_Keyboard_END; k++) {
        if (!ImGui::IsKeyPressed((ImGuiKey)k, false)) continue;
        g_listening = false;
        if (k != ImGuiKey_Escape) {
            g_key = (ImGuiKey)k;
            save();
            ml_log("shovel: key set to %s", ImGui::GetKeyName(g_key));
        }
        break;
    }
}

extern "C" void shovel_ui_frame(void) {
    static bool loaded;
    if (!loaded) {
        loaded = true;
        load();
    }
    shovel_mouse_free = !ImGui::GetIO().WantCaptureMouse;
    keys();
    hud();
    controls_field();
}
