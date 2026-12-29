#include "bord/app/workers.hpp"

#include <algorithm>
#include <utility>

namespace bord::app {

namespace {

constexpr std::size_t kMaxQueued{1024U};
constexpr std::size_t kMinThreads{1U};
constexpr std::size_t kMaxThreads{16U};

[[nodiscard]] constexpr std::size_t index_of(const Lane lane) noexcept {
    return static_cast<std::size_t>(lane);
}

}  // namespace

Workers::Workers(const std::size_t threads) noexcept {
    const std::size_t count{std::clamp(threads, kMinThreads, kMaxThreads)};
    long_limit_ = std::max<std::size_t>(count - 1U, 1U);
    limits_[index_of(Lane::kQuick)] = count;
    limits_[index_of(Lane::kRun)] = (count >= 4U) ? (count - 2U) : long_limit_;
    limits_[index_of(Lane::kMetric)] = (count >= 4U) ? (count - 2U) : 1U;
    threads_.reserve(count);
    for (std::size_t i{0U}; i < count; ++i) {
        threads_.emplace_back([this]() noexcept { work(); });
    }
}

Workers::~Workers() {
    shutdown();
}

void Workers::close() noexcept {
    std::deque<Queued> dropped{};  // what these jobs hold goes without the lock
    {
        const std::scoped_lock<std::mutex> lock{jobs_mutex_};
        stopping_ = true;
        dropped.swap(jobs_);
    }
    jobs_cv_.notify_all();
}

void Workers::shutdown() noexcept {
    close();
    for (std::thread& thread : threads_) {
        if (thread.joinable()) {
            thread.join();
        }
    }
    threads_.clear();
}

takt::Status Workers::submit(Job job, const Lane lane) noexcept {
    takt::Status status{takt::Status::kOk};
    {
        const std::scoped_lock<std::mutex> lock{jobs_mutex_};
        if (stopping_) {
            status = takt::Status::kNotRunning;
        } else if (jobs_.size() >= kMaxQueued) {
            status = takt::Status::kResourceLimit;
        } else {
            jobs_.push_back(Queued{std::move(job), lane});
        }
    }
    if (status == takt::Status::kOk) {
        jobs_cv_.notify_one();
    }
    return status;
}

void Workers::post(Job fn) noexcept {
    {
        const std::scoped_lock<std::mutex> lock{posted_mutex_};
        posted_.push_back(std::move(fn));
    }
    // wake_ is set before jobs are submitted, so it is only read here.
    if (wake_) {
        wake_();
    }
}

std::size_t Workers::drain(const std::size_t max) noexcept {
    std::vector<Job> batch{};
    {
        const std::scoped_lock<std::mutex> lock{posted_mutex_};
        batch.swap(posted_);
    }
    const std::size_t count{std::min(batch.size(), max)};
    for (std::size_t i{0U}; i < count; ++i) {
        if (batch[i]) {
            batch[i]();
        }
    }
    if (count < batch.size()) {
        // Put the rest back in front of what was posted meanwhile.
        const std::scoped_lock<std::mutex> lock{posted_mutex_};
        batch.erase(batch.begin(), batch.begin() + static_cast<std::ptrdiff_t>(count));
        for (Job& later : posted_) {
            batch.push_back(std::move(later));
        }
        posted_.swap(batch);
    }
    return count;
}

bool Workers::has_posted() const noexcept {
    const std::scoped_lock<std::mutex> lock{posted_mutex_};
    return !posted_.empty();
}

void Workers::set_wake(std::function<void()> wake) noexcept {
    wake_ = std::move(wake);
}

std::size_t Workers::busy() const noexcept {
    const std::scoped_lock<std::mutex> lock{jobs_mutex_};
    return jobs_.size() + running();
}

std::deque<Workers::Queued>::iterator Workers::next_job() noexcept {
    const bool long_room{(running() - running_[index_of(Lane::kQuick)]) < long_limit_};
    return std::find_if(jobs_.begin(), jobs_.end(), [this, long_room](const Queued& queued) noexcept {
        const std::size_t lane{index_of(queued.lane)};
        return (running_[lane] < limits_[lane]) && ((queued.lane == Lane::kQuick) || long_room);
    });
}

void Workers::work() noexcept {
    bool alive{true};
    while (alive) {  // ends when stopping_ is set; shutdown() sets it
        Queued next{};
        {
            std::unique_lock<std::mutex> lock{jobs_mutex_};
            jobs_cv_.wait(lock, [this]() noexcept { return stopping_ || (next_job() != jobs_.end()); });
            if (stopping_) {
                alive = false;
            } else {
                const auto found{next_job()};
                next = std::move(*found);
                jobs_.erase(found);
                ++running_[index_of(next.lane)];
            }
        }
        if (alive) {
            if (next.job) {
                next.job();
            }
            // This thread looks for the next job itself, so nobody has to be told that its lane has room again.
            const std::scoped_lock<std::mutex> lock{jobs_mutex_};
            --running_[index_of(next.lane)];
        }
    }
}

}  // namespace bord::app
