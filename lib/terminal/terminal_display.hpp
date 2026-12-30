#pragma once

#include "replay/book_snapshot.hpp"
#include "replay/replay_clock.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <iosfwd>
#include <memory>
#include <string>
#include <vector>

class BookReplay;

struct DisplayOptions {
    std::size_t levels = 5;
    unsigned refresh_hz = 10;
    double speed = 0; // Zero means unpaced, maximum-speed parsing.
    std::uint64_t start_ns = 0; // Earlier events are still replayed, at full speed.
};

struct ProgramOptions {
    std::string input_path;
    bool display = false;
    bool help = false;
    DisplayOptions view;
};

bool parse_program_options(int argc, const char* const argv[], ProgramOptions& options,
                           std::string& error);
void print_usage(std::ostream& output);

struct ReplayProgress {
    std::uint64_t records{}, bytes{}, file_bytes{}, timestamp_ns{}, skipped{};
    char last_message = '-';
    char last_nvda_event = '-';
    char last_system_event = '-';
};

struct TerminalView {
    BookSnapshot book;
    ReplayProgress progress;
    std::array<std::uint64_t, 7> applied{}; // A F E C X D U
    std::string status = "RUNNING";
    double speed = 0;
    double elapsed_seconds = 0;
    std::size_t requested_levels = 5;
};

// Pure text formatter: safe for files and tests, no cursor-control sequences.
std::string format_terminal_view(const TerminalView& view, unsigned width = 80,
                                 unsigned height = 24);

class TerminalDisplay {
public:
    explicit TerminalDisplay(DisplayOptions options);
    ~TerminalDisplay();
    // Wait before applying a future event; render the previously committed state.
    bool before_message(std::uint64_t timestamp, const ReplayProgress& progress,
                        const BookReplay& replay);
    void after_message(const ReplayProgress& progress, const BookReplay& replay,
                       bool book_changed = false);
    void finish(const ReplayProgress& progress, const BookReplay& replay, bool completed);
private:
    struct Impl; // Keeps Windows/POSIX terminal details out of parser.cpp.
    std::unique_ptr<Impl> impl_;
};
