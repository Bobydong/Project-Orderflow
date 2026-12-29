#pragma once

#include <array>
#include <cstdint>

// These message types begin with the same fields after their type byte.
struct MessageHeader {
    std::uint16_t stock_locate{};
    std::uint16_t tracking_number{};
    std::uint64_t timestamp_ns{};
};

struct SystemEvent {
    MessageHeader header;
    char event_code{};
};

struct StockDirectory {
    MessageHeader header;
    std::array<char, 8> stock{};
    char market_category{};
    char financial_status{};
    std::uint32_t round_lot_size{};
    char round_lots_only{};
    char issue_classification{};
    std::array<char, 2> issue_subtype{};
    char authenticity{};
    char short_sale_threshold{};
    char ipo_flag{};
    char luld_price_tier{};
    char etp_flag{};
    std::uint32_t etp_leverage_factor{};
    char inverse_indicator{};
};

struct AddOrder {
    MessageHeader header;
    std::uint64_t order_reference{};
    char side{};
    std::uint32_t shares{};
    std::array<char, 8> stock{};
    std::uint32_t price{}; // Four implied decimal places: 1151200 means 115.1200.
};

// Type F contains the same order fields as A, followed by an MPID attribution.
struct AttributedAddOrder {
    AddOrder order;
    std::array<char, 4> attribution{};
};

struct OrderExecuted {
    MessageHeader header;
    std::uint64_t order_reference{};
    std::uint32_t executed_shares{};
    std::uint64_t match_number{};
};

// C extends the E fields with a printable flag and an explicit execution price.
struct OrderExecutedWithPrice {
    OrderExecuted execution;
    char printable{};
    std::uint32_t execution_price{};
};

struct OrderCancel {
    MessageHeader header;
    std::uint64_t order_reference{};
    std::uint32_t canceled_shares{}; // Quantity removed, not the remaining quantity.
};

struct OrderDelete {
    MessageHeader header;
    std::uint64_t order_reference{};
};

struct OrderReplace {
    MessageHeader header;
    std::uint64_t original_order_reference{};
    std::uint64_t new_order_reference{};
    std::uint32_t shares{}; // Total displayed quantity of the replacement order.
    std::uint32_t price{};
};
