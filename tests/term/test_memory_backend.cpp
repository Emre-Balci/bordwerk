#include <string>

#include "bord/term/memory_backend.hpp"
#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"
#include "test_framework.hpp"

// Tests of bord/term/memory_backend.hpp.

namespace {
constexpr takt::Duration kNoWait{std::chrono::milliseconds{0}};
}  // namespace

TEST_CASE(memory_backend_read_and_write_need_start) {
    bord::term::MemoryBackend backend;
    std::string out;
    CHECK(!backend.started());
    CHECK(backend.read(out, kNoWait) == takt::Status::kNotRunning);
    CHECK(backend.write("x") == takt::Status::kNotRunning);
    CHECK(backend.output().empty());
}

TEST_CASE(memory_backend_start_twice_is_already_running) {
    bord::term::MemoryBackend backend;
    CHECK(backend.start() == takt::Status::kOk);
    CHECK(backend.started());
    CHECK(backend.start() == takt::Status::kAlreadyRunning);
    backend.stop();
    CHECK(!backend.started());
    backend.stop();
    CHECK(backend.start() == takt::Status::kOk);
}

TEST_CASE(memory_backend_returns_one_chunk_per_read) {
    bord::term::MemoryBackend backend;
    REQUIRE(backend.start() == takt::Status::kOk);
    backend.push_input("ab");
    backend.push_input("cd");
    std::string out;
    CHECK(backend.read(out, kNoWait) == takt::Status::kOk);
    CHECK(out == "ab");
    CHECK(backend.read(out, kNoWait) == takt::Status::kOk);
    CHECK(out == "abcd");
    out.clear();
    CHECK(backend.read(out, kNoWait) == takt::Status::kOk);
    CHECK(out.empty());
}

TEST_CASE(memory_backend_close_input_disconnects_after_the_chunks) {
    bord::term::MemoryBackend backend;
    REQUIRE(backend.start() == takt::Status::kOk);
    backend.push_input("z");
    backend.close_input();
    std::string out;
    CHECK(backend.read(out, kNoWait) == takt::Status::kOk);
    CHECK(out == "z");
    CHECK(backend.read(out, kNoWait) == takt::Status::kDisconnected);
    CHECK(backend.read(out, kNoWait) == takt::Status::kDisconnected);
}

TEST_CASE(memory_backend_set_size_reports_one_resize) {
    bord::term::MemoryBackend backend{bord::term::Size{100U, 30U}};
    CHECK(backend.size().columns == 100U);
    CHECK(backend.size().rows == 30U);
    CHECK(!backend.take_resize());
    backend.set_size(bord::term::Size{120U, 40U});
    CHECK(backend.size().columns == 120U);
    CHECK(backend.size().rows == 40U);
    CHECK(backend.take_resize());
    CHECK(!backend.take_resize());
}

TEST_CASE(memory_backend_write_captures_output) {
    bord::term::MemoryBackend backend;
    REQUIRE(backend.start() == takt::Status::kOk);
    CHECK(backend.write("hello ") == takt::Status::kOk);
    CHECK(backend.write("world") == takt::Status::kOk);
    CHECK(backend.output() == "hello world");
    backend.clear_output();
    CHECK(backend.output().empty());
}

TEST_CASE(memory_backend_wake_does_not_block_or_fail) {
    bord::term::MemoryBackend backend;
    REQUIRE(backend.start() == takt::Status::kOk);
    backend.wake();
    std::string out;
    CHECK(backend.read(out, std::chrono::seconds{10}) == takt::Status::kOk);
    CHECK(out.empty());
}
