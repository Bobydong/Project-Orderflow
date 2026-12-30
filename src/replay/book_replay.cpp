#include "replay/book_replay.hpp"

#include <array>
#include <exception>
#include <iostream>
#include <map>

static constexpr std::array<char, 8> nvda_symbol{'N', 'V', 'D', 'A', ' ', ' ', ' ', ' '};

BookSnapshot BookReplay::snapshot(std::size_t levels) const {
    BookSnapshot result;
    result.stock_locate = stock_locate_;
    result.active_orders = orders_.size();
    std::map<std::int64_t, PriceLevelSnapshot, std::greater<std::int64_t>> bids;
    std::map<std::int64_t, PriceLevelSnapshot> asks;
    for (const auto& [reference, tracked] : orders_) {
        const auto& order = tracked.order;
        if (order.side == clob::Side::BUY) {
            auto& level = bids[order.price];
            level.price = order.price;
            level.shares += static_cast<std::uint64_t>(order.size);
            ++level.orders;
            result.bid_shares += static_cast<std::uint64_t>(order.size);
        } else {
            auto& level = asks[order.price];
            level.price = order.price;
            level.shares += static_cast<std::uint64_t>(order.size);
            ++level.orders;
            result.ask_shares += static_cast<std::uint64_t>(order.size);
        }
    }
    result.bid_levels = bids.size();
    result.ask_levels = asks.size();
    for (const auto& [price, level] : bids) {
        if (result.bids.size() == levels) break;
        result.bids.push_back(level);
    }
    for (const auto& [price, level] : asks) {
        if (result.asks.size() == levels) break;
        result.asks.push_back(level);
    }
    return result;
}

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

const TrackedOrder* BookReplay::find_order(clob::OrderId reference) const {
    const auto entry = orders_.find(reference);
    return entry == orders_.end() ? nullptr : &entry->second;
}

bool BookReplay::insert_tracked_order(const TrackedOrder& tracked) {
    try {
        const auto [entry, inserted] = orders_.try_emplace(tracked.order.id, tracked);
        if (!inserted) {
            std::cerr << "NVDA order reference is already active: " << tracked.order.id << '\n';
            return false;
        }
        try {
            book_.add_order(tracked.order);
        } catch (...) {
            // Keep metadata and the passive book consistent if insertion fails.
            orders_.erase(entry);
            throw;
        }
    } catch (const std::exception& error) {
        std::cerr << "NVDA insertion failed: " << error.what() << '\n';
        return false;
    }
    return true;
}

bool BookReplay::insert_order(const AddOrder& order,
                             std::optional<std::array<char, 4>> attribution) {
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
    // ITCH prices stay in their original scale of 10,000.
    return insert_tracked_order({{order.price, order.order_reference, order.shares, side}, attribution});
}

bool BookReplay::on_add_order(const AddOrder& order) {
    if (!insert_order(order)) return false;
    if (tracks(order.header)) ++add_orders_;
    return true;
}

bool BookReplay::on_attributed_add_order(const AttributedAddOrder& event) {
    // clob stores the order; the replay map additionally retains its MPID.
    if (!insert_order(event.order, event.attribution)) return false;
    if (tracks(event.order.header)) ++attributed_add_orders_;
    return true;
}

bool BookReplay::reduce_order(const MessageHeader& header, clob::OrderId reference,
                             std::uint32_t quantity) {
    if (!tracks(header)) return true;
    const auto entry = orders_.find(reference);
    if (entry == orders_.end() || !book_.contains(reference)) {
        std::cerr << "NVDA reduction references an unknown order: " << reference << '\n';
        return false;
    }
    if (quantity == 0 || quantity > entry->second.order.size) {
        std::cerr << "NVDA reduction must be positive and cannot exceed remaining shares\n";
        return false;
    }

    // Validate first: consume_order() relies on these preconditions.
    book_.consume_order(reference, quantity);
    entry->second.order.size -= quantity;
    if (entry->second.order.size == 0) orders_.erase(entry);
    return true;
}

bool BookReplay::on_order_executed(const OrderExecuted& event) {
    if (!reduce_order(event.header, event.order_reference, event.executed_shares)) return false;
    if (tracks(event.header)) ++order_executions_;
    return true;
}

bool BookReplay::on_order_executed_with_price(const OrderExecutedWithPrice& event) {
    if (!tracks(event.execution.header)) return true;
    if (event.printable != 'Y' && event.printable != 'N') {
        std::cerr << "NVDA execution printable flag must be Y or N\n";
        return false;
    }
    // Printable controls trade reporting, not whether the quantity is consumed.
    // The execution price does not change the resting order's displayed price.
    if (!reduce_order(event.execution.header, event.execution.order_reference,
                      event.execution.executed_shares)) return false;
    ++priced_order_executions_;
    return true;
}

bool BookReplay::on_order_cancel(const OrderCancel& event) {
    if (!reduce_order(event.header, event.order_reference, event.canceled_shares)) return false;
    if (tracks(event.header)) ++order_cancels_;
    return true;
}

bool BookReplay::on_order_delete(const OrderDelete& event) {
    if (!tracks(event.header)) return true;
    if (orders_.find(event.order_reference) == orders_.end() ||
        !book_.cancel_order(event.order_reference)) {
        std::cerr << "NVDA deletion references an unknown order: " << event.order_reference << '\n';
        return false;
    }
    orders_.erase(event.order_reference);
    ++order_deletes_;
    return true;
}

bool BookReplay::on_order_replace(const OrderReplace& event) {
    if (!tracks(event.header)) return true;
    const auto old = orders_.find(event.original_order_reference);
    if (old == orders_.end() || !book_.contains(event.original_order_reference)) {
        std::cerr << "NVDA replacement references an unknown order: " << event.original_order_reference << '\n';
        return false;
    }
    if (event.shares == 0 || orders_.find(event.new_order_reference) != orders_.end() ||
        book_.contains(event.new_order_reference)) {
        std::cerr << "NVDA replacement needs positive shares and a distinct, inactive new reference\n";
        return false;
    }

    // Preserve side and attribution; NVDA is implicit in this single-symbol book.
    TrackedOrder replacement = old->second;
    replacement.order.id = event.new_order_reference;
    replacement.order.size = event.shares; // A new total, not a delta.
    replacement.order.price = event.price;

    // Stage the new insertion first so an allocation/insertion failure keeps the
    // original order intact. add_order() gives the replacement fresh FIFO priority.
    if (!insert_tracked_order(replacement)) return false;
    if (!book_.cancel_order(event.original_order_reference)) {
        book_.cancel_order(event.new_order_reference);
        orders_.erase(event.new_order_reference);
        std::cerr << "NVDA replacement could not remove the original order\n";
        return false;
    }
    // Insertion may rehash orders_: erase by key, not the old iterator.
    orders_.erase(event.original_order_reference);
    ++order_replacements_;
    return true;
}
