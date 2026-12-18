#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace lazplot {

// Fixed-capacity ring buffer with zero heap allocations after construction.
template <typename T>
class RingBuffer {
public:
    explicit RingBuffer(size_t capacity = 65536)
        : data_(capacity > 0 ? capacity : 1) {}

    void push(const T &v) noexcept {
        data_[head_] = v;
        head_ = (head_ + 1) % data_.size();
        if (size_ < data_.size()) {
            ++size_;
        }
        ++totalWritten_;
    }

    void clear() noexcept {
        head_ = 0;
        size_ = 0;
    }

    size_t size() const noexcept { return size_; }
    size_t capacity() const noexcept { return data_.size(); }
    bool empty() const noexcept { return size_ == 0; }
    uint64_t totalWritten() const noexcept { return totalWritten_; }

    // Logical index: 0 = oldest item currently retained, size()-1 = newest.
    const T &at(size_t logicalIndex) const noexcept {
        size_t start = (size_ < data_.size()) ? 0 : head_;
        return data_[(start + logicalIndex) % data_.size()];
    }

    const T &latest() const noexcept {
        size_t idx = (head_ == 0) ? (data_.size() - 1) : (head_ - 1);
        return data_[idx];
    }

    // Copies the entire logical ring (oldest -> newest) into out without reallocating if capacity matches.
    void copyLinearTo(std::vector<T> &out) const {
        out.resize(size_);
        if (size_ == 0) return;
        size_t cap = data_.size();
        size_t start = (size_ < cap) ? 0 : head_;
        size_t firstPart = cap - start;
        if (firstPart >= size_) {
            for (size_t i = 0; i < size_; ++i) out[i] = data_[start + i];
        } else {
            for (size_t i = 0; i < firstPart; ++i) out[i] = data_[start + i];
            size_t rem = size_ - firstPart;
            for (size_t i = 0; i < rem; ++i) out[firstPart + i] = data_[i];
        }
    }

private:
    std::vector<T> data_;
    size_t head_ = 0;
    size_t size_ = 0;
    uint64_t totalWritten_ = 0;
};

} // namespace lazplot
