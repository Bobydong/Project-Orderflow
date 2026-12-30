#include "replay/book_replay.hpp"

#include <iostream>
#include <stdexcept>

static constexpr std::array<char, 8> nvda{'N','V','D','A',' ',' ',' ',' '};
static constexpr MessageHeader header{7, 0, 1};

static void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

static void select_nvda(BookReplay& replay) {
    StockDirectory directory;
    directory.header = header;
    directory.stock = nvda;
    check(replay.on_stock_directory(directory), "Could not select NVDA");
}

static AddOrder order(std::uint64_t id, char side = 'B', std::uint32_t shares = 100,
                      std::uint32_t price = 1151200) {
    return {header, id, side, shares, nvda, price};
}

static void check_quantity(const BookReplay& replay, std::uint64_t id, std::int64_t quantity) {
    const auto* tracked = replay.find_order(id);
    check(tracked && tracked->order.size == quantity, "Wrong tracked remaining quantity");
    check(replay.book().contains(id), "Tracked reference is absent from passive book");
}

static void test_executions() {
    BookReplay replay;
    select_nvda(replay);
    check(replay.on_add_order(order(1001)), "Could not add execution fixture");
    check(replay.on_order_executed({header, 1001, 40, 1}), "Partial E failed");
    check_quantity(replay, 1001, 60);
    check(replay.book().level_depth(clob::Side::BUY, 1151200) == 60, "E did not reduce level depth");

    // A non-printable execution still consumes quantity at the resting price.
    check(replay.on_order_executed_with_price({{header, 1001, 20, 2}, 'N', 2000000}), "Non-printable C failed");
    check_quantity(replay, 1001, 40);
    check(replay.find_order(1001)->order.price == 1151200, "C changed the resting price");
    check(replay.book().level_depth(clob::Side::BUY, 1151200) == 40, "C did not reduce original price level");
    check(replay.book().level_depth(clob::Side::BUY, 2000000) == 0, "C created an execution-price level");

    check(replay.on_order_executed_with_price({{header, 1001, 40, 3}, 'Y', 1151200}), "Full C failed");
    check(!replay.find_order(1001) && !replay.book().contains(1001), "Filled order was retained");
    check(replay.active_orders() == 0 && !replay.book().best_order(clob::Side::BUY), "Filled bid side is not empty");
    check(replay.order_executions() == 1 && replay.priced_order_executions() == 2, "Execution counters are wrong");

    check(replay.on_add_order(order(1002, 'S', 10)), "Could not add full E fixture");
    check(replay.on_order_executed({header, 1002, 10, 4}), "Full E failed");
    check(replay.active_orders() == 0 && !replay.book().best_order(clob::Side::SELL), "Full E retained ask");
}

static void test_cancel_delete() {
    BookReplay replay;
    select_nvda(replay);
    check(replay.on_add_order(order(2001, 'S')), "Could not add first ask");
    check(replay.on_add_order(order(2002, 'S', 50)), "Could not add second ask");
    check(replay.on_order_cancel({header, 2001, 25}), "Partial X failed");
    check_quantity(replay, 2001, 75);
    check(replay.book().level_depth(clob::Side::SELL, 1151200) == 125, "X did not subtract quantity");
    check(replay.book().best_order(clob::Side::SELL)->id == 2001, "Partial X changed FIFO priority");
    check(replay.on_order_delete({header, 2001}), "D failed");
    check(!replay.find_order(2001) && !replay.book().contains(2001), "D retained its reference");
    check(replay.book().best_order(clob::Side::SELL)->id == 2002, "D did not reveal the next order");
    check(replay.book().level_depth(clob::Side::SELL, 1151200) == 50, "D removed wrong quantity");
    check(replay.on_order_cancel({header, 2002, 50}), "Full X failed");
    check(replay.active_orders() == 0 && !replay.book().best_order(clob::Side::SELL), "Full X retained its level");
    check(replay.order_cancels() == 2 && replay.order_deletes() == 1, "Cancel/delete counters are wrong");
}

static void test_replacements() {
    BookReplay replay;
    select_nvda(replay);
    const std::array<char, 4> mpid{'T','E','S','T'};
    check(replay.on_attributed_add_order({order(3001, 'S'), mpid}), "Could not add attributed ask");
    check(replay.on_order_executed({header, 3001, 40, 1}), "Could not partially fill old order");
    check(replay.on_order_replace({header, 3001, 3002, 80, 1200000}), "U failed");
    check(!replay.find_order(3001) && !replay.book().contains(3001), "U retained old reference");
    check_quantity(replay, 3002, 80);
    const auto* replacement = replay.find_order(3002);
    check(replacement->order.side == clob::Side::SELL && replacement->order.price == 1200000,
          "U lost side or price");
    check(replacement->attribution && *replacement->attribution == mpid, "U lost attribution");
    check(replay.book().level_depth(clob::Side::SELL, 1151200) == 0, "U retained old price level");
    check(replay.book().level_depth(clob::Side::SELL, 1200000) == 80, "U used shares as a delta");
    check(replay.active_orders() == 1, "U changed active order count");
    check(replay.on_order_executed({header, 3002, 10, 2}), "Update using replacement reference failed");
    check_quantity(replay, 3002, 70);
    check(replay.on_order_delete({header, 3002}), "Could not delete replacement");
    check(replay.active_orders() == 0 && replay.order_replacements() == 1, "Replacement lifecycle failed");

    // Even a same-price replacement is a new arrival behind existing orders.
    check(replay.on_add_order(order(3010)), "Could not add FIFO old order");
    check(replay.on_add_order(order(3011)), "Could not add FIFO peer");
    check(replay.on_order_replace({header, 3010, 3012, 50, 1151200}), "Same-price U failed");
    check(replay.book().best_order(clob::Side::BUY)->id == 3011, "U retained old FIFO priority");
    check(!replay.find_order(3012)->attribution, "Unattributed replacement acquired an MPID");
    check(replay.on_order_delete({header, 3011}), "Could not delete FIFO peer");
    check(replay.book().best_order(clob::Side::BUY)->id == 3012, "New FIFO position is wrong");
}

static void test_rejected_updates() {
    BookReplay replay;
    select_nvda(replay);
    check(replay.on_add_order(order(4001)), "Could not add rejection fixture");
    check(replay.on_add_order(order(4002, 'B', 50)), "Could not add collision fixture");
    check(!replay.on_order_executed({header, 9999, 1, 1}), "Unknown E was accepted");
    check(!replay.on_order_executed_with_price({{header, 9999, 1, 1}, 'Y', 1}), "Unknown C was accepted");
    check(!replay.on_order_cancel({header, 9999, 1}), "Unknown X was accepted");
    check(!replay.on_order_delete({header, 9999}), "Unknown D was accepted");
    check(!replay.on_order_replace({header, 9999, 4003, 10, 1}), "Unknown U was accepted");
    for (std::uint32_t quantity : {0u, 101u}) {
        check(!replay.on_order_executed({header, 4001, quantity, 1}), "Invalid E quantity accepted");
        check(!replay.on_order_executed_with_price({{header, 4001, quantity, 1}, 'N', 1}), "Invalid C quantity accepted");
        check(!replay.on_order_cancel({header, 4001, quantity}), "Invalid X quantity accepted");
    }
    check(!replay.on_order_executed_with_price({{header, 4001, 10, 1}, '?', 1}), "Invalid printable flag accepted");
    check(!replay.on_order_replace({header, 4001, 4002, 10, 1}), "U with active new reference accepted");
    check(!replay.on_order_replace({header, 4001, 4001, 10, 1}), "U reused its original reference");
    check(!replay.on_order_replace({header, 4001, 4003, 0, 1}), "Zero-size U accepted");
    check_quantity(replay, 4001, 100);
    check_quantity(replay, 4002, 50);
    check(replay.active_orders() == 2 && !replay.find_order(4003), "Rejected update changed references");
    check(replay.book().level_depth(clob::Side::BUY, 1151200) == 150, "Rejected update changed depth");
    check(replay.order_executions() == 0 && replay.priced_order_executions() == 0 &&
          replay.order_cancels() == 0 && replay.order_deletes() == 0 && replay.order_replacements() == 0,
          "Rejected update incremented counters");
}

static void test_other_symbols() {
    BookReplay replay;
    select_nvda(replay);
    check(replay.on_add_order(order(5001)), "Could not add routing fixture");
    const MessageHeader other{8, 0, 1};
    // Deliberately reuse an existing NVDA reference under another locate.
    check(replay.on_order_executed({other, 5001, 100, 1}), "Other-stock E was not ignored");
    check(replay.on_order_executed_with_price({{other, 5001, 100, 1}, 'Y', 1}), "Other-stock C was not ignored");
    check(replay.on_order_cancel({other, 5001, 100}), "Other-stock X was not ignored");
    check(replay.on_order_delete({other, 5001}), "Other-stock D was not ignored");
    check(replay.on_order_replace({other, 5001, 5002, 10, 1}), "Other-stock U was not ignored");
    check_quantity(replay, 5001, 100);
    check(replay.active_orders() == 1 && !replay.find_order(5002), "Other-stock update changed NVDA references");
    check(replay.order_executions() == 0 && replay.priced_order_executions() == 0 &&
          replay.order_cancels() == 0 && replay.order_deletes() == 0 && replay.order_replacements() == 0,
          "Other-stock update incremented NVDA counters");
}

int main() {
    try {
        test_executions();
        test_cancel_delete();
        test_replacements();
        test_rejected_updates();
        test_other_symbols();
        std::cout << "PASS: NVDA executions, cancellations, deletions, replacements, metadata, and rejected updates\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
