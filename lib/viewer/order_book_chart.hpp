#pragma once

#include "replay/replay_worker.hpp"

#include <limits>
#include <vector>

// Consumer-side chart state only. Never reads or mutates a live BookReplay.
class OrderBookChart {
public:
    void reset();
    void draw(const WorkerSnapshot& snapshot);
private:
    void update(const WorkerSnapshot& snapshot);
    std::uint64_t generation_ = std::numeric_limits<std::uint64_t>::max();
    std::vector<double> bid_quantities_, bid_prices_, ask_quantities_, ask_prices_;
    double bar_height_ = 0.008;
    float price_radius_ = 1.0f;
    bool follow_ = true, fit_requested_ = false;
};
