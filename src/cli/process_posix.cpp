#include "bord/cli/process.hpp"

#include <dirent.h>
#include <errno.h>  // NOLINT(modernize-deprecated-headers): POSIX
#include <fcntl.h>
#include <poll.h>
#include <signal.h>  // NOLINT(modernize-deprecated-headers): kill is POSIX
#include <spawn.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

extern char** environ;  // NOLINT(readability-redundant-declaration,cppcoreguidelines-avoid-non-const-global-variables): POSIX: the program declares it

namespace bord::cli {

namespace {

constexpr int kSliceMs{50};
constexpr std::int64_t kGraceMs{2000};
constexpr std::int64_t kReapPollMs{10};
constexpr std::size_t kMaxRounds{200'000'000U};  ///< a day of 50 ms slices is 1.7e6: a bound, never reached
constexpr std::size_t kMaxReapTries{100'000U};
constexpr std::int64_t kSessionScanMs{100};    ///< between two looks at all processes of the system
constexpr std::size_t kMaxProcesses{4'000'000U};  ///< Linux allows no more
constexpr std::size_t kReadSize{4096U};
constexpr int kPipeSize{65536};  ///< what a pipe holds, where it cannot be asked
constexpr int kExitNotFound{127};

/// The child gets a session of its own, or at least a process group where the system cannot do that.
#if defined(POSIX_SPAWN_SETSID)
constexpr unsigned int kOwnGroup{POSIX_SPAWN_SETSID};
#else
constexpr unsigned int kOwnGroup{POSIX_SPAWN_SETPGROUP};
#endif

#if defined(__GLIBC__) && defined(__GLIBC_MINOR__) && ((__GLIBC__ > 2) || ((__GLIBC__ == 2) && (__GLIBC_MINOR__ >= 29)))
constexpr bool kHasAddChdir{true};
#else
constexpr bool kHasAddChdir{false};
#endif

void close_fd(int& fd) noexcept {
    if (fd >= 0) {
        static_cast<void>(::close(fd));  // nothing was written through it, or it is given up
        fd = -1;
    }
}

[[nodiscard]] takt::Status status_of_errno(const int error) noexcept {
    takt::Status status{takt::Status::kSystemError};
    if ((error == ENOENT) || (error == ENOTDIR)) {
        status = takt::Status::kNotFound;
    } else if (error == EACCES) {
        status = takt::Status::kPermissionDenied;
    } else if (error == ENOSYS) {
        status = takt::Status::kNotSupported;
    } else {
        // kSystemError.
    }
    return status;
}

/// Owns the spawn attribute and file actions objects.
class SpawnObjects final {
public:
    SpawnObjects() noexcept = default;
    SpawnObjects(const SpawnObjects&) = delete;
    SpawnObjects& operator=(const SpawnObjects&) = delete;
    SpawnObjects(SpawnObjects&&) = delete;
    SpawnObjects& operator=(SpawnObjects&&) = delete;
    ~SpawnObjects() {
        if (actions_ready_) {
            static_cast<void>(::posix_spawn_file_actions_destroy(&actions));  // there is no remedy
        }
        if (attr_ready_) {
            static_cast<void>(::posix_spawnattr_destroy(&attr));  // there is no remedy
        }
    }

    [[nodiscard]] int init() noexcept {
        int error{::posix_spawn_file_actions_init(&actions)};
        if (error == 0) {
            actions_ready_ = true;
            error = ::posix_spawnattr_init(&attr);
        }
        if (error == 0) {
            attr_ready_ = true;
        }
        return error;
    }

    posix_spawn_file_actions_t actions{};
    posix_spawnattr_t attr{};

private:
    bool actions_ready_{false};
    bool attr_ready_{false};
};

/// The length of the UTF-8 character that starts with @p byte.
[[nodiscard]] constexpr std::size_t character_length(const unsigned char byte) noexcept {
    if (byte >= 0xF0U) {
        return 4U;
    }
    if (byte >= 0xE0U) {
        return 3U;
    }
    return (byte >= 0xC0U) ? 2U : 1U;
}

/// How many of the first @p size bytes of @p text are whole UTF-8 characters: a piece must not end within one.
[[nodiscard]] std::size_t whole_characters(const std::string& text, const std::size_t size) noexcept {
    std::size_t start{size};  // of the last character
    for (std::size_t back{0U}; (back < 3U) && (start > 0U); ++back) {
        --start;
        const auto byte{static_cast<unsigned char>(text[start])};
        if ((byte & 0xC0U) != 0x80U) {
            return ((start + character_length(byte)) > size) ? start : size;
        }
    }
    return size;  // no UTF-8, or a character of four bytes that is complete
}

/// Splits the child's bytes into lines for the sink.
class LineSplitter final {
public:
    LineSplitter(const LineSink& sink, const std::size_t max_line) noexcept
        : sink_{&sink}, max_line_{std::max<std::size_t>(max_line, 1U)} {}

    void feed(const char* const data, const std::size_t size) noexcept {
        for (std::size_t i{0U}; i < size; ++i) {
            if (data[i] == '\n') {
                if ((!pending_.empty()) && (pending_.back() == '\r')) {
                    pending_.pop_back();
                }
                emit();
            } else {
                pending_.push_back(data[i]);
                if (pending_.size() >= max_line_) {
                    make_room();
                }
            }
        }
    }

    void finish() noexcept {
        if (!pending_.empty()) {
            if (pending_.back() == '\r') {
                pending_.pop_back();
            }
            emit();
        }
    }

private:
    /// The pending line is as long as one may be. What it has written over itself goes; without that a piece of it is
    /// handed over.
    void make_room() noexcept {
        const std::size_t over{(pending_.size() > 1U) ? pending_.rfind('\r', pending_.size() - 2U) : std::string::npos};
        if (over != std::string::npos) {
            pending_.erase(0U, over + 1U);
            return;
        }
        const std::size_t whole{whole_characters(pending_, pending_.size())};
        const std::string rest{(whole > 0U) ? pending_.substr(whole) : std::string{}};
        pending_.resize((whole > 0U) ? whole : pending_.size());
        emit();
        pending_ = rest;
    }

    void emit() noexcept {
        if (*sink_) {
            (*sink_)(std::string_view{pending_});
        }
        pending_.clear();
    }

    const LineSink* sink_;
    std::size_t max_line_;
    std::string pending_{};
};

/// waitpid with EINTR retried. @return the pid reaped, 0 (WNOHANG, still running), or -1.
[[nodiscard]] pid_t wait_child(const pid_t pid, int& wait_status, const bool block) noexcept {
    pid_t reaped{-1};
    for (std::size_t tries{0U}; tries < kMaxReapTries; ++tries) {
        reaped = ::waitpid(pid, &wait_status, block ? 0 : WNOHANG);
        if ((reaped >= 0) || (errno != EINTR)) {
            break;
        }
    }
    return reaped;
}

void sleep_ms(const std::int64_t ms) noexcept {
    static_cast<void>(takt::sleep_for(std::chrono::milliseconds{ms}));  // woken early, it only looks sooner
}

enum class Stop : std::uint8_t { kNone, kCancel, kTimeout };

/// The read end of the child's output: splits it into lines and applies the size limit.
class OutputReader final {
public:
    OutputReader(const int fd, const LineSink& sink, const ProcessOptions& options, ProcessResult& result) noexcept
        : fd_{fd}, splitter_{sink, options.max_line}, max_output_{options.max_output}, result_{&result} {}

    [[nodiscard]] bool open() const noexcept { return open_; }
    [[nodiscard]] bool any_output() const noexcept { return any_output_; }
    void finish() noexcept { splitter_.finish(); }

    /// Waits up to @p timeout_ms for output and reads what is there.
    void pump(const int timeout_ms) noexcept {
        pollfd poll_fd{fd_, POLLIN, 0};
        const int ready{::poll(&poll_fd, 1, timeout_ms)};
        if ((ready > 0) && ((poll_fd.revents & (POLLIN | POLLHUP | POLLERR)) != 0)) {
            read_some();
        }
    }

    /// Reads what is in the pipe now, without waiting: a program that the child left behind may hold the pipe open for
    /// good, and go on writing.
    void drain() noexcept {
        int waiting{0};
        if (::ioctl(fd_, FIONREAD, &waiting) != 0) {  // NOLINT(cppcoreguidelines-pro-type-vararg,hicpp-vararg): POSIX
            waiting = kPipeSize;
        }
        std::size_t left{static_cast<std::size_t>(std::max(waiting, 0))};
        for (std::size_t round{0U}; open_ && (left > 0U) && (round < kMaxRounds); ++round) {
            pollfd poll_fd{fd_, POLLIN, 0};
            if ((::poll(&poll_fd, 1, 0) <= 0) || ((poll_fd.revents & (POLLIN | POLLHUP | POLLERR)) == 0)) {
                break;
            }
            left -= std::min(left, read_some());
        }
    }

private:
    /// @return how many bytes were read.
    std::size_t read_some() noexcept {
        ssize_t count{-1};
        for (std::size_t tries{0U}; tries < kMaxReapTries; ++tries) {
            count = ::read(fd_, buffer_.data(), buffer_.size());
            if ((count >= 0) || (errno != EINTR)) {
                break;
            }
        }
        if (count > 0) {
            any_output_ = true;
            const std::size_t got{static_cast<std::size_t>(count)};
            const std::size_t room{(total_ < max_output_) ? (max_output_ - total_) : 0U};
            const std::size_t take{std::min(got, room)};
            result_->truncated = result_->truncated || (take < got);
            total_ += take;
            splitter_.feed(buffer_.data(), take);
        } else if ((count < 0) && (errno == EAGAIN)) {
            // Nothing yet.
        } else {
            open_ = false;  // End of file or a hard error.
        }
        return (count > 0) ? static_cast<std::size_t>(count) : 0U;
    }

    int fd_;
    std::vector<char> buffer_ = std::vector<char>(kReadSize, '\0');  ///< of read_some()
    LineSplitter splitter_;
    std::size_t max_output_;
    ProcessResult* result_;
    std::size_t total_{0U};
    bool open_{true};
    bool any_output_{false};
};

[[nodiscard]] int prepare_spawn(SpawnObjects& spawn, const int write_fd, const ProcessOptions& options) noexcept {
    int error{spawn.init()};
    if (error == 0) {
        error = ::posix_spawn_file_actions_addopen(&spawn.actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    }
    if (error == 0) {
        error = ::posix_spawn_file_actions_adddup2(&spawn.actions, write_fd, STDOUT_FILENO);
    }
    if (error == 0) {
        error = options.drop_errors
                    ? ::posix_spawn_file_actions_addopen(&spawn.actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0)
                    : ::posix_spawn_file_actions_adddup2(&spawn.actions, write_fd, STDERR_FILENO);
    }
#if defined(__GLIBC__) && defined(__GLIBC_MINOR__) && ((__GLIBC__ > 2) || ((__GLIBC__ == 2) && (__GLIBC_MINOR__ >= 29)))
    if ((error == 0) && (!options.working_directory.empty())) {
        error = ::posix_spawn_file_actions_addchdir_np(&spawn.actions, options.working_directory.c_str());
    }
#endif
    // A host that blocks or ignores SIGTERM would pass that on, and the child would not learn that it is to stop.
    sigset_t signals{};
    static_cast<void>(::sigemptyset(&signals));  // it only fails for a bad signal number
    if (error == 0) {
        error = ::posix_spawnattr_setsigmask(&spawn.attr, &signals);
    }
    if (error == 0) {
        static_cast<void>(::sigaddset(&signals, SIGPIPE));  // it only fails for a bad signal number
        static_cast<void>(::sigaddset(&signals, SIGTERM));  // it only fails for a bad signal number
        error = ::posix_spawnattr_setsigdefault(&spawn.attr, &signals);
    }
    if (error == 0) {
        error = ::posix_spawnattr_setpgroup(&spawn.attr, 0);
    }
    if (error == 0) {
        constexpr unsigned int kFlags{kOwnGroup | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK};
        error = ::posix_spawnattr_setflags(&spawn.attr, static_cast<short>(kFlags));
    }
    return error;
}

/// Starts the child. On kOk @p read_fd is the read end of its output.
[[nodiscard]] takt::Status spawn_child(const std::vector<std::string>& argv, const ProcessOptions& options,
                                         pid_t& pid, int& read_fd) noexcept {
    std::vector<char*> args{};
    args.reserve(argv.size() + 1U);
    for (const std::string& argument : argv) {
        args.push_back(const_cast<char*>(argument.c_str()));  // NOLINT(cppcoreguidelines-pro-type-const-cast): posix_spawn() does not write to it
    }
    args.push_back(nullptr);

    std::array<int, 2> pipe_fds{-1, -1};
    if (::pipe(pipe_fds.data()) != 0) {
        return takt::Status::kSystemError;
    }
    read_fd = pipe_fds[0];
    int write_fd{pipe_fds[1]};
    static_cast<void>(::fcntl(read_fd, F_SETFD, FD_CLOEXEC));  // it only fails for a bad descriptor
    static_cast<void>(::fcntl(write_fd, F_SETFD, FD_CLOEXEC));  // it only fails for a bad descriptor

    SpawnObjects spawn{};
    int error{prepare_spawn(spawn, write_fd, options)};
    if (error == 0) {
        error = ::posix_spawnp(&pid, args.front(), &spawn.actions, &spawn.attr, args.data(), environ);
    }
    close_fd(write_fd);
    if (error != 0) {
        close_fd(read_fd);
    }
    return (error == 0) ? takt::Status::kOk : status_of_errno(error);
}

[[nodiscard]] Stop check_stop(const ProcessOptions& options, const takt::TimePoint start) noexcept {
    Stop stop{Stop::kNone};
    if ((options.cancel != nullptr) && options.cancel->load(std::memory_order_acquire)) {
        stop = Stop::kCancel;
    } else if ((options.timeout > takt::Duration{0}) &&
               ((takt::MonotonicClock::now() - start) >= options.timeout)) {
        stop = Stop::kTimeout;
    } else {
        // Keep running.
    }
    return stop;
}

/// Reads the output until the child is reaped or a stop is due. @return the stop requested (kNone when it ended).
[[nodiscard]] Stop supervise(const pid_t pid, const ProcessOptions& options, OutputReader& reader, bool& reaped,
                             int& wait_status) noexcept {
    const takt::TimePoint start{takt::MonotonicClock::now()};
    Stop stop{Stop::kNone};
    for (std::size_t round{0U}; (round < kMaxRounds) && (!reaped) && (stop == Stop::kNone); ++round) {
        stop = check_stop(options, start);
        if (stop == Stop::kNone) {
            if (reader.open()) {
                reader.pump(kSliceMs);
            } else {
                sleep_ms(kReapPollMs);  // Output ended: the child is about to end.
            }
            const pid_t done{wait_child(pid, wait_status, false)};
            if (done != 0) {
                reaped = true;  // Ended (or not ours any more).
                wait_status = (done == pid) ? wait_status : 0;
                reader.drain();
            }
        }
    }
    return stop;
}

/// A running child and what it has started: its process group, and on Linux what has left the group but not the
/// session, which the child has to itself (timeout(1) and shells with job control make groups of their own).
class ChildTree final {
public:
    explicit ChildTree(const pid_t leader) noexcept : leader_{leader} {}

    /// Sends @p number to all of it. @return false when some of it may not be signalled.
    bool signal(const int number) noexcept {
        bool allowed{(::kill(-leader_, number) == 0) || (errno != EPERM)};
        std::vector<Member> members{};
        static_cast<void>(find_members(members));  // without /proc the process group is all there is
        for (const Member& member : members) {
            if (!member.in_group) {
                allowed = ((::kill(member.pid, number) == 0) || (errno != EPERM)) && allowed;
            }
        }
        return allowed;
    }

    /// Whether some of it still runs, once the child itself has been reaped (as of the last 100 ms).
    [[nodiscard]] bool alive() noexcept {
        // Where this process is init (in a container), the group's orphans are its children now, and are there until
        // somebody asks for them.
        int ignored{0};
        for (std::size_t tries{0U}; (tries < kMaxReapTries) && (::waitpid(-leader_, &ignored, WNOHANG) > 0); ++tries) {
        }
        const takt::TimePoint now{takt::MonotonicClock::now()};
        if ((now - looked_) >= std::chrono::milliseconds{kSessionScanMs}) {
            looked_ = now;
            std::vector<Member> members{};
            alive_ = find_members(members) ? !members.empty() : ((::kill(-leader_, 0) == 0) || (errno == EPERM));
        }
        return alive_;
    }

private:
    struct Member final {
        pid_t pid{0};
        bool in_group{true};
    };

    /// All that runs in the group and the session, without what has ended and is not reaped yet. @return false where
    /// that cannot be asked (no Linux, or no /proc).
    [[nodiscard]] bool find_members(std::vector<Member>& found) const noexcept {
#if defined(__linux__)
        DIR* const processes{::opendir("/proc")};
        if (processes == nullptr) {
            return false;
        }
        for (std::size_t n{0U}; n < kMaxProcesses; ++n) {
            const dirent* const entry{::readdir(processes)};  // NOLINT(concurrency-mt-unsafe): a stream of its own
            if (entry == nullptr) {
                break;
            }
            const char* const name{static_cast<const char*>(entry->d_name)};
            Member member{};
            if ((*name >= '1') && (*name <= '9') && is_member(name, member.in_group)) {
                member.pid = static_cast<pid_t>(std::strtol(name, nullptr, 10));
                found.push_back(member);
            }
        }
        static_cast<void>(::closedir(processes));  // nothing was written through it, or it is given up
        return true;
#else
        static_cast<void>(found);  // not used on this system
        return false;
#endif
    }

    /// Reads /proc/<pid>/stat: "pid (name) state parent group session ...", where the name may hold blanks and ')'.
    [[nodiscard]] bool is_member(const std::string& pid, bool& in_group) const noexcept {
        const std::string path{"/proc/" + pid + "/stat"};
        const int fd{::open(path.c_str(), O_RDONLY | O_CLOEXEC)};
        if (fd < 0) {
            return false;  // it has just ended
        }
        std::array<char, 512> buffer{};
        const ssize_t got{::read(fd, buffer.data(), buffer.size())};
        static_cast<void>(::close(fd));  // nothing was written through it, or it is given up
        const std::string text{buffer.data(), (got > 0) ? static_cast<std::size_t>(got) : 0U};
        std::size_t at{text.rfind(") ")};
        if (at == std::string::npos) {
            return false;
        }
        std::array<std::string, 4> fields{};  // state, parent, group, session
        ++at;
        for (std::string& field : fields) {
            const std::size_t start{at + 1U};
            at = std::min(text.find(' ', start), text.size());
            field = (start < at) ? text.substr(start, at - start) : std::string{};
        }
        const std::string leader{std::to_string(leader_)};
        in_group = fields[2] == leader;
        return (in_group || (fields[3] == leader)) && (fields[0] != "Z") && (fields[0] != "X");
    }

    pid_t leader_;
    takt::TimePoint looked_{};
    bool alive_{true};
};

/// SIGTERM to the child and what it has started, then 2 s for all of it, not only for the child: a shell ends at once,
/// what it has started may have to clean up. Its output is read meanwhile, or a program that writes a lot would hang
/// on the full pipe. What is left then gets SIGKILL. Reaps the child.
void terminate_child(const pid_t pid, const ProcessOptions& options, OutputReader& reader, int& wait_status) noexcept {
    ChildTree tree{pid};
    bool refused{!tree.signal(SIGTERM)};
    static_cast<void>(tree.signal(SIGCONT));  // one that is stopped would not see it
    const takt::TimePoint stopped{takt::MonotonicClock::now()};
    const auto grace{std::chrono::milliseconds{kGraceMs}};
    bool reaped{false};
    bool alive{true};
    bool killed{false};
    bool told{false};
    // After SIGKILL only the child itself is waited for. What bordwerk may not signal is waited for to its end.
    for (std::size_t round{0U}; (round < kMaxRounds) && alive; ++round) {
        if (refused && !told && options.on_refused) {
            options.on_refused();
        }
        told = told || refused;
        reaped = reaped || (wait_child(pid, wait_status, false) != 0);
        alive = !reaped || ((refused || !killed) && tree.alive());
        if (alive && !killed && ((takt::MonotonicClock::now() - stopped) >= grace)) {
            killed = true;
            refused = !tree.signal(SIGKILL) || refused;
        }
        if (alive && reader.open()) {
            reader.pump(static_cast<int>(kReapPollMs));
        } else if (alive) {
            sleep_ms(kReapPollMs);
        } else {
            // All of it has ended.
        }
    }
    reader.drain();
}

}  // namespace

takt::Status run_process(const std::vector<std::string>& argv, const ProcessOptions& options, const LineSink& sink,
                           ProcessResult& result) noexcept {
    result = ProcessResult{};
    if (argv.empty() || argv.front().empty()) {
        return takt::Status::kInvalidArgument;
    }
    if ((!options.working_directory.empty()) && (!kHasAddChdir)) {
        return takt::Status::kNotSupported;
    }
    if (check_stop(options, takt::MonotonicClock::now()) == Stop::kCancel) {
        return takt::Status::kInterrupted;
    }
    pid_t pid{-1};
    int read_fd{-1};
    const takt::Status spawned{spawn_child(argv, options, pid, read_fd)};
    if (!takt::is_ok(spawned)) {
        return spawned;
    }

    OutputReader reader{read_fd, sink, options, result};
    bool reaped{false};
    int wait_status{0};
    const Stop stop{supervise(pid, options, reader, reaped, wait_status)};
    if (!reaped) {
        terminate_child(pid, options, reader, wait_status);
    }
    close_fd(read_fd);
    reader.finish();

    if (WIFEXITED(wait_status)) {
        result.exit_code = WEXITSTATUS(wait_status);
    } else if (WIFSIGNALED(wait_status)) {
        result.exit_code = -1;
        result.signal = WTERMSIG(wait_status);
    } else {
        // Unknown: keep the defaults.
    }

    takt::Status status{takt::Status::kOk};
    if (stop == Stop::kCancel) {
        status = takt::Status::kInterrupted;
    } else if (stop == Stop::kTimeout) {
        status = takt::Status::kTimeout;
    } else if ((result.exit_code == kExitNotFound) && (!reader.any_output())) {
        status = takt::Status::kNotFound;
    } else {
        // kOk.
    }
    return status;
}

takt::Status capture_process(const std::vector<std::string>& argv, const ProcessOptions& options, std::string& out,
                               ProcessResult& result) noexcept {
    out.clear();
    bool first{true};
    const LineSink sink{[&out, &first](const std::string_view line) noexcept {
        if (!first) {
            out.push_back('\n');
        }
        first = false;
        out.append(line);
    }};
    ProcessOptions whole_lines{options};
    whole_lines.max_line = std::max(options.max_line, options.max_output);  // no line is longer: none is cut
    return run_process(argv, whole_lines, sink, result);
}

}  // namespace bord::cli
