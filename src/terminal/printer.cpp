#include "terminal/printer.hpp"
#include "parser/decoder.hpp"

#include <iomanip>
#include <iostream>
#include <string_view>

static void print_header(const MessageHeader& header) {
    std::cout << "Stock locate: " << header.stock_locate << '\n';
    std::cout << "Tracking number: " << header.tracking_number << '\n';
    std::cout << "Timestamp: " << header.timestamp_ns << " ns since midnight\n";
}

void print_system_event(const SystemEvent& event) {
    print_header(event.header);
    std::cout << "Event code: " << event.event_code << '\n';
    std::cout << "Meaning: " << system_event_meaning(event.event_code) << '\n';
}

void print_stock_directory(const StockDirectory& stock) {
    print_header(stock.header);
    // Fixed-width text is space-padded, not null-terminated. Supply its length.
    std::cout << "Stock: [" << std::string_view(stock.stock.data(), stock.stock.size()) << "]\n";
    std::cout << "Market category: " << stock.market_category << '\n';
    std::cout << "Financial status: " << stock.financial_status << '\n';
    std::cout << "Round lot size: " << stock.round_lot_size << '\n';
    std::cout << "Round lots only: " << stock.round_lots_only << '\n';
    std::cout << "Issue classification: " << stock.issue_classification << '\n';
    std::cout << "Issue subtype: [" << std::string_view(stock.issue_subtype.data(), stock.issue_subtype.size()) << "]\n";
    std::cout << "Authenticity: " << stock.authenticity << '\n';
    std::cout << "Short sale threshold: " << stock.short_sale_threshold << '\n';
    std::cout << "IPO flag: " << stock.ipo_flag << '\n';
    std::cout << "LULD price tier: " << stock.luld_price_tier << '\n';
    std::cout << "ETP flag: " << stock.etp_flag << '\n';
    std::cout << "ETP leverage factor: " << stock.etp_leverage_factor << '\n';
    std::cout << "Inverse indicator: " << stock.inverse_indicator << '\n';
}

void print_add_order(const AddOrder& order) {
    print_header(order.header);
    std::cout << "Order reference: " << order.order_reference << '\n';
    std::cout << "Side: " << order.side << '\n';
    std::cout << "Shares: " << order.shares << '\n';
    std::cout << "Stock: [" << std::string_view(order.stock.data(), order.stock.size()) << "]\n";
    std::cout << "Price (scaled integer): " << order.price << '\n';
    // Format the integer exactly instead of converting it to floating point.
    std::cout << "Price: " << order.price / 10000 << '.'
              << std::setfill('0') << std::setw(4) << order.price % 10000
              << std::setfill(' ') << '\n';
}

void print_attributed_add_order(const AttributedAddOrder& event) {
    print_add_order(event.order);
    std::cout << "Attribution: ["
              << std::string_view(event.attribution.data(), event.attribution.size()) << "]\n";
}

void print_order_executed(const OrderExecuted& event) {
    print_header(event.header);
    std::cout << "Order reference: " << event.order_reference << '\n';
    std::cout << "Executed shares: " << event.executed_shares << '\n';
    std::cout << "Match number: " << event.match_number << '\n';
}

void print_order_executed_with_price(const OrderExecutedWithPrice& event) {
    print_order_executed(event.execution);
    std::cout << "Printable: " << event.printable << '\n';
    std::cout << "Execution price (scaled integer): " << event.execution_price << '\n';
    std::cout << "Execution price: " << event.execution_price / 10000 << '.'
              << std::setfill('0') << std::setw(4) << event.execution_price % 10000
              << std::setfill(' ') << '\n';
}

void print_order_cancel(const OrderCancel& event) {
    print_header(event.header);
    std::cout << "Order reference: " << event.order_reference << '\n';
    std::cout << "Canceled shares: " << event.canceled_shares << '\n';
}

void print_order_delete(const OrderDelete& event) {
    print_header(event.header);
    std::cout << "Order reference: " << event.order_reference << '\n';
}

void print_order_replace(const OrderReplace& event) {
    print_header(event.header);
    std::cout << "Original order reference: " << event.original_order_reference << '\n';
    std::cout << "New order reference: " << event.new_order_reference << '\n';
    std::cout << "Replacement shares: " << event.shares << '\n';
    std::cout << "Price (scaled integer): " << event.price << '\n';
    std::cout << "Price: " << event.price / 10000 << '.'
              << std::setfill('0') << std::setw(4) << event.price % 10000
              << std::setfill(' ') << '\n';
}

