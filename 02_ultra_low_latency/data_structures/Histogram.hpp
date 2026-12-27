//
// Histogram: fixed-bucket histogram over a std::chrono duration with running
// min / max / sum / count and outlier tracking. Recording is lock-free.
//
// RECONSTRUCTED: best-effort rebuild from a partial, garbled transcription of
// Histogram.cpp. Items marked ASSUMPTION were not readable in the source and
// must be verified against the original implementation.
//
#pragma once

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <type_traits>
#include <utility>
#include <vector>

namespace muse2::util {

// ASSUMPTION: HistogramStats / BasicHistogramStats were not present in the
// source; minimal local equivalents are defined here.
template <typename TDuration>
struct BasicHistogramStats {
    std::uint64_t sampleCount{0};
    TDuration min{};
    TDuration max{};
    TDuration avg{};
};

template <typename TDuration>
struct HistogramStats {
    std::uint64_t sampleCount{0};
    TDuration min{};
    TDuration max{};
    TDuration avg{};
    std::uint64_t outliers{0};
    std::vector<std::uint64_t> bucketCounts;
};

template <typename TDuration>
class Histogram {
    static_assert(std::is_same_v<TDuration, std::chrono::duration<typename TDuration::rep, typename TDuration::period>>,
                  "TDuration must be a std::chrono::duration");

public:
    using Duration = TDuration;
    using Rep = typename TDuration::rep;
    using SampleReadings = std::vector<std::atomic<std::uint64_t>>;
    using Report = HistogramStats<TDuration>;
    using BasicStats = BasicHistogramStats<TDuration>;

    Histogram() = default;
    ~Histogram() = default;
    Histogram(const Histogram&) = delete;
    Histogram& operator=(const Histogram&) = delete;

    // ASSUMPTION: bucketSize > 0 covers [start, start + bucketCount * bucketSize);
    // bucketSize < 0 covers [start + bucketSize * bucketCount, start).
    Histogram(std::size_t bucketCount, TDuration bucketSize, TDuration start = TDuration{})
        : m_bucketCount{static_cast<std::int64_t>(bucketCount)},
          m_bucketSize{bucketSize.count() > 0 ? bucketSize.count() : -bucketSize.count()},
          m_firstBucket{bucketSize.count() > 0 ? start.count()
                                               : (start.count() + bucketSize.count() * static_cast<Rep>(bucketCount))} {
        assert(m_bucketSize != 0);
        assert(m_bucketCount != 0);
        m_histogramValues = SampleReadings(bucketCount);
        for (auto& value : m_histogramValues) {
            value.store(0, std::memory_order_relaxed);
        }
        m_snapshot.resize(bucketCount);
    }

    // ASSUMPTION: move operations transfer state by value; the snapshot mutex is not moved.
    Histogram(Histogram&& other) noexcept
        : m_bucketCount{other.m_bucketCount},
          m_bucketSize{other.m_bucketSize},
          m_firstBucket{other.m_firstBucket},
          m_histogramValues{std::move(other.m_histogramValues)},
          m_snapshot{std::move(other.m_snapshot)},
          m_min{other.m_min.load()},
          m_max{other.m_max.load()},
          m_sum{other.m_sum.load()},
          m_sampleCount{other.m_sampleCount.load()},
          m_outliers{other.m_outliers.load()} {}

    Histogram& operator=(Histogram&& other) noexcept {
        if (this != &other) {
            m_bucketCount = other.m_bucketCount;
            m_bucketSize = other.m_bucketSize;
            m_firstBucket = other.m_firstBucket;
            m_histogramValues = std::move(other.m_histogramValues);
            m_snapshot = std::move(other.m_snapshot);
            m_min.store(other.m_min.load());
            m_max.store(other.m_max.load());
            m_sum.store(other.m_sum.load());
            m_sampleCount.store(other.m_sampleCount.load());
            m_outliers.store(other.m_outliers.load());
        }
        return *this;
    }

    [[nodiscard]] bool empty() const noexcept { return m_sampleCount.load(std::memory_order_relaxed) == 0; }

    // Records one sample. Samples outside the bucket range are counted as outliers.
    template <typename TSourceDuration>
    void record(TSourceDuration value) noexcept {
        if (m_bucketSize == 0) [[unlikely]] {
            return;  // ASSUMPTION: default-constructed histogram ignores samples.
        }
        const Rep raw = std::chrono::duration_cast<TDuration>(value).count();

        m_sampleCount.fetch_add(1, std::memory_order_relaxed);
        m_sum.fetch_add(raw, std::memory_order_relaxed);

        Rep currentMin = m_min.load(std::memory_order_relaxed);
        while (raw < currentMin && !m_min.compare_exchange_weak(currentMin, raw, std::memory_order_relaxed)) {
        }
        Rep currentMax = m_max.load(std::memory_order_relaxed);
        while (raw > currentMax && !m_max.compare_exchange_weak(currentMax, raw, std::memory_order_relaxed)) {
        }

        const auto diff = static_cast<std::int64_t>(raw) - m_firstBucket;
        if (diff < 0) {
            m_outliers.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        const auto index = diff / m_bucketSize;
        if (index >= m_bucketCount) {
            m_outliers.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        m_histogramValues[static_cast<std::size_t>(index)].fetch_add(1, std::memory_order_relaxed);
    }

    // ASSUMPTION: reset clears only the summary counters (count, min, max, sum);
    // bucket counts and outliers are cleared by report(true).
    template <typename ToDuration = TDuration>
    [[nodiscard]] BasicHistogramStats<ToDuration> getBasicStats(bool reset = false) noexcept {
        if (m_sampleCount.load(std::memory_order_relaxed) == 0) [[unlikely]] {
            return {};
        }
        std::int64_t count{};
        Rep min{};
        Rep max{};
        Rep sum{};
        if (reset) {
            count = m_sampleCount.exchange(0, std::memory_order_relaxed);
            min = m_min.exchange(std::numeric_limits<Rep>::max(), std::memory_order_relaxed);
            max = m_max.exchange(std::numeric_limits<Rep>::lowest(), std::memory_order_relaxed);
            sum = m_sum.exchange(0, std::memory_order_relaxed);
        } else {
            count = m_sampleCount.load(std::memory_order_relaxed);
            min = m_min.load(std::memory_order_relaxed);
            max = m_max.load(std::memory_order_relaxed);
            sum = m_sum.load(std::memory_order_relaxed);
        }
        if (count == 0) [[unlikely]] {
            return {};
        }
        const auto avg = static_cast<Rep>(sum / count);
        return {static_cast<std::uint64_t>(count), toDuration<ToDuration>(min), toDuration<ToDuration>(max),
                toDuration<ToDuration>(avg)};
    }

    // ASSUMPTION: report(reset) also clears bucket counts and outliers when reset is true.
    template <typename ToDuration = TDuration>
    [[nodiscard]] HistogramStats<ToDuration> report(bool reset = false) {
        assert(m_bucketCount != 0);
        const std::lock_guard lock{m_snapshotMutex};

        HistogramStats<ToDuration> res{};
        res.bucketCounts.resize(m_histogramValues.size());
        if (m_sampleCount.load(std::memory_order_relaxed) == 0) [[unlikely]] {
            return res;
        }

        for (std::size_t i = 0; i < m_histogramValues.size(); ++i) {
            m_snapshot[i] = reset ? m_histogramValues[i].exchange(0, std::memory_order_relaxed)
                                  : m_histogramValues[i].load(std::memory_order_relaxed);
            res.bucketCounts[i] = m_snapshot[i];
        }
        res.outliers = reset ? m_outliers.exchange(0, std::memory_order_relaxed)
                             : m_outliers.load(std::memory_order_relaxed);

        const auto basic = getBasicStats<ToDuration>(reset);
        res.sampleCount = basic.sampleCount;
        res.min = basic.min;
        res.max = basic.max;
        res.avg = basic.avg;
        return res;
    }

private:
    template <typename ToDuration>
    static ToDuration toDuration(Rep value) noexcept {
        return std::chrono::duration_cast<ToDuration>(TDuration{value});
    }

    std::int64_t m_bucketCount{0};
    std::int64_t m_bucketSize{0};
    std::int64_t m_firstBucket{0};

    SampleReadings m_histogramValues;
    std::vector<std::uint64_t> m_snapshot;

    std::atomic<Rep> m_min{std::numeric_limits<Rep>::max()};
    std::atomic<Rep> m_max{std::numeric_limits<Rep>::lowest()};
    std::atomic<Rep> m_sum{0};
    std::atomic<std::int64_t> m_sampleCount{0};
    std::atomic<std::uint64_t> m_outliers{0};

    std::mutex m_snapshotMutex;
};

}  // namespace muse2::util




