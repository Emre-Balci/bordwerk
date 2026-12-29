#include "bord/term/memory_backend.hpp"

#include <string>
#include <string_view>
#include <utility>

namespace bord::term {

MemoryBackend::MemoryBackend(const Size size) noexcept : size_{size} {}

takt::Status MemoryBackend::start() noexcept {
    if (started_) {
        return takt::Status::kAlreadyRunning;
    }
    started_ = true;
    resized_ = false;
    mouse_ = true;
    return takt::Status::kOk;
}

void MemoryBackend::stop() noexcept {
    started_ = false;
    mouse_ = false;
}

takt::Status MemoryBackend::set_mouse(const bool on) noexcept {
    if (!started_) {
        return takt::Status::kNotRunning;
    }
    mouse_ = on;
    return takt::Status::kOk;
}

takt::Status MemoryBackend::read(std::string& out, const takt::Duration /*timeout*/) noexcept {
    if (!started_) {
        return takt::Status::kNotRunning;
    }
    // A wake() ends this read at once; the result is the same as for a timeout.
    woken_.store(false, std::memory_order_relaxed);
    if (!input_.empty()) {
        out.append(input_.front());
        input_.pop_front();
        return takt::Status::kOk;
    }
    if (closed_) {
        return takt::Status::kDisconnected;
    }
    return takt::Status::kOk;
}

takt::Status MemoryBackend::write(const std::string_view bytes) noexcept {
    if (!started_) {
        return takt::Status::kNotRunning;
    }
    output_.append(bytes);
    return takt::Status::kOk;
}

bool MemoryBackend::take_resize() noexcept {
    const bool resized{resized_};
    resized_ = false;
    return resized;
}

void MemoryBackend::wake() noexcept {
    woken_.store(true, std::memory_order_relaxed);
}

void MemoryBackend::push_input(const std::string_view bytes) noexcept {
    input_.emplace_back(bytes);
}

void MemoryBackend::set_size(const Size size) noexcept {
    size_ = size;
    resized_ = true;
}

}  // namespace bord::term
