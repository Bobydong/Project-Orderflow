#include "viewer/pressure_display.hpp"
#include "analytics/order_book_pressure.hpp"

#include <imgui.h>

void draw_order_book_pressure(const BookSnapshot& book, std::size_t levels) {
    const auto pressure = calculate_order_book_pressure(book, levels);
    const auto green = ImVec4(0.2f, 0.9f, 0.6f, 1);
    const auto red = ImVec4(1, 0.4f, 0.5f, 1);
    if (pressure.imbalance) {
        const double value = *pressure.imbalance;
        const auto color = value > 0 ? green : value < 0 ? red : ImGui::GetStyleColorVec4(ImGuiCol_Text);
        ImGui::TextColored(color, "ORDER-BOOK PRESSURE (top %zu): %+.3f", levels, value);
    } else {
        ImGui::TextDisabled("ORDER-BOOK PRESSURE (top %zu): unavailable", levels);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted("(Bid shares - Ask shares) / (Bid shares + Ask shares)");
        ImGui::TextUnformatted("Displayed liquidity at the nearest levels; not executed buying/selling.");
        ImGui::TextUnformatted("Fewer populated levels can include distant prices.");
        ImGui::EndTooltip();
    }

    const auto position = ImGui::GetCursorScreenPos();
    const ImVec2 size(ImGui::GetContentRegionAvail().x, 20);
    const float center = position.x + size.x * 0.5f;
    const float end = center + static_cast<float>(pressure.imbalance.value_or(0)) * size.x * 0.5f;
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(position, ImVec2(position.x + size.x, position.y + size.y),
                        ImGui::GetColorU32(ImGuiCol_FrameBg), 3);
    if (end != center)
        draw->AddRectFilled(ImVec2(end < center ? end : center, position.y + 2),
                            ImVec2(end > center ? end : center, position.y + size.y - 2),
                            ImGui::GetColorU32(end > center ? green : red));
    draw->AddLine(ImVec2(center, position.y), ImVec2(center, position.y + size.y),
                  ImGui::GetColorU32(ImGuiCol_TextDisabled));
    ImGui::Dummy(size);
    ImGui::TextWrapped("-1: ask-heavy | 0: balanced | +1: bid-heavy");
    ImGui::TextWrapped("Bid: %llu shares (%zu levels) | Ask: %llu shares (%zu levels)",
                       static_cast<unsigned long long>(pressure.bid_shares), pressure.bid_levels,
                       static_cast<unsigned long long>(pressure.ask_shares), pressure.ask_levels);
}
