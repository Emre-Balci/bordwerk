#include "bord/log/store.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "takt/numeric/integer.hpp"
#include "bord/log/text.hpp"

namespace bord::log {
namespace {

constexpr std::uint64_t kOne{1U};

}  // namespace

takt::Status LogStore::init(const StoreConfig& config) noexcept {
    const bool history_ok{(config.history_lines > 0U) && (config.history_lines <= kMaxHistoryLines)};
    const bool message_ok{(config.max_message_bytes >= kMinMessageBytes) &&
                          (config.max_message_bytes <= kMaxMessageBytes)};
    if (!history_ok || !message_ok) {
        return takt::Status::kInvalidArgument;
    }
    config_ = config;
    ready_ = true;
    ring_.clear();
    head_ = 0U;
    summaries_ = {};
    total_ = 0U;
    dropped_ = 0U;
    ++version_;
    ++generation_;
    return takt::Status::kOk;
}

void LogStore::add(const Level level, const std::int64_t unix_ms, const std::string_view message) noexcept {
    if (!ready_) {
        return;
    }
    const Level stored_level{level_from_index(level_index(level))};  // A level past kFatal is kFatal.
    LevelSummary& entry{summaries_[level_index(stored_level)]};
    entry.count = takt::saturating_add(entry.count, kOne);
    entry.has_latest = true;
    entry.latest_unix_ms = unix_ms;
    entry.latest_text.clear();  // sanitize() appends.
    sanitize(message, entry.latest_text, config_.max_message_bytes);  // Stops at max_message_bytes: no larger copy.

    StoredLine* slot{nullptr};
    if (ring_.size() < config_.history_lines) {
        ring_.emplace_back();
        slot = &ring_.back();
    } else {
        slot = &ring_[head_];  // The oldest line: its storage is reused.
        head_ = (head_ + 1U) % config_.history_lines;
    }
    slot->level = stored_level;
    slot->unix_ms = unix_ms;
    slot->text = entry.latest_text;
    total_ = takt::saturating_add(total_, kOne);
    ++version_;
}

void LogStore::set_dropped(const std::uint64_t dropped) noexcept {
    if (dropped_ != dropped) {
        dropped_ = dropped;
        ++version_;
    }
}

void LogStore::clear() noexcept {
    ring_.clear();
    head_ = 0U;
    summaries_ = {};
    total_ = 0U;
    ++version_;
    ++generation_;
}

const LevelSummary& LogStore::summary(const Level level) const noexcept {
    return summaries_[level_index(level_from_index(level_index(level)))];
}

std::size_t LogStore::size() const noexcept {
    return ring_.size();
}

const StoredLine& LogStore::line(const std::size_t index) const noexcept {
    return ring_[(head_ + index) % ring_.size()];
}

std::uint64_t LogStore::total() const noexcept {
    return total_;
}

std::uint64_t LogStore::dropped() const noexcept {
    return dropped_;
}

std::uint64_t LogStore::version() const noexcept {
    return version_;
}

std::uint64_t LogStore::generation() const noexcept {
    return generation_;
}

const StoreConfig& LogStore::config() const noexcept {
    return config_;
}

}  // namespace bord::log
