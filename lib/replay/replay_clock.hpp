#pragma once

#include <chrono>
#include <cstdint>
#include <string_view>
#include <vector>

bool valid_replay_speed(double speed);
bool parse_market_time(std::string_view text, std::uint64_t& timestamp_ns);
std::uint64_t read_replay_timestamp(const std::vector<char>& payload, std::uint64_t fallback);

// Inject time points into these methods to test playback without real sleeps.
class ReplayClock {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    explicit ReplayClock(double speed = 0, std::uint64_t start_ns = 0);
    void observe(std::uint64_t timestamp, TimePoint now);
    std::chrono::nanoseconds delay(std::uint64_t timestamp, TimePoint now) const;
    void set_speed(double speed, std::uint64_t current_timestamp, TimePoint now);
    void set_paused(bool paused, TimePoint now);
    bool paused() const { return paused_; }
    bool started() const { return started_; }
    double speed() const { return speed_; }
    std::uint64_t start_ns() const { return start_ns_; }
private:
    long double position(TimePoint now) const;
    double speed_;
    std::uint64_t start_ns_;
    bool started_ = false, paused_ = false;
    long double anchor_market_ns_ = 0;
    TimePoint anchor_wall_{};
};

