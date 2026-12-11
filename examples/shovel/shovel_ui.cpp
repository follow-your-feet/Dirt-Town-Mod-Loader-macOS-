// The shovel's keys, its slot next to the game's tool belt, the aim mark, and its row in the game's controls
// settings. Drawn with Dear ImGui at the end of each of the game's frames (ml_on_frame).
#include "imgui.h"
#include "imgui_internal.h"
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <stdio.h>
#include <string.h>
#include "shovel.h"

static ImGuiKey g_key = ImGuiKey_9;
static bool g_listening;   // the controls row waits for a key
static int g_ignore_1;     // frames to ignore "1": shovel_hands_free pressed it, not the player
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
    ml_log("shovel: %s takes it up, a left click digs or lays", ImGui::GetKeyName(g_key));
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
        shovel_hands_free();
        ml_log("shovel: taken up");
    }
    for (int k = ImGuiKey_1; k <= ImGuiKey_8; k++)
        if (k != g_key && shovel_on && ImGui::IsKeyPressed((ImGuiKey)k, false) && !(k == ImGuiKey_1 && g_ignore_1)) {
            shovel_on = 0;
            ml_log("shovel: put away");
        }
}

// The belt's bar is no window: the game draws it straight into the foreground draw list. Measured on its frames
// (Dirt Town 0.2.0): a dark rounded band of slots, each a pitch wide with faint white lines between them, dashed
// white lines along its top and bottom, the slot's number top left; the chosen slot is a wider one, with a white
// tile over the band that stands out above and below it and casts a shadow. All of it scales with the band's
// height, so it is drawn here in units of that. ponytail: found by its colours; look again when a game update
// restyles the belt
#define COL_DASH IM_COL32(255, 255, 255, 0x38)
#define COL_SEP IM_COL32(255, 255, 255, 0x24)
#define COL_NUMBER IM_COL32(255, 255, 255, 0xbf)
#define COL_TILE IM_COL32(255, 255, 255, 0xf5)
#define COL_SHADOW IM_COL32(0, 0, 0, 0x38)
#define COL_INK IM_COL32(0x11, 0x11, 0x11, 0xff)

struct Belt {
    ImU32 band_col;
    ImVec2 lo, hi;          // the band
    float u;                // the band's height
    ImVec2 tile_lo, tile_hi;   // the game's chosen tile, from its shadow; none: tile_hi.x == 0
};

static bool belt_bar(Belt *b) {
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImVec2 d = ImGui::GetIO().DisplaySize;
    auto in_belt = [&](const ImDrawVert &v) { return v.pos.y > d.y * 0.75f && v.pos.y < d.y && fabsf(v.pos.x - d.x / 2) < d.x * 0.3f; };
    // its dashes: only the belt has them (a machine's hint box above it is the band's colour, too)
    ImVec2 dlo = d, dhi(0, 0);
    for (const ImDrawVert &v : dl->VtxBuffer)
        if (in_belt(v) && v.col == COL_DASH) dlo = ImMin(dlo, v.pos), dhi = ImMax(dhi, v.pos);
    if (dhi.y <= dlo.y) return false;
    float pad = (dhi.y - dlo.y) * 0.25f;
    auto in_band = [&](const ImDrawVert &v) { return in_belt(v) && v.pos.y > dlo.y - pad && v.pos.y < dhi.y + pad; };
    // the band: of the half-see-through colours there, the one that spans furthest
    ImU32 cols[32];
    ImVec2 lo[32], hi[32];
    int n = 0;
    for (const ImDrawVert &v : dl->VtxBuffer) {
        int a = v.col >> IM_COL32_A_SHIFT & 0xff;
        if (!in_band(v) || a < 0x40 || a > 0xe0) continue;
        int k = 0;
        while (k < n && cols[k] != v.col) k++;
        if (k == n) {
            if (n == 32) continue;
            cols[n] = v.col, lo[n] = hi[n] = v.pos, n++;
        }
        lo[k] = ImMin(lo[k], v.pos), hi[k] = ImMax(hi[k], v.pos);
    }
    int best = -1;
    for (int k = 0; k < n; k++)
        if (best < 0 || hi[k].x - lo[k].x > hi[best].x - lo[best].x) best = k;
    if (best < 0 || hi[best].x - lo[best].x < d.y * 0.1f) return false;
    b->band_col = cols[best];
    b->lo = ImVec2(lo[best].x - 0.5f, lo[best].y - 0.5f), b->hi = ImVec2(hi[best].x + 0.5f, hi[best].y + 0.5f);   // AA inset
    b->u = b->hi.y - b->lo.y;
    // the chosen tile, from its shadow
    b->tile_lo = d, b->tile_hi = ImVec2(0, 0);
    for (const ImDrawVert &v : dl->VtxBuffer)
        if (in_band(v) && v.col == COL_SHADOW) b->tile_lo = ImMin(b->tile_lo, v.pos), b->tile_hi = ImMax(b->tile_hi, v.pos);
    return true;
}

// While the shovel is in hand the game still shows its own chosen slot (the "no tool" the shovel put in its place):
// its tile and shadow are made see-through and its dark icon and number white, so it looks like any other slot.
static void unchoose_game_slot(const Belt &b) {
    if (b.tile_hi.x <= 0) return;
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImVec2 lo(b.tile_lo.x - 1, b.lo.y - b.u * 0.2f), hi(b.tile_hi.x + 1, b.hi.y + b.u * 0.25f);
    for (ImDrawVert &v : dl->VtxBuffer) {
        if (v.pos.x < lo.x || v.pos.x > hi.x || v.pos.y < lo.y || v.pos.y > hi.y) continue;
        ImU32 a = v.col & IM_COL32_A_MASK;
        if (v.col == COL_SHADOW || v.col == COL_TILE) v.col &= ~IM_COL32_A_MASK;   // the tile and its shadow
        else if ((v.col & ~IM_COL32_A_MASK) == (COL_INK & ~IM_COL32_A_MASK)) {   // its dark icon and number
            ImU32 to = v.pos.x < b.tile_lo.x + b.u * 0.3f && v.pos.y < b.lo.y + b.u * 0.35f ? COL_NUMBER : COL_TILE;
            v.col = (to & ~IM_COL32_A_MASK) | (a ? to & IM_COL32_A_MASK : 0);
        }
    }
    float left = b.tile_lo.x - 0.5f - b.u * 0.08f, right = left + b.u * 1.276f;   // the chosen slot, wider than others
    float xs[2] = {left, right};
    for (float x : xs)
        if (x > b.lo.x + b.u * 0.2f && x < b.hi.x - b.u * 0.2f)
            dl->AddLine(ImVec2(x, b.lo.y), ImVec2(x, b.hi.y), COL_SEP, ImMax(1.0f, b.u / 66.0f));
}

// The two icons (assets/shovel_empty.png, shovel_full.png in the mod's folder), as textures of our own that the
// game's renderer uploads with its own.
static ImTextureData *load_png(const char *path) {
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), false);
    CGImageSourceRef src = url ? CGImageSourceCreateWithURL(url, NULL) : NULL;
    CGImageRef img = src ? CGImageSourceCreateImageAtIndex(src, 0, NULL) : NULL;
    if (url) CFRelease(url);
    if (src) CFRelease(src);
    if (!img) {
        ml_log("shovel: no icon %s", path);
        return nullptr;
    }
    int w = (int)CGImageGetWidth(img), h = (int)CGImageGetHeight(img);
    ImTextureData *t = IM_NEW(ImTextureData)();
    t->Create(ImTextureFormat_RGBA32, w, h);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(t->Pixels, (size_t)w, (size_t)h, 8, (size_t)w * 4, cs,
                                             kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
    CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), img);
    CGContextRelease(ctx);
    CGColorSpaceRelease(cs);
    CGImageRelease(img);
    for (unsigned char *p = t->Pixels, *e = p + w * h * 4; p < e; p += 4)   // Dear ImGui wants straight alpha
        if (p[3] && p[3] < 255)
            for (int k = 0; k < 3; k++) p[k] = (unsigned char)ImMin(255, p[k] * 255 / p[3]);
    t->UseColors = true;
    ImGui::RegisterUserTexture(t);
    return t;
}

static ImTextureData *g_icon[2];   // empty, full

static void load_icons(void) {
    char path[1200];
    snprintf(path, sizeof path, "%s/assets/shovel_empty.png", shovel_dir);
    g_icon[0] = load_png(path);
    snprintf(path, sizeof path, "%s/assets/shovel_full.png", shovel_dir);
    g_icon[1] = load_png(path);
}

// Slot 9, drawn as the game draws its slots (see Belt): one more piece of the band, or, while the shovel is in
// hand, a chosen one, wider, with the white tile.
static void hud(void) {
    Belt b;
    if (!shovel_foot || !belt_bar(&b)) return;   // no belt: in a menu or a machine
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImVec2 d = ImGui::GetIO().DisplaySize;
    bool on = shovel_on;
    float u = b.u, r = u * 0.178f, x0 = b.hi.x - u * 0.077f, x1 = x0 + (on ? u * 1.276f : u * 0.941f);
    if (on) unchoose_game_slot(b);
    // the band, carried on past its rounded end: first the two corners it leaves out, then the rest
    ImDrawListFlags flags = dl->Flags;
    dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    for (int k = 0; k < 2; k++) {
        float cy = k ? b.hi.y - r : b.lo.y + r, ey = k ? b.hi.y : b.lo.y;
        dl->PathLineTo(ImVec2(b.hi.x, ey));
        dl->PathArcTo(ImVec2(b.hi.x - r, cy), r, k ? IM_PI * 0.5f : -IM_PI * 0.5f, 0, 12);
        dl->PathFillConvex(b.band_col);
    }
    dl->Flags = flags;
    dl->AddRectFilled(ImVec2(b.hi.x, b.lo.y), ImVec2(x1, b.hi.y), b.band_col, r, ImDrawFlags_RoundCornersRight);
    float inset = u * 0.096f, dash = u * 0.0875f, period = u * 0.1765f, t = ImMax(1.0f, u / 66.0f);
    float start = b.lo.x + 8.3f / 66.0f * u;   // the game's dashes start just inside the band, every period
    for (float x = start + ceilf((b.hi.x - r * 0.5f - start) / period) * period; x + dash <= x1 - r * 0.5f; x += period) {
        dl->AddLine(ImVec2(x, b.lo.y + inset), ImVec2(x + dash, b.lo.y + inset), COL_DASH, t);
        dl->AddLine(ImVec2(x, b.hi.y - inset), ImVec2(x + dash, b.hi.y - inset), COL_DASH, t);
    }
    ImVec2 a(x0, b.lo.y), z(x1, b.hi.y);
    if (on) {
        a = ImVec2(x0 + u * 0.08f, b.lo.y - u * 0.0875f), z = ImVec2(a.x + u * 1.176f, a.y + u * 1.176f);
        dl->AddRectFilled(ImVec2(a.x, a.y + u * 0.072f), ImVec2(z.x, z.y + u * 0.072f), COL_SHADOW, u * 0.14f);
        dl->AddRectFilled(a, z, COL_TILE, u * 0.14f);
    } else
        dl->AddLine(ImVec2(x0 + 0.5f, b.lo.y), ImVec2(x0 + 0.5f, b.hi.y), COL_SEP, t);
    dl->AddText(ImGui::GetFont(), u * 0.27f, ImVec2(a.x + u * 0.0965f, (on ? a.y + u * 0.06f : b.lo.y + u * 0.09f)),
                on ? COL_INK : COL_NUMBER, ImGui::GetKeyName(g_key));
    ImTextureData *icon = g_icon[shovel_load > 0];
    ImVec2 c((a.x + z.x) / 2, (a.y + z.y) / 2 + u * 0.04f);
    float s = on ? u * 0.36f : u * 0.31f;   // the icon fills its square; chosen, it is dark and bigger, as the game's
    if (icon) dl->AddImage(icon->GetTexRef(), ImVec2(c.x - s, c.y - s), ImVec2(c.x + s, c.y + s), ImVec2(0, 0),
                           ImVec2(1, 1), on ? COL_INK : IM_COL32_WHITE);
    if (on)   // the aim mark, as the spray can's
        dl->AddCircle(ImVec2(d.x / 2, d.y / 2), d.y * 0.006f, IM_COL32(255, 255, 255, 230), 0, 2.0f);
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
        load_icons();
    }
    shovel_mouse_free = !ImGui::GetIO().WantCaptureMouse;
    keys();
    hud();
    controls_field();
}
