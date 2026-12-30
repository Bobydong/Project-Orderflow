#include "replay/replay_clock.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <stdexcept>

bool valid_replay_speed(double speed) {
    return std::isfinite(speed) && (speed == 0 || (speed >= 0.01 && speed <= 1000000));
}

bool parse_market_time(std::string_view text, std::uint64_t& value) {
    if (text.size() != 8 || text[2] != ':' || text[5] != ':') return false;
    auto field = [&](std::size_t offset, unsigned maximum, unsigned& result) {
        const auto first = text.data() + offset;
        const auto parsed = std::from_chars(first, first + 2, result);
        return parsed.ec == std::errc{} && parsed.ptr == first + 2 && result <= maximum;
    };
    unsigned hours, minutes, seconds;
    if (!field(0,23,hours) || !field(3,59,minutes) || !field(6,59,seconds)) return false;
    value = (hours * 3600ULL + minutes * 60ULL + seconds) * 1000000000ULL;
    return true;
}

std::uint64_t read_replay_timestamp(const std::vector<char>& payload, std::uint64_t fallback) {
    if (payload.size() < 11) return fallback;
    std::uint64_t result = 0;
    for (std::size_t i = 5; i < 11; ++i) result = (result << 8) | static_cast<unsigned char>(payload[i]);
    return result;
}

ReplayClock::ReplayClock(double speed, std::uint64_t start_ns) : speed_(speed), start_ns_(start_ns) {
    if (!valid_replay_speed(speed)) throw std::invalid_argument("Invalid playback speed");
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
    if (!valid_replay_speed(speed)) throw std::invalid_argument("Invalid playback speed");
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

