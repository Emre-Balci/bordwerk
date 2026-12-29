#include "bord/log/source.hpp"

#include <cstddef>
#include <cstdint>

#include "bord/log/inbox.hpp"
#include "bord/log/store.hpp"
#include "bord/log/wall_clock.hpp"
#include "takt/containers/span.hpp"

namespace bord::log {
namespace {

struct InboxTarget final {
    LogStore* store;
};

void add_line(const InboxLine& line, void* const context) noexcept {
    // Deviation (MISRA C++:2023 Rule 8.2.6): the context is the InboxTarget drain_inbox() passed, of exactly this type.
    static_cast<const InboxTarget*>(context)->store->add(line.level, line.unix_ms, line.text);
}

std::size_t drain_inbox(void* const context, LogStore& store, const WallClock& clock, const std::size_t max) noexcept {
    static_cast<void>(clock);  // Inbox lines carry their own Unix times.
    InboxTarget target{&store};
    // Deviation (MISRA C++:2023 Rule 8.2.6): the context is the LineInbox log_source() stored.
    return static_cast<LineInbox*>(context)->drain(&add_line, &target, max);
}

std::uint64_t inbox_dropped(const void* const context) noexcept {
    // Deviation (MISRA C++:2023 Rule 8.2.6): the context is the LineInbox log_source() stored.
    return static_cast<const LineInbox*>(context)->dropped();
}

}  // namespace

namespace detail {

void add_entry(const Entry& entry, void* const context) noexcept {
    // Deviation (MISRA C++:2023 Rule 8.2.6): the context is the StoreTarget drain_logger() passed.
    const StoreTarget* const target{static_cast<const StoreTarget*>(context)};
    target->store->add(entry.level, target->clock->to_unix_ms(entry.time), entry.message);
}

}  // namespace detail

LogSource log_source(LineInbox& inbox) noexcept {
    return LogSource{&drain_inbox, &inbox_dropped, &inbox};
}

std::size_t drain_sources(const takt::Span<const LogSource> sources, LogStore& store, const WallClock& clock,
                          const std::size_t max_per_source, const std::uint64_t extra_dropped) noexcept {
    std::size_t drained{0U};
    std::uint64_t dropped{extra_dropped};
    for (const LogSource& source : sources) {
        if (source.drain != nullptr) {
            drained += source.drain(source.context, store, clock, max_per_source);
        }
        if (source.dropped != nullptr) {
            const std::uint64_t more{source.dropped(source.context)};
            dropped = (dropped > (UINT64_MAX - more)) ? UINT64_MAX : (dropped + more);
        }
    }
    store.set_dropped(dropped);
    return drained;
}

}  // namespace bord::log
