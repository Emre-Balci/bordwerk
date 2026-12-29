/// @file source.hpp
/// @brief Something bordwerk drains into its LogStore each frame: a Logger, a LineInbox, or anything that fills a
/// store.
///
/// A host hands its sources to bordwerk
/// in bord::app::AppOptions::log_sources:
/// @code
///   bord::log::Logger<4096U> g_log{};
///   bord::app::AppOptions options{};
///   options.log_sources.push_back(bord::log::log_source(g_log));
/// @endcode

#ifndef BORD_LOG_SOURCE_HPP
#define BORD_LOG_SOURCE_HPP

#include <cstddef>
#include <cstdint>

#include "bord/log/inbox.hpp"
#include "bord/log/logger.hpp"
#include "bord/log/store.hpp"
#include "bord/log/wall_clock.hpp"
#include "takt/containers/span.hpp"

namespace bord::log {

/// A source of log lines. drain and dropped are called on the draining thread only.
struct LogSource final {
    /// Moves at most @p max records into @p store, their times mapped by @p clock; returns how many.
    std::size_t (*drain)(void* context, LogStore& store, const WallClock& clock, std::size_t max) noexcept {nullptr};
    /// The records this source has lost so far.
    std::uint64_t (*dropped)(const void* context) noexcept {nullptr};
    void* context{nullptr};
};

namespace detail {

struct StoreTarget final {
    LogStore* store;
    const WallClock* clock;
};

/// An EntrySink that adds @p entry to the StoreTarget @p context points to.
void add_entry(const Entry& entry, void* context) noexcept;

template <std::size_t Capacity, std::uint32_t MaxAttempts>
std::size_t drain_logger(void* const context, LogStore& store, const WallClock& clock, const std::size_t max) noexcept {
    StoreTarget target{&store, &clock};
    // Deviation (MISRA C++:2023 Rule 8.2.6): the context is the Logger log_source() stored, of exactly this type.
    return static_cast<Logger<Capacity, MaxAttempts>*>(context)->drain(&add_entry, &target, max);
}

template <std::size_t Capacity, std::uint32_t MaxAttempts>
std::uint64_t logger_dropped(const void* const context) noexcept {
    // Deviation (MISRA C++:2023 Rule 8.2.6): the context is the Logger log_source() stored, of exactly this type.
    return static_cast<const Logger<Capacity, MaxAttempts>*>(context)->dropped();
}

}  // namespace detail

/// A source that drains @p logger (which must outlive the App it is given to).
template <std::size_t Capacity, std::uint32_t MaxAttempts>
[[nodiscard]] LogSource log_source(Logger<Capacity, MaxAttempts>& logger) noexcept {
    return LogSource{&detail::drain_logger<Capacity, MaxAttempts>, &detail::logger_dropped<Capacity, MaxAttempts>,
                     &logger};
}

/// A source that drains @p inbox (which must outlive the App it is given to). Inbox lines carry their own times.
[[nodiscard]] LogSource log_source(LineInbox& inbox) noexcept;

/// Drains each source of @p sources into @p store, at most @p max_per_source records each (sources without a drain
/// function are skipped), then sets store.set_dropped(@p extra_dropped + the sum of the sources' dropped(),
/// saturating). @return the records moved.
std::size_t drain_sources(takt::Span<const LogSource> sources, LogStore& store, const WallClock& clock,
                          std::size_t max_per_source, std::uint64_t extra_dropped = 0U) noexcept;

}  // namespace bord::log

#endif  // BORD_LOG_SOURCE_HPP
