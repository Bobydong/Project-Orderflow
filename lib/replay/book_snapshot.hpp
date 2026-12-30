#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

struct PriceLevelSnapshot {
    std::int64_t price{};
    std::uint64_t shares{};
    std::uint64_t orders{};
};

// Owning display data. Constructed on refresh, never on every input message.
struct BookSnapshot {
    std::optional<std::uint16_t> stock_locate;
    std::size_t active_orders{};
    std::size_t bid_levels{}, ask_levels{}; // All populated prices, before depth limiting.
    std::uint64_t bid_shares{}, ask_shares{};
    std::vector<PriceLevelSnapshot> bids; // Highest price first.
    std::vector<PriceLevelSnapshot> asks; // Lowest price first.
};
