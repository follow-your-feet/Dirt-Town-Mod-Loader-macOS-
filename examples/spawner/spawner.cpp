// F10 is an opt-in station order, never a change to the normal station menu.
#include "station.h"
#include "imgui.h"
#include "imgui_internal.h"

namespace {
using namespace station;
bool open, onFoot, single, waiting, freeDelivery = true;
uintptr_t last;
int frameAge;
std::vector<Item> rows;
std::string selected, message, pending;
Action action;
int filter;
char search[96];

void close() {
    open = false;
    selected.clear();
    pending.clear();
    message.clear();
    rows.clear();
    search[0] = 0;
}

void step(uintptr_t site) {
    if (site != last) close();
    last = site;
    frameAge = 0;
    if (!open) return;
    single = solo(site);
    uintptr_t player = ml_controlled(site);
    onFoot = player && ml_is_walker(player);
    waiting = busy(site);
    if (rows.empty() && single) rows = items();
    if (!pending.empty()) {
        // Re-resolve the row on the current site. Never keep a catalog or
        // machine pointer across frames, reloads or send-back operations.
        message = run(site, pending, action, freeDelivery);
        ml_log("spawner: %s: %s", pending.c_str(), message.c_str());
        pending.clear();
    }
}

bool active(const char *name) {
    ImGuiWindow *w = ImGui::FindWindowByName(name);
    return w && w->Active;
}

void frame() {
    if (!last || ++frameAge > 3 || active("start screen") || active("loading") || active("esc card")) {
        if (open) close();
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F10, false)) {
        if (open) { close(); return; }
        open = true;
        single = onFoot = waiting = false;
    }
    if (!open) return;
    ml_free_mouse();
    ImVec2 d = ImGui::GetIO().DisplaySize;
    float u = std::clamp(d.y / 900.f, .8f, 1.55f);
    const ImU32 ink = IM_COL32(46, 37, 28, 255), paper = IM_COL32(243, 233, 205, 255);
    ImGui::SetNextWindowPos({d.x * .5f, d.y * .48f}, ImGuiCond_Always, {.5f,.5f});
    ImGui::SetNextWindowSize({std::min(d.x * .94f, 670*u), std::min(d.y * .92f, 590*u)});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, paper);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, IM_COL32(110, 100, 85, 255));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, IM_COL32(139, 121, 96, 255));
    ImGui::PushStyleColor(ImGuiCol_Text, ink);
    ImGui::PushStyleColor(ImGuiCol_Border, ink);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(255,249,227,255));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(255,255,245,255));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(255,255,245,255));
    ImGui::PushStyleColor(ImGuiCol_CheckMark, ink);
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(221,207,172,255));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(251,201,98,255));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(221,159,60,255));
    ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(242,193,93,255));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(229,213,177,255));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32(229,192,119,255));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {20*u,16*u});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {9*u,8*u});
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {9*u,6*u});
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);
    ImGui::PushFont(nullptr, 18*u);
    bool done = false;
    if (ImGui::Begin("Machine delivery##spawner", nullptr, ImGuiWindowFlags_NoDecoration |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove)) {
        ImGui::TextUnformatted("MACHINE DELIVERY");
        ImGui::SameLine(ImGui::GetWindowWidth() - 136*u);
        done = ImGui::Button("Close  F10", {115*u,0});
        ImGui::Separator();
        if (!single) ImGui::TextUnformatted("Available in single player only.");
        else {
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputTextWithHint("##search", "Find by machine name or ID", search, sizeof search))
                selected.clear();
            if (ImGui::RadioButton("Vehicles", &filter, 0)) selected.clear();
            ImGui::SameLine();
            if (ImGui::RadioButton("Attachments", &filter, 1)) selected.clear();
            ImGui::SameLine();
            unsigned limits = ml_station_limits();
            if (limits & ML_STATION_BOARD_DELIVERY) ImGui::TextUnformatted("Order on station board");
            else if (limits & ML_STATION_NO_REFUND) ImGui::TextUnformatted("Station fees apply");
            else ImGui::Checkbox("Free delivery", &freeDelivery);
            float line = ImGui::GetFrameHeightWithSpacing();
            if (ImGui::BeginChild("Catalog", {0, -2*line}, ImGuiChildFlags_Borders)) {
                int matches = 0;
                for (auto &row : rows) {
                    if (row.kind != 0x100 + filter) continue;
                    if (!strcasestr(row.title.c_str(), search) && !strcasestr(row.id.c_str(), search)) continue;
                    ++matches;
                    ImGui::PushID(row.id.c_str());
                    if (ImGui::Selectable(row.title.c_str(), selected == row.id)) {
                        selected = row.id;
                        message.clear();
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", row.id.c_str());
                    ImGui::PopID();
                }
                if (!matches) ImGui::TextUnformatted("No matching equipment");
            }
            ImGui::EndChild();
            const char *hint = !onFoot ? "Step out of your machine first" : waiting ? "Station busy" :
                !message.empty() ? message.c_str() : selected.empty() ? "Choose a machine" : selected.c_str();
            ImGui::TextUnformatted(hint);
            ImGui::BeginDisabled(!onFoot || waiting || !pending.empty() || selected.empty());
            float width = (ImGui::GetContentRegionAvail().x - 18*u) / 3;
            auto request = [](Action a) { pending = selected; action = a; };
            ImGui::BeginDisabled(limits & (ML_STATION_NO_BESIDE | ML_STATION_BOARD_DELIVERY));
            if (ImGui::Button("Beside me", {width,0})) request(Action::Beside);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(limits & ML_STATION_BOARD_DELIVERY);
            if (ImGui::Button("At station", {width,0})) request(Action::Station);
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Send back", {width,0})) request(Action::Return);
            ImGui::EndDisabled();
        }
    }
    ImGui::End();
    ImGui::PopFont();
    ImGui::PopStyleVar(4);
    ImGui::PopStyleColor(15);
    if (done) close();
}
}

ML_MOD_SWITCHED(int) { close(); last = 0; }
ML_MOD_START(const char *) {
    if (!station::init()) { ml_log("spawner: requires the staging3 C490278E station"); return; }
    ml_on_site_step(step);
    ml_on_frame(frame);
    ml_log("spawner: F10 for machine delivery");
}
