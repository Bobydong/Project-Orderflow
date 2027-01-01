#pragma once

#include "analytics/pressure_history.hpp"
#include "replay/replay_worker.hpp"

#include <vector>

class PressureHistoryChart {
public:
    void reset();
    void observe(const WorkerSnapshot& snapshot);
    void draw();
private:
    PressureHistory history_;
    std::vector<double> times_, values_;
    float window_seconds_ = 60;
    bool follow_ = true, fit_requested_ = false;
};
