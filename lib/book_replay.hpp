#pragma once

#include "messages.hpp"
#include "clob.hpp"

#include <cstdint>
#include <optional>

// First replay step: retain only NVDA A/F insertions in a passive order book.
// E/C/X/D/U updates are not applied yet, so this is not the current live book.
class BookReplay {
public:
    bool on_stock_directory(const StockDirectory& stock);
    bool on_add_order(const AddOrder& order);
    bool on_attributed_add_order(const AttributedAddOrder& event);

    bool tracks(const MessageHeader& header) const;
    std::optional<std::uint16_t> stock_locate() const { return stock_locate_; }
    std::uint64_t add_orders() const { return add_orders_; }
    std::uint64_t attributed_add_orders() const { return attributed_add_orders_; }
    const clob::order_book& book() const { return book_; }

private:
    bool insert_order(const AddOrder& order);

    std::optional<std::uint16_t> stock_locate_;
    clob::order_book book_;
    std::uint64_t add_orders_ = 0;
    std::uint64_t attributed_add_orders_ = 0;
};
