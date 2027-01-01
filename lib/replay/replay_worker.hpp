#pragma once

#include "replay/book_snapshot.hpp"
#include "analytics/order_flow.hpp"

#include <array>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

enum class ReplayState { idle, catching_up, running, paused, complete, stopped, error };
const char* replay_state_name(ReplayState state);

struct ReplaySettings {
    std::filesystem::path input_path;
    double speed = 100;
    std::uint64_t start_ns = 34200000000000ULL; // 09:30:00; earlier records still replay.
    unsigned publication_hz = 10;
    bool start_paused = false;
};

// Every field is owned. Published instances are shared as const and never mutated.
struct WorkerSnapshot {
    BookSnapshot book;
    OrderFlowSnapshot order_flow;
    ReplayState state = ReplayState::idle;
    std::uint64_t generation{}, records{}, bytes{}, file_bytes{}, timestamp_ns{}, skipped{};
    std::array<std::uint64_t, 7> applied{}; // A F E C X D U
    char last_system_event = '-';
    char last_nvda_event = '-';
    double speed = 0;
    double elapsed_seconds = 0;
    std::string error;
};

// Producer: the worker exclusively owns and mutates its BookReplay.
// Consumer: latest() briefly locks to copy a shared pointer, then renders unlocked.
class ReplayWorker {
public:
    explicit ReplayWorker(ReplaySettings settings);
    ~ReplayWorker();
    ReplayWorker(const ReplayWorker&) = delete;
    ReplayWorker& operator=(const ReplayWorker&) = delete;

    void start(); // Once per worker instance; restart by creating a fresh worker.
    void request_stop();
    void set_paused(bool paused);
    void set_speed(double speed);
    std::shared_ptr<const WorkerSnapshot> latest() const;

private:
    void run(std::stop_token stop);
    ReplaySettings settings_;
    mutable std::mutex snapshot_mutex_;
    std::shared_ptr<const WorkerSnapshot> latest_;
    std::mutex control_mutex_;
    std::condition_variable control_changed_;
    bool paused_;
    double speed_;
    std::jthread thread_; // Joined before mutexes and publication storage are destroyed.
};
