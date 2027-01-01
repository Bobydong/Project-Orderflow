#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

struct PressureSample {
    std::uint64_t records{};
    std::uint64_t timestamp_ns{}; // Original replay time, never wall time.
    std::optional<double> imbalance; // An empty book is a gap, not a zero value.
};

// Consumer-owned fixed-capacity ring. No graphics, threads, or live-book access.
class PressureHistory {
public:
    explicit PressureHistory(std::size_t capacity = 3600);
    // Ignore idle/repeated progress (including pause/status-only publications).
    // Returns true when a sample was retained. Restart requires clear().
    bool append(std::uint64_t records, std::uint64_t timestamp_ns, std::optional<double> imbalance);
    void clear();
    std::size_t size() const { return size_; }
    std::size_t capacity() const { return samples_.size(); }
    const PressureSample& at(std::size_t index) const; // Oldest retained first.
private:
    std::vector<PressureSample> samples_;
    std::size_t first_ = 0, size_ = 0;
    std::uint64_t last_records_ = 0;
};
