#include "replay/book_replay.hpp"
#include "parser/decoder.hpp"
#include "parser/framer.hpp"
#include "terminal/printer.hpp"
#include "terminal/terminal_display.hpp"

#include <cstdint>
#include <fstream>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string_view>
#include <vector>

int main(int argc, char* argv[]) {
    ProgramOptions options;
    std::string option_error;
    if (!parse_program_options(argc, argv, options, option_error)) {
        std::cerr << option_error << '\n';
        print_usage(std::cerr);
        return 1;
    }
    if (options.help) { print_usage(std::cout); return 0; }
    const bool verbose = !options.display;

    std::ifstream input(options.input_path, std::ios::binary);
    if (!input) {
        std::cerr << "Cannot open input file: " << options.input_path << '\n';
        return 1;
    }

    // Keep one payload buffer and reuse its storage between records.
    BookReplay replay;
    std::unique_ptr<TerminalDisplay> display;
    ReplayProgress progress;
    bool stopped_by_user = false;
    if (options.display) {
        std::error_code error;
        progress.file_bytes = std::filesystem::file_size(options.input_path, error);
        if (error) progress.file_bytes = 0;
        display = std::make_unique<TerminalDisplay>(options.view);
        display->after_message(progress, replay);
    } else std::cout << "Replay mode: NVDA displayed-order updates (A/F/E/C/X/D/U)\n";
    std::vector<char> payload;
    std::uint64_t records = 0;
    std::uint64_t system_events = 0;
    std::uint64_t stock_directories = 0;
    std::uint64_t add_orders = 0;
    std::uint64_t attributed_add_orders = 0;
    std::uint64_t order_executions = 0;
    std::uint64_t priced_order_executions = 0;
    std::uint64_t order_cancels = 0;
    std::uint64_t order_deletes = 0;
    std::uint64_t order_replacements = 0;
    std::uint64_t skipped = 0;
    bool last_was_end_event = false;
    // Decode every supported message; print a few examples per non-system type.
    constexpr std::uint64_t preview_limit = 3;

    while (true) {
        const FrameResult result = read_frame(input, payload, records + 1);
        if (result == FrameResult::end_of_file) {
            // Session interpretation belongs here, not in the framer.
            if (last_was_end_event) {
                if (verbose) std::cout << "\nReached EOF after End of Messages (no BinaryFILE terminator)\n";
                break;
            }
            std::cerr << "Incomplete length prefix, read error, or unexpected EOF at record "
                      << records + 1 << '\n';
            return 1;
        }
        if (result == FrameResult::session_end) {
            progress.bytes += 2;
            if (verbose) std::cout << "\nFound the BinaryFILE session terminator\n";
            break;
        }
        if (result == FrameResult::error) return 1;

        const auto length = payload.size();
        const auto market_time = display ? read_replay_timestamp(payload, progress.timestamp_ns) : 0;
        if (display && !display->before_message(market_time, progress, replay)) {
            stopped_by_user = true;
            break;
        }
        ++records;

        // Dispatch: choose a decoder based on the first payload byte.
        last_was_end_event = false;
        if (payload[0] == 'S') {
            SystemEvent event;
            if (!decode_system_event(payload, event)) {
                std::cerr << "System Event decoding failed at record " << records << '\n';
                return 1;
            }
            if (verbose) {
                std::cout << "\nRecord: " << records << "\nPayload length: " << length
                          << " bytes\nMessage type: S\n";
                print_system_event(event);
            }
            progress.last_system_event = event.event_code;
            ++system_events;
            last_was_end_event = event.event_code == 'C';
        } else if (payload[0] == 'R') {
            StockDirectory stock;
            if (!decode_stock_directory(payload, stock)) {
                std::cerr << "Stock Directory decoding failed at record " << records << '\n';
                return 1;
            }
            const bool was_tracking = replay.stock_locate().has_value();
            if (!replay.on_stock_directory(stock)) {
                std::cerr << "Directory replay failed at record " << records << '\n';
                return 1;
            }
            if (verbose && !was_tracking && replay.stock_locate()) {
                std::cout << "\nTracking NVDA at stock locate " << *replay.stock_locate() << '\n';
                print_stock_directory(stock);
            }
            ++stock_directories;
            if (verbose && stock_directories <= preview_limit) {
                std::cout << "\nRecord: " << records << "\nPayload length: " << length
                          << " bytes\nMessage type: R\n";
                print_stock_directory(stock);
            }
        } else if (payload[0] == 'A') {
            AddOrder order;
            if (!decode_add_order(payload, order)) {
                std::cerr << "Add Order decoding failed at record " << records << '\n';
                return 1;
            }
            if (!replay.on_add_order(order)) {
                std::cerr << "Add Order replay failed at record " << records << '\n';
                return 1;
            }
            ++add_orders;
            if (verbose && replay.tracks(order.header) && replay.add_orders() <= preview_limit) {
                std::cout << "\nRecord: " << records << "\nPayload length: " << length
                          << " bytes\nMessage type: A\n";
                print_add_order(order);
            }
        } else if (payload[0] == 'F') {
            AttributedAddOrder event;
            if (!decode_attributed_add_order(payload, event)) {
                std::cerr << "Attributed Add Order decoding failed at record " << records << '\n';
                return 1;
            }
            if (!replay.on_attributed_add_order(event)) {
                std::cerr << "Attributed Add Order replay failed at record " << records << '\n';
                return 1;
            }
            ++attributed_add_orders;
            if (verbose && replay.tracks(event.order.header) && replay.attributed_add_orders() <= preview_limit) {
                std::cout << "\nRecord: " << records << "\nPayload length: " << length
                          << " bytes\nMessage type: F\n";
                print_attributed_add_order(event);
            }
        } else if (payload[0] == 'E') {
            OrderExecuted event;
            if (!decode_order_executed(payload, event)) {
                std::cerr << "Order Executed decoding failed at record " << records << '\n';
                return 1;
            }
            if (!replay.on_order_executed(event)) {
                std::cerr << "Order Executed replay failed at record " << records << '\n';
                return 1;
            }
            ++order_executions;
            if (verbose && replay.tracks(event.header) && replay.order_executions() <= preview_limit) {
                std::cout << "\nRecord: " << records << "\nPayload length: " << length
                          << " bytes\nMessage type: E\n";
                print_order_executed(event);
            }
        } else if (payload[0] == 'C') {
            OrderExecutedWithPrice event;
            if (!decode_order_executed_with_price(payload, event)) {
                std::cerr << "Order Executed With Price decoding failed at record " << records << '\n';
                return 1;
            }
            if (!replay.on_order_executed_with_price(event)) {
                std::cerr << "Order Executed With Price replay failed at record " << records << '\n';
                return 1;
            }
            ++priced_order_executions;
            if (verbose && replay.tracks(event.execution.header) && replay.priced_order_executions() <= preview_limit) {
                std::cout << "\nRecord: " << records << "\nPayload length: " << length
                          << " bytes\nMessage type: C\n";
                print_order_executed_with_price(event);
            }
        } else if (payload[0] == 'X') {
            OrderCancel event;
            if (!decode_order_cancel(payload, event)) {
                std::cerr << "Order Cancel decoding failed at record " << records << '\n';
                return 1;
            }
            if (!replay.on_order_cancel(event)) {
                std::cerr << "Order Cancel replay failed at record " << records << '\n';
                return 1;
            }
            ++order_cancels;
            if (verbose && replay.tracks(event.header) && replay.order_cancels() <= preview_limit) {
                std::cout << "\nRecord: " << records << "\nPayload length: " << length
                          << " bytes\nMessage type: X\n";
                print_order_cancel(event);
            }
        } else if (payload[0] == 'D') {
            OrderDelete event;
            if (!decode_order_delete(payload, event)) {
                std::cerr << "Order Delete decoding failed at record " << records << '\n';
                return 1;
            }
            if (!replay.on_order_delete(event)) {
                std::cerr << "Order Delete replay failed at record " << records << '\n';
                return 1;
            }
            ++order_deletes;
            if (verbose && replay.tracks(event.header) && replay.order_deletes() <= preview_limit) {
                std::cout << "\nRecord: " << records << "\nPayload length: " << length
                          << " bytes\nMessage type: D\n";
                print_order_delete(event);
            }
        } else if (payload[0] == 'U') {
            OrderReplace event;
            if (!decode_order_replace(payload, event)) {
                std::cerr << "Order Replace decoding failed at record " << records << '\n';
                return 1;
            }
            if (!replay.on_order_replace(event)) {
                std::cerr << "Order Replace replay failed at record " << records << '\n';
                return 1;
            }
            ++order_replacements;
            if (verbose && replay.tracks(event.header) && replay.order_replacements() <= preview_limit) {
                std::cout << "\nRecord: " << records << "\nPayload length: " << length
                          << " bytes\nMessage type: U\n";
                print_order_replace(event);
            }
        } else {
            // Framed successfully, but fields for this type are not decoded yet.
            ++skipped;
        }
        if (display) {
            progress.records = records;
            progress.bytes += length + 2;
            progress.timestamp_ns = market_time;
            progress.skipped = skipped;
            progress.last_message = payload[0];
            bool changed = false;
            if (payload.size() >= 11) {
                const auto locate = static_cast<std::uint16_t>(
                    (static_cast<unsigned char>(payload[1]) << 8) | static_cast<unsigned char>(payload[2]));
                changed = replay.stock_locate() == locate &&
                          std::string_view("AFECXDU").find(payload[0]) != std::string_view::npos;
                if (changed) progress.last_nvda_event = payload[0];
            }
            display->after_message(progress, replay, changed);
        }
    }

    if (display) {
        display->finish(progress, replay, !stopped_by_user);
        return 0;
    }
    std::cout << "\nRecords read: " << records << '\n';
    std::cout << "System Events decoded: " << system_events << '\n';
    std::cout << "Stock Directories decoded: " << stock_directories << '\n';
    std::cout << "Add Orders decoded: " << add_orders << '\n';
    std::cout << "Attributed Add Orders decoded: " << attributed_add_orders << '\n';
    std::cout << "Order Executed messages decoded: " << order_executions << '\n';
    std::cout << "Order Executed With Price messages decoded: " << priced_order_executions << '\n';
    std::cout << "Order Cancels decoded: " << order_cancels << '\n';
    std::cout << "Order Deletes decoded: " << order_deletes << '\n';
    std::cout << "Order Replacements decoded: " << order_replacements << '\n';
    std::cout << "Other messages skipped: " << skipped << '\n';
    if (replay.stock_locate()) {
        std::cout << "\nNVDA stock locate: " << *replay.stock_locate() << '\n';
        std::cout << "NVDA A insertions: " << replay.add_orders() << '\n';
        std::cout << "NVDA F insertions: " << replay.attributed_add_orders() << '\n';
        std::cout << "NVDA E executions: " << replay.order_executions() << '\n';
        std::cout << "NVDA C executions: " << replay.priced_order_executions() << '\n';
        std::cout << "NVDA X cancellations: " << replay.order_cancels() << '\n';
        std::cout << "NVDA D deletions: " << replay.order_deletes() << '\n';
        std::cout << "NVDA U replacements: " << replay.order_replacements() << '\n';
        std::cout << "NVDA active orders: " << replay.active_orders() << '\n';
    } else {
        std::cout << "\nNVDA was not found in the directory messages\n";
    }
    return 0;
}
