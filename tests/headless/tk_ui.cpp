// The test kit's hands: mouse and key events put into the game's Dear ImGui (the loader's copy, on the game's context).
#include "imgui.h"
extern "C" void tk_mouse(float x, float y) { ImGui::GetIO().AddMousePosEvent(x, y); }
extern "C" void tk_button(int down) { ImGui::GetIO().AddMouseButtonEvent(0, down != 0); }
extern "C" void tk_size(float out[2]) { out[0] = ImGui::GetIO().DisplaySize.x, out[1] = ImGui::GetIO().DisplaySize.y; }
