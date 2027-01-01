#include "viewer/pressure_history_chart.hpp"
#include "analytics/order_book_pressure.hpp"

#include <imgui.h>
#include <implot.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace {
int format_replay_time(double seconds, char* buffer, int size, void*) {
    const auto s = static_cast<unsigned long long>(std::max(0.0, seconds));
    return std::snprintf(buffer, static_cast<std::size_t>(size), "%02llu:%02llu:%02llu",
                         s / 3600, s / 60 % 60, s % 60);
}
}

void PressureHistoryChart::reset() {
    history_.clear(); times_.clear(); values_.clear();
    follow_ = true; fit_requested_ = false;
}

void PressureHistoryChart::observe(const WorkerSnapshot& snapshot) {
    const auto pressure = calculate_order_book_pressure(snapshot.book);
    if (!history_.append(snapshot.records, snapshot.timestamp_ns, pressure.imbalance)) return;
    times_.resize(history_.size()); values_.resize(history_.size());
    for (std::size_t i = 0; i < history_.size(); ++i) {
        const auto& sample = history_.at(i);
        times_[i] = static_cast<double>(sample.timestamp_ns) / 1000000000.0;
        values_[i] = sample.imbalance.value_or(std::numeric_limits<double>::quiet_NaN());
    }
}

void PressureHistoryChart::draw() {
    ImGui::TextUnformatted("PRESSURE HISTORY / TOP 5 LEVELS");
    ImGui::SameLine();
    ImGui::Checkbox("Follow replay##pressure", &follow_);
    ImGui::SameLine();
    if (ImGui::Button("Fit retained##pressure")) { follow_ = false; fit_requested_ = true; }
    ImGui::SetNextItemWidth(120);
    ImGui::DragFloat("Replay seconds##pressure", &window_seconds_, 1, 1, 3600, "%.0f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SameLine();
    ImGui::TextDisabled("%zu / %zu samples", history_.size(), history_.capacity());
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted("One sample per consumed snapshot with new records; oldest samples expire.");
        ImGui::TextUnformatted("Empty books create gaps. Paused/status-only updates add no samples.");
        ImGui::EndTooltip();
    }
    if (follow_ && !times_.empty()) {
        const auto latest = *std::max_element(times_.begin(), times_.end());
        ImPlot::SetNextAxisLimits(ImAxis_X1, std::max(0.0, latest - window_seconds_),
                                  latest + std::max(0.1, window_seconds_ * 0.02), ImPlotCond_Always);
    } else if (fit_requested_) {
        ImPlot::SetNextAxisToFit(ImAxis_X1);
        fit_requested_ = false;
    }
    ImPlot::SetNextAxisLimits(ImAxis_Y1, -1, 1, ImPlotCond_Always);
    const float height = std::clamp(ImGui::GetContentRegionAvail().y * 0.35f, 100.0f, 200.0f);
    if (ImPlot::BeginPlot("##pressure_history", ImVec2(-1, height), ImPlotFlags_NoLegend | ImPlotFlags_NoTitle)) {
        ImPlot::SetupAxes("Replay time", "Imbalance");
        ImPlot::SetupAxisFormat(ImAxis_X1, format_replay_time);
        ImPlot::SetupAxisFormat(ImAxis_Y1, "%+.1f");
        const double zero = 0;
        ImPlot::SetNextLineStyle(ImVec4(0.6f,0.65f,0.7f,0.5f));
        ImPlot::PlotInfLines("##balanced", &zero, 1, ImPlotInfLinesFlags_Horizontal);
        if (!times_.empty()) {
            ImPlot::SetNextLineStyle(ImVec4(0.3f,0.8f,1,1), 2);
            // Default NaN behavior breaks the line at unavailable samples.
            ImPlot::PlotLine("Imbalance", times_.data(), values_.data(), static_cast<int>(times_.size()));
            ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle, 2, ImVec4(0.3f,0.8f,1,1));
            ImPlot::PlotScatter("##samples", times_.data(), values_.data(), static_cast<int>(times_.size()));
        }
        if (ImPlot::IsPlotHovered()) {
            if (ImGui::GetIO().MouseWheel != 0 || ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1)) follow_ = false;
            if (!times_.empty()) {
                const double mouse_time = ImPlot::GetPlotMousePos().x;
                std::size_t nearest = 0;
                for (std::size_t i = 1; i < times_.size(); ++i)
                    if (std::abs(times_[i] - mouse_time) < std::abs(times_[nearest] - mouse_time)) nearest = i;
                if (std::abs(times_[nearest] - mouse_time) < ImPlot::GetPlotLimits().X.Size() * 0.03) {
                    const auto& sample = history_.at(nearest);
                    char time[32]; format_replay_time(times_[nearest], time, sizeof(time), nullptr);
                    ImGui::BeginTooltip();
                    ImGui::Text("%s.%09llu", time, static_cast<unsigned long long>(sample.timestamp_ns % 1000000000));
                    if (sample.imbalance) ImGui::Text("Pressure: %+.4f", *sample.imbalance);
                    else ImGui::TextUnformatted("Pressure: unavailable (empty book)");
                    ImGui::Text("Records: %llu", static_cast<unsigned long long>(sample.records));
                    ImGui::EndTooltip();
                }
            }
        }
        ImPlot::EndPlot();
    }
}
