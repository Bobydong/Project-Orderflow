#include "replay/book_replay.hpp"

#include <iostream>
#include <stdexcept>

static void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

int main() {
    try {
        const std::array<char, 8> nvda{'N','V','D','A',' ',' ',' ',' '};
        const std::array<char, 8> aapl{'A','A','P','L',' ',' ',' ',' '};
        StockDirectory directory;
        directory.header.stock_locate = 7;
        directory.stock = nvda;
        AddOrder bid{{7, 0, 1}, 1001, 'B', 100, nvda, 1151200};

        BookReplay replay;
        check(!replay.stock_locate(), "A new replay already has a locate");
        check(!replay.on_add_order(bid), "NVDA add before directory was accepted");
        check(replay.on_stock_directory(directory), "NVDA directory was rejected");
        check(replay.stock_locate() == 7, "Wrong NVDA locate");
        check(replay.on_stock_directory(directory), "Repeated consistent directory was rejected");

        AddOrder other{{8, 0, 1}, 1001, 'B', 999, aapl, 1151200};
        check(replay.on_add_order(other), "Other symbol was not ignored");
        check(!replay.book().contains(1001), "Other symbol entered NVDA book");
        check(replay.on_add_order(bid), "NVDA bid insertion failed");
        check(replay.book().contains(1001), "Inserted NVDA reference is missing");

        AttributedAddOrder ask{{{7, 0, 2}, 1002, 'S', 50, nvda, 1152000}, {'T','E','S','T'}};
        check(replay.on_attributed_add_order(ask), "NVDA F insertion failed");
        check(replay.find_order(1002) && replay.find_order(1002)->attribution == ask.attribution,
              "Attributed insertion lost its MPID");
        check(replay.active_orders() == 2, "Wrong active order count after A/F");
        const auto* best_bid = replay.book().best_order(clob::Side::BUY);
        const auto* best_ask = replay.book().best_order(clob::Side::SELL);
        check(best_bid && best_bid->id == 1001 && best_bid->price == 1151200 && best_bid->size == 100,
              "Bid fields were converted incorrectly");
        check(best_ask && best_ask->id == 1002 && best_ask->price == 1152000 && best_ask->size == 50,
              "Ask fields were converted incorrectly");

        AddOrder second = bid;
        second.order_reference = 1003;
        second.shares = 25;
        check(replay.on_add_order(second), "Second bid insertion failed");
        check(replay.book().level_depth(clob::Side::BUY, 1151200) == 125, "Level depth did not accumulate");
        check(replay.book().best_order(clob::Side::BUY)->id == 1001, "Same-price insertion broke FIFO");
        check(!replay.on_add_order(bid), "Duplicate NVDA reference was accepted");
        check(replay.add_orders() == 2 && replay.attributed_add_orders() == 1, "Wrong insertion counters");

        AddOrder invalid = bid;
        invalid.order_reference = 2000;
        invalid.shares = 0;
        check(!replay.on_add_order(invalid), "Zero-sized add was accepted");
        invalid.shares = 10;
        invalid.side = '?';
        check(!replay.on_add_order(invalid), "Invalid side was accepted");
        invalid.side = 'B';
        invalid.header.stock_locate = 8;
        check(!replay.on_add_order(invalid), "NVDA with wrong locate was accepted");
        invalid.header.stock_locate = 7;
        invalid.stock = aapl;
        check(!replay.on_add_order(invalid), "Another symbol using NVDA locate was accepted");
        check(!replay.book().contains(2000), "Invalid order changed the book");
        check(replay.add_orders() == 2 && replay.attributed_add_orders() == 1, "Failure changed counters");

        directory.header.stock_locate = 8;
        check(!replay.on_stock_directory(directory), "Changing NVDA locate was accepted");
        check(replay.stock_locate() == 7, "Rejected directory changed target locate");
        BookReplay another_day;
        check(another_day.on_stock_directory(directory) && another_day.stock_locate() == 8,
              "Locate was hard-coded instead of read from directory");

        std::cout << "PASS: NVDA routing, A/F insertion, fields, FIFO, depth, and rejected updates\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
