#include "analytics/order_book_pressure.hpp"
#include "replay/book_replay.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

static void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
static void expect(const OrderBookPressure& pressure, double expected) {
    check(pressure.imbalance.has_value(), "Pressure unexpectedly unavailable");
    check(std::abs(*pressure.imbalance - expected) < 1e-12, "Incorrect pressure value");
}
static void test_empty_and_one_sided() {
    BookSnapshot book;
    check(!calculate_order_book_pressure(book).imbalance, "Empty book must be unavailable");
    book.bids = {{1000000,100,1}};
    auto result = calculate_order_book_pressure(book);
    expect(result, 1);
    check(result.requested_levels == 5 && result.bid_levels == 1 && result.ask_levels == 0,
          "Available level counts incorrect");
    book.bids.clear(); book.asks = {{1010000,100,1}};
    expect(calculate_order_book_pressure(book), -1);
    book.asks[0].shares = 0;
    check(!calculate_order_book_pressure(book).imbalance, "Zero totals must be unavailable");
    bool rejected = false;
    try { calculate_order_book_pressure(book,0); } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, "Zero depth must be rejected");
}
static void test_nearby_depth_and_extremes() {
    BookSnapshot book;
    for (int i=0;i<5;++i) {
        book.bids.push_back({1000000-i*100,6000,1});
        book.asks.push_back({1000100+i*100,2000,1});
    }
    // Huge distant sixth levels must not contaminate the top-five calculation.
    book.bids.push_back({1,1000000000,1});
    book.asks.push_back({1999999900,2000000000,1});
    book.bid_shares = 999; book.ask_shares = 999; // Full-side metadata is not the selected depth.
    const auto result = calculate_order_book_pressure(book);
    expect(result,0.5);
    check(result.bid_shares == 30000 && result.ask_shares == 10000 && result.bid_levels == 5 && result.ask_levels == 5,
          "Top-five totals incorrect");
    const auto top_one = calculate_order_book_pressure(book,1);
    check(top_one.bid_shares == 6000 && top_one.ask_shares == 2000, "Requested depth ignored");
    const auto all = calculate_order_book_pressure(book,10);
    check(all.bid_levels == 6 && all.ask_levels == 6 && all.bid_shares == 1000030000 && all.ask_shares == 2000010000,
          "Available depth or distant quantities incorrectly filtered");
    check(book.bids[5].shares == 1000000000 && book.asks[5].price == 1999999900, "Calculation mutated snapshot");
    book.asks = book.bids;
    expect(calculate_order_book_pressure(book),0);
}
static void test_large_totals() {
    BookSnapshot book;
    const auto maximum = std::numeric_limits<std::uint64_t>::max();
    book.bids = {{100,maximum,1}}; book.asks = {{200,maximum,1}};
    expect(calculate_order_book_pressure(book),0);
    book.bids[0].shares = maximum/2;
    expect(calculate_order_book_pressure(book),-1.0/3);
    book.bids = {{100,maximum,1},{99,1,1}};
    bool rejected = false;
    try { calculate_order_book_pressure(book); } catch (const std::overflow_error&) { rejected = true; }
    check(rejected, "Side total silently overflowed");
}
static void test_replay_snapshots() {
    const std::array<char,8> symbol{'N','V','D','A',' ',' ',' ',' '};
    const MessageHeader header{7,0,0};
    BookReplay replay;
    StockDirectory directory; directory.header = header; directory.stock = symbol;
    check(replay.on_stock_directory(directory), "Directory failed");
    check(replay.on_add_order({header,1,'B',100,symbol,1000000}), "Bid add failed");
    check(replay.on_add_order({header,2,'S',300,symbol,1010000}), "Ask add failed");
    const auto saved = replay.snapshot();
    expect(calculate_order_book_pressure(saved),-0.5);
    check(replay.on_order_cancel({header,2,200}), "Cancel failed");
    expect(calculate_order_book_pressure(replay.snapshot()),0);
    check(replay.on_order_executed({header,1,75,1}), "Execution failed");
    expect(calculate_order_book_pressure(replay.snapshot()),-0.6);
    check(replay.on_order_replace({header,2,3,50,1020000}), "Replacement failed");
    expect(calculate_order_book_pressure(replay.snapshot()),-1.0/3);
    check(replay.on_order_executed_with_price({{header,3,25,2},'Y',1020000}), "Priced execution failed");
    expect(calculate_order_book_pressure(replay.snapshot()),0);
    check(replay.on_order_delete({header,1}), "Delete failed");
    expect(calculate_order_book_pressure(replay.snapshot()),-1);
    check(replay.on_order_executed({header,3,25,3}), "Final execution failed");
    check(!calculate_order_book_pressure(replay.snapshot()).imbalance, "Final empty book retained pressure");
    expect(calculate_order_book_pressure(saved),-0.5);
}
int main() {
    try {
        test_empty_and_one_sided(); test_nearby_depth_and_extremes(); test_large_totals(); test_replay_snapshots();
        std::cout << "PASS: pressure depth, extremes, empty sides, large totals, and replay updates\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
