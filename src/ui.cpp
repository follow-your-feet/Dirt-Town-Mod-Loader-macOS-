// Drawing into the game's own Dear ImGui frame.
//
// The game is built with Dear ImGui 1.92.9 (docking branch), the same as third_party/imgui: its ImGuiIO,
// ImGuiStyle and ImGuiContext have the layout of ours (checked: IMGUI_CHECKVERSION's sizes in the game, and the
// context fields its EndFrame reads). So this library runs its own copy of ImGui's code on the game's context:
// it takes the context from the game's GImGui and adds a context hook, which the game's EndFrame calls each frame
// before it ends the frame. Inside it any ImGui call works as in the game's own UI code.
#include <stdlib.h>
#include <string.h>
#include "imgui.h"
#include "imgui_internal.h"
extern "C" {
#include "loader.h"
}

#define GAME_GIMGUI ML_GAME_VALUE(0x101381e70, 0x101415d90, 0x101425db0, 0x1013ca3b0)   // ImGuiContext *GImGui (unslid; 0.2.0: 0x101329d10)

static ImGuiContext *g_ctx;
static bool g_dump;
static void (*g_fns[16])(void);
static int g_owner[16], g_n;

extern "C" void ml_on_frame(void (*fn)(void)) {
    if (g_n < 16) g_owner[g_n] = ml_starting, g_fns[g_n++] = fn;
}

static void end_frame_pre(ImGuiContext *ctx, ImGuiContextHook *) {
    ImGui::SetCurrentContext(ctx);
    if (g_dump) {
        g_dump = false;
        for (ImGuiWindow *w : ctx->Windows)
            if (w->Active)
                ml_log("ui: window '%s' at %.0f %.0f size %.0f %.0f, content %.0f, flags %x", w->Name, w->Pos.x, w->Pos.y,
                       w->Size.x, w->Size.y, w->ContentSize.y, w->Flags);
        ml_log("ui: display %.0f x %.0f", ctx->IO.DisplaySize.x, ctx->IO.DisplaySize.y);
    }
    if (getenv("DT_LOADER_UI_TRACE")) {   // logs the shown windows each time they change
        static char last[2048];
        char now[2048] = "";
        for (ImGuiWindow *w : ctx->Windows)
            if (w->Active && strlen(now) + strlen(w->Name) + 2 < sizeof now) strcat(strcat(now, w->Name), ",");
        if (strcmp(now, last)) ml_log("ui: %s", strcpy(last, now));
    }
    ml_disp_w = ctx->IO.DisplaySize.x, ml_disp_h = ctx->IO.DisplaySize.y, ml_site_age++;
    ml_menu_frame();
    ml_belt_begin();
    for (int i = 0; i < g_n; i++)
        if (ml_mod_on(g_owner[i])) g_fns[i]();
    ml_belt_end();
}

extern "C" int ml_ui_attach(void) {
    if (g_ctx) return 1;
    ImGuiContext *ctx = *(ImGuiContext **)(GAME_GIMGUI + ml_slide());
    if (!ctx || !ctx->Initialized) return 0;
    g_ctx = ctx;
    ImGui::SetCurrentContext(ctx);
    ImGuiContextHook hook;
    hook.Type = ImGuiContextHookType_EndFramePre;
    hook.Callback = end_frame_pre;
    ImGui::AddContextHook(ctx, &hook);
    ml_log("ui: attached to the game's ImGui %s context", ImGui::GetVersion());
    return 1;
}

extern "C" void ml_ui_dump_windows(void) { g_dump = true; }

// The game takes the mouse back (relative mode, ImGui's NoMouse) each frame unless a menu is open or ImGui's
// io.WantTextInput is set (its main loop, 0x100635bfc). EndFrame sets that from PlatformImeData.WantTextInput for the
// next frame: set here, in EndFramePre, it frees the pointer as a text field being typed into does.
extern "C" void ml_free_mouse(void) {
    if (g_ctx) g_ctx->PlatformImeData.WantTextInput = true;
}
