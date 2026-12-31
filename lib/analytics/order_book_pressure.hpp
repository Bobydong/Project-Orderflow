#pragma once

#include "replay/book_snapshot.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>

struct OrderBookPressure {
    std::size_t requested_levels{};
    std::size_t bid_levels{}, ask_levels{}; // Levels actually available and used.
    std::uint64_t bid_shares{}, ask_shares{};
    std::optional<double> imbalance; // [-1, +1]; unavailable when both totals are zero.
};

// Reads an owning snapshot; requires bids/asks sorted best price first, as supplied
// by BookReplay. Uses up to `levels` prices per side, independently of chart zoom.
// Throws invalid_argument for zero depth or overflow_error if a side's sum exceeds uint64_t.
OrderBookPressure calculate_order_book_pressure(const BookSnapshot& book, std::size_t levels = 5);
