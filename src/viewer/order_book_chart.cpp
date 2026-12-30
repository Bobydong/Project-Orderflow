#include "viewer/order_book_chart.hpp"

#include <imgui.h>
#include <implot.h>
#include <algorithm>
#include <cmath>

void OrderBookChart::reset() {
    generation_ = std::numeric_limits<std::uint64_t>::max();
    bid_quantities_.clear(); bid_prices_.clear(); ask_quantities_.clear(); ask_prices_.clear();
    follow_ = true;
    fit_requested_ = false;
}

void OrderBookChart::update(const WorkerSnapshot& snapshot) {
    if (generation_ == snapshot.generation) return;
    generation_ = snapshot.generation;
    bid_quantities_.clear(); bid_prices_.clear(); ask_quantities_.clear(); ask_prices_.clear();
    double spacing = 1.0;
    auto copy = [&](const auto& levels, auto& quantities, auto& prices, double sign) {
        quantities.reserve(levels.size()); prices.reserve(levels.size());
        for (std::size_t i = 0; i < levels.size(); ++i) {
            quantities.push_back(sign * static_cast<double>(levels[i].shares));
            prices.push_back(static_cast<double>(levels[i].price) / 10000.0);
            if (i > 0) spacing = std::min(spacing, std::abs(prices[i] - prices[i - 1]));
        }
    };
    copy(snapshot.book.bids, bid_quantities_, bid_prices_, -1);
    copy(snapshot.book.asks, ask_quantities_, ask_prices_, 1);
    bar_height_ = std::max(0.0001, spacing) * 0.8;
}

void OrderBookChart::draw(const WorkerSnapshot& snapshot) {
    update(snapshot);
    if (ImGui::Button("Fit entire book")) { follow_ = false; fit_requested_ = true; }
    ImGui::SameLine();
    if (ImGui::Button("Center on spread")) follow_ = true;
    ImGui::SameLine();
    ImGui::Checkbox("Follow best prices", &follow_);
    ImGui::SetNextItemWidth(160);
    ImGui::DragFloat("Price radius", &price_radius_, 0.05f, 0.01f, 100.0f, "$%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SameLine();
    ImGui::TextDisabled("Wheel: zoom  |  drag: pan  |  hover a bar: details");

    const bool has_bids = !bid_prices_.empty(), has_asks = !ask_prices_.empty();
    if (!has_bids && !has_asks) ImGui::TextDisabled("No active NVDA orders at this replay point.");
    if (follow_ && (has_bids || has_asks)) {
        const double bid = has_bids ? bid_prices_.front() : ask_prices_.front();
        const double ask = has_asks ? ask_prices_.front() : bid_prices_.front();
        const double center = (bid + ask) * 0.5;
        const double radius = std::max(static_cast<double>(price_radius_), std::abs(ask - bid) * 0.55);
        double maximum = 1;
        for (std::size_t i = 0; i < bid_prices_.size(); ++i)
            if (std::abs(bid_prices_[i] - center) <= radius) maximum = std::max(maximum, -bid_quantities_[i]);
        for (std::size_t i = 0; i < ask_prices_.size(); ++i)
            if (std::abs(ask_prices_[i] - center) <= radius) maximum = std::max(maximum, ask_quantities_[i]);
        ImPlot::SetNextAxisLimits(ImAxis_X1, -maximum * 1.15, maximum * 1.15, ImPlotCond_Always);
        ImPlot::SetNextAxisLimits(ImAxis_Y1, center - radius, center + radius, ImPlotCond_Always);
    } else if (fit_requested_) {
        ImPlot::SetNextAxesToFit();
        fit_requested_ = false;
    }

    if (ImPlot::BeginPlot("##nvda_depth", ImVec2(-1,-1), ImPlotFlags_NoTitle)) {
        ImPlot::SetupAxes("Remaining shares  (bids left / asks right)", "Price");
        ImPlot::SetupAxisFormat(ImAxis_Y1, "%.4f");
        ImPlot::SetupAxisFormat(ImAxis_X1, "%.0f");
        ImPlot::SetNextFillStyle(ImVec4(0.15f,0.80f,0.56f,1), 0.9f);
        ImPlot::SetNextLineStyle(ImVec4(0.21f,0.95f,0.67f,1), 1);
        if (has_bids) ImPlot::PlotBars("Bid shares", bid_quantities_.data(), bid_prices_.data(),
                                      static_cast<int>(bid_prices_.size()), bar_height_, ImPlotBarsFlags_Horizontal);
        ImPlot::SetNextFillStyle(ImVec4(0.96f,0.30f,0.40f,1), 0.9f);
        ImPlot::SetNextLineStyle(ImVec4(1,0.45f,0.52f,1), 1);
        if (has_asks) ImPlot::PlotBars("Ask shares", ask_quantities_.data(), ask_prices_.data(),
                                      static_cast<int>(ask_prices_.size()), bar_height_, ImPlotBarsFlags_Horizontal);
        const double zero = 0;
        ImPlot::SetNextLineStyle(ImVec4(0.5f,0.55f,0.65f,0.6f), 1);
        ImPlot::PlotInfLines("##zero", &zero, 1);
        if (ImPlot::IsPlotHovered()) {
            if (ImGui::GetIO().MouseWheel != 0 || ImGui::IsMouseDragging(ImGuiMouseButton_Left,1)) follow_ = false;
            const auto mouse = ImPlot::GetPlotMousePos();
            const auto& levels = mouse.x < 0 ? snapshot.book.bids : snapshot.book.asks;
            if (!levels.empty()) {
                const auto nearest = std::min_element(levels.begin(),levels.end(),[&](const auto& a,const auto& b) {
                    return std::abs(a.price / 10000.0 - mouse.y) < std::abs(b.price / 10000.0 - mouse.y);
                });
                const auto tolerance = std::max(bar_height_ * 0.5, ImPlot::GetPlotLimits().Y.Size() * 0.005);
                if (std::abs(nearest->price / 10000.0 - mouse.y) < tolerance) {
                    ImGui::BeginTooltip();
                    ImGui::Text("%s at %.4f", mouse.x < 0 ? "BID" : "ASK", nearest->price / 10000.0);
                    ImGui::Text("Shares: %llu", static_cast<unsigned long long>(nearest->shares));
                    ImGui::Text("Orders: %llu", static_cast<unsigned long long>(nearest->orders));
                    ImGui::EndTooltip();
                }
            }
        }
        ImPlot::EndPlot();
    }
}
