#include "analytics/pressure_history.hpp"

#include <cmath>
#include <stdexcept>

PressureHistory::PressureHistory(std::size_t capacity) : samples_(capacity) {
    if (capacity == 0) throw std::invalid_argument("Pressure history needs positive capacity");
}

bool PressureHistory::append(std::uint64_t records, std::uint64_t timestamp_ns,
                             std::optional<double> imbalance) {
    if (records <= last_records_) return false;
    if (imbalance && (!std::isfinite(*imbalance) || *imbalance < -1 || *imbalance > 1))
        throw std::invalid_argument("Invalid pressure history value");

    const auto next = (first_ + size_) % samples_.size();
    samples_[next] = {records, timestamp_ns, imbalance};
    if (size_ == samples_.size()) first_ = (first_ + 1) % samples_.size();
    else ++size_;
    last_records_ = records;
    return true;
}

void PressureHistory::clear() {
    first_ = size_ = 0;
    last_records_ = 0;
}

const PressureSample& PressureHistory::at(std::size_t index) const {
    if (index >= size_) throw std::out_of_range("Pressure history index outside retained samples");
    return samples_[(first_ + index) % samples_.size()];
}
