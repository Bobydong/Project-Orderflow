#include "analytics/order_book_pressure.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

OrderBookPressure calculate_order_book_pressure(const BookSnapshot& book, std::size_t levels) {
    if (levels == 0) throw std::invalid_argument("Pressure requires at least one price level");

    OrderBookPressure result;
    result.requested_levels = levels;
    result.bid_levels = std::min(levels, book.bids.size());
    result.ask_levels = std::min(levels, book.asks.size());
    const auto sum = [](const auto& prices, std::size_t count) {
        std::uint64_t shares = 0;
        for (std::size_t i = 0; i < count; ++i) {
            if (prices[i].shares > std::numeric_limits<std::uint64_t>::max() - shares)
                throw std::overflow_error("Pressure share total exceeds uint64_t");
            shares += prices[i].shares;
        }
        return shares;
    };
    result.bid_shares = sum(book.bids, result.bid_levels);
    result.ask_shares = sum(book.asks, result.ask_levels);
    if (result.bid_shares != 0 || result.ask_shares != 0) {
        // Convert before subtraction/addition: unsigned subtraction and a combined
        // uint64_t total would overflow for otherwise valid per-side quantities.
        const auto bids = static_cast<long double>(result.bid_shares);
        const auto asks = static_cast<long double>(result.ask_shares);
        result.imbalance = static_cast<double>((bids - asks) / (bids + asks));
    }
    return result;
}
