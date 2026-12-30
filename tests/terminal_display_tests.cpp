#include "terminal/terminal_display.hpp"
#include "replay/book_replay.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>

static void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

static void test_snapshots() {
    BookReplay replay;
    const std::array<char, 8> symbol{'N','V','D','A',' ',' ',' ',' '};
    StockDirectory directory;
    directory.header.stock_locate = 7;
    directory.stock = symbol;
    check(replay.on_stock_directory(directory), "Could not select NVDA");
    auto add = [&](std::uint64_t ref, char side, std::uint32_t shares, std::uint32_t price) {
        check(replay.on_add_order({{7,0,0},ref,side,shares,symbol,price}), "Snapshot insertion failed");
    };
    add(1, 'B', 100, 1000000);
    add(2, 'B', 200, 1000000);
    add(3, 'B', 50, 990000);
    add(4, 'S', 80, 1010000);
    add(5, 'S', 20, 1020000);
    const auto before = replay.snapshot(1);
    check(before.stock_locate == 7 && before.active_orders == 5, "Snapshot identity/count incorrect");
    check(before.bids.size() == 1 && before.asks.size() == 1, "Depth limit ignored");
    check(before.bid_levels == 2 && before.ask_levels == 2, "Total level counts were depth-limited");
    check(before.bids[0].price == 1000000 && before.bids[0].shares == 300 && before.bids[0].orders == 2,
          "Bid aggregation incorrect");
    check(before.bid_shares == 350 && before.ask_shares == 100, "Full-side totals were depth-limited");
    check(before.bids[0].shares == static_cast<std::uint64_t>(replay.book().level_depth(clob::Side::BUY, 1000000)),
          "Snapshot disagrees with passive book");
    check(replay.on_order_executed({{7,0,0},1,40,1}), "Snapshot reduction failed");
    check(replay.on_order_replace({{7,0,0},4,6,120,1005000}), "Snapshot replacement failed");
    check(replay.on_order_delete({{7,0,0},2}), "Snapshot deletion failed");
    const auto after = replay.snapshot(5);
    check(after.bids.size() == 2 && after.bids[0].price > after.bids[1].price, "Bids not descending");
    check(after.asks.size() == 2 && after.asks[0].price < after.asks[1].price, "Asks not ascending");
    check(after.bids[0].shares == 60 && after.bids[0].orders == 1, "Snapshot missed reduction/removal");
    check(after.asks[0].price == 1005000 && after.asks[0].shares == 120, "Snapshot missed replacement");
    check(before.bids[0].shares == 300 && before.asks[0].price == 1010000, "Old snapshot did not own its values");
    check(replay.snapshot(0).bids.empty(), "Zero-depth library snapshot is not empty");
    BookReplay empty;
    check(empty.snapshot().bids.empty() && empty.snapshot().asks.empty(), "Empty snapshot invalid");
}

static void test_clock() {
    using namespace std::chrono;
    const ReplayClock::TimePoint zero{};
    const std::uint64_t start = (9 * 3600ULL + 30 * 60) * 1000000000ULL;
    ReplayClock clock(2, start);
    clock.observe(start - 1, zero);
    check(!clock.started() && clock.delay(start - 1, zero).count() == 0, "Catch-up was paced");
    clock.observe(start, zero);
    check(clock.started(), "Clock did not start at requested time");
    check(clock.delay(start + 2000000000ULL, zero) == seconds(1), "2x pacing incorrect");
    clock.set_paused(true, zero + milliseconds(500));
    check(clock.paused(), "Pause state missing");
    clock.set_paused(false, zero + seconds(10));
    check(clock.delay(start + 2000000000ULL, zero + seconds(10)) == milliseconds(500),
          "Paused wall time advanced playback");
    clock.set_speed(4, start, zero + seconds(10));
    check(clock.delay(start + 2000000000ULL, zero + seconds(10)) == milliseconds(250),
          "Speed change lost playback position");
    check(clock.delay(start - 100, zero + seconds(10)).count() == 0, "Backward timestamp requested a delay");
    ReplayClock fast;
    fast.observe(1000000000ULL, zero);
    check(fast.delay(99999999999ULL, zero).count() == 0, "Fast mode was paced");
    fast.set_speed(1, 600000000000ULL, zero);
    check(fast.delay(601000000000ULL, zero) == seconds(1), "Fast-to-paced switch used stale market time");
    for (double bad : {-1.0, 0.001, std::numeric_limits<double>::infinity(), std::nan("")}) {
        bool rejected = false;
        try { ReplayClock invalid(bad); } catch (const std::invalid_argument&) { rejected = true; }
        check(rejected, "Invalid clock speed was accepted");
    }
}

static bool options(std::vector<std::string> args, ProgramOptions& result) {
    std::vector<const char*> argv;
    for (const auto& arg : args) argv.push_back(arg.c_str());
    std::string error;
    return parse_program_options(static_cast<int>(argv.size()), argv.data(), result, error);
}

static void test_options() {
    ProgramOptions parsed;
    check(options({"parser", "data/file.txt"}, parsed) && !parsed.display, "Old invocation changed");
    check(options({"parser", "--speed", "50", "--start", "09:30:00", "--levels", "8", "--refresh", "15", "file"}, parsed),
          "Valid display options rejected");
    check(parsed.display && parsed.view.speed == 50 && parsed.view.levels == 8 && parsed.view.refresh_hz == 15 &&
          parsed.view.start_ns == 34200000000000ULL, "Options decoded incorrectly");
    check(options({"parser", "--help"}, parsed) && parsed.help, "Help requires an input file");
    check(options({"parser", "--", "-filename"}, parsed) && parsed.input_path == "-filename", "Positional escape failed");
    for (auto args : std::vector<std::vector<std::string>>{
        {"parser"}, {"parser","a","b"}, {"parser","--unknown","file"}, {"parser","--speed"},
        {"parser","--speed","nan","file"}, {"parser","--speed","-1","file"},
        {"parser","--levels","0","file"}, {"parser","--levels","21","file"},
        {"parser","--refresh","31","file"}, {"parser","--start","24:00:00","file"},
        {"parser","--start","09:60:00","file"}}) check(!options(args, parsed), "Bad CLI options accepted");
}

static void test_formatter() {
    TerminalView view;
    view.status = "PAUSED";
    view.speed = 50;
    view.book.stock_locate = 7;
    view.book.active_orders = 3;
    view.book.bids = {{1151200, 300, 2}};
    view.book.asks = {{1151300, 100, 1}};
    view.book.bid_shares = 300;
    view.book.ask_shares = 100;
    view.progress = {123456, 50, 100, 34200123456789ULL, 10, 'A', 'A', 'Q'};
    view.elapsed_seconds = 2;
    const auto text = format_terminal_view(view);
    for (const auto& expected : {"NVDA ORDER BOOK", "PAUSED", "09:30:00.123456789", "50x", "123,456",
                                 "50.0%", "115.1200", "115.1300", "Spread: 0.0100", "300", "Space pause/resume"})
        check(text.find(expected) != std::string::npos, "Formatter omitted a required field");
    check(text.find('\x1b') == std::string::npos, "Plain formatter emitted terminal escapes");
    view.book.asks[0].price = 1151100;
    check(format_terminal_view(view).find("CROSSED") != std::string::npos, "Crossed spread not labelled");
    view.book.asks[0].price = 1151200;
    check(format_terminal_view(view).find("LOCKED") != std::string::npos, "Locked spread not labelled");
    view.progress.last_message = '\x1b';
    check(format_terminal_view(view).find('\x1b') == std::string::npos, "Untrusted type injected an escape");
    for (const auto dimensions : {std::pair{80u,24u}, std::pair{50u,24u}, std::pair{40u,12u}}) {
        std::istringstream lines(format_terminal_view(view, dimensions.first, dimensions.second));
        std::size_t count = 0;
        for (std::string line; std::getline(lines, line);) {
            check(line.size() < dimensions.first, "Formatter exceeds terminal width");
            ++count;
        }
        check(count < dimensions.second, "Formatter exceeds terminal height");
    }
    TerminalView empty;
    check(format_terminal_view(empty).find("Spread: --") != std::string::npos, "Empty book has a fake spread");

    TerminalView depth;
    depth.book.bid_levels = 7;
    depth.book.ask_levels = 9;
    for (int i = 0; i < 5; ++i) {
        depth.book.bids.push_back({1000000 - i * 100, 100, 1});
        depth.book.asks.push_back({1001000 + i * 100, 100, 1});
    }
    for (const auto dimensions : {std::pair{80u,19u}, std::pair{60u,19u}, std::pair{50u,22u}}) {
        const auto rendered = format_terminal_view(depth, dimensions.first, dimensions.second);
        check(rendered.find("99.9600") != std::string::npos, "Compact layout hid fifth bid level");
        check(rendered.find("100.1400") != std::string::npos, "Compact layout hid fifth ask level");
        check(rendered.find("Levels 5/5") != std::string::npos, "Compact depth label is wrong");
        check(rendered.find("book 7/9") != std::string::npos, "Full book level counts are missing");
        std::istringstream rows(rendered);
        std::size_t count = 0;
        for (std::string line; std::getline(rows, line);) {
            check(line.size() < dimensions.first, "Compact layout exceeds terminal width");
            ++count;
        }
        check(count < dimensions.second, "Compact layout exceeds terminal height");
    }
    check(format_terminal_view(depth, 80, 12).find("[height limit]") != std::string::npos,
          "Height clipping is not explained");
}

int main() {
    try {
        test_snapshots();
        test_clock();
        test_options();
        test_formatter();
        std::cout << "PASS: depth snapshots, pacing clock, CLI validation, and terminal layout\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
