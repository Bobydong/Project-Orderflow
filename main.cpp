#include "me.hpp"

#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool condition, const char* message) {
    // Keep checks enabled in Release builds too.
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void check_integration() {
    using clob::Side;
    clob::MatchingEngine engine;
    check(engine.best_order(Side::BUY) == nullptr, "New book has a bid");
    check(engine.best_order(Side::SELL) == nullptr, "New book has an ask");

    check(engine.add_order({100, 1, 10, Side::SELL}).empty(), "Resting ask traded");
    check(engine.add_order({100, 2, 5, Side::SELL}).empty(), "Second ask traded");
    check(engine.add_order({99, 3, 2, Side::BUY}).empty(), "Non-crossing bid traded");

    auto trades = engine.add_order({105, 4, 12, Side::BUY});
    check(trades.size() == 2, "Expected two fills");
    check(trades[0].maker_id == 1 && trades[0].taker_id == 4 &&
          trades[0].price == 100 && trades[0].quantity == 10,
          "First fill violated FIFO, resting price, or quantity");
    check(trades[1].maker_id == 2 && trades[1].taker_id == 4 &&
          trades[1].price == 100 && trades[1].quantity == 2,
          "Second fill violated FIFO, resting price, or quantity");
    const auto* ask = engine.best_order(Side::SELL);
    check(ask && ask->id == 2 && ask->size == 3, "Incorrect partial-fill remainder");
    const auto* bid = engine.best_order(Side::BUY);
    check(bid && bid->id == 3 && bid->size == 2, "Non-crossing bid changed");

    bool rejected = false;
    try {
        engine.add_order({98, 3, 1, Side::BUY});
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    check(rejected, "Duplicate active order ID was accepted");
    check(engine.cancel_order(2), "Could not cancel remaining ask");
    check(!engine.cancel_order(2), "Canceled order remained active");
    check(engine.best_order(Side::SELL) == nullptr, "Canceled ask remained in book");

    trades = engine.add_order({98, 5, 2, Side::SELL});
    check(trades.size() == 1 && trades[0].maker_id == 3 &&
          trades[0].taker_id == 5 && trades[0].price == 99 && trades[0].quantity == 2,
          "Sell-side matching failed");
    check(engine.best_order(Side::BUY) == nullptr, "Filled bid remained in book");
    check(engine.best_order(Side::SELL) == nullptr, "Filled sell remained in book");
}
}

int main() {
    try {
        check_integration();
        std::cout << "PASS: library integration, matching, FIFO, partial fills, cancellation, and duplicate rejection\n";
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
