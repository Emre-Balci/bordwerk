#include "test_framework.hpp"

// Tests of bord/fs/file_ops.hpp. Every test works only inside its own temporary directory.

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#if defined(__linux__)
#include <sched.h>
#include <sys/mount.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/xattr.h>
#endif
#include <unistd.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "takt/core/status.hpp"
#include "bord/fs/file_ops.hpp"
#include "refused_calls.hpp"

namespace fs = bord::fs;
using takt::Status;

namespace {

/// $TMPDIR, or /tmp.
std::string temp_base() {
    const char* const base{std::getenv("TMPDIR")};  // NOLINT(concurrency-mt-unsafe)
    return ((base != nullptr) && (base[0] == '/')) ? base : "/tmp";
}

/// A directory made with mkdtemp below @p base, removed with everything in it when the object ends.
class TempDir final {
public:
    explicit TempDir(const std::string& base = temp_base()) {
        std::string pattern{base + "/bord_fs_test_XXXXXX"};
        std::vector<char> text(pattern.begin(), pattern.end());
        text.push_back('\0');
        if (::mkdtemp(text.data()) != nullptr) {
            path_ = text.data();
        }
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
    ~TempDir() {
        if (!path_.empty()) {
            static_cast<void>(fs::remove_entry(path_, fs::OpContext{}));
        }
    }
    [[nodiscard]] const std::string& path() const noexcept { return path_; }
    [[nodiscard]] std::string at(const std::string& name) const { return fs::join(path_, name); }

private:
    std::string path_{};
};

/// Sets an environment variable for a scope and restores the old value.
class EnvGuard final {
public:
    EnvGuard(const char* name, const std::string& value) : name_{name} {
        const char* old{std::getenv(name)};  // NOLINT(concurrency-mt-unsafe)
        had_ = (old != nullptr);
        if (had_) {
            old_ = old;
        }
        static_cast<void>(::setenv(name, value.c_str(), 1));  // NOLINT(concurrency-mt-unsafe)
    }
    EnvGuard(const EnvGuard&) = delete;
    EnvGuard& operator=(const EnvGuard&) = delete;
    EnvGuard(EnvGuard&&) = delete;
    EnvGuard& operator=(EnvGuard&&) = delete;
    ~EnvGuard() {
        if (had_) {
            static_cast<void>(::setenv(name_.c_str(), old_.c_str(), 1));  // NOLINT(concurrency-mt-unsafe)
        } else {
            static_cast<void>(::unsetenv(name_.c_str()));  // NOLINT(concurrency-mt-unsafe)
        }
    }

private:
    std::string name_;
    std::string old_{};
    bool had_{false};
};

bool write_file(const std::string& path, const std::string& content, const mode_t mode = 0644) {
    const int fd{::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode)};
    if (fd < 0) {
        return false;
    }
    const ssize_t n{::write(fd, content.data(), content.size())};
    static_cast<void>(::close(fd));
    static_cast<void>(::chmod(path.c_str(), mode));
    return n == static_cast<ssize_t>(content.size());
}

bool read_file(const std::string& path, std::string& out) {
    const int fd{::open(path.c_str(), O_RDONLY | O_CLOEXEC)};
    if (fd < 0) {
        return false;
    }
    out.clear();
    std::vector<char> buf(4096U);
    for (std::int32_t i{0}; i < 100000; ++i) {
        const ssize_t n{::read(fd, buf.data(), buf.size())};
        if (n <= 0) {
            break;
        }
        out.append(buf.data(), static_cast<std::size_t>(n));
    }
    static_cast<void>(::close(fd));
    return true;
}

bool exists(const std::string& path) {
    struct stat info{};
    return ::lstat(path.c_str(), &info) == 0;
}

bool make_dir(const std::string& path) {
    return ::mkdir(path.c_str(), 0755) == 0;
}

std::size_t count_fds() {
    std::size_t count{0U};
    DIR* dir{::opendir("/proc/self/fd")};
    if (dir == nullptr) {
        return 0U;
    }
    for (std::int32_t i{0}; i < 100000; ++i) {
        const dirent* entry{::readdir(dir)};  // NOLINT(concurrency-mt-unsafe)
        if (entry == nullptr) {
            break;
        }
        ++count;
    }
    static_cast<void>(::closedir(dir));
    return count;
}

fs::Entry make_entry(const std::string& name, const fs::EntryType type, const std::uint64_t size = 0U,
                     const std::int64_t modified = 0) {
    fs::Entry entry{};
    entry.name = name;
    entry.type = type;
    entry.size = size;
    entry.modified = modified;
    return entry;
}

std::string names(const std::vector<fs::Entry>& entries) {
    std::string out{};
    for (const fs::Entry& entry : entries) {
        out += entry.name;
        out += ',';
    }
    return out;
}

}  // namespace

TEST_CASE(fs_path_text) {
    CHECK(fs::join("/a", "b") == "/a/b");
    CHECK(fs::join("/a/", "b") == "/a/b");
    CHECK(fs::join("/a/", "/b") == "/a/b");
    CHECK(fs::join("/", "b") == "/b");
    CHECK(fs::parent("/") == "/");
    CHECK(fs::parent("/x") == "/");
    CHECK(fs::parent("/x/y") == "/x");
    CHECK(fs::parent("/x/y/") == "/x");
    CHECK(fs::normalize("/a/b/../c/./d//") == "/a/c/d");
    CHECK(fs::normalize("/..") == "/");
    CHECK(fs::normalize("/a/../..") == "/");
    CHECK(fs::normalize("") == "/");
    CHECK(fs::normalize("x/y", "/base") == "/base/x/y");
    CHECK(fs::normalize("../z", "/base/q") == "/base/z");
    CHECK(fs::normalize("/abs", "/base") == "/abs");
    CHECK(fs::normalize("//a///b") == "/a/b");
    CHECK(fs::current_directory().front() == '/');
    CHECK(!fs::home_directory().empty());
}

TEST_CASE(fs_format_size) {
    CHECK(fs::format_size(0U) == "0 B");
    CHECK(fs::format_size(512U) == "512 B");
    CHECK(fs::format_size(1023U) == "1023 B");
    CHECK(fs::format_size(1024U) == "1.0 KiB");
    CHECK(fs::format_size(1536U) == "1.5 KiB");
    CHECK(fs::format_size(1024ULL * 1024ULL) == "1.0 MiB");
    CHECK(fs::format_size((3ULL * 1024ULL * 1024ULL) + (1024ULL * 1024ULL / 5ULL) + 1024ULL) == "3.2 MiB");
    CHECK(fs::format_size(1024ULL * 1024ULL * 1024ULL) == "1.0 GiB");
    CHECK(fs::format_size((1024ULL * 1024ULL * 1024ULL * 1024ULL * 2ULL) + (1024ULL * 1024ULL * 1024ULL * 300ULL)) ==
          "2.2 TiB");
    CHECK(fs::format_size(~0ULL).substr(fs::format_size(~0ULL).size() - 3U) == "TiB");
}

TEST_CASE(fs_list_directory) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    CHECK(write_file(tmp.at("a.txt"), "hello", 0644));
    CHECK(write_file(tmp.at(".hidden"), "x"));
    CHECK(write_file(tmp.at("run.sh"), "#!/bin/sh\n", 0755));
    CHECK(make_dir(tmp.at("sub")));
    CHECK(::symlink("sub", tmp.at("link_dir").c_str()) == 0);
    CHECK(::symlink("a.txt", tmp.at("link_file").c_str()) == 0);

    std::vector<fs::Entry> entries{};
    CHECK(fs::list_directory(tmp.path(), false, entries) == Status::kOk);
    CHECK(entries.size() == 5U);
    CHECK(fs::list_directory(tmp.path(), true, entries) == Status::kOk);
    CHECK(entries.size() == 6U);
    for (const fs::Entry& entry : entries) {
        if (entry.name == "a.txt") {
            CHECK(entry.type == fs::EntryType::kFile);
            CHECK(entry.size == 5U);
            CHECK(entry.mode == 0644U);
            CHECK(!entry.executable);
        } else if (entry.name == "run.sh") {
            CHECK(entry.executable);
        } else if (entry.name == "sub") {
            CHECK(entry.type == fs::EntryType::kDirectory);
        } else if (entry.name == "link_dir") {
            CHECK(entry.type == fs::EntryType::kSymlink);
            CHECK(entry.link_to_directory);
        } else if (entry.name == "link_file") {
            CHECK(entry.type == fs::EntryType::kSymlink);
            CHECK(!entry.link_to_directory);
        }
    }
    CHECK(fs::list_directory(tmp.path(), true, entries, 3U) == Status::kResourceLimit);
    CHECK(entries.size() == 3U);
    CHECK(fs::list_directory(tmp.at("nope"), true, entries) == Status::kNotFound);
    CHECK(fs::list_directory(tmp.at("a.txt"), true, entries) == Status::kInvalidArgument);
}

TEST_CASE(fs_sort_entries) {
    std::vector<fs::Entry> entries{};
    entries.push_back(make_entry("file10", fs::EntryType::kFile, 5U, 30));
    entries.push_back(make_entry("File2", fs::EntryType::kFile, 50U, 10));
    entries.push_back(make_entry("zdir", fs::EntryType::kDirectory, 4096U, 20));
    entries.push_back(make_entry("adir", fs::EntryType::kDirectory, 4096U, 40));
    entries.push_back(make_entry("b.txt", fs::EntryType::kFile, 7U, 50));
    entries.push_back(make_entry("a.zip", fs::EntryType::kFile, 9U, 60));
    fs::Entry link{make_entry("mlink", fs::EntryType::kSymlink)};
    link.link_to_directory = true;
    entries.push_back(link);

    fs::sort_entries(entries, fs::SortKey::kName, false);
    CHECK(names(entries) == "adir,mlink,zdir,a.zip,b.txt,File2,file10,");
    fs::sort_entries(entries, fs::SortKey::kName, true);
    CHECK(names(entries) == "zdir,mlink,adir,file10,File2,b.txt,a.zip,");
    fs::sort_entries(entries, fs::SortKey::kSize, false);
    CHECK(names(entries).substr(names(entries).find("file10")) == "file10,b.txt,a.zip,File2,");
    fs::sort_entries(entries, fs::SortKey::kModified, false);
    CHECK(names(entries).substr(names(entries).find("File2")) == "File2,file10,b.txt,a.zip,");
    fs::sort_entries(entries, fs::SortKey::kExtension, false);
    CHECK(names(entries).substr(names(entries).find("File2")) == "File2,file10,b.txt,a.zip,");
}

TEST_CASE(fs_read_head) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    std::string out{};
    bool binary{true};
    CHECK(write_file(tmp.at("t.txt"), "hello world\n"));
    CHECK(fs::read_head(tmp.at("t.txt"), 5U, out, binary) == Status::kOk);
    CHECK(out == "hello");
    CHECK(!binary);
    CHECK(write_file(tmp.at("u.txt"), "h\xC3\xA9llo \xE2\x82\xAC"));
    CHECK(fs::read_head(tmp.at("u.txt"), 100U, out, binary) == Status::kOk);
    CHECK(!binary);
    CHECK(fs::read_head(tmp.at("u.txt"), 8U, out, binary) == Status::kOk);  // cuts the euro sign
    CHECK(!binary);
    CHECK(write_file(tmp.at("b.bin"), std::string{"ab\0cd", 5U}));
    CHECK(fs::read_head(tmp.at("b.bin"), 100U, out, binary) == Status::kOk);
    CHECK(binary);
    CHECK(write_file(tmp.at("bad.bin"), "\xFF\xFE\xFD\xFC\xFB\xFA\xF9 text"));
    CHECK(fs::read_head(tmp.at("bad.bin"), 100U, out, binary) == Status::kOk);
    CHECK(binary);
    CHECK(fs::read_head(tmp.at("missing"), 100U, out, binary) == Status::kNotFound);
    CHECK(::symlink("t.txt", tmp.at("l").c_str()) == 0);
    CHECK(fs::read_head(tmp.at("l"), 100U, out, binary) == Status::kInvalidArgument);
    CHECK(fs::read_head(tmp.path(), 100U, out, binary) == Status::kInvalidArgument);
    CHECK(::mkfifo(tmp.at("fifo").c_str(), 0600) == 0);
    CHECK(fs::read_head(tmp.at("fifo"), 100U, out, binary) == Status::kInvalidArgument);
}

TEST_CASE(fs_make_directory_and_rename) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    CHECK(fs::make_directory(tmp.at("d")) == Status::kOk);
    CHECK(fs::make_directory(tmp.at("d")) == Status::kAlreadyExists);
    CHECK(fs::make_directory(tmp.at("x/y")) == Status::kNotFound);
    CHECK(write_file(tmp.at("a"), "A"));
    CHECK(write_file(tmp.at("b"), "B"));
    CHECK(fs::rename_entry(tmp.at("a"), tmp.at("b")) == Status::kAlreadyExists);
    std::string text{};
    CHECK(read_file(tmp.at("b"), text));
    CHECK(text == "B");
    CHECK(exists(tmp.at("a")));
    CHECK(fs::rename_entry(tmp.at("a"), tmp.at("c")) == Status::kOk);
    CHECK(!exists(tmp.at("a")));
    CHECK(fs::rename_entry(tmp.at("c"), tmp.at("d")) == Status::kAlreadyExists);  // onto a directory
    CHECK(fs::rename_entry(tmp.at("d"), tmp.at("b")) == Status::kAlreadyExists);  // directory onto a file
    CHECK(fs::rename_entry(tmp.at("d"), tmp.at("e")) == Status::kOk);
    CHECK(fs::rename_entry(tmp.at("nope"), tmp.at("f")) == Status::kNotFound);
}

TEST_CASE(fs_copy_file_link_and_tree) {
    const TempDir tmp{};
    const TempDir outside{};
    REQUIRE(!tmp.path().empty());
    REQUIRE(!outside.path().empty());
    CHECK(write_file(outside.at("secret"), "outside"));

    CHECK(write_file(tmp.at("f"), std::string(300000U, 'x'), 0640));
    const std::array<timeval, 2> times{{{1000000000, 0}, {1100000000, 0}}};
    CHECK(::utimes(tmp.at("f").c_str(), times.data()) == 0);
    CHECK(fs::copy_entry(tmp.at("f"), tmp.at("g"), fs::OpContext{}) == Status::kOk);
    struct stat a{};
    struct stat b{};
    CHECK(::stat(tmp.at("f").c_str(), &a) == 0);
    CHECK(::stat(tmp.at("g").c_str(), &b) == 0);
    CHECK((b.st_mode & 07777) == 0640U);
    CHECK(b.st_mtim.tv_sec == 1100000000);
    CHECK(b.st_size == 300000);
    CHECK(fs::copy_entry(tmp.at("f"), tmp.at("g"), fs::OpContext{}) == Status::kAlreadyExists);
    CHECK(fs::copy_entry(tmp.at("nope"), tmp.at("h"), fs::OpContext{}) == Status::kNotFound);

    CHECK(::symlink(outside.path().c_str(), tmp.at("lnk").c_str()) == 0);
    CHECK(fs::copy_entry(tmp.at("lnk"), tmp.at("lnk2"), fs::OpContext{}) == Status::kOk);
    struct stat l{};
    CHECK(::lstat(tmp.at("lnk2").c_str(), &l) == 0);
    CHECK(S_ISLNK(l.st_mode));

    // A tree with a read-only directory, a link to the outside directory and a FIFO (skipped).
    CHECK(make_dir(tmp.at("t")));
    CHECK(make_dir(tmp.at("t/sub")));
    CHECK(write_file(tmp.at("t/sub/x"), "xx", 0600));
    CHECK(write_file(tmp.at("t/top"), "top", 0755));
    CHECK(::symlink(outside.path().c_str(), tmp.at("t/out").c_str()) == 0);
    CHECK(::mkfifo(tmp.at("t/fifo").c_str(), 0600) == 0);
    CHECK(::chmod(tmp.at("t/sub").c_str(), 0555) == 0);
    std::vector<std::string> skipped{};
    fs::OpContext context{};
    context.progress = [&skipped](std::uint64_t, std::uint64_t, std::string_view current) {
        if (current.substr(0U, 8U) == "skipped:") {
            skipped.emplace_back(current);
        }
    };
    CHECK(fs::copy_entry(tmp.at("t"), tmp.at("t2"), context) == Status::kOk);
    CHECK(skipped.size() == 1U);
    CHECK(!exists(tmp.at("t2/fifo")));
    struct stat d{};
    CHECK(::stat(tmp.at("t2/sub").c_str(), &d) == 0);
    CHECK((d.st_mode & 07777) == 0555U);
    std::string text{};
    CHECK(read_file(tmp.at("t2/sub/x"), text));
    CHECK(text == "xx");
    CHECK(::stat(tmp.at("t2/top").c_str(), &d) == 0);
    CHECK((d.st_mode & 07777) == 0755U);
    CHECK(::lstat(tmp.at("t2/out").c_str(), &l) == 0);
    CHECK(S_ISLNK(l.st_mode));
    CHECK(exists(outside.at("secret")));
    CHECK(::chmod(tmp.at("t/sub").c_str(), 0755) == 0);
    CHECK(::chmod(tmp.at("t2/sub").c_str(), 0755) == 0);

    // Into itself, cancelled, too deep.
    CHECK(fs::copy_entry(tmp.at("t"), tmp.at("t/sub/copy"), fs::OpContext{}) == Status::kInvalidArgument);
    const std::atomic<bool> cancel{true};
    fs::OpContext cancelled{};
    cancelled.cancel = &cancel;
    CHECK(fs::copy_entry(tmp.at("t"), tmp.at("t3"), cancelled) == Status::kInterrupted);
    fs::OpContext shallow{};
    shallow.max_depth = 1U;
    CHECK(fs::copy_entry(tmp.at("t"), tmp.at("t4"), shallow) == Status::kResourceLimit);
}

TEST_CASE(fs_move_entry) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    CHECK(make_dir(tmp.at("d")));
    CHECK(write_file(tmp.at("d/f"), "data"));
    CHECK(fs::move_entry(tmp.at("d"), tmp.at("e"), fs::OpContext{}) == Status::kOk);
    CHECK(!exists(tmp.at("d")));
    std::string text{};
    CHECK(read_file(tmp.at("e/f"), text));
    CHECK(text == "data");
    CHECK(write_file(tmp.at("x"), "X"));
    CHECK(fs::move_entry(tmp.at("x"), tmp.at("e"), fs::OpContext{}) == Status::kAlreadyExists);
    CHECK(exists(tmp.at("x")));
}

namespace {

/// Whether @p a and @p b are on different devices.
bool on_other_devices(const std::string& a, const std::string& b) {
    struct stat sa{};
    struct stat sb{};
    return (::stat(a.c_str(), &sa) == 0) && (::stat(b.c_str(), &sb) == 0) && (sa.st_dev != sb.st_dev);
}

bool append_file(const std::string& path, const std::string& content) {
    const int fd{::open(path.c_str(), O_WRONLY | O_APPEND | O_CLOEXEC)};
    if (fd < 0) {
        return false;
    }
    const ssize_t n{::write(fd, content.data(), content.size())};
    static_cast<void>(::close(fd));
    return n == static_cast<ssize_t>(content.size());
}

/// The paths progress reported with @p prefix, in the order they came.
fs::OpContext collecting(const std::string& prefix, std::vector<std::string>& out) {
    fs::OpContext context{};
    context.progress = [prefix, &out](std::uint64_t, std::uint64_t, const std::string_view current) {
        if (current.substr(0U, prefix.size()) == prefix) {
            out.emplace_back(current.substr(prefix.size()));
        }
    };
    return context;
}

/// A directory for the tests that need two file systems: /dev/shm is one of its own on Linux.
const std::string kOtherFileSystem{"/dev/shm"};

/// Gives @p path a modification time of long ago, as cp -p, rsync and tar do.
bool make_old(const std::string& path) {
    const std::array<timespec, 2> times{{{1000000000, 0}, {1000000000, 0}}};
    return ::utimensat(AT_FDCWD, path.c_str(), times.data(), AT_SYMLINK_NOFOLLOW) == 0;
}

/// Lets the clock of the file system go on (its ticks are 10 ms at most): what is changed from now on has another time.
void next_tick() {
    std::this_thread::sleep_for(std::chrono::milliseconds{50});
}

/// Moves @p from to @p to and calls @p change once, as soon as the first bytes have been copied.
Status move_while(const std::string& from, const std::string& to, const std::function<void()>& change) {
    bool changed{false};
    fs::OpContext context{};
    context.progress = [&changed, &change](std::uint64_t, std::uint64_t, std::string_view) {
        if (!changed) {
            changed = true;
            change();
        }
    };
    const Status status{fs::move_entry(from, to, context)};
    CHECK(changed);
    return status;
}

}  // namespace

// A copy takes the file as far as it goes, not as far as its size said when it was opened.
TEST_CASE(fs_copy_reads_to_the_end_of_the_file) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    const std::string start(300000U, 'x');
    CHECK(write_file(tmp.at("log"), start));
    bool appended{false};
    fs::OpContext context{};
    context.progress = [&](std::uint64_t, std::uint64_t, std::string_view) {
        if (!appended) {
            appended = append_file(tmp.at("log"), "a late line\n");
        }
    };
    CHECK(fs::copy_entry(tmp.at("log"), tmp.at("copy"), context) == Status::kOk);
    CHECK(appended);
    std::string text{};
    CHECK(read_file(tmp.at("copy"), text));
    CHECK(text == start + "a late line\n");

#if defined(__linux__)
    // Files of /proc say they hold 0 bytes.
    CHECK(fs::copy_entry("/proc/self/status", tmp.at("status"), fs::OpContext{}) == Status::kOk);
    CHECK(read_file(tmp.at("status"), text));
    CHECK(text.find("Pid:") != std::string::npos);
#endif
}

// A set-user-ID program runs with its owner's rights: a copy that belongs to somebody else must not.
TEST_CASE(fs_copy_drops_set_id_bits_for_another_owner) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    CHECK(write_file(tmp.at("own"), "#!/bin/sh\n"));
    CHECK(::chmod(tmp.at("own").c_str(), 06755) == 0);
    CHECK(fs::copy_entry(tmp.at("own"), tmp.at("own_copy"), fs::OpContext{}) == Status::kOk);
    struct stat info{};
    CHECK(::stat(tmp.at("own_copy").c_str(), &info) == 0);
    CHECK((info.st_mode & 07777) == 06755U);  // the owner is the same: nothing is gained

    // Root gives a file to somebody else (not where a user namespace has no other user); others take one of the system.
    std::string source{tmp.at("other")};
    CHECK(write_file(source, "#!/bin/sh\n"));
    if ((::geteuid() != 0U) || (::chown(source.c_str(), 65534U, 65534U) != 0)) {
        source.clear();
        for (const char* const candidate : {"/usr/bin/passwd", "/usr/bin/su", "/usr/bin/mount", "/bin/su"}) {
            if ((::stat(candidate, &info) == 0) && S_ISREG(info.st_mode) && ((info.st_mode & S_ISUID) != 0U) &&
                (info.st_uid != ::geteuid()) && (::access(candidate, R_OK) == 0)) {
                source = candidate;
                break;
            }
        }
    } else {
        CHECK(::chmod(source.c_str(), 06755) == 0);
    }
    if (source.empty()) {
        std::printf("  (skipped: no readable set-user-ID file of another user here)\n");
        return;
    }
    struct stat original{};
    CHECK(::stat(source.c_str(), &original) == 0);
    CHECK(fs::copy_entry(source, tmp.at("copy"), fs::OpContext{}) == Status::kOk);
    CHECK(::stat(tmp.at("copy").c_str(), &info) == 0);
    CHECK((info.st_mode & (S_ISUID | S_ISGID)) == 0U);
    CHECK((info.st_mode & 0777) == (original.st_mode & 0777));
}

TEST_CASE(fs_move_to_another_file_system) {
    const TempDir tmp{};
    const TempDir other{kOtherFileSystem};
    REQUIRE(!tmp.path().empty());
    if (other.path().empty() || !on_other_devices(tmp.path(), other.path())) {
        std::printf("  (skipped: /dev/shm is not another file system here)\n");
        return;
    }
    CHECK(make_dir(tmp.at("t")));
    CHECK(make_dir(tmp.at("t/sub")));
    CHECK(write_file(tmp.at("t/sub/x"), "xx", 0600));
    CHECK(write_file(tmp.at("t/empty"), ""));
    CHECK(::symlink("sub/x", tmp.at("t/link").c_str()) == 0);
    CHECK(fs::rename_entry(tmp.at("t"), other.at("t")) == Status::kNotSupported);
    CHECK(fs::move_entry(tmp.at("t"), other.at("t"), fs::OpContext{}) == Status::kOk);
    CHECK(!exists(tmp.at("t")));
    std::string text{};
    CHECK(read_file(other.at("t/sub/x"), text));
    CHECK(text == "xx");
    CHECK(exists(other.at("t/empty")));
    CHECK(exists(other.at("t/link")));

    CHECK(write_file(tmp.at("f"), "one"));
    CHECK(fs::move_entry(tmp.at("f"), other.at("f"), fs::OpContext{}) == Status::kOk);
    CHECK(!exists(tmp.at("f")));
    CHECK(read_file(other.at("f"), text));
    CHECK(text == "one");

    // Two names of one file: deleting the first changes the time of the second, which is in the copy all the same.
    CHECK(make_dir(tmp.at("links")));
    CHECK(write_file(tmp.at("links/a"), "one"));
    CHECK(::link(tmp.at("links/a").c_str(), tmp.at("links/b").c_str()) == 0);
    next_tick();
    CHECK(fs::move_entry(tmp.at("links"), other.at("links"), fs::OpContext{}) == Status::kOk);
    CHECK(!exists(tmp.at("links")));
    struct stat first{};
    struct stat second{};
    CHECK(::stat(other.at("links/a").c_str(), &first) == 0);
    CHECK(::stat(other.at("links/b").c_str(), &second) == 0);
    CHECK(first.st_ino == second.st_ino);

    // Cancelled while it copies: the source is whole.
    CHECK(make_dir(tmp.at("g")));
    for (const char* const name : {"g/a", "g/b", "g/c"}) {
        CHECK(write_file(tmp.at(name), "two"));
    }
    std::atomic<bool> cancel{false};
    fs::OpContext cancelled{};
    cancelled.cancel = &cancel;
    cancelled.progress = [&cancel](std::uint64_t, std::uint64_t, std::string_view) { cancel.store(true); };
    CHECK(fs::move_entry(tmp.at("g"), other.at("g"), cancelled) == Status::kInterrupted);
    CHECK(exists(other.at("g")));  // the copy had begun
    for (const char* const name : {"g/a", "g/b", "g/c"}) {
        CHECK(read_file(tmp.at(name), text));
        CHECK(text == "two");
    }
}

// Across file systems a move is a copy and a delete: nothing may be deleted that is not in the copy.
TEST_CASE(fs_move_keeps_what_the_copy_lacks) {
    const TempDir tmp{};
    const TempDir other{kOtherFileSystem};
    REQUIRE(!tmp.path().empty());
    if (other.path().empty() || !on_other_devices(tmp.path(), other.path())) {
        std::printf("  (skipped: /dev/shm is not another file system here)\n");
        return;
    }
    CHECK(make_dir(tmp.at("t")));
    CHECK(make_dir(tmp.at("t/run")));
    CHECK(make_dir(tmp.at("t/done")));
    CHECK(::mkfifo(tmp.at("t/run/pipe").c_str(), 0600) == 0);
    CHECK(write_file(tmp.at("t/run/pid"), "7"));
    CHECK(write_file(tmp.at("t/done/x"), "x"));
    std::vector<std::string> kept{};
    CHECK(fs::move_entry(tmp.at("t"), other.at("t"), collecting("kept: ", kept)) == Status::kPermissionDenied);
    CHECK(kept == (std::vector<std::string>{tmp.at("t/run/pipe")}));
    CHECK(exists(tmp.at("t/run/pipe")));
    CHECK(!exists(tmp.at("t/run/pid")));  // the rest has moved
    CHECK(!exists(tmp.at("t/done")));
    std::string text{};
    CHECK(read_file(other.at("t/run/pid"), text));
    CHECK(text == "7");
    CHECK(!exists(other.at("t/run/pipe")));

    // A file that is written to after it was copied, while the next one is, and a file that is new since.
    CHECK(make_dir(tmp.at("logs")));
    CHECK(write_file(tmp.at("logs/a"), "first\n"));
    CHECK(write_file(tmp.at("logs/b"), "first\n"));
    std::string earlier{};
    bool changed{false};
    fs::OpContext context{};
    context.progress = [&](std::uint64_t, std::uint64_t, const std::string_view current) {
        if (earlier.empty()) {
            earlier = current;
        } else if (!changed && (current != earlier)) {
            changed = append_file(earlier, "second\n") && write_file(tmp.at("logs/new"), "new") &&
                      make_dir(tmp.at("logs/newdir"));
        } else {
            // Copying the same file, or deleting.
        }
    };
    CHECK(fs::move_entry(tmp.at("logs"), other.at("logs"), context) == Status::kPermissionDenied);
    REQUIRE(changed);
    CHECK(read_file(earlier, text));
    CHECK(text == "first\nsecond\n");  // its new line is nowhere else
    CHECK(read_file(tmp.at("logs/new"), text));
    CHECK(text == "new");
    CHECK(exists(tmp.at("logs/newdir")));
    CHECK(exists(other.at("logs/a")));
    CHECK(exists(other.at("logs/b")));
    CHECK(exists(tmp.at("logs/a")) != exists(tmp.at("logs/b")));  // the other one has moved

    // The same for a single file.
    CHECK(write_file(tmp.at("log"), "first\n"));
    CHECK(move_while(tmp.at("log"), other.at("log"), [&]() { CHECK(append_file(tmp.at("log"), "second\n")); }) ==
          Status::kPermissionDenied);
    CHECK(read_file(tmp.at("log"), text));
    CHECK(text == "first\nsecond\n");
}

// A file with two names that changes after the copy of the first: that copy does not have what the file holds now. So
// the first name stays; the second is copied as it is now, and goes.
TEST_CASE(fs_move_keeps_a_linked_file_that_changed) {
    const TempDir tmp{};
    const TempDir other{kOtherFileSystem};
    REQUIRE(!tmp.path().empty());
    if (other.path().empty() || !on_other_devices(tmp.path(), other.path())) {
        std::printf("  (skipped: /dev/shm is not another file system here)\n");
        return;
    }
    CHECK(make_dir(tmp.at("t")));
    CHECK(write_file(tmp.at("t/a"), "old"));
    CHECK(::link(tmp.at("t/a").c_str(), tmp.at("t/b").c_str()) == 0);
    CHECK(move_while(tmp.at("t"), other.at("t"), [&]() { CHECK(append_file(tmp.at("t/a"), " and new")); }) ==
          Status::kPermissionDenied);
    std::size_t left{0U};
    for (const char* const name : {"t/a", "t/b"}) {  // which of them is read first is up to the system
        const bool stayed{exists(tmp.at(name))};
        left += stayed ? 1U : 0U;
        std::string text{};
        CHECK(read_file(stayed ? tmp.at(name) : other.at(name), text));
        CHECK(text == "old and new");
        CHECK(exists(other.at(name)));
    }
    CHECK(left == 1U);
}

// A change need not show in the size of a file, nor in its modification time.
TEST_CASE(fs_move_keeps_a_file_that_changed_unseen) {
    const TempDir tmp{};
    const TempDir other{kOtherFileSystem};
    REQUIRE(!tmp.path().empty());
    if (other.path().empty() || !on_other_devices(tmp.path(), other.path())) {
        std::printf("  (skipped: /dev/shm is not another file system here)\n");
        return;
    }
    CHECK(write_file(tmp.at("same_size"), "port=80"));
    CHECK(write_file(tmp.at("replaced"), "port=80"));
    CHECK(make_old(tmp.at("same_size")) && make_old(tmp.at("replaced")));
    next_tick();
    std::string text{};
    CHECK(move_while(tmp.at("same_size"), other.at("same_size"),
                     [&]() { CHECK(write_file(tmp.at("same_size"), "port=81")); }) == Status::kPermissionDenied);
    CHECK(read_file(tmp.at("same_size"), text));
    CHECK(text == "port=81");
    // Another file is put in its place, with the size and the modification time of the one before.
    CHECK(move_while(tmp.at("replaced"), other.at("replaced"), [&]() {
              CHECK(write_file(tmp.at("new"), "port=82"));
              CHECK(make_old(tmp.at("new")));
              CHECK(::rename(tmp.at("new").c_str(), tmp.at("replaced").c_str()) == 0);
          }) == Status::kPermissionDenied);
    CHECK(read_file(tmp.at("replaced"), text));
    CHECK(text == "port=82");
    // A directory in the place of the file.
    CHECK(write_file(tmp.at("file"), "x"));
    CHECK(move_while(tmp.at("file"), other.at("file"), [&]() {
              CHECK(::unlink(tmp.at("file").c_str()) == 0);
              CHECK(make_dir(tmp.at("file")));
          }) == Status::kPermissionDenied);
    CHECK(exists(tmp.at("file")));
}

// What cannot be deleted from the source stays, and is named; the rest has moved all the same. What cannot go at all is
// not copied in the first place.
TEST_CASE(fs_move_names_what_it_could_not_delete) {
    const TempDir tmp{};
    const TempDir other{kOtherFileSystem};
    REQUIRE(!tmp.path().empty());
    if (other.path().empty() || !on_other_devices(tmp.path(), other.path())) {
        std::printf("  (skipped: /dev/shm is not another file system here)\n");
        return;
    }
    CHECK(make_dir(tmp.at("home")));
    CHECK(write_file(tmp.at("home/doc"), "d"));
    {
        const EnvGuard guard{"HOME", tmp.at("home")};
        CHECK(fs::move_entry(tmp.at("home"), other.at("home"), fs::OpContext{}) == Status::kPermissionDenied);
        CHECK(fs::move_entry(tmp.at("home/../home/doc"), other.at("doc"), fs::OpContext{}) == Status::kInvalidArgument);
    }
    CHECK(exists(tmp.at("home/doc")));
    CHECK(!exists(other.at("home")));
    CHECK(!exists(other.at("doc")));
    if (::geteuid() == 0U) {
        std::printf("  (skipped in part: root may delete from a read-only directory)\n");
        return;
    }
    CHECK(make_dir(tmp.at("t")));
    CHECK(make_dir(tmp.at("t/locked")));
    for (const char* const name : {"t/a", "t/locked/f", "t/z"}) {
        CHECK(write_file(tmp.at(name), "x"));
    }
    CHECK(::chmod(tmp.at("t/locked").c_str(), 0555) == 0);
    std::vector<std::string> kept{};
    CHECK(fs::move_entry(tmp.at("t"), other.at("t"), collecting("kept: ", kept)) == Status::kPermissionDenied);
    CHECK(kept == (std::vector<std::string>{tmp.at("t/locked/f")}));
    CHECK(exists(tmp.at("t/locked/f")));
    CHECK(!exists(tmp.at("t/a")));
    CHECK(!exists(tmp.at("t/z")));
    CHECK(exists(other.at("t/a")) && exists(other.at("t/locked/f")) && exists(other.at("t/z")));

    kept.clear();
    CHECK(fs::move_entry(tmp.at("t/locked/f"), other.at("f"), collecting("kept: ", kept)) == Status::kPermissionDenied);
    CHECK(kept.empty());
    CHECK(exists(tmp.at("t/locked/f")));
    CHECK(!exists(other.at("f")));
    CHECK(::chmod(tmp.at("t/locked").c_str(), 0755) == 0);  // so that they can be removed
    CHECK(::chmod(other.at("t/locked").c_str(), 0755) == 0);
}

// A directory cannot be copied into itself, whatever path leads there: it would be copied again and again.
TEST_CASE(fs_copy_refuses_a_directory_into_itself) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    CHECK(make_dir(tmp.at("a")));
    CHECK(make_dir(tmp.at("a/sub")));
    CHECK(write_file(tmp.at("a/x"), "x"));
    CHECK(::symlink("a", tmp.at("link").c_str()) == 0);
    CHECK(::symlink("a/sub", tmp.at("deep").c_str()) == 0);
    for (const char* const target : {"a/copy", "a/sub/copy", "link/copy", "link/sub/copy", "deep/copy"}) {
        CHECK(fs::copy_entry(tmp.at("a"), tmp.at(target), fs::OpContext{}) == Status::kInvalidArgument);
        CHECK(!exists(tmp.at(target)));
    }
    CHECK(fs::copy_entry(tmp.at("link/sub"), tmp.at("a/copy"), fs::OpContext{}) == Status::kOk);  // beside it: fine
    CHECK(fs::copy_entry(tmp.at("a"), tmp.at("ab"), fs::OpContext{}) == Status::kOk);
}

TEST_CASE(fs_copy_keeps_links_holes_and_attributes) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    CHECK(make_dir(tmp.at("t")));
    CHECK(make_dir(tmp.at("t/sub")));
    CHECK(write_file(tmp.at("t/a"), "one file"));
    CHECK(::link(tmp.at("t/a").c_str(), tmp.at("t/sub/b").c_str()) == 0);
    CHECK(::link(tmp.at("t/a").c_str(), tmp.at("outside").c_str()) == 0);
    // Data in the middle and holes around it: a copy that writes the zeros could fill the disk.
    constexpr off_t kSize{8 << 20};
    const std::string data(10000U, 'd');
    const int fd{::open(tmp.at("t/holes").c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644)};
    REQUIRE(fd >= 0);
    CHECK(::pwrite(fd, data.data(), data.size(), kSize / 2) == static_cast<ssize_t>(data.size()));
    CHECK(::ftruncate(fd, kSize) == 0);
    CHECK(::close(fd) == 0);
#if defined(__linux__)
    const bool attributes{::setxattr(tmp.at("t/a").c_str(), "user.bord", "noted", 5U, 0) == 0};
    CHECK(!attributes || (::setxattr(tmp.at("t/sub").c_str(), "user.bord", "too", 3U, 0) == 0));
    // An access list as the kernel takes it, a version and then entries: tag, permissions, user.
    const std::array<unsigned char, 44> list{
        2,    0, 0, 0,                                // version 2
        0x01, 0, 6, 0, 0xFF, 0xFF, 0xFF, 0xFF,        // the owner: rw
        0x02, 0, 4, 0, 0x39, 0x30, 0,    0,           // user 12345: r
        0x04, 0, 4, 0, 0xFF, 0xFF, 0xFF, 0xFF,        // the group: r
        0x10, 0, 4, 0, 0xFF, 0xFF, 0xFF, 0xFF,        // the mask: r
        0x20, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF};       // others: nothing
    const char* const list_name{"system.posix_acl_access"};
    const bool lists{::setxattr(tmp.at("t/holes").c_str(), list_name, list.data(), list.size(), 0) == 0};
#endif

    std::vector<std::string> lost{};
    CHECK(fs::copy_entry(tmp.at("t"), tmp.at("copy"), collecting("not kept: ", lost)) == Status::kOk);
    CHECK(lost.empty());
    struct stat a{};
    struct stat b{};
    CHECK(::stat(tmp.at("copy/a").c_str(), &a) == 0);
    CHECK(::stat(tmp.at("copy/sub/b").c_str(), &b) == 0);
    CHECK(a.st_ino == b.st_ino);
    CHECK(a.st_nlink == 2U);  // the third name is not in the tree

    struct stat source{};
    CHECK(::stat(tmp.at("t/holes").c_str(), &source) == 0);
    CHECK(::stat(tmp.at("copy/holes").c_str(), &b) == 0);
    CHECK(b.st_size == kSize);
    CHECK((source.st_blocks > 1000) || (b.st_blocks < 1000));  // as long as the file system has holes: 0.5 MB, not 8
    std::string text{};
    CHECK(read_file(tmp.at("copy/holes"), text));
    CHECK(text.size() == static_cast<std::size_t>(kSize));
    CHECK(text.find(data) == static_cast<std::size_t>(kSize / 2));
    CHECK(text.find_first_not_of('\0') == static_cast<std::size_t>(kSize / 2));
    CHECK(text.find_last_not_of('\0') == (static_cast<std::size_t>(kSize / 2) + data.size() - 1U));
#if defined(__linux__)
    std::array<char, 64> value{};
    if (attributes) {
        CHECK(::getxattr(tmp.at("copy/sub/b").c_str(), "user.bord", value.data(), value.size()) == 5);
        CHECK(std::string(value.data(), 5U) == "noted");
        CHECK(::getxattr(tmp.at("copy/sub").c_str(), "user.bord", value.data(), value.size()) == 3);
    } else {
        std::printf("  (skipped in part: no user attributes on this file system)\n");
    }
    if (lists) {
        CHECK(::getxattr(tmp.at("copy/holes").c_str(), list_name, value.data(), value.size()) == 44);
        CHECK(std::memcmp(value.data(), list.data(), list.size()) == 0);
    } else {
        std::printf("  (skipped in part: no access lists on this file system)\n");
    }
#endif
}

TEST_CASE(fs_directory_lock_is_for_one_at_a_time) {
    const TempDir dir{};
    const auto begun{std::chrono::steady_clock::now()};
    {
        const bord::fs::DirectoryLock first{dir.path(), std::chrono::milliseconds{0}};
        CHECK(first.held());
        const bord::fs::DirectoryLock second{dir.path(), std::chrono::milliseconds{50}};
        CHECK(!second.held());
        CHECK((std::chrono::steady_clock::now() - begun) >= std::chrono::milliseconds{50});
    }
    const bord::fs::DirectoryLock third{dir.path(), std::chrono::milliseconds{0}};
    CHECK(third.held());
    const bord::fs::DirectoryLock nowhere{dir.path() + "/missing", std::chrono::milliseconds{50}};
    CHECK(!nowhere.held());
}

// A file with two names that changes between the copy of the first and the second: the second gets what is in it now,
// not a link to the older copy. The same holds for another file that got the inode number of one that is gone.
TEST_CASE(fs_copy_links_only_what_is_still_the_same) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    CHECK(make_dir(tmp.at("t")));
    CHECK(write_file(tmp.at("t/a"), "old"));
    CHECK(::link(tmp.at("t/a").c_str(), tmp.at("t/b").c_str()) == 0);
    bool changed{false};
    fs::OpContext context{};
    context.progress = [&](std::uint64_t /*done*/, std::uint64_t /*total*/, const std::string_view /*current*/) {
        if (!changed) {
            changed = true;
            CHECK(write_file(tmp.at("t/a"), "longer and new"));
        }
    };
    CHECK(fs::copy_entry(tmp.at("t"), tmp.at("copy"), context) == Status::kOk);
    std::string a{};
    std::string b{};
    CHECK(read_file(tmp.at("copy/a"), a));
    CHECK(read_file(tmp.at("copy/b"), b));
    CHECK(changed);
    CHECK((a == "longer and new") || (b == "longer and new"));  // which of them is read first is up to the system
}

#if defined(__linux__)
// An access list that lets nobody write comes last: the other attributes could not be set after it.
TEST_CASE(fs_copy_keeps_attributes_beside_a_read_only_list) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    CHECK(write_file(tmp.at("f"), "f"));
    const std::array<unsigned char, 44> list{2,    0, 0, 0,                          // version 2
                                             0x01, 0, 4, 0, 0xFF, 0xFF, 0xFF, 0xFF,  // the owner: r
                                             0x02, 0, 4, 0, 0x39, 0x30, 0,    0,     // user 12345: r
                                             0x04, 0, 4, 0, 0xFF, 0xFF, 0xFF, 0xFF,  // the group: r
                                             0x10, 0, 4, 0, 0xFF, 0xFF, 0xFF, 0xFF,  // the mask: r
                                             0x20, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF};
    if ((::setxattr(tmp.at("f").c_str(), "user.bord", "noted", 5U, 0) != 0) ||
        (::setxattr(tmp.at("f").c_str(), "system.posix_acl_access", list.data(), list.size(), 0) != 0)) {
        std::printf("  (skipped: no attributes and access lists on this file system)\n");
        return;
    }
    std::vector<std::string> lost{};
    CHECK(fs::copy_entry(tmp.at("f"), tmp.at("copy"), collecting("not kept: ", lost)) == Status::kOk);
    CHECK(lost.empty());
    std::array<char, 64> value{};
    CHECK(::getxattr(tmp.at("copy").c_str(), "user.bord", value.data(), value.size()) == 5);
    CHECK(::getxattr(tmp.at("copy").c_str(), "system.posix_acl_access", value.data(), value.size()) == 44);
}

namespace {

/// Whether @p code, of with_refused_calls(), says that this system does not let a test do that.
bool skipped_here(const int code) {
    if (code == 77) {
        std::printf("  (skipped: this system does not let a test refuse system calls)\n");
    }
    return code == 77;
}

}  // namespace

// FAT has no symbolic links. What is there besides them is copied, and a move leaves them where they are.
TEST_CASE(fs_copy_leaves_out_links_where_there_are_none) {
    const TempDir tmp{};
    const TempDir other{kOtherFileSystem};
    REQUIRE(!tmp.path().empty());
    CHECK(make_dir(tmp.at("t")));
    CHECK(::symlink("target", tmp.at("t/link").c_str()) == 0);
    CHECK(write_file(tmp.at("t/a"), "a"));
    CHECK(write_file(tmp.at("t/z"), "z"));
    const int code{with_refused_calls({{SYS_symlinkat, EPERM}, {SYS_renameat2, EXDEV}}, [&]() {
        std::vector<std::string> left_out{};
        if ((fs::copy_entry(tmp.at("t"), tmp.at("copy"), collecting("skipped: ", left_out)) != Status::kOk) ||
            !exists(tmp.at("copy/a")) || !exists(tmp.at("copy/z"))) {
            return 1;
        }
        if (left_out != std::vector<std::string>{tmp.at("t/link")}) {
            return 2;
        }
        if (fs::copy_entry(tmp.at("t/link"), tmp.at("l"), fs::OpContext{}) != Status::kNotSupported) {
            return 3;  // nothing was copied, so it must not say that it was
        }
        std::vector<std::string> kept{};
        const Status moved{fs::move_entry(tmp.at("t"), tmp.at("moved"), collecting("kept: ", kept))};
        return ((moved == Status::kPermissionDenied) && exists(tmp.at("t/link")) && !exists(tmp.at("t/a")) &&
                exists(tmp.at("moved/a")) && !kept.empty())
                   ? 0
                   : 4;
    })};
    CHECK(skipped_here(code) || (code == 0));
}

// Some FUSE file systems cannot give a file a size: the hole at its end is written as zeros then.
TEST_CASE(fs_copy_writes_the_hole_at_the_end_where_it_must) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    constexpr off_t kSize{3 << 20};
    const int fd{::open(tmp.at("holes").c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644)};
    REQUIRE(fd >= 0);
    CHECK(::pwrite(fd, "data", 4U, 100000) == 4);
    CHECK(::ftruncate(fd, kSize) == 0);
    CHECK(::close(fd) == 0);
#if defined(SYS_ftruncate64)
    const std::vector<RefusedCall> calls{{SYS_ftruncate, EOPNOTSUPP}, {SYS_ftruncate64, EOPNOTSUPP}};
#else
    const std::vector<RefusedCall> calls{{SYS_ftruncate, EOPNOTSUPP}};
#endif
    const int code{with_refused_calls(calls, [&]() {
        std::string source{};
        std::string copy{};
        if (fs::copy_entry(tmp.at("holes"), tmp.at("copy"), fs::OpContext{}) != Status::kOk) {
            return 1;
        }
        return (read_file(tmp.at("holes"), source) && read_file(tmp.at("copy"), copy) && (source == copy) &&
                (copy.size() == static_cast<std::size_t>(kSize)))
                   ? 0
                   : 2;
    })};
    CHECK(skipped_here(code) || (code == 0));
}

TEST_CASE(fs_copy_says_when_the_times_are_lost) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    CHECK(make_dir(tmp.at("t")));
    CHECK(write_file(tmp.at("t/a"), "a"));
    CHECK(::symlink("a", tmp.at("link").c_str()) == 0);
#if defined(SYS_utimensat_time64)
    const std::vector<RefusedCall> calls{{SYS_utimensat, EPERM}, {SYS_utimensat_time64, EPERM}};
#else
    const std::vector<RefusedCall> calls{{SYS_utimensat, EPERM}};
#endif
    const int code{with_refused_calls(calls, [&]() {
        std::vector<std::string> lost{};
        if (fs::copy_entry(tmp.at("t"), tmp.at("copy"), collecting("not kept: ", lost)) != Status::kOk) {
            return 1;
        }
        if (lost != std::vector<std::string>{"times: " + tmp.at("t")}) {
            return 2;
        }
        lost.clear();
        return ((fs::copy_entry(tmp.at("link"), tmp.at("link2"), collecting("not kept: ", lost)) == Status::kOk) &&
                (lost.size() == 1U))
                   ? 0
                   : 3;
    })};
    CHECK(skipped_here(code) || (code == 0));
}

// FAT and many FUSE file systems refuse chmod(): the copy is good all the same.
TEST_CASE(fs_copy_where_permissions_cannot_be_set) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    CHECK(make_dir(tmp.at("t")));
    CHECK(write_file(tmp.at("t/x"), "xx"));
    const int code{with_refused_calls({{SYS_fchmod, EPERM}}, [&]() {
        std::vector<std::string> lost{};
        std::string text{};
        if ((fs::copy_entry(tmp.at("t/x"), tmp.at("file"), collecting("not kept: ", lost)) != Status::kOk) ||
            !read_file(tmp.at("file"), text) || (text != "xx")) {
            return 1;
        }
        if (lost != std::vector<std::string>{"permissions: " + tmp.at("t/x")}) {
            return 2;
        }
        lost.clear();
        if ((fs::copy_entry(tmp.at("t"), tmp.at("tree"), collecting("not kept: ", lost)) != Status::kOk) ||
            !exists(tmp.at("tree/x")) || (lost.size() != 1U)) {
            return 3;  // said once, not for each file
        }
        return 0;
    })};
    if (code == 77) {
        std::printf("  (skipped: this system does not let a test refuse system calls)\n");
        return;
    }
    CHECK(code == 0);
}

// Where a file system knows neither RENAME_NOREPLACE nor hard links, files can be renamed and trashed, and still
// nothing is replaced.
TEST_CASE(fs_rename_without_noreplace_and_links) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    const EnvGuard data{"XDG_DATA_HOME", tmp.at("data")};
    CHECK(write_file(tmp.at("a"), "a"));
    CHECK(write_file(tmp.at("b"), "b"));
    CHECK(::symlink("a", tmp.at("l").c_str()) == 0);
    const int code{with_refused_calls({{SYS_renameat2, EINVAL}, {SYS_linkat, EPERM}}, [&]() {
        std::string text{};
        if (fs::rename_entry(tmp.at("a"), tmp.at("b")) != Status::kAlreadyExists) {
            return 1;
        }
        if (!read_file(tmp.at("a"), text) || (text != "a") || !read_file(tmp.at("b"), text) || (text != "b")) {
            return 2;
        }
        if ((fs::rename_entry(tmp.at("a"), tmp.at("c")) != Status::kOk) || exists(tmp.at("a")) ||
            !read_file(tmp.at("c"), text) || (text != "a")) {
            return 3;
        }
        if ((fs::rename_entry(tmp.at("l"), tmp.at("m")) != Status::kOk) || exists(tmp.at("l"))) {
            return 4;
        }
        std::string name{};
        if ((fs::move_to_trash(tmp.at("b"), name) != Status::kOk) || exists(tmp.at("b")) ||
            !exists(tmp.at("data/Trash/files/b"))) {
            return 5;
        }
        // One that cannot be renamed leaves no empty file under the new name.
        if ((fs::rename_entry(tmp.at("c"), tmp.at("no/such")) == Status::kOk) || !exists(tmp.at("c"))) {
            return 6;
        }
        return 0;
    })};
    if (code == 77) {
        std::printf("  (skipped: this system does not let a test refuse system calls)\n");
        return;
    }
    CHECK(code == 0);
}

TEST_CASE(fs_rename_takes_its_empty_file_back) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    CHECK(write_file(tmp.at("a"), "a"));
    const std::vector<RefusedCall> calls{
        {SYS_renameat2, EINVAL}, {SYS_linkat, EPERM}, {SYS_rename, EIO}, {SYS_renameat, EIO}};
    const int code{with_refused_calls(calls, [&]() {
        const Status status{fs::rename_entry(tmp.at("a"), tmp.at("b"))};
        return ((status == Status::kSystemError) && exists(tmp.at("a")) && !exists(tmp.at("b"))) ? 0 : 1;
    })};
    if (code == 77) {
        std::printf("  (skipped: this system does not let a test refuse system calls)\n");
        return;
    }
    CHECK(code == 0);
}
#endif

TEST_CASE(fs_remove_tree_keeps_outside) {
    const TempDir tmp{};
    const TempDir outside{};
    REQUIRE(!tmp.path().empty());
    REQUIRE(!outside.path().empty());
    CHECK(write_file(outside.at("keep"), "keep"));
    CHECK(make_dir(tmp.at("t")));
    CHECK(make_dir(tmp.at("t/a")));
    CHECK(make_dir(tmp.at("t/a/b")));
    CHECK(write_file(tmp.at("t/a/b/f"), "1"));
    CHECK(write_file(tmp.at("t/g"), "2"));
    CHECK(::symlink(outside.path().c_str(), tmp.at("t/a/out").c_str()) == 0);
    CHECK(::symlink("nowhere", tmp.at("t/dangling").c_str()) == 0);
    CHECK(::mkfifo(tmp.at("t/fifo").c_str(), 0600) == 0);
    std::uint64_t last_done{0U};
    fs::OpContext context{};
    context.progress = [&last_done](std::uint64_t done, std::uint64_t, std::string_view) { last_done = done; };
    CHECK(fs::remove_entry(tmp.at("t"), context) == Status::kOk);
    CHECK(!exists(tmp.at("t")));
    CHECK(last_done == 8U);  // f, g, out, dangling, fifo and the directories b, a, t
    CHECK(exists(outside.at("keep")));
    CHECK(exists(outside.path()));

    // A link given directly removes the link only.
    CHECK(::symlink(outside.path().c_str(), tmp.at("l").c_str()) == 0);
    CHECK(fs::remove_entry(tmp.at("l"), fs::OpContext{}) == Status::kOk);
    CHECK(!exists(tmp.at("l")));
    CHECK(exists(outside.at("keep")));
    CHECK(fs::remove_entry(tmp.at("l"), fs::OpContext{}) == Status::kNotFound);
    CHECK(fs::remove_entry(tmp.at("a/../b"), fs::OpContext{}) == Status::kInvalidArgument);
}

#if defined(__linux__)
namespace {

/// Writes @p text to the file @p path (for /proc/self/uid_map and friends).
bool write_proc(const char* path, const std::string& text) {
    const int fd{::open(path, O_WRONLY | O_CLOEXEC)};
    if (fd < 0) {
        return false;
    }
    const ssize_t n{::write(fd, text.data(), text.size())};
    static_cast<void>(::close(fd));
    return n == static_cast<ssize_t>(text.size());
}

/// Gives this process, a forked child, a user and mount namespace of its own, and mounts @p from on @p onto there.
/// @return false when this system does not allow it (unprivileged user namespaces off).
bool bind_in_namespace(const std::string& from, const std::string& onto) {
    const std::string uid{std::to_string(::getuid())};
    const std::string gid{std::to_string(::getgid())};
    return (::unshare(CLONE_NEWUSER | CLONE_NEWNS) == 0) && write_proc("/proc/self/setgroups", "deny") &&
           write_proc("/proc/self/uid_map", uid + " " + uid + " 1") &&
           write_proc("/proc/self/gid_map", gid + " " + gid + " 1") &&
           (::mount(nullptr, "/", nullptr, MS_REC | MS_PRIVATE, nullptr) == 0) &&
           (::mount(from.c_str(), onto.c_str(), nullptr, MS_BIND, nullptr) == 0);
}

/// Runs @p check in a forked child in which @p from is mounted on @p onto too. @return its exit code; -1 when it did
/// not end by itself. A system that does not allow it is said to skip the test, and counts as 0.
int with_bind_mount(const std::string& from, const std::string& onto, const std::function<int()>& check) {
    const pid_t child{::fork()};
    if (child == 0) {
        ::_exit(bind_in_namespace(from, onto) ? check() : 77);
    }
    int status{0};
    CHECK(child > 0);
    CHECK(::waitpid(child, &status, 0) == child);
    const int code{WIFEXITED(status) ? WEXITSTATUS(status) : -1};
    if (code == 77) {
        std::printf("  (skipped: this system does not allow unprivileged user and mount namespaces)\n");
    }
    return (code == 77) ? 0 : code;
}

/// In a forked child: a user and mount namespace of its own, @p from bind-mounted on @p onto, then a copy of @p tree,
/// which holds @p onto; attempts to delete, trash and move @p onto itself (to @p elsewhere, on another file system);
/// a delete of @p tree; and a move of what is mounted read-only. @return the child's exit code: 0 when every check
/// held, 77 when this system does not allow the namespaces (unprivileged user namespaces off), 76 when all but the last
/// one held and that could not be made, another code for the failed check.
int bind_mount_child(const std::string& from, const std::string& onto, const std::string& tree,
                     const std::string& copy, const std::string& elsewhere) {
    if (!bind_in_namespace(from, onto)) {
        return 77;
    }
    struct stat a{};
    struct stat b{};
    if ((::stat(from.c_str(), &a) != 0) || (::stat(tree.c_str(), &b) != 0) || (a.st_dev != b.st_dev)) {
        return 77;  // not the case under test: the bind mount must be on the tree's own device
    }
    if (fs::copy_entry(tree, copy, fs::OpContext{}) != Status::kOk) {
        return 1;
    }
    if (!exists(fs::join(copy, "a.txt")) || exists(fs::join(copy, "inner"))) {
        return 2;  // the bind mount was copied into
    }
    // The mount point itself: deleting it would empty what is mounted there.
    std::string name{};
    if ((fs::remove_entry(onto, fs::OpContext{}) != Status::kPermissionDenied) ||
        (fs::move_to_trash(onto, name) != Status::kPermissionDenied) || !exists(fs::join(from, "keep.txt"))) {
        return 5;
    }
    // Moving it to another file system is a copy and a delete: refused before anything is copied. Within one, the
    // system would refuse it.
    for (const std::string& to : {copy + "_moved", elsewhere}) {
        if ((fs::move_entry(onto, to, fs::OpContext{}) != Status::kPermissionDenied) || exists(to) ||
            !exists(fs::join(from, "keep.txt"))) {
            return 6;
        }
    }
    if (fs::remove_entry(tree, fs::OpContext{}) != Status::kPermissionDenied) {
        return 3;
    }
    if (!exists(fs::join(from, "keep.txt")) || exists(fs::join(tree, "a.txt"))) {
        return 4;  // deleted through the bind mount, or not the rest
    }
    // What is on a read-only file system cannot be moved to another one, so it is not copied there either. Outside the
    // namespace the mount may have flags that must not be taken away.
    struct statvfs mounted{};
    if (::statvfs(onto.c_str(), &mounted) != 0) {
        return 76;
    }
    const unsigned long locked{mounted.f_flag & (MS_NOSUID | MS_NODEV | MS_NOEXEC)};  // NOLINT(google-runtime-int): mount()'s
    if (::mount(nullptr, onto.c_str(), nullptr, MS_REMOUNT | MS_BIND | MS_RDONLY | locked, nullptr) != 0) {
        return 76;
    }
    if ((fs::move_entry(fs::join(onto, "keep.txt"), elsewhere, fs::OpContext{}) != Status::kPermissionDenied) ||
        exists(elsewhere)) {
        return 7;
    }
    return 0;
}

}  // namespace

// With data/homes mounted on /home the home directory is below data as well, which going up from it does not show.
TEST_CASE(fs_remove_and_move_leave_the_home_that_a_mount_shows) {
    const TempDir tmp{};
    const TempDir other{kOtherFileSystem};
    REQUIRE(!tmp.path().empty());
    for (const char* const name : {"data", "data/homes", "data/homes/me", "home"}) {
        CHECK(make_dir(tmp.at(name)));
    }
    CHECK(write_file(tmp.at("data/homes/me/doc"), "doc"));
    CHECK(write_file(tmp.at("data/file"), "file"));
    const EnvGuard home{"HOME", tmp.at("home/me")};
    const int code{with_bind_mount(tmp.at("data/homes"), tmp.at("home"), [&]() {
        if (!exists(tmp.at("home/me/doc"))) {
            return 1;
        }
        if (!other.path().empty()) {
            // To another file system: the rest moves.
            if ((fs::move_entry(tmp.at("data"), other.at("data"), fs::OpContext{}) != Status::kPermissionDenied) ||
                !exists(tmp.at("home/me/doc")) || exists(other.at("data/homes/me")) || !exists(other.at("data/file"))) {
                return 2;
            }
        }
        if ((fs::remove_entry(tmp.at("data"), fs::OpContext{}) != Status::kPermissionDenied) ||
            exists(tmp.at("data/file")) || !exists(tmp.at("home/me/doc"))) {
            return 3;
        }
        return 0;
    })};
    CHECK(code == 0);
    CHECK(exists(tmp.at("data/homes/me/doc")));
}

// The same for a copy: a mount shows the walk the directory it writes to.
TEST_CASE(fs_copy_refuses_a_directory_into_itself_through_a_mount) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    for (const char* const name : {"a", "a/sub", "mnt"}) {
        CHECK(make_dir(tmp.at(name)));
    }
    CHECK(write_file(tmp.at("a/file"), "file"));
    const int code{with_bind_mount(tmp.at("a/sub"), tmp.at("mnt"), [&]() {
        const Status status{fs::copy_entry(tmp.at("a"), tmp.at("mnt/copy"), fs::OpContext{})};
        return ((status == Status::kInvalidArgument) && !exists(tmp.at("a/sub/copy/sub/copy"))) ? 0 : 1;
    })};
    CHECK(code == 0);
}

TEST_CASE(fs_copy_and_remove_skip_a_bind_mount_of_the_same_device) {
    const TempDir tmp{};
    const TempDir other{kOtherFileSystem};
    REQUIRE(!tmp.path().empty());
    CHECK(make_dir(tmp.at("outside")));
    CHECK(write_file(tmp.at("outside/keep.txt"), "keep"));
    CHECK(make_dir(tmp.at("tree")));
    CHECK(make_dir(tmp.at("tree/inner")));
    CHECK(write_file(tmp.at("tree/a.txt"), "a"));
    const pid_t child{::fork()};
    REQUIRE(child >= 0);
    if (child == 0) {
        const std::string elsewhere{other.path().empty() ? tmp.at("elsewhere") : other.at("moved")};
        ::_exit(bind_mount_child(tmp.at("outside"), tmp.at("tree/inner"), tmp.at("tree"), tmp.at("copy"), elsewhere));
    }
    int status{0};
    REQUIRE(::waitpid(child, &status, 0) == child);
    REQUIRE(WIFEXITED(status));
    const int code{WEXITSTATUS(status)};
    if (code == 77) {
        std::printf("  (skipped: this system does not allow unprivileged user and mount namespaces)\n");
        return;
    }
    if (code == 76) {
        std::printf("  (skipped in part: a bind mount cannot be made read-only here)\n");
    }
    CHECK((code == 0) || (code == 76));
    CHECK(exists(tmp.at("outside/keep.txt")));
    CHECK(exists(tmp.at("tree/inner")));  // the mount point and its parent stay
}
#endif

TEST_CASE(fs_remove_refuses_root_and_home) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    CHECK(make_dir(tmp.at("home")));
    CHECK(write_file(tmp.at("home/doc"), "d"));
    const EnvGuard guard{"HOME", tmp.at("home")};
    CHECK(fs::remove_entry("/", fs::OpContext{}) == Status::kPermissionDenied);
    CHECK(fs::remove_entry("//", fs::OpContext{}) == Status::kPermissionDenied);
    CHECK(fs::remove_entry(tmp.at("home"), fs::OpContext{}) == Status::kPermissionDenied);
    CHECK(fs::remove_entry(tmp.at("home") + "/", fs::OpContext{}) == Status::kPermissionDenied);
    CHECK(fs::remove_entry(tmp.at("home/."), fs::OpContext{}) == Status::kPermissionDenied);
    CHECK(::symlink("home", tmp.at("alias").c_str()) == 0);
    CHECK(exists(tmp.at("home/doc")));
    // A link to home is only a link: removing it leaves home alone.
    CHECK(fs::remove_entry(tmp.at("alias"), fs::OpContext{}) == Status::kOk);
    CHECK(!exists(tmp.at("alias")));
    CHECK(exists(tmp.at("home/doc")));
    // A directory that holds home would take it along.
    CHECK(make_dir(tmp.at("users")));
    CHECK(make_dir(tmp.at("users/me")));
    CHECK(make_dir(tmp.at("users/other")));
    CHECK(::symlink("users", tmp.at("alias").c_str()) == 0);
    {
        const EnvGuard inner{"HOME", tmp.at("alias/me")};
        const EnvGuard data{"XDG_DATA_HOME", tmp.at("data")};
        std::string name{};
        CHECK(fs::remove_entry(tmp.at("users"), fs::OpContext{}) == Status::kPermissionDenied);
        CHECK(fs::move_to_trash(tmp.at("users"), name) == Status::kPermissionDenied);
        CHECK(exists(tmp.at("users/me")));
        CHECK(fs::remove_entry(tmp.at("users/other"), fs::OpContext{}) == Status::kOk);  // beside it: fine
        // Neither within its file system.
        CHECK(fs::move_entry(tmp.at("users"), tmp.at("people"), fs::OpContext{}) == Status::kPermissionDenied);
        CHECK(fs::move_entry(tmp.at("users/me"), tmp.at("you"), fs::OpContext{}) == Status::kPermissionDenied);
        CHECK(exists(tmp.at("users/me")));
        // The link holds nothing, but without it $HOME leads nowhere.
        CHECK(fs::remove_entry(tmp.at("alias"), fs::OpContext{}) == Status::kPermissionDenied);
        CHECK(exists(tmp.at("alias")));
    }
    // The trash refuses the same, also when $HOME names the directory by another path.
    const EnvGuard data{"XDG_DATA_HOME", tmp.at("data")};
    std::string name{};
    CHECK(fs::move_to_trash("/", name) == Status::kPermissionDenied);
    CHECK(fs::move_to_trash(tmp.at("home"), name) == Status::kPermissionDenied);
    CHECK(::symlink("home", tmp.at("link").c_str()) == 0);
    {
        const EnvGuard linked{"HOME", tmp.at("link")};
        CHECK(fs::remove_entry(tmp.at("home"), fs::OpContext{}) == Status::kPermissionDenied);
        CHECK(fs::move_to_trash(tmp.at("home"), name) == Status::kPermissionDenied);
        CHECK(fs::move_to_trash(tmp.at("home/../home/doc"), name) == Status::kInvalidArgument);
    }
    CHECK(exists(tmp.at("home/doc")));
    // Inside home is fine.
    CHECK(fs::remove_entry(tmp.at("home/doc"), fs::OpContext{}) == Status::kOk);
    CHECK(!exists(tmp.at("home/doc")));
}

TEST_CASE(fs_remove_cancel_and_depth) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    std::string dir{tmp.at("deep")};
    CHECK(make_dir(dir));
    for (std::int32_t i{0}; i < 6; ++i) {
        dir = fs::join(dir, "d");
        CHECK(make_dir(dir));
    }
    CHECK(write_file(fs::join(dir, "f"), "x"));
    fs::OpContext shallow{};
    shallow.max_depth = 3U;
    CHECK(fs::remove_entry(tmp.at("deep"), shallow) == Status::kResourceLimit);
    CHECK(exists(fs::join(dir, "f")));  // failed on the way down, nothing below was touched
    shallow.max_depth = 0U;
    CHECK(fs::remove_entry(tmp.at("deep"), shallow) == Status::kResourceLimit);

    const std::atomic<bool> cancel{true};
    fs::OpContext cancelled{};
    cancelled.cancel = &cancel;
    CHECK(fs::remove_entry(tmp.at("deep"), cancelled) == Status::kInterrupted);
    CHECK(exists(fs::join(dir, "f")));
    CHECK(write_file(tmp.at("single"), "s"));
    CHECK(fs::remove_entry(tmp.at("single"), cancelled) == Status::kInterrupted);
    CHECK(exists(tmp.at("single")));

    // Cancelling from the progress callback stops in the middle.
    CHECK(make_dir(tmp.at("many")));
    for (std::int32_t i{0}; i < 10; ++i) {
        CHECK(write_file(tmp.at("many/f" + std::to_string(i)), "x"));
    }
    std::atomic<bool> stop{false};
    fs::OpContext mid{};
    mid.cancel = &stop;
    mid.progress = [&stop](std::uint64_t done, std::uint64_t, std::string_view) { stop.store(done >= 3U); };
    CHECK(fs::remove_entry(tmp.at("many"), mid) == Status::kInterrupted);
    CHECK(exists(tmp.at("many")));

    // Without limits the deep tree goes.
    CHECK(fs::remove_entry(tmp.at("deep"), fs::OpContext{}) == Status::kOk);
    CHECK(!exists(tmp.at("deep")));
}

TEST_CASE(fs_trash) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    CHECK(make_dir(tmp.at("data")));
    const EnvGuard guard{"XDG_DATA_HOME", tmp.at("data")};
    CHECK(make_dir(tmp.at("work")));
    CHECK(write_file(tmp.at("work/a b.txt"), "one"));
    std::string name{};
    CHECK(fs::move_to_trash(tmp.at("work/a b.txt"), name) == Status::kOk);
    CHECK(name == "a b.txt");
    CHECK(!exists(tmp.at("work/a b.txt")));
    CHECK(exists(tmp.at("data/Trash/files/a b.txt")));
    std::string info{};
    CHECK(read_file(tmp.at("data/Trash/info/a b.txt.trashinfo"), info));
    CHECK(info.find("[Trash Info]\nPath=" + tmp.path() + "/work/a%20b.txt\nDeletionDate=") == 0U);
    const std::size_t date{info.find("DeletionDate=") + 13U};
    CHECK(info.size() == date + 19U + 1U);
    CHECK(info[date + 4U] == '-');
    CHECK(info[date + 10U] == 'T');
    CHECK(info[date + 13U] == ':');
    struct stat st{};
    CHECK(::stat(tmp.at("data/Trash/files").c_str(), &st) == 0);
    CHECK((st.st_mode & 0777) == 0700U);

    // A name clash.
    CHECK(write_file(tmp.at("work/a b.txt"), "two"));
    CHECK(fs::move_to_trash(tmp.at("work/a b.txt"), name) == Status::kOk);
    CHECK(name == "a b.txt (2)");
    CHECK(exists(tmp.at("data/Trash/info/a b.txt (2).trashinfo")));
    std::string text{};
    CHECK(read_file(tmp.at("data/Trash/files/a b.txt (2)"), text));
    CHECK(text == "two");

    // A directory, a missing path, "/" and a stale info file without a file.
    CHECK(make_dir(tmp.at("work/dir")));
    CHECK(write_file(tmp.at("work/dir/f"), "f"));
    CHECK(fs::move_to_trash(tmp.at("work/dir"), name) == Status::kOk);
    CHECK(exists(tmp.at("data/Trash/files/dir/f")));
    CHECK(fs::move_to_trash(tmp.at("work/none"), name) == Status::kNotFound);
    CHECK(fs::move_to_trash("/", name) == Status::kPermissionDenied);
    CHECK(write_file(tmp.at("data/Trash/files/z"), "z"));  // a file without info: the name is taken
    CHECK(write_file(tmp.at("work/z"), "new"));
    CHECK(fs::move_to_trash(tmp.at("work/z"), name) == Status::kOk);
    CHECK(name == "z (2)");
    CHECK(!exists(tmp.at("data/Trash/info/z.trashinfo")));
}

// ".trashinfo" has to fit behind the name: a longer one is cut in the trash, and the whole one stays in Path.
TEST_CASE(fs_trash_long_names) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    CHECK(make_dir(tmp.at("data")));
    const EnvGuard guard{"XDG_DATA_HOME", tmp.at("data")};
    CHECK(make_dir(tmp.at("work")));
    std::string umlauts{"x"};  // so that the cut would fall into the middle of a character
    for (std::size_t i{0U}; i < 127U; ++i) {
        umlauts += "\xC3\xA4";
    }
    CHECK(umlauts.size() == 255U);
    const std::string fits(245U, 'f');
    const std::string longer(246U, 'l');
    for (const std::string& full : {fits, longer, umlauts}) {
        for (std::size_t round{0U}; round < 2U; ++round) {
            const std::string text{"content " + std::to_string(round)};
            CHECK(write_file(tmp.at("work/" + full), text));
            std::string name{};
            CHECK(fs::move_to_trash(tmp.at("work/" + full), name) == Status::kOk);
            CHECK(name.size() <= 245U);
            const std::string suffix{(round == 0U) ? "" : " (2)"};
            const std::string start{name.substr(0U, name.size() - suffix.size())};
            CHECK(name == start + suffix);
            CHECK(full.compare(0U, start.size(), start) == 0);
            CHECK((full == longer) || (full == fits) || ((start.size() % 2U) == 1U));  // whole characters
            CHECK(!exists(tmp.at("work/" + full)));
            std::string moved{};
            CHECK(read_file(tmp.at("data/Trash/files/" + name), moved));
            CHECK(moved == text);
            std::string info{};
            CHECK(read_file(tmp.at("data/Trash/info/" + name + ".trashinfo"), info));
            CHECK((full == umlauts) || (info.find("/work/" + full + "\nDeletionDate=") != std::string::npos));
        }
    }
}

TEST_CASE(fs_follow_links) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    CHECK(make_dir(tmp.at("d")));
    CHECK(write_file(tmp.at("d/file"), "f"));
    CHECK(::symlink("d/file", tmp.at("relative").c_str()) == 0);
    CHECK(::symlink(tmp.at("relative").c_str(), tmp.at("chain").c_str()) == 0);
    CHECK(::symlink("d/new", tmp.at("dangling").c_str()) == 0);
    CHECK(::symlink("ring", tmp.at("ring").c_str()) == 0);
    std::string target{};
    CHECK(fs::follow_links(tmp.at("d/file"), target) == Status::kOk);
    CHECK(target == tmp.at("d/file"));
    CHECK(fs::follow_links(tmp.at("none"), target) == Status::kOk);
    CHECK(target == tmp.at("none"));
    CHECK(fs::follow_links(tmp.at("relative"), target) == Status::kOk);
    CHECK(target == tmp.at("d/file"));
    CHECK(fs::follow_links(tmp.at("chain"), target) == Status::kOk);
    CHECK(target == tmp.at("d/file"));
    CHECK(fs::follow_links(tmp.at("dangling"), target) == Status::kOk);
    CHECK(target == tmp.at("d/new"));
    CHECK(fs::follow_links(tmp.at("ring"), target) == Status::kInvalidArgument);
}

TEST_CASE(fs_no_descriptor_leaks) {
    const TempDir tmp{};
    REQUIRE(!tmp.path().empty());
    CHECK(make_dir(tmp.at("t")));
    CHECK(make_dir(tmp.at("t/a")));
    CHECK(write_file(tmp.at("t/a/f"), "f"));
    CHECK(write_file(tmp.at("t/g"), "g"));
    CHECK(make_dir(tmp.at("data")));
    const EnvGuard guard{"XDG_DATA_HOME", tmp.at("data")};
    const std::size_t before{count_fds()};
    std::vector<fs::Entry> entries{};
    std::string out{};
    bool binary{false};
    std::string name{};
    const std::atomic<bool> cancel{true};
    fs::OpContext cancelled{};
    cancelled.cancel = &cancel;
    fs::OpContext shallow{};
    shallow.max_depth = 1U;
    CHECK(fs::list_directory(tmp.path(), true, entries) == Status::kOk);
    CHECK(fs::list_directory(tmp.path(), true, entries, 1U) == Status::kResourceLimit);
    CHECK(fs::read_head(tmp.at("t/g"), 10U, out, binary) == Status::kOk);
    CHECK(fs::read_head(tmp.at("t"), 10U, out, binary) == Status::kInvalidArgument);
    CHECK(fs::copy_entry(tmp.at("t"), tmp.at("c1"), fs::OpContext{}) == Status::kOk);
    CHECK(fs::copy_entry(tmp.at("t"), tmp.at("c2"), cancelled) == Status::kInterrupted);
    CHECK(fs::copy_entry(tmp.at("t"), tmp.at("c3"), shallow) == Status::kResourceLimit);
    CHECK(fs::copy_entry(tmp.at("t"), tmp.at("c1"), fs::OpContext{}) == Status::kAlreadyExists);
    CHECK(fs::remove_entry(tmp.at("c2"), cancelled) == Status::kInterrupted);
    CHECK(fs::remove_entry(tmp.at("c1"), shallow) == Status::kResourceLimit);
    CHECK(fs::remove_entry(tmp.at("c1"), fs::OpContext{}) == Status::kOk);
    CHECK(fs::remove_entry(tmp.at("c3"), fs::OpContext{}) == Status::kOk);
    CHECK(fs::move_to_trash(tmp.at("t/g"), name) == Status::kOk);
    CHECK(fs::rename_entry(tmp.at("t"), tmp.at("u")) == Status::kOk);
    CHECK(fs::move_entry(tmp.at("u"), tmp.at("v"), fs::OpContext{}) == Status::kOk);
    CHECK(count_fds() == before);
}
