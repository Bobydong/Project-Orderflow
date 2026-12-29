#include "terminal_display.hpp"
#include "book_replay.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <csignal>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <conio.h>
#include <io.h>
#else
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace {
volatile std::sig_atomic_t interrupted = 0;
void request_stop(int) { interrupted = 1; }

bool valid_speed(double speed) {
    return std::isfinite(speed) && (speed == 0 || (speed >= 0.01 && speed <= 1000000));
}

bool parse_unsigned(std::string_view text, unsigned& value) {
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

bool parse_start(std::string_view text, std::uint64_t& value) {
    if (text.size() != 8 || text[2] != ':' || text[5] != ':') return false;
    unsigned hours, minutes, seconds;
    if (!parse_unsigned(text.substr(0, 2), hours) || hours > 23 ||
        !parse_unsigned(text.substr(3, 2), minutes) || minutes > 59 ||
        !parse_unsigned(text.substr(6, 2), seconds) || seconds > 59) return false;
    value = (hours * 3600ULL + minutes * 60ULL + seconds) * 1000000000ULL;
    return true;
}

std::string number(std::uint64_t value) {
    auto text = std::to_string(value);
    for (int pos = static_cast<int>(text.size()) - 3; pos > 0; pos -= 3) text.insert(pos, ",");
    return text;
}

std::string price(std::int64_t value) {
    const auto magnitude = value < 0 ? static_cast<std::uint64_t>(-(value + 1)) + 1
                                     : static_cast<std::uint64_t>(value);
    std::ostringstream out;
    if (value < 0) out << '-';
    out << magnitude / 10000 << '.' << std::setfill('0') << std::setw(4) << magnitude % 10000;
    return out.str();
}

std::string timestamp(std::uint64_t ns) {
    const auto seconds = ns / 1000000000ULL;
    std::ostringstream out;
    out << std::setfill('0') << std::setw(2) << seconds / 3600 << ':'
        << std::setw(2) << seconds / 60 % 60 << ':' << std::setw(2) << seconds % 60
        << '.' << std::setw(9) << ns % 1000000000ULL;
    return out.str();
}

std::string speed_text(double speed) {
    if (speed == 0) return "FAST";
    std::ostringstream out;
    out << std::setprecision(5) << speed << 'x';
    return out.str();
}

char visible_type(char value) {
    return value >= ' ' && value <= '~' ? value : '?';
}

std::string level_text(const PriceLevelSnapshot* level, std::uint64_t maximum, bool bars) {
    std::ostringstream out;
    if (!level) {
        out << std::setw(11) << "--" << std::setw(10) << "--" << std::setw(6) << "--";
    } else {
        out << std::setw(11) << price(level->price) << std::setw(10) << number(level->shares)
            << std::setw(6) << number(level->orders);
        if (bars) {
            const auto length = maximum == 0 ? 0u : std::max(1u, static_cast<unsigned>(
                static_cast<long double>(level->shares) * 8 / maximum));
            out << ' ' << std::left << std::setw(8) << std::string(length, '#');
        }
    }
    auto text = out.str();
    if (bars && text.size() < 36) text.resize(36, ' ');
    return text;
}
}

void print_usage(std::ostream& output) {
    output << "Usage: itch_parser [options] <uncompressed-file>\n"
           << "  --display          Live NVDA terminal dashboard\n"
           << "  --speed N          Playback multiplier (0 = fast, default; 0.01 to 1000000)\n"
           << "  --start HH:MM:SS   Replay earlier records fast before starting paced playback\n"
           << "  --levels N         Price levels per side (1 to 20; default 5)\n"
           << "  --refresh N        Maximum display refreshes/second (1 to 30; default 10)\n"
           << "  --help             Show this help\n"
           << "Display settings imply --display. Keys: Space pause, +/- speed, f fast, q quit.\n";
}

bool parse_program_options(int argc, const char* const argv[], ProgramOptions& options,
                           std::string& error) {
    options = {};
    error.clear();
    bool positional_only = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (!positional_only && arg == "--") { positional_only = true; continue; }
        if (!positional_only && arg == "--help") { options.help = true; continue; }
        if (!positional_only && arg == "--display") { options.display = true; continue; }
        if (!positional_only && (arg == "--speed" || arg == "--start" ||
                                  arg == "--levels" || arg == "--refresh")) {
            if (++i >= argc) { error = "Missing value for " + std::string(arg); return false; }
            const std::string value(argv[i]);
            options.display = true;
            if (arg == "--speed") {
                try {
                    std::size_t consumed = 0;
                    options.view.speed = std::stod(value, &consumed);
                    if (consumed != value.size() || !valid_speed(options.view.speed)) throw std::invalid_argument("speed");
                } catch (const std::exception&) {
                    error = "Speed must be 0 (fast) or a finite multiplier from 0.01 to 1000000";
                    return false;
                }
            } else if (arg == "--start") {
                if (!parse_start(value, options.view.start_ns)) {
                    error = "Start time must be HH:MM:SS, from 00:00:00 to 23:59:59";
                    return false;
                }
            } else {
                unsigned count = 0;
                const unsigned maximum = arg == "--levels" ? 20 : 30;
                if (!parse_unsigned(value, count) || count < 1 || count > maximum) {
                    error = std::string(arg) + " must be an integer from 1 to " + std::to_string(maximum);
                    return false;
                }
                if (arg == "--levels") options.view.levels = count;
                else options.view.refresh_hz = count;
            }
        } else if (!positional_only && arg.starts_with('-')) {
            error = "Unknown option: " + std::string(arg);
            return false;
        } else if (!options.input_path.empty()) {
            error = "Specify exactly one input file";
            return false;
        } else options.input_path = arg;
    }
    if (options.input_path.empty() && !options.help) { error = "Missing input file"; return false; }
    return true;
}

std::uint64_t read_replay_timestamp(const std::vector<char>& payload, std::uint64_t fallback) {
    if (payload.size() < 11) return fallback;
    std::uint64_t result = 0;
    for (std::size_t i = 5; i < 11; ++i) result = (result << 8) | static_cast<unsigned char>(payload[i]);
    return result;
}

ReplayClock::ReplayClock(double speed, std::uint64_t start_ns) : speed_(speed), start_ns_(start_ns) {
    if (!valid_speed(speed)) throw std::invalid_argument("Invalid playback speed");
}

void ReplayClock::observe(std::uint64_t time, TimePoint now) {
    if (time < start_ns_) return;
    if (!started_ || (speed_ == 0 && !paused_)) {
        started_ = true;
        anchor_market_ns_ = time;
        anchor_wall_ = now;
    }
}

long double ReplayClock::position(TimePoint now) const {
    if (paused_ || speed_ == 0) return anchor_market_ns_;
    const auto elapsed = std::max(0.0L, std::chrono::duration<long double, std::nano>(now - anchor_wall_).count());
    return anchor_market_ns_ + elapsed * speed_;
}

std::chrono::nanoseconds ReplayClock::delay(std::uint64_t time, TimePoint now) const {
    if (!started_ || time < start_ns_ || speed_ == 0 || paused_) return {};
    const auto remaining = std::max(0.0L, (time - position(now)) / speed_);
    const auto bounded = std::min(remaining, static_cast<long double>(std::numeric_limits<std::int64_t>::max() / 2));
    return std::chrono::nanoseconds(static_cast<std::int64_t>(bounded));
}

void ReplayClock::set_speed(double speed, std::uint64_t current_time, TimePoint now) {
    if (!valid_speed(speed)) throw std::invalid_argument("Invalid playback speed");
    if (started_) {
        anchor_market_ns_ = speed_ == 0 ? current_time : position(now);
        anchor_wall_ = now;
    }
    speed_ = speed;
}

void ReplayClock::set_paused(bool paused, TimePoint now) {
    if (paused == paused_) return;
    if (started_) anchor_market_ns_ = position(now);
    anchor_wall_ = now;
    paused_ = paused;
}

std::string format_terminal_view(const TerminalView& view, unsigned width, unsigned height) {
    width = std::clamp(width, 32u, 200u);
    height = std::clamp(height, 8u, 100u);
    const auto available = std::max<std::size_t>(1, std::max(view.book.bids.size(), view.book.asks.size()));
    const bool side_by_side = width >= 58;
    const bool bars = width >= 78;
    const std::size_t rows_per_level = side_by_side ? 1 : 2;
    // Prefer requested depth over auxiliary statistics when vertical space is tight.
    constexpr std::size_t compact_lines = 10;
    constexpr std::size_t detailed_lines = 15;
    const bool detailed = detailed_lines + available * rows_per_level < height;
    const auto overhead = detailed ? detailed_lines : compact_lines;
    const auto capacity = height > overhead + 1 ? (height - overhead - 1) / rows_per_level : 1;
    const auto rows = std::min<std::size_t>(available, std::max<std::size_t>(1, capacity));
    std::vector<std::string> lines;
    lines.push_back("NVDA ORDER BOOK  |  " + view.status);
    lines.push_back("Time " + timestamp(view.progress.timestamp_ns) + " | locate " +
        (view.book.stock_locate ? std::to_string(*view.book.stock_locate) : "waiting for NVDA") +
        " | " + speed_text(view.speed));
    std::ostringstream rates;
    rates << "Records " << number(view.progress.records) << " | " << std::fixed << std::setprecision(0)
          << (view.elapsed_seconds > 0 ? view.progress.records / view.elapsed_seconds : 0) << " msg/s"
          << " | elapsed " << std::setprecision(1) << view.elapsed_seconds << 's';
    lines.push_back(rates.str());
    const auto fraction = view.progress.file_bytes ? std::min(1.0L,
        static_cast<long double>(view.progress.bytes) / view.progress.file_bytes) : 0;
    const auto filled = static_cast<std::size_t>(fraction * 20);
    std::ostringstream progress;
    progress << '[' << std::string(filled, '#') << std::string(20 - filled, '-') << "] "
             << std::fixed << std::setprecision(1) << fraction * 100 << "% | ";
    if (view.progress.file_bytes < 1048576)
        progress << number(view.progress.bytes) << '/' << number(view.progress.file_bytes) << " bytes";
    else progress << view.progress.bytes / 1048576 << '/' << view.progress.file_bytes / 1048576 << " MiB";
    lines.push_back(progress.str());
    std::string spread = "--";
    if (!view.book.bids.empty() && !view.book.asks.empty()) {
        const auto difference = view.book.asks.front().price - view.book.bids.front().price;
        spread = price(difference);
        if (difference < 0) spread += " CROSSED";
        else if (difference == 0) spread += " LOCKED";
    }
    lines.push_back("Active orders: " + number(view.book.active_orders) + " | Spread: " + spread);
    if (detailed)
        lines.push_back(std::string("Last feed: ") + visible_type(view.progress.last_message) + " | Last NVDA: " +
                        visible_type(view.progress.last_nvda_event) + " | System event: " + visible_type(view.progress.last_system_event));
    lines.push_back(std::string(width - 1, '-'));

    std::uint64_t maximum = 0;
    for (const auto& level : view.book.bids) maximum = std::max(maximum, level.shares);
    for (const auto& level : view.book.asks) maximum = std::max(maximum, level.shares);
    auto level_at = [](const auto& levels, std::size_t index) -> const PriceLevelSnapshot* {
        return index < levels.size() ? &levels[index] : nullptr;
    };
    if (side_by_side) {
        std::ostringstream heading, labels;
        heading << std::left << std::setw(bars ? 36 : 27) << "BID (buy)" << " | ASK (sell)";
        labels << std::right << std::setw(11) << "PRICE" << std::setw(10) << "SHARES" << std::setw(6) << "ORDERS";
        if (bars) labels << " DEPTH   ";
        lines.push_back(heading.str());
        lines.push_back(labels.str() + " | " + labels.str());
        for (std::size_t i = 0; i < rows; ++i)
            lines.push_back(level_text(level_at(view.book.bids, i), maximum, bars) + " | " +
                            level_text(level_at(view.book.asks, i), maximum, bars));
    } else {
        lines.push_back("BID (buy):     PRICE    SHARES ORDERS");
        for (std::size_t i = 0; i < rows; ++i) lines.push_back(level_text(level_at(view.book.bids, i), maximum, false));
        lines.push_back("ASK (sell):    PRICE    SHARES ORDERS");
        for (std::size_t i = 0; i < rows; ++i) lines.push_back(level_text(level_at(view.book.asks, i), maximum, false));
    }
    if (detailed) {
        lines.push_back(std::string(width - 1, '-'));
        lines.push_back("Total shares: bid " + number(view.book.bid_shares) + " | ask " + number(view.book.ask_shares));
        lines.push_back("Applied NVDA: A " + number(view.applied[0]) + " | F " + number(view.applied[1]) +
                        " | E " + number(view.applied[2]) + " | C " + number(view.applied[3]));
        lines.push_back("              X " + number(view.applied[4]) + " | D " + number(view.applied[5]) +
                        " | U " + number(view.applied[6]));
    }
    const auto bid_levels = std::max(view.book.bid_levels, view.book.bids.size());
    const auto ask_levels = std::max(view.book.ask_levels, view.book.asks.size());
    lines.push_back("Levels " + std::to_string(rows) + '/' + std::to_string(view.requested_levels) +
                    (rows < available ? " [height limit]" : "") + " | book " +
                    std::to_string(bid_levels) + '/' + std::to_string(ask_levels));
    const std::string controls = "Space pause/resume | +/- speed | f fast | q quit";
    lines.push_back(controls);
    if (lines.size() >= height) {
        lines.resize(height - 2);
        lines.push_back(controls);
    }
    std::ostringstream output;
    for (const auto& line : lines) output << line.substr(0, width - 1) << '\n';
    return output.str();
}

struct TerminalDisplay::Impl {
    using Clock = ReplayClock::Clock;
    DisplayOptions options;
    ReplayClock playback;
    Clock::time_point start = Clock::now(), last_draw = start - std::chrono::seconds(1);
    std::uint64_t last_checkpoint = 0;
    bool interactive = false, keyboard = false, stopped = false, drawn = false;
    void (*previous_signal)(int) = SIG_DFL;
#ifdef _WIN32
    DWORD original_output_mode{};
#else
    termios original_input{};
    bool input_changed = false;
#endif

    explicit Impl(DisplayOptions settings) : options(settings), playback(settings.speed, settings.start_ns) {
        if (options.levels < 1 || options.levels > 20 || options.refresh_hz < 1 || options.refresh_hz > 30)
            throw std::invalid_argument("Invalid display depth or refresh rate");
        interrupted = 0;
        previous_signal = std::signal(SIGINT, request_stop);
#ifdef _WIN32
        const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
        if (_isatty(_fileno(stdout)) && GetConsoleMode(output, &original_output_mode) &&
            SetConsoleMode(output, original_output_mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING)) {
            interactive = true;
            keyboard = _isatty(_fileno(stdin)) != 0;
        }
#else
        interactive = isatty(STDOUT_FILENO);
        if (interactive && isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &original_input) == 0) {
            auto mode = original_input;
            mode.c_lflag &= static_cast<tcflag_t>(~(ICANON | ECHO));
            mode.c_cc[VMIN] = 0;
            mode.c_cc[VTIME] = 0;
            input_changed = tcsetattr(STDIN_FILENO, TCSANOW, &mode) == 0;
            keyboard = input_changed;
        }
#endif
        if (interactive) std::cout << "\x1b[2J\x1b[H\x1b[?25l" << std::flush;
    }

    ~Impl() {
        if (interactive) std::cout << "\x1b[?25h\x1b[0m" << std::flush;
#ifdef _WIN32
        if (interactive) SetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), original_output_mode);
#else
        if (input_changed) tcsetattr(STDIN_FILENO, TCSANOW, &original_input);
#endif
        if (previous_signal != SIG_ERR) std::signal(SIGINT, previous_signal);
    }

    int key() {
        if (!keyboard) return -1;
#ifdef _WIN32
        return _kbhit() ? _getch() : -1;
#else
        fd_set ready;
        FD_ZERO(&ready);
        FD_SET(STDIN_FILENO, &ready);
        timeval timeout{};
        if (select(STDIN_FILENO + 1, &ready, nullptr, nullptr, &timeout) <= 0) return -1;
        unsigned char value;
        return ::read(STDIN_FILENO, &value, 1) == 1 ? value : -1;
#endif
    }

    void poll(const ReplayProgress& progress) {
        if (interrupted) stopped = true;
        for (int value = key(); value != -1; value = key()) {
            const auto now = Clock::now();
            if (value == 'q' || value == 'Q' || value == 3) stopped = true;
            else if (value == ' ') {
                playback.set_speed(playback.speed(), progress.timestamp_ns, now);
                playback.set_paused(!playback.paused(), now);
            } else if (value == '+' || value == '=' || value == '-') {
                const auto speed = playback.speed() == 0 ? 1.0 : std::clamp(
                    playback.speed() * (value == '-' ? 0.5 : 2.0), 0.01, 1000000.0);
                playback.set_speed(speed, progress.timestamp_ns, now);
            } else if (value == 'f' || value == 'F') playback.set_speed(0, progress.timestamp_ns, now);
        }
    }

    void draw(const ReplayProgress& progress, const BookReplay& replay, std::string status = {}) {
        const auto now = Clock::now();
        if (status.empty()) {
            if (!interactive && drawn) return; // Redirected output: initial and final snapshots only.
            if (now - last_draw < std::chrono::duration<double>(1.0 / options.refresh_hz)) return;
            status = playback.paused() ? "PAUSED" : (!playback.started() ? "CATCHING UP" : "RUNNING");
        }
        TerminalView view;
        view.book = replay.snapshot(options.levels);
        view.progress = progress;
        view.applied = {replay.add_orders(), replay.attributed_add_orders(), replay.order_executions(),
                        replay.priced_order_executions(), replay.order_cancels(), replay.order_deletes(),
                        replay.order_replacements()};
        view.status = std::move(status);
        view.speed = playback.speed();
        view.elapsed_seconds = std::chrono::duration<double>(now - start).count();
        view.requested_levels = options.levels;
        unsigned width = 80, height = 24;
#ifdef _WIN32
        CONSOLE_SCREEN_BUFFER_INFO size{};
        if (interactive && GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &size)) {
            width = static_cast<unsigned>(size.srWindow.Right - size.srWindow.Left + 1);
            height = static_cast<unsigned>(size.srWindow.Bottom - size.srWindow.Top + 1);
        }
#else
        winsize size{};
        if (interactive && ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col && size.ws_row) {
            width = size.ws_col;
            height = size.ws_row;
        }
#endif
        const auto text = format_terminal_view(view, width, height);
        if (interactive) {
            std::ostringstream frame;
            frame << "\x1b[H";
            std::istringstream lines(text);
            for (std::string line; std::getline(lines, line);) frame << "\x1b[2K" << line << '\n';
            frame << "\x1b[J";
            std::cout << frame.str() << std::flush;
        } else std::cout << text << '\n' << std::flush;
        last_draw = now;
        drawn = true;
    }
};

TerminalDisplay::TerminalDisplay(DisplayOptions options) : impl_(std::make_unique<Impl>(options)) {}
TerminalDisplay::~TerminalDisplay() = default;

bool TerminalDisplay::before_message(std::uint64_t time, const ReplayProgress& progress,
                                     const BookReplay& replay) {
    auto& state = *impl_;
    // Poll in batches or across market-time gaps, not with a clock syscall per record.
    const bool gap = time >= state.last_checkpoint && time - state.last_checkpoint >= 20000000;
    if (!interrupted && !state.playback.paused() && progress.records % 4096 != 0 && !gap &&
        (state.playback.started() || time < state.playback.start_ns())) return true;
    state.last_checkpoint = time;
    state.poll(progress);
    state.playback.observe(time, Impl::Clock::now());
    while (!state.stopped) {
        const auto delay = state.playback.delay(time, Impl::Clock::now());
        if (!state.playback.paused() && delay.count() == 0) return true;
        state.draw(progress, replay);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        state.poll(progress);
    }
    return false;
}

void TerminalDisplay::after_message(const ReplayProgress& progress, const BookReplay& replay, bool changed) {
    if (changed || progress.records % 4096 == 0 || progress.records == 1) impl_->draw(progress, replay);
}

void TerminalDisplay::finish(const ReplayProgress& progress, const BookReplay& replay, bool completed) {
    impl_->draw(progress, replay, completed ? "COMPLETE" : "STOPPED BY USER");
}
