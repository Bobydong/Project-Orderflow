#include "book_replay.hpp"

#include <array>
#include <exception>
#include <iostream>

static constexpr std::array<char, 8> nvda_symbol{'N', 'V', 'D', 'A', ' ', ' ', ' ', ' '};

bool BookReplay::on_stock_directory(const StockDirectory& stock) {
    if (stock.stock != nvda_symbol) {
        if (tracks(stock.header)) {
            std::cerr << "NVDA stock locate was assigned to a different symbol\n";
            return false;
        }
        return true;
    }
    if (stock.header.stock_locate == 0 ||
        (stock_locate_ && *stock_locate_ != stock.header.stock_locate)) {
        std::cerr << "Invalid or changing NVDA stock locate\n";
        return false;
    }
    stock_locate_ = stock.header.stock_locate;
    return true;
}

bool BookReplay::tracks(const MessageHeader& header) const {
    return stock_locate_ && header.stock_locate == *stock_locate_;
}

bool BookReplay::insert_order(const AddOrder& order) {
    const bool symbol_matches = order.stock == nvda_symbol;
    const bool locate_matches = tracks(order.header);
    if (!symbol_matches && !locate_matches) return true; // Another security.

    if (!symbol_matches || !locate_matches) {
        std::cerr << "NVDA add has no matching directory entry or has inconsistent symbol/locate\n";
        return false;
    }
    // The passive library requires these preconditions, even in Release builds.
    if (order.shares == 0 || (order.side != 'B' && order.side != 'S')) {
        std::cerr << "NVDA add requires positive shares and side B or S\n";
        return false;
    }

    const auto side = order.side == 'B' ? clob::Side::BUY : clob::Side::SELL;
    try {
        // ITCH prices stay in their original scale of 10,000.
        book_.add_order({order.price, order.order_reference, order.shares, side});
    } catch (const std::exception& error) {
        std::cerr << "NVDA insertion failed: " << error.what() << '\n';
        return false;
    }
    return true;
}

bool BookReplay::on_add_order(const AddOrder& order) {
    if (!insert_order(order)) return false;
    if (tracks(order.header)) ++add_orders_;
    return true;
}

bool BookReplay::on_attributed_add_order(const AttributedAddOrder& event) {
    // Both wire formats have the same book action. MPID is not stored by clob.
    if (!insert_order(event.order)) return false;
    if (tracks(event.order.header)) ++attributed_add_orders_;
    return true;
}
