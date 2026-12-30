#include "replay/replay_worker.hpp"
#include "replay/book_replay.hpp"
#include "replay/replay_clock.hpp"
#include "parser/decoder.hpp"
#include "parser/framer.hpp"

#include <fstream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

const char* replay_state_name(ReplayState state) {
    switch (state) {
        case ReplayState::idle: return "IDLE";
        case ReplayState::catching_up: return "REBUILDING EARLIER STATE";
        case ReplayState::running: return "PLAYING";
        case ReplayState::paused: return "PAUSED";
        case ReplayState::complete: return "COMPLETE";
        case ReplayState::stopped: return "STOPPED";
        case ReplayState::error: return "ERROR";
    }
    return "UNKNOWN";
}

namespace {
bool apply_payload(const std::vector<char>& payload, BookReplay& book,
                   bool& last_end, WorkerSnapshot& progress) {
    last_end = false;
    switch (payload[0]) {
        case 'S': {
            SystemEvent event;
            if (!decode_system_event(payload, event)) return false;
            progress.last_system_event = event.event_code;
            last_end = event.event_code == 'C';
            return true;
        }
        case 'R': {
            StockDirectory event;
            return decode_stock_directory(payload, event) && book.on_stock_directory(event);
        }
        case 'A': {
            AddOrder event;
            return decode_add_order(payload, event) && book.on_add_order(event);
        }
        case 'F': {
            AttributedAddOrder event;
            return decode_attributed_add_order(payload, event) && book.on_attributed_add_order(event);
        }
        case 'E': {
            OrderExecuted event;
            return decode_order_executed(payload, event) && book.on_order_executed(event);
        }
        case 'C': {
            OrderExecutedWithPrice event;
            return decode_order_executed_with_price(payload, event) && book.on_order_executed_with_price(event);
        }
        case 'X': {
            OrderCancel event;
            return decode_order_cancel(payload, event) && book.on_order_cancel(event);
        }
        case 'D': {
            OrderDelete event;
            return decode_order_delete(payload, event) && book.on_order_delete(event);
        }
        case 'U': {
            OrderReplace event;
            return decode_order_replace(payload, event) && book.on_order_replace(event);
        }
        default: ++progress.skipped; return true;
    }
}

bool nvda_update(const std::vector<char>& payload, const BookReplay& book) {
    if (payload.size() < 11 || std::string_view("AFECXDU").find(payload[0]) == std::string_view::npos) return false;
    const auto locate = static_cast<std::uint16_t>((static_cast<unsigned char>(payload[1]) << 8) |
                                                  static_cast<unsigned char>(payload[2]));
    return book.stock_locate() == locate;
}
}

ReplayWorker::ReplayWorker(ReplaySettings settings)
    : settings_(std::move(settings)), latest_(std::make_shared<WorkerSnapshot>()),
      paused_(settings_.start_paused), speed_(settings_.speed) {
    if (!valid_replay_speed(speed_) || settings_.publication_hz < 1 || settings_.publication_hz > 60)
        throw std::invalid_argument("Invalid replay speed or publication rate");
}

ReplayWorker::~ReplayWorker() {
    request_stop();
    if (thread_.joinable()) thread_.join();
}

void ReplayWorker::start() {
    if (thread_.joinable()) throw std::logic_error("Replay worker already started");
    thread_ = std::jthread([this](std::stop_token stop) { run(stop); });
}

void ReplayWorker::request_stop() {
    if (thread_.joinable()) thread_.request_stop();
    control_changed_.notify_all();
}

void ReplayWorker::set_paused(bool paused) {
    { std::lock_guard lock(control_mutex_); paused_ = paused; }
    control_changed_.notify_all();
}

void ReplayWorker::set_speed(double speed) {
    if (!valid_replay_speed(speed)) throw std::invalid_argument("Invalid replay speed");
    { std::lock_guard lock(control_mutex_); speed_ = speed; }
    control_changed_.notify_all();
}

std::shared_ptr<const WorkerSnapshot> ReplayWorker::latest() const {
    std::lock_guard lock(snapshot_mutex_);
    return latest_;
}

void ReplayWorker::run(std::stop_token stop) {
    using Clock = ReplayClock::Clock;
    const auto began = Clock::now();
    auto last_publication = began - std::chrono::seconds(1);
    ReplayClock playback(settings_.speed, settings_.start_ns);
    BookReplay book;
    WorkerSnapshot progress;
    std::uint64_t last_checkpoint = 0;
    bool last_end = false;

    auto sync_controls = [&] {
        bool paused;
        double speed;
        { std::lock_guard lock(control_mutex_); paused = paused_; speed = speed_; }
        const auto now = Clock::now();
        if (speed != playback.speed()) playback.set_speed(speed, progress.timestamp_ns, now);
        if (paused != playback.paused()) {
            // Fast mode must anchor pauses at the last committed event too.
            playback.set_speed(playback.speed(), progress.timestamp_ns, now);
            playback.set_paused(paused, now);
        }
    };

    auto publish = [&](ReplayState state, bool force = false) {
        const auto now = Clock::now();
        if (!force && now - last_publication < std::chrono::duration<double>(1.0 / settings_.publication_hz)) return;
        // All expensive copying/aggregation happens outside the publication lock.
        auto next = std::make_shared<WorkerSnapshot>(progress);
        next->book = book.snapshot(std::numeric_limits<std::size_t>::max());
        next->applied = {book.add_orders(), book.attributed_add_orders(), book.order_executions(),
                         book.priced_order_executions(), book.order_cancels(), book.order_deletes(),
                         book.order_replacements()};
        next->generation = ++progress.generation;
        next->state = state;
        next->speed = playback.speed();
        next->elapsed_seconds = std::chrono::duration<double>(now - began).count();
        { std::lock_guard lock(snapshot_mutex_); latest_ = std::move(next); }
        last_publication = now;
    };
    auto state = [&] {
        return playback.paused() ? ReplayState::paused :
            (playback.started() ? ReplayState::running : ReplayState::catching_up);
    };
    auto fail = [&](std::string message) {
        progress.error = std::move(message);
        publish(ReplayState::error, true);
    };

    try {
        std::ifstream input(settings_.input_path, std::ios::binary);
        if (!input) { fail("Cannot open input: " + settings_.input_path.string()); return; }
        std::error_code error;
        progress.file_bytes = std::filesystem::file_size(settings_.input_path, error);
        if (error) progress.file_bytes = 0;
        sync_controls();
        publish(state(), true);
        std::vector<char> payload;
        while (!stop.stop_requested()) {
            const auto result = read_frame(input, payload, progress.records + 1);
            if (result == FrameResult::error) {
                fail("Framing failed at record " + std::to_string(progress.records + 1)); return;
            }
            if (result == FrameResult::end_of_file || result == FrameResult::session_end) {
                if (result == FrameResult::end_of_file && !last_end) {
                    fail("Unexpected EOF before End of Messages"); return;
                }
                if (result == FrameResult::session_end) progress.bytes += 2;
                publish(ReplayState::complete, true);
                return;
            }

            const auto timestamp = read_replay_timestamp(payload, progress.timestamp_ns);
            const bool gap = timestamp >= last_checkpoint && timestamp - last_checkpoint >= 20000000;
            if (progress.records % 4096 == 0 || gap || playback.paused() ||
                (!playback.started() && timestamp >= playback.start_ns())) {
                last_checkpoint = timestamp;
                sync_controls();
                playback.observe(timestamp, Clock::now());
                while (!stop.stop_requested()) {
                    sync_controls();
                    const auto delay = playback.delay(timestamp, Clock::now());
                    if (!playback.paused() && delay.count() == 0) break;
                    publish(state()); // Publish the old state before a future event.
                    std::unique_lock lock(control_mutex_);
                    control_changed_.wait_for(lock, std::chrono::milliseconds(20));
                }
            }
            if (stop.stop_requested()) break;

            if (!apply_payload(payload, book, last_end, progress)) {
                fail("Type " + std::string(1, payload[0]) + " decoding/replay rejected at record " +
                     std::to_string(progress.records + 1) + "; see console diagnostics");
                return;
            }
            ++progress.records;
            progress.bytes += payload.size() + 2;
            progress.timestamp_ns = timestamp;
            const bool changed = nvda_update(payload, book);
            if (changed) progress.last_nvda_event = payload[0];
            if (changed || progress.records % 4096 == 0 || progress.records == 1) publish(state());
        }
        publish(ReplayState::stopped, true);
    } catch (const std::exception& error) {
        fail(error.what());
    }
}
