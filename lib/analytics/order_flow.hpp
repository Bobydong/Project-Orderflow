#pragma once

#include <cstdint>
#include <deque>
#include <optional>

struct SideOrderFlow {
    std::uint64_t added{}, cancelled{}, executed{};
    std::uint64_t replacement_added{}, replacement_removed{};
};

struct OrderFlowTotals {
    SideOrderFlow bid, ask;
    std::uint64_t events{}; // A/F/E/C/X/D/U messages; a replacement is one event.
};

struct OrderFlowSnapshot {
    std::uint64_t window_ns = 10000000000ULL;
    std::uint64_t as_of_ns{}; // Nondecreasing committed replay-time watermark.
    OrderFlowTotals rolling, cumulative;
    // Positive means more shares executed against displayed asks; no executions => unavailable.
    std::optional<double> execution_imbalance() const;
};

// Producer-owned exact rolling window (as_of-window, as_of]. Stores only NVDA
// changes in that interval, not raw records or book snapshots. No wall clock.
class OrderFlow {
public:
    explicit OrderFlow(std::uint64_t window_ns = 10000000000ULL);
    void record(std::uint64_t timestamp_ns, const OrderFlowTotals& change);
    void advance(std::uint64_t timestamp_ns); // Age the window on other committed messages too.
    OrderFlowSnapshot snapshot() const { return state_; }
private:
    struct Entry { std::uint64_t timestamp_ns; OrderFlowTotals change; };
    OrderFlowSnapshot state_;
    std::deque<Entry> entries_;
};
