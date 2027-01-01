#include "analytics/order_flow.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace {
void add(std::uint64_t& total, std::uint64_t value) {
    if (value > std::numeric_limits<std::uint64_t>::max() - total)
        throw std::overflow_error("Order-flow share/event total overflow");
    total += value;
}
void add(SideOrderFlow& a, const SideOrderFlow& b) {
    add(a.added,b.added); add(a.cancelled,b.cancelled); add(a.executed,b.executed);
    add(a.replacement_added,b.replacement_added); add(a.replacement_removed,b.replacement_removed);
}
void add(OrderFlowTotals& a, const OrderFlowTotals& b) {
    add(a.bid,b.bid); add(a.ask,b.ask); add(a.events,b.events);
}
void subtract(SideOrderFlow& a, const SideOrderFlow& b) {
    a.added-=b.added; a.cancelled-=b.cancelled; a.executed-=b.executed;
    a.replacement_added-=b.replacement_added; a.replacement_removed-=b.replacement_removed;
}
}

std::optional<double> OrderFlowSnapshot::execution_imbalance() const {
    const auto buys = static_cast<long double>(rolling.ask.executed);
    const auto sells = static_cast<long double>(rolling.bid.executed);
    if (buys + sells == 0) return std::nullopt;
    return static_cast<double>((buys - sells) / (buys + sells));
}

OrderFlow::OrderFlow(std::uint64_t window_ns) {
    if (!window_ns) throw std::invalid_argument("Order-flow window must be positive");
    state_.window_ns = window_ns;
}

void OrderFlow::advance(std::uint64_t timestamp_ns) {
    state_.as_of_ns = std::max(state_.as_of_ns, timestamp_ns);
    while (!entries_.empty() && state_.as_of_ns >= state_.window_ns &&
           entries_.front().timestamp_ns <= state_.as_of_ns - state_.window_ns) {
        const auto& change = entries_.front().change;
        subtract(state_.rolling.bid,change.bid); subtract(state_.rolling.ask,change.ask);
        state_.rolling.events -= change.events;
        entries_.pop_front();
    }
}

void OrderFlow::record(std::uint64_t timestamp_ns, const OrderFlowTotals& change) {
    if (change.events != 1) throw std::invalid_argument("Record exactly one committed order-flow event");
    // Validate cumulative arithmetic before changing the window or its queue.
    auto cumulative = state_.cumulative;
    add(cumulative,change);
    advance(timestamp_ns);
    auto rolling = state_.rolling;
    add(rolling,change);
    // Backward feed timestamps are assigned to the current watermark, preserving
    // file order without resurrecting expired buckets or reordering book events.
    entries_.push_back({state_.as_of_ns,change});
    state_.rolling = rolling;
    state_.cumulative = cumulative;
}
