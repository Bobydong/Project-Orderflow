#include "viewer/order_flow_display.hpp"
#include <imgui.h>

void draw_order_flow(const OrderFlowSnapshot& flow) {
    ImGui::Separator();
    ImGui::Text("ORDER FLOW / LAST %.0fs", flow.window_ns / 1000000000.0);
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted("Shares from every committed NVDA update, measured in replay time.");
        ImGui::TextUnformatted("Bid executions remove bids; ask executions remove asks.");
        ImGui::TextUnformatted("Replacements have separate removal/addition legs.");
        ImGui::TextUnformatted("E/C include displayed executions, including non-printable C.");
        ImGui::TextUnformatted("This excludes non-displayed trades and is not total traded volume.");
        ImGui::EndTooltip();
    }
    const auto& bid = flow.rolling.bid;
    const auto& ask = flow.rolling.ask;
    if (ImGui::BeginTable("order_flow",3,ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableSetupColumn("Shares"); ImGui::TableSetupColumn("Bid"); ImGui::TableSetupColumn("Ask");
        ImGui::TableHeadersRow();
        auto row = [](const char* label, std::uint64_t b, std::uint64_t a) {
            ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextUnformatted(label);
            ImGui::TableNextColumn(); ImGui::Text("%llu",static_cast<unsigned long long>(b));
            ImGui::TableNextColumn(); ImGui::Text("%llu",static_cast<unsigned long long>(a));
        };
        row("Added",bid.added,ask.added);
        row("Cancelled",bid.cancelled,ask.cancelled);
        row("Executed",bid.executed,ask.executed);
        row("Replace in",bid.replacement_added,ask.replacement_added);
        row("Replace out",bid.replacement_removed,ask.replacement_removed);
        ImGui::EndTable();
    }
    if (const auto value = flow.execution_imbalance()) ImGui::Text("Execution imbalance: %+.3f",*value);
    else ImGui::TextDisabled("Execution imbalance: unavailable");
    ImGui::Text("Window events: %llu",static_cast<unsigned long long>(flow.rolling.events));
}
