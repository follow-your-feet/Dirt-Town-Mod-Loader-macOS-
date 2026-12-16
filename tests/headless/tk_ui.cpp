// The test kit's hands: mouse and key events put into the game's Dear ImGui (the loader's copy, on the game's context).
#include "imgui.h"
extern "C" void tk_mouse(float x, float y) { ImGui::GetIO().AddMousePosEvent(x, y); }
extern "C" void tk_button(int down) { ImGui::GetIO().AddMouseButtonEvent(0, down != 0); }
extern "C" void tk_size(float out[2]) { out[0] = ImGui::GetIO().DisplaySize.x, out[1] = ImGui::GetIO().DisplaySize.y; }

// The game's own debug dump (its F8), written to PATH: every machine's state, the soil tools, the ground's blocks.
// 0x100b4d9e4: void dump(Site *, const std::string &path, const char *sections, size_t len), "all" as F8 asks.
#include <string>
extern "C" void tk_dump(uintptr_t site, uintptr_t fn, const char *path) {
    std::string p(path);
    ((void (*)(uintptr_t, const std::string *, const char *, size_t))fn)(site, &p, "all", 3);
}
