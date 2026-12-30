#pragma once

#include "parser/messages.hpp"
#include "replay/book_snapshot.hpp"
#include "clob.hpp"

#include <cstdint>
#include <cstddef>
#include <optional>
#include <unordered_map>

// Metadata needed to validate reductions and carry side/MPID into replacements.
struct TrackedOrder {
    clob::Order order;
    std::optional<std::array<char, 4>> attribution;
};

// Apply displayed-order events for NVDA, preserving their file order.
class BookReplay {
public:
    bool on_stock_directory(const StockDirectory& stock);
    bool on_add_order(const AddOrder& order);
    bool on_attributed_add_order(const AttributedAddOrder& event);
    bool on_order_executed(const OrderExecuted& event);
    bool on_order_executed_with_price(const OrderExecutedWithPrice& event);
    bool on_order_cancel(const OrderCancel& event);
    bool on_order_delete(const OrderDelete& event);
    bool on_order_replace(const OrderReplace& event);

    bool tracks(const MessageHeader& header) const;
    std::optional<std::uint16_t> stock_locate() const { return stock_locate_; }
    std::uint64_t add_orders() const { return add_orders_; }
    std::uint64_t attributed_add_orders() const { return attributed_add_orders_; }
    std::uint64_t order_executions() const { return order_executions_; }
    std::uint64_t priced_order_executions() const { return priced_order_executions_; }
    std::uint64_t order_cancels() const { return order_cancels_; }
    std::uint64_t order_deletes() const { return order_deletes_; }
    std::uint64_t order_replacements() const { return order_replacements_; }
    std::size_t active_orders() const { return orders_.size(); }
    // The returned pointer must not be retained across replay updates.
    const TrackedOrder* find_order(clob::OrderId reference) const;
    const clob::order_book& book() const { return book_; }
    BookSnapshot snapshot(std::size_t levels = 5) const;

private:
    bool insert_order(const AddOrder& order,
                      std::optional<std::array<char, 4>> attribution = std::nullopt);
    bool insert_tracked_order(const TrackedOrder& tracked);
    bool reduce_order(const MessageHeader& header, clob::OrderId reference,
                      std::uint32_t quantity);

    std::optional<std::uint16_t> stock_locate_;
    clob::order_book book_;
    std::unordered_map<clob::OrderId, TrackedOrder> orders_;
    std::uint64_t add_orders_ = 0;
    std::uint64_t attributed_add_orders_ = 0;
    std::uint64_t order_executions_ = 0;
    std::uint64_t priced_order_executions_ = 0;
    std::uint64_t order_cancels_ = 0;
    std::uint64_t order_deletes_ = 0;
    std::uint64_t order_replacements_ = 0;
};
