// The game's tool belt and slots of the mods' own after it (ml_belt, ml_belt_slot), their icons (ml_icon), the
// controls card of a mod's tool (ml_hint), the game's texts (ml_tr), and the game's "no tool" key pressed for a mod's
// tool (ml_tool_away).
//
// The belt's bar is no window: the game draws it straight into the foreground draw list. Measured on its frames
// (Dirt Town 0.2.0): a dark rounded band of slots, each a pitch wide with faint white lines between them, dashed
// white lines along its top and bottom, the slot's number top left; the chosen slot is a wider one, with a white
// tile over the band that stands out above and below it and casts a shadow. All of it scales with the band's
// height, so it is drawn here in units of that. ponytail: found by its colours; look again when a game update
// restyles the belt
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "imgui.h"
#include "imgui_internal.h"
extern "C" {
#include "loader.h"
}

#define COL_DASH IM_COL32(255, 255, 255, 0x38)
#define COL_SEP IM_COL32(255, 255, 255, 0x24)
#define COL_NUMBER IM_COL32(255, 255, 255, 0xbf)
#define COL_TILE IM_COL32(255, 255, 255, 0xf5)
#define COL_SHADOW IM_COL32(0, 0, 0, 0x38)
#define COL_INK IM_COL32(0x11, 0x11, 0x11, 0xff)

struct Belt {
    bool there;
    ImU32 band_col;
    ImVec2 lo, hi;             // the band
    float u;                   // the band's height
    ImVec2 tile_lo, tile_hi;   // the game's chosen tile, from its shadow; none: tile_hi.x == 0
};
struct Slot { char key[16]; ImTextureData *icon; bool chosen; };

static Belt g_belt;
static void draw_card(void);
static int g_nh;
static float g_end;   // where the mods' slots ended last frame
static Slot g_slots[8];
static int g_n;

static bool measure(Belt *b) {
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
    b->tile_lo = d, b->tile_hi = ImVec2(0, 0);   // the chosen tile, from its shadow
    for (const ImDrawVert &v : dl->VtxBuffer)
        if (in_band(v) && v.col == COL_SHADOW) b->tile_lo = ImMin(b->tile_lo, v.pos), b->tile_hi = ImMax(b->tile_hi, v.pos);
    return true;
}

// While a mod's tool is in hand the game still shows its own chosen slot (the "no tool" ml_tool_away put in its
// place): its tile and shadow are made see-through and its dark icon and number white, as any other slot.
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

static int order(const char *key) { return key[0] == '0' && !key[1] ? 10 : key[0] >= '1' && key[0] <= '9' && !key[1] ? key[0] - '0' : 11; }

// The mods' slots, in their keys' order on the keyboard (1 .. 9, 0): the band carried on past the game's end, each a
// slot drawn as the game draws its slots, a chosen one wider with the white tile.
static void draw_slots(void) {
    const Belt &b = g_belt;
    if (!g_n || !b.there) return;
    for (int i = 1; i < g_n; i++)
        for (int k = i; k > 0 && order(g_slots[k].key) < order(g_slots[k - 1].key); k--) {
            Slot t = g_slots[k];
            g_slots[k] = g_slots[k - 1], g_slots[k - 1] = t;
        }
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    float u = b.u, r = u * 0.178f, x0 = b.hi.x - u * 0.077f, x1 = x0;
    bool any = false;
    for (int i = 0; i < g_n; i++) x1 += g_slots[i].chosen ? u * 1.276f : u * 0.941f, any |= g_slots[i].chosen;
    g_end = x1;
    if (any) unchoose_game_slot(b);
    ImDrawListFlags flags = dl->Flags;   // first the two corners the game's rounded end leaves out, then the rest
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
    float x = x0;
    for (int i = 0; i < g_n; i++) {
        const Slot &s = g_slots[i];
        float w = s.chosen ? u * 1.276f : u * 0.941f;
        ImVec2 a(x, b.lo.y), z(x + w, b.hi.y);
        if (s.chosen) {
            a = ImVec2(x + u * 0.08f, b.lo.y - u * 0.0875f), z = ImVec2(a.x + u * 1.176f, a.y + u * 1.176f);
            dl->AddRectFilled(ImVec2(a.x, a.y + u * 0.072f), ImVec2(z.x, z.y + u * 0.072f), COL_SHADOW, u * 0.14f);
            dl->AddRectFilled(a, z, COL_TILE, u * 0.14f);
        } else if (!i || !g_slots[i - 1].chosen)
            dl->AddLine(ImVec2(x + 0.5f, b.lo.y), ImVec2(x + 0.5f, b.hi.y), COL_SEP, t);
        dl->AddText(ImGui::GetFont(), u * 0.27f, ImVec2(a.x + u * 0.0965f, s.chosen ? a.y + u * 0.06f : b.lo.y + u * 0.09f),
                    s.chosen ? COL_INK : COL_NUMBER, s.key);
        ImVec2 c((a.x + z.x) / 2, (a.y + z.y) / 2 + u * 0.04f);
        float h = s.chosen ? u * 0.36f : u * 0.31f;   // the icon fills its square; chosen, dark and bigger, as the game's
        if (s.icon)
            dl->AddImage(s.icon->GetTexRef(), ImVec2(c.x - h, c.y - h), ImVec2(c.x + h, c.y + h), ImVec2(0, 0), ImVec2(1, 1),
                         s.chosen ? COL_INK : IM_COL32_WHITE);
        x += w;
    }
}

extern "C" void ml_belt_begin(void) {
    g_belt.there = measure(&g_belt);
    if (!g_belt.there) g_end = 0;
    g_n = 0;
}

extern "C" void ml_belt_end(void) {
    draw_slots();
    draw_card();
    g_nh = 0;
}

extern "C" int ml_belt(MlBelt *out) {
    if (!g_belt.there) return 0;
    out->x0 = g_belt.lo.x, out->y0 = g_belt.lo.y, out->x1 = g_end > g_belt.hi.x ? g_end : g_belt.hi.x;
    out->y1 = g_belt.hi.y, out->u = g_belt.u, out->color = g_belt.band_col;
    return 1;
}

extern "C" void ml_belt_slot(const char *key, void *icon, int chosen) {
    if (g_n == 8) return;
    snprintf(g_slots[g_n].key, sizeof g_slots[g_n].key, "%s", key);
    g_slots[g_n].icon = (ImTextureData *)icon, g_slots[g_n].chosen = chosen != 0;
    g_n++;
}

// A PNG as a texture of one's own that the game's renderer uploads with its own.
extern "C" void *ml_icon(const char *path) {
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), false);
    CGImageSourceRef src = url ? CGImageSourceCreateWithURL(url, NULL) : NULL;
    CGImageRef img = src ? CGImageSourceCreateImageAtIndex(src, 0, NULL) : NULL;
    if (url) CFRelease(url);
    if (src) CFRelease(src);
    if (!img) {
        ml_log("icon: cannot read %s", path);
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

// ---- the controls card: the game's box of a tool's keys at the bottom right, rows of a label and a key chip ----
// Measured on its frames (Dirt Town 0.2.1, a 16:10 display) in units of the belt's height u: 0.28 u in from the
// display's right and bottom edges, the belt's colour, rows 0.52 u apart, labels white, keys as dark text on white
// rounded chips 0.36 u high, and last, under a line, "Minimize" with F1. ponytail: the game's own card is found by its
// colour at the bottom right and made see-through while a mod's is shown; look again when an update restyles it

static struct { char label[64], key[16]; } g_hints[12];
static bool g_card_small;   // F1, as the game's card

extern "C" void ml_hint(const char *label, const char *key) {
    if (g_nh == 12) return;
    snprintf(g_hints[g_nh].label, sizeof g_hints[g_nh].label, "%s", label);
    snprintf(g_hints[g_nh].key, sizeof g_hints[g_nh].key, "%s", key);
    g_nh++;
}

#define TR ML_GAME_VALUE(0x100cc2070, 0x100d3f35c, 0x100d4dd9c, 0x100cfaab8)   // const char *translate(const char *en): the game's text for the player's language
static const uint8_t TR_CODE[16] = {0xf6, 0x57, 0xbd, 0xa9, 0xf4, 0x4f, 0x01, 0xa9,
                                    0xfd, 0x7b, 0x02, 0xa9, 0xfd, 0x83, 0x00, 0x91};

extern "C" const char *ml_tr(const char *en) {
    static int ok;
    if (!ok) {
        ok = memcmp((void *)(TR + ml_slide()), TR_CODE, 16) ? -1 : 1;
        if (ok < 0) ml_log("tr: not this game build, texts stay English");
    }
    if (ok < 0 || !en) return en;
    const char *t = ((const char *(*)(const char *))(TR + ml_slide()))(en);
    return t ? t : en;
}

static void hide_game_card(const Belt &b) {
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImVec2 d = ImGui::GetIO().DisplaySize, lo = d, hi(0, 0);
    for (const ImDrawVert &v : dl->VtxBuffer)
        if (v.col == b.band_col && v.pos.x > d.x * 0.6f && v.pos.y > d.y * 0.5f && v.pos.y > b.hi.y - b.u * 6 &&
            v.pos.x > b.hi.x + b.u)
            lo = ImMin(lo, v.pos), hi = ImMax(hi, v.pos);
    if (hi.x <= lo.x) return;
    for (ImDrawVert &v : dl->VtxBuffer)
        if (v.pos.x >= lo.x - 1 && v.pos.x <= hi.x + 1 && v.pos.y >= lo.y - 1 && v.pos.y <= hi.y + 1) v.col &= ~IM_COL32_A_MASK;
}

static void draw_card(void) {
    const Belt &b = g_belt;
    if (ImGui::IsKeyPressed(ImGuiKey_F1, false)) g_card_small = !g_card_small;
    if (!g_nh || !b.there) return;
    hide_game_card(b);
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *font = ImGui::GetFont();
    ImVec2 d = ImGui::GetIO().DisplaySize;
    float u = b.u, fs = u * 0.27f, ks = u * 0.24f, pitch = u * 0.52f, pad = u * 0.28f, chip_h = u * 0.36f;
    const char *last = ml_tr(g_card_small ? "Controls" : "Minimize");
    int rows = g_card_small ? 0 : g_nh;
    float lw = font->CalcTextSizeA(fs, FLT_MAX, 0, last).x + fs, kw = font->CalcTextSizeA(ks, FLT_MAX, 0, "F1").x;
    for (int i = 0; i < rows; i++) {
        lw = ImMax(lw, font->CalcTextSizeA(fs, FLT_MAX, 0, g_hints[i].label).x);
        kw = ImMax(kw, font->CalcTextSizeA(ks, FLT_MAX, 0, g_hints[i].key).x);
    }
    float cw = ImMax(chip_h, kw + u * 0.2f);
    float w = pad + lw + u * 0.6f + cw + pad, h = u * 0.2f + pitch * rows + (rows ? u * 0.16f : 0) + pitch + u * 0.12f;
    ImVec2 hi(d.x - pad, d.y - pad), lo(hi.x - w, hi.y - h);
    dl->AddRectFilled(lo, hi, b.band_col, u * 0.15f);
    auto row = [&](float cy, const char *label, const char *key, float indent) {
        dl->AddText(font, fs, ImVec2(lo.x + pad + indent, cy - fs * 0.5f), IM_COL32(255, 255, 255, 0xe6), label);
        float tw = font->CalcTextSizeA(ks, FLT_MAX, 0, key).x, cwi = ImMax(chip_h, tw + u * 0.2f);
        ImVec2 c1(hi.x - pad, cy + chip_h * 0.5f), c0(c1.x - cwi, cy - chip_h * 0.5f);
        dl->AddRectFilled(c0, c1, COL_TILE, u * 0.08f);
        dl->AddText(font, ks, ImVec2((c0.x + c1.x - tw) * 0.5f, cy - ks * 0.5f), COL_INK, key);
    };
    float cy = lo.y + u * 0.2f + pitch * 0.5f;
    for (int i = 0; i < rows; i++, cy += pitch) row(cy, g_hints[i].label, g_hints[i].key, 0);
    if (rows) {
        dl->AddLine(ImVec2(lo.x + pad, cy - pitch * 0.5f + u * 0.04f), ImVec2(hi.x - pad, cy - pitch * 0.5f + u * 0.04f),
                    COL_SEP, ImMax(1.0f, u / 66.0f));
        cy += u * 0.16f;
    }
    float t = fs * 0.32f, tx = lo.x + pad + t, ty = cy;   // the game's small triangle: down to minimize, right to open
    if (g_card_small) dl->AddTriangleFilled(ImVec2(tx - t * 0.6f, ty - t), ImVec2(tx - t * 0.6f, ty + t), ImVec2(tx + t * 0.7f, ty), IM_COL32_WHITE);
    else dl->AddTriangleFilled(ImVec2(tx - t, ty - t * 0.6f), ImVec2(tx + t, ty - t * 0.6f), ImVec2(tx, ty + t * 0.7f), IM_COL32_WHITE);
    row(cy, last, "F1", fs);
}

// ponytail: the default key of player.belt_none; read bindings.toml if someone rebinds it
#define EV_KEY_DOWN 10
#define KEY_1 18   // macOS key code of "1"
static id msg(id to, const char *sel) { return ((id (*)(id, SEL))objc_msgSend)(to, sel_registerName(sel)); }

extern "C" void ml_tool_away(void) {
    id app = msg((id)objc_getClass("NSApplication"), "sharedApplication"), win = msg(app, "keyWindow");
    if (!win) return;
    long num = ((long (*)(id, SEL))objc_msgSend)(win, sel_registerName("windowNumber"));
    id one = ((id (*)(Class, SEL, const char *))objc_msgSend)(objc_getClass("NSString"), sel_registerName("stringWithUTF8String:"), "1");
    for (unsigned long type = EV_KEY_DOWN; type <= EV_KEY_DOWN + 1; type++) {   // down, then up (11)
        typedef struct { double x, y; } Pt;
        id ev = ((id (*)(Class, SEL, unsigned long, Pt, unsigned long, double, long, id, id, id, signed char, unsigned short))objc_msgSend)(
            objc_getClass("NSEvent"),
            sel_registerName("keyEventWithType:location:modifierFlags:timestamp:windowNumber:context:characters:"
                             "charactersIgnoringModifiers:isARepeat:keyCode:"),
            type, (Pt){0, 0}, 0, 0.0, num, (id)0, one, one, (signed char)0, KEY_1);
        ((void (*)(id, SEL, id, signed char))objc_msgSend)(app, sel_registerName("postEvent:atStart:"), ev, (signed char)0);
    }
}
