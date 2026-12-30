// POSIX file operations for the file manager (blocking; workers only). See bord/fs/file_ops.hpp for the contract.
//
// Trees are walked with an explicit stack of open directory streams and *at() calls relative to them, never
// following links, never leaving the starting file system.
#include "bord/fs/file_ops.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <pwd.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/xattr.h>
#endif

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "takt/core/assert.hpp"

namespace bord::fs {

namespace {

constexpr std::uint64_t kMaxWalkSteps{500000000U};  ///< bound of every tree walk (entries plus directory ends)
constexpr std::size_t kMaxDirScan{16777216U};       ///< raw directory entries read by one listing
constexpr std::int32_t kMaxIntrRetries{100};
constexpr std::uint32_t kMaxRescans{3U};            ///< rewinds of a directory that was not empty after its sweep
constexpr std::size_t kCopyChunk{131072U};
constexpr std::uint64_t kMaxFileReads{1ULL << 40U};  ///< bound of copying one file, which goes on to its end
constexpr std::size_t kHoleBlock{4096U};  ///< zeros that fill such a block of a sparse file are a hole in its copy
constexpr std::size_t kReadChunk{65536U};
constexpr std::int32_t kMaxTrashTries{1000};
constexpr std::size_t kMaxLinkTarget{PATH_MAX};
constexpr mode_t kPermissionMask{07777};
constexpr std::size_t kMaxPathComponents{65536U};

/// How a directory is opened that is only a base for *at() calls: reading it is not needed for that.
#ifdef O_PATH
constexpr int kDirectoryBase{O_PATH};
#else
constexpr int kDirectoryBase{O_RDONLY};
#endif

#ifndef RENAME_NOREPLACE
constexpr unsigned int kRenameNoReplace{1U};
#else
constexpr unsigned int kRenameNoReplace{RENAME_NOREPLACE};
#endif

/// Maps an errno to the Status the header documents.
[[nodiscard]] takt::Status map_errno(const int error) noexcept {
    takt::Status status{takt::Status::kSystemError};
    switch (error) {
        case ENOENT:
            status = takt::Status::kNotFound;
            break;
        case EACCES:
        case EPERM:
        case EROFS:
            status = takt::Status::kPermissionDenied;
            break;
        case ENOTDIR:
        case ELOOP:
        case ENAMETOOLONG:
            status = takt::Status::kInvalidArgument;
            break;
        case EEXIST:
            status = takt::Status::kAlreadyExists;
            break;
        case EXDEV:
            status = takt::Status::kNotSupported;
            break;
        default:
            break;
    }
    return status;
}

/// Owns a file descriptor.
class FileDescriptor final {
public:
    FileDescriptor() noexcept = default;
    explicit FileDescriptor(const int fd) noexcept : fd_{fd} {}
    FileDescriptor(const FileDescriptor&) = delete;
    FileDescriptor& operator=(const FileDescriptor&) = delete;
    FileDescriptor(FileDescriptor&& other) noexcept : fd_{other.release()} {}
    FileDescriptor& operator=(FileDescriptor&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }
    ~FileDescriptor() { reset(-1); }

    [[nodiscard]] int get() const noexcept { return fd_; }
    [[nodiscard]] bool valid() const noexcept { return fd_ >= 0; }
    [[nodiscard]] int release() noexcept {
        const int fd{fd_};
        fd_ = -1;
        return fd;
    }
    void reset(const int fd) noexcept {
        if (fd_ >= 0) {
            static_cast<void>(::close(fd_));  // nothing was written through it, or it is given up
        }
        fd_ = fd;
    }
    /// Closes and reports a failure (a write may only fail here).
    [[nodiscard]] takt::Status close_checked() noexcept {
        takt::Status status{takt::Status::kOk};
        if (fd_ >= 0) {
            const int fd{release()};
            if (::close(fd) != 0) {
                status = map_errno(errno);
            }
        }
        return status;
    }

private:
    int fd_{-1};
};

/// Owns a directory stream opened from a descriptor this object made, so no other thread uses it.
class DirStream final {
public:
    DirStream() noexcept = default;
    DirStream(const DirStream&) = delete;
    DirStream& operator=(const DirStream&) = delete;
    DirStream(DirStream&& other) noexcept : dir_{other.dir_}, fd_{other.fd_} {
        other.dir_ = nullptr;
        other.fd_ = -1;
    }
    DirStream& operator=(DirStream&& other) noexcept {
        if (this != &other) {
            close();
            dir_ = other.dir_;
            fd_ = other.fd_;
            other.dir_ = nullptr;
            other.fd_ = -1;
        }
        return *this;
    }
    ~DirStream() { close(); }

    /// Opens @p name below @p parent (AT_FDCWD allowed) as a directory; a link there is refused.
    [[nodiscard]] takt::Status open_at(const int parent, const char* name) noexcept {
        close();
        const int fd{::openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
        if (fd < 0) {
            return map_errno(errno);
        }
        return adopt(fd);
    }
    /// Opens @p path following links in it (for listings the user navigated to).
    [[nodiscard]] takt::Status open_path(const char* path) noexcept {
        close();
        const int fd{::open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
        if (fd < 0) {
            return map_errno(errno);
        }
        return adopt(fd);
    }
    /// The stream's descriptor (-1 when closed): the one it was opened from, so dirfd(), which may fail, is not needed.
    [[nodiscard]] int fd() const noexcept { return fd_; }
    /// The next entry of the open stream, nullptr at the end (errno is set to 0 first; non-zero afterwards means an
    /// error).
    [[nodiscard]] const dirent* next() noexcept {
        TAKT_ASSERT(dir_ != nullptr);
        errno = 0;
        // readdir is safe here: this stream is private to the calling thread.
        return ::readdir(dir_);  // NOLINT(concurrency-mt-unsafe): a stream of its own
    }
    void rewind() noexcept { ::rewinddir(dir_); }

private:
    [[nodiscard]] takt::Status adopt(const int fd) noexcept {
        dir_ = ::fdopendir(fd);
        if (dir_ == nullptr) {
            const int error{errno};
            static_cast<void>(::close(fd));  // nothing was written through it, or it is given up
            return map_errno(error);
        }
        fd_ = fd;
        return takt::Status::kOk;
    }
    void close() noexcept {
        if (dir_ != nullptr) {
            static_cast<void>(::closedir(dir_));  // nothing was written through it, or it is given up
            dir_ = nullptr;
        }
        fd_ = -1;
    }

    DIR* dir_{nullptr};
    int fd_{-1};  ///< owned by dir_ (closedir closes it)
};

[[nodiscard]] bool is_dot_or_dotdot(const char* name) noexcept {
    return (std::strcmp(name, ".") == 0) || (std::strcmp(name, "..") == 0);
}

[[nodiscard]] bool cancelled(const OpContext& context) noexcept {
    return (context.cancel != nullptr) && context.cancel->load();
}

void report(const OpContext& context, const std::uint64_t done, const std::string_view current) noexcept {
    if (static_cast<bool>(context.progress)) {
        context.progress(done, 0U, current);
    }
}

/// The path of @p leaf below @p root, through the names of the frames after the first (the first is the root).
template <typename Frames>
[[nodiscard]] std::string frame_path(const std::string& root, const Frames& frames, const char* leaf) {
    std::string path{root};
    for (std::size_t i{1U}; i < frames.size(); ++i) {
        path = join(path, frames[i].name);
    }
    if (leaf != nullptr) {
        path = join(path, leaf);
    }
    return path;
}

[[nodiscard]] bool has_dotdot(std::string_view path) noexcept {
    std::size_t start{0U};
    for (std::size_t guard{0U}; guard <= path.size(); ++guard) {
        std::size_t end{path.find('/', start)};
        if (end == std::string_view::npos) {
            end = path.size();
        }
        if (path.substr(start, end - start) == "..") {
            return true;
        }
        if (end >= path.size()) {
            break;
        }
        start = end + 1U;
    }
    return false;
}

/// Absolute normalised form of @p path against the working directory.
[[nodiscard]] std::string absolute(std::string_view path) noexcept {
    return normalize(path, current_directory());
}

/// Splits an absolute normalised path (not "/") into its parent directory and last component.
void split_path(const std::string& path, std::string& directory, std::string& base) noexcept {
    directory = parent(path);
    const std::size_t slash{path.rfind('/')};
    base = path.substr(slash + 1U);
}

[[nodiscard]] takt::Status open_directory_fd(const std::string& path, FileDescriptor& out) noexcept {
    const int fd{::open(path.c_str(), kDirectoryBase | O_DIRECTORY | O_CLOEXEC)};
    if (fd < 0) {
        return map_errno(errno);
    }
    out.reset(fd);
    return takt::Status::kOk;
}

[[nodiscard]] takt::Status write_all(const int fd, const char* data, const std::size_t size) noexcept {
    std::size_t offset{0U};
    const std::size_t attempts{size + static_cast<std::size_t>(kMaxIntrRetries)};
    for (std::size_t attempt{0U}; (attempt < attempts) && (offset < size); ++attempt) {
        const ssize_t written{::write(fd, data + offset, size - offset)};
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return map_errno(errno);
        }
        offset += static_cast<std::size_t>(written);
    }
    return (offset == size) ? takt::Status::kOk : takt::Status::kSystemError;
}

[[nodiscard]] bool same_file(const struct stat& a, const struct stat& b) noexcept {
    return (a.st_dev == b.st_dev) && (a.st_ino == b.st_ino);
}

/// Whether the directory whose stat is @p outer is the directory @p path or holds it, whatever links and mounts lead
/// there: goes up from @p path. false also where that cannot be told.
[[nodiscard]] bool holds_directory(const struct stat& outer, const std::string& path) noexcept {
    FileDescriptor here{};
    struct stat info{};
    if ((open_directory_fd(path, here) != takt::Status::kOk) || (::fstat(here.get(), &info) != 0)) {
        return false;
    }
    for (std::size_t level{0U}; level < kMaxPathComponents; ++level) {
        if (same_file(info, outer)) {
            return true;
        }
        FileDescriptor above{::openat(here.get(), "..", kDirectoryBase | O_DIRECTORY | O_CLOEXEC)};
        struct stat above_info{};
        if (!above.valid() || (::fstat(above.get(), &above_info) != 0) || same_file(above_info, info)) {
            return false;  // the root, or a directory that may not be entered
        }
        here = std::move(above);
        info = above_info;
    }
    return false;
}

/// The mount a directory entry is on, which tells a bind mount from its parent when both are on one device.
/// Linux: name_to_handle_at (2.6.39+; file systems that export handles), else statx STATX_MNT_ID (5.8+, where the C
/// library declares it). @return false when neither knows it (other systems, or a file system with neither).
[[nodiscard]] bool mount_id_of(const int dirfd, const char* const name, std::uint64_t& id) noexcept {
#if defined(__linux__)
    // file_handle ends in a flexible array: room for MAX_HANDLE_SZ bytes after its header, suitably aligned.
    alignas(file_handle) std::array<unsigned char, sizeof(file_handle) + MAX_HANDLE_SZ> storage{};
    auto* const handle{reinterpret_cast<file_handle*>(storage.data())};  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): the room for it, aligned
    handle->handle_bytes = MAX_HANDLE_SZ;
    int mount{-1};
    if (::name_to_handle_at(dirfd, name, handle, &mount, 0) == 0) {
        id = static_cast<std::uint64_t>(static_cast<unsigned int>(mount));
        return true;
    }
#if defined(STATX_MNT_ID)
    struct statx sx{};
    if ((::statx(dirfd, name, AT_SYMLINK_NOFOLLOW | AT_NO_AUTOMOUNT, STATX_MNT_ID, &sx) == 0) &&
        ((sx.stx_mask & STATX_MNT_ID) != 0U)) {
        id = sx.stx_mnt_id;
        return true;
    }
#endif
#else
    static_cast<void>(dirfd);  // not used on this system
    static_cast<void>(name);  // not used on this system
#endif
    id = 0U;
    return false;
}

/// The file system a tree walk stays on: its device and, where it can be known, its mount (bind mounts of the same
/// device are other mounts). A walk that deletes stays out of the home directory too.
struct Boundary final {
    dev_t dev{0};
    bool has_mount{false};
    std::uint64_t mount{0U};
    bool has_home{false};
    struct stat home{};

    /// The boundary of the entry @p name below @p dirfd, whose lstat is @p info.
    [[nodiscard]] static Boundary of(const int dirfd, const char* const name, const struct stat& info) noexcept {
        Boundary b{};
        b.dev = info.st_dev;
        b.has_mount = mount_id_of(dirfd, name, b.mount);
        return b;
    }

    /// From now on the home directory is outside. Going up from it, as holds_directory() does, does not lead to every
    /// directory that shows it: with /srv/homes mounted on /home it is below /srv as well.
    void leave_out_home() noexcept {
        has_home = ::stat(home_directory().c_str(), &home) == 0;
    }

    /// @return true when the directory @p name below @p dirfd (lstat @p info) is inside: same device and, when the
    /// root's mount is known, the same mount (one whose mount cannot be told then counts as outside).
    [[nodiscard]] bool contains(const int dirfd, const char* const name, const struct stat& info) const noexcept {
        if ((info.st_dev != dev) || (has_home && same_file(info, home))) {
            return false;
        }
        if (!has_mount) {
            return true;
        }
        std::uint64_t id{0U};
        return mount_id_of(dirfd, name, id) && (id == mount);
    }
};

/// @return true when something is mounted at the entry @p name below @p dirfd (lstat @p info): its mount is not the
/// directory's. Where the mounts cannot be known, a directory on another device is one. A file is none then: an overlay
/// gives files the device of their layer, and the system itself refuses to delete or rename a file that is mounted on.
[[nodiscard]] bool mounted_at(const int dirfd, const char* const name, const struct stat& info) noexcept {
    std::uint64_t own{0U};
    std::uint64_t around{0U};
    if (mount_id_of(dirfd, name, own) && mount_id_of(dirfd, ".", around)) {
        return own != around;
    }
    struct stat directory{};
    return S_ISDIR(info.st_mode) && (::fstat(dirfd, &directory) == 0) && (directory.st_dev != info.st_dev);
}

[[nodiscard]] bool same_time(const timespec& a, const timespec& b) noexcept {
    return (a.tv_sec == b.tv_sec) && (a.tv_nsec == b.tv_nsec);
}

/// What a move across file systems has copied: each entry as it was when its copy began. The source is deleted
/// afterwards, and of it only what is still exactly that: what was skipped, what has changed and what is new stays.
class CopiedEntries final {
public:
    void add(const std::string& path, const struct stat& info) noexcept {
        entries_[path] = Stamp{info.st_mode & S_IFMT, info.st_size, info.st_mtim, info.st_ctim, info.st_nlink > 1U};
    }
    /// @return true when the entry @p path, whose lstat is @p info now, is in the copy as it is. A directory only has
    /// to be there: it changes while it is emptied, and what is new in it is an entry of its own. A file must have the
    /// same size and times. Its change time tells also a file that was put in its place with the old modification time
    /// (cp -p, rsync, tar); it says nothing when the file had more links, as deleting one of them sets it for all. The
    /// inode number is not compared: on FAT and FUSE a file may get another one while nothing happens to it.
    [[nodiscard]] bool covers(const std::string& path, const struct stat& info) const noexcept {
        const auto found{entries_.find(path)};
        if ((found == entries_.end()) || (found->second.type != (info.st_mode & S_IFMT))) {
            return false;
        }
        const Stamp& then{found->second};
        return S_ISDIR(info.st_mode) || ((then.size == info.st_size) && same_time(then.modified, info.st_mtim) &&
                                         (then.linked || same_time(then.changed, info.st_ctim)));
    }

private:
    struct Stamp final {
        mode_t type{0};
        off_t size{0};
        timespec modified{};
        timespec changed{};
        bool linked{false};  ///< it had more than one link
    };
    std::unordered_map<std::string, Stamp> entries_{};
};

// ---------------------------------------------------------------------------------------------------------------
// Natural, case-insensitive comparison

[[nodiscard]] bool is_digit(const char c) noexcept {
    return (c >= '0') && (c <= '9');
}

[[nodiscard]] char lower(const char c) noexcept {
    return ((c >= 'A') && (c <= 'Z')) ? static_cast<char>(c - 'A' + 'a') : c;
}

/// -1, 0, 1. Digit runs compare as numbers, other characters case-insensitively.
// NOLINTNEXTLINE(readability-function-cognitive-complexity): one scan over two strings with digit runs; splitting it would hide the algorithm
[[nodiscard]] int natural_compare(std::string_view a, std::string_view b) noexcept {
    std::size_t i{0U};
    std::size_t j{0U};
    const std::size_t guard_limit{a.size() + b.size() + 2U};
    for (std::size_t guard{0U}; guard < guard_limit; ++guard) {
        if ((i >= a.size()) || (j >= b.size())) {
            break;
        }
        if (is_digit(a[i]) && is_digit(b[j])) {
            std::size_t ie{i};
            while ((ie < a.size()) && is_digit(a[ie])) {
                ++ie;
            }
            std::size_t je{j};
            while ((je < b.size()) && is_digit(b[je])) {
                ++je;
            }
            std::string_view na{a.substr(i, ie - i)};
            std::string_view nb{b.substr(j, je - j)};
            while ((na.size() > 1U) && (na.front() == '0')) {
                na.remove_prefix(1U);
            }
            while ((nb.size() > 1U) && (nb.front() == '0')) {
                nb.remove_prefix(1U);
            }
            if (na.size() != nb.size()) {
                return (na.size() < nb.size()) ? -1 : 1;
            }
            const int cmp{na.compare(nb)};
            if (cmp != 0) {
                return (cmp < 0) ? -1 : 1;
            }
            i = ie;
            j = je;
        } else {
            const char ca{lower(a[i])};
            const char cb{lower(b[j])};
            if (ca != cb) {
                return (static_cast<unsigned char>(ca) < static_cast<unsigned char>(cb)) ? -1 : 1;
            }
            ++i;
            ++j;
        }
    }
    const bool a_done{i >= a.size()};
    const bool b_done{j >= b.size()};
    if (a_done && b_done) {
        return 0;
    }
    return a_done ? -1 : 1;
}

[[nodiscard]] std::string_view extension_of(const std::string& name) noexcept {
    const std::size_t dot{name.rfind('.')};
    if ((dot == std::string::npos) || (dot == 0U)) {
        return {};
    }
    return std::string_view{name}.substr(dot + 1U);
}

[[nodiscard]] bool is_directory_like(const Entry& entry) noexcept {
    return (entry.type == EntryType::kDirectory) || ((entry.type == EntryType::kSymlink) && entry.link_to_directory);
}

template <typename T>
[[nodiscard]] int three_way(const T a, const T b) noexcept {
    if (a < b) {
        return -1;
    }
    return (b < a) ? 1 : 0;
}

[[nodiscard]] int compare_entries(const Entry& a, const Entry& b, const SortKey key) noexcept {
    int result{0};
    switch (key) {
        case SortKey::kSize:
            result = three_way(a.size, b.size);
            break;
        case SortKey::kModified:
            result = three_way(a.modified, b.modified);
            break;
        case SortKey::kExtension:
            result = natural_compare(extension_of(a.name), extension_of(b.name));
            break;
        case SortKey::kName:
        default:
            break;
    }
    if (result == 0) {
        result = natural_compare(a.name, b.name);
    }
    if (result == 0) {
        result = three_way(a.name.compare(b.name), 0);
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------
// remove

struct RemoveFrame final {
    DirStream dir{};
    std::string name{};
    bool skipped{false};
    std::uint32_t rescans{0U};
};

/// Empties and removes the directory @p name below @p parent_fd. @p display is its full path for progress. With
/// @p copied (the end of a move) only what it covers is deleted, and what cannot be deleted is left as well, so that
/// the rest still goes; without (nullptr) everything is deleted, and the first error ends it.
// NOLINTNEXTLINE(readability-function-cognitive-complexity): the explicit-stack walk; splitting it would hide the algorithm
[[nodiscard]] takt::Status remove_tree(const int parent_fd, const std::string& name, const Boundary& boundary,
                                         const OpContext& context, const std::string& display,
                                         const CopiedEntries* const copied) noexcept {
    const char* const left_out{(copied != nullptr) ? "kept: " : "skipped: "};
    std::uint64_t done{0U};
    if (context.max_depth == 0U) {
        return takt::Status::kResourceLimit;
    }
    std::vector<RemoveFrame> stack{};
    {
        RemoveFrame root{};
        const takt::Status opened{root.dir.open_at(parent_fd, name.c_str())};
        if (opened != takt::Status::kOk) {
            return opened;
        }
        root.name = name;
        stack.push_back(std::move(root));
    }
    bool skipped_any{false};
    for (std::uint64_t step{0U}; step < kMaxWalkSteps; ++step) {
        if (stack.empty()) {
            return skipped_any ? takt::Status::kPermissionDenied : takt::Status::kOk;
        }
        if (cancelled(context)) {
            return takt::Status::kInterrupted;
        }
        RemoveFrame& top{stack.back()};
        const dirent* entry{top.dir.next()};
        if (entry != nullptr) {
            const std::string entry_name{static_cast<const char*>(entry->d_name)};
            if (is_dot_or_dotdot(entry_name.c_str())) {
                continue;
            }
            const std::string path{frame_path(display, stack, entry_name.c_str())};
            takt::Status failed{takt::Status::kOk};
            struct stat info{};
            if (::fstatat(top.dir.fd(), entry_name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0) {
                if (errno == ENOENT) {
                    continue;
                }
                failed = map_errno(errno);
            } else if ((S_ISDIR(info.st_mode) && !boundary.contains(top.dir.fd(), entry_name.c_str(), info)) ||
                       ((copied != nullptr) && !copied->covers(path, info))) {
                // Not to be deleted: left out below.
            } else if (S_ISDIR(info.st_mode)) {
                if (stack.size() >= context.max_depth) {
                    return takt::Status::kResourceLimit;
                }
                RemoveFrame child{};
                failed = child.dir.open_at(top.dir.fd(), entry_name.c_str());
                if (failed == takt::Status::kOk) {
                    child.name = entry_name;
                    stack.push_back(std::move(child));
                    continue;
                }
            } else if ((::unlinkat(top.dir.fd(), entry_name.c_str(), 0) == 0) || (errno == ENOENT)) {
                ++done;
                report(context, done, path);
                continue;
            } else {
                failed = map_errno(errno);
            }
            if ((failed != takt::Status::kOk) && (copied == nullptr)) {
                return failed;
            }
            top.skipped = true;
            skipped_any = true;
            report(context, done, left_out + path);
            continue;
        }
        if (errno != 0) {
            return map_errno(errno);
        }
        // The end of this directory: it goes too, unless something was left in it.
        if (!top.skipped) {
            const int up_fd{(stack.size() >= 2U) ? stack[stack.size() - 2U].dir.fd() : parent_fd};
            if (::unlinkat(up_fd, top.name.c_str(), AT_REMOVEDIR) == 0) {
                ++done;
                report(context, done, frame_path(display, stack, nullptr));
            } else if (errno == ENOENT) {
                // Gone already.
            } else if (((errno == ENOTEMPTY) || (errno == EEXIST)) && (top.rescans < kMaxRescans)) {
                // Some file systems skip entries when the directory changes while it is read: sweep again.
                ++top.rescans;
                top.dir.rewind();
                continue;
            } else if (copied == nullptr) {
                return map_errno(errno);
            } else {
                top.skipped = true;
                skipped_any = true;
                report(context, done, left_out + frame_path(display, stack, nullptr));
            }
        }
        if (top.skipped && (stack.size() >= 2U)) {
            stack[stack.size() - 2U].skipped = true;
        }
        stack.pop_back();
    }
    return takt::Status::kResourceLimit;
}

// ---------------------------------------------------------------------------------------------------------------
// copy

/// What a copy could not take over from its source (bits of CopyState::lost).
constexpr std::uint32_t kLostOwner{1U};
constexpr std::uint32_t kLostAttributes{2U};
constexpr std::uint32_t kLostLinks{4U};
constexpr std::uint32_t kLostMode{8U};
constexpr std::uint32_t kLostTimes{16U};

/// The first copy of a file that has several names.
struct FirstLink final {
    std::string copy{};         ///< its path
    struct stat copy_info{};    ///< its stat
    struct stat source_info{};  ///< the source's when its copy began
};

struct CopyState final {
    const OpContext* context{nullptr};
    std::vector<char> buffer{};
    std::uint64_t done{0U};
    Boundary root{};
    std::string display{};
    std::string target{};            ///< the new path of display
    CopiedEntries* copied{nullptr};  ///< a move's: takes note of each entry that is copied
    std::map<std::pair<dev_t, ino_t>, FirstLink> links{};
    std::uint32_t lost{0U};
};

struct CopyFrame final {
    DirStream src{};
    FileDescriptor dst{};
    std::string name{};
    struct stat info{};  ///< the source's
};

/// Gives the copy @p fd the modification time @p mtime.
void keep_time(const int fd, const timespec& mtime, CopyState& state) noexcept {
    const std::array<timespec, 2> times{{{0, UTIME_OMIT}, mtime}};
    if (::futimens(fd, times.data()) != 0) {
        state.lost |= kLostTimes;
    }
}

/// Gives @p fd, whose source's stat is @p source, the same owner and group. Root can; others can at most hand it to
/// another group of theirs, and what they move belongs to them then, as with mv. @return false when root could not.
[[nodiscard]] bool keep_owner(const int fd, const struct stat& source) noexcept {
    if (::fchown(fd, source.st_uid, source.st_gid) == 0) {
        return true;
    }
    const int group{::fchown(fd, static_cast<uid_t>(-1), source.st_gid)};
    static_cast<void>(group);  // when it fails, the file has the group of whoever moves it (glibc wants it looked at)
    return ::geteuid() != 0U;
}

#if defined(__linux__)
/// Whether the extended attribute @p name belongs to a file and not to the place it is in: access lists, and what
/// programs note. Labels of security modules do not, the system gives a new file its own. File capabilities are rights
/// like the set-user-ID bit, so they need @p same_owner.
[[nodiscard]] bool is_kept_attribute(const std::string_view name, const bool same_owner) noexcept {
    return (name.substr(0U, 5U) == "user.") || (name.substr(0U, 8U) == "trusted.") ||
           (name == "system.posix_acl_access") || (name == "system.posix_acl_default") ||
           (same_owner && (name == "security.capability"));
}

/// Copies one extended attribute. @return whether it could.
[[nodiscard]] bool copy_attribute(const int from, const int to, const char* const name) noexcept {
    const ssize_t size{::fgetxattr(from, name, nullptr, 0U)};
    if (size < 0) {
        return errno == ENODATA;  // gone meanwhile
    }
    std::vector<char> value(static_cast<std::size_t>(size) + 1U, '\0');
    const ssize_t got{::fgetxattr(from, name, value.data(), value.size())};
    return (got >= 0) && (::fsetxattr(to, name, value.data(), static_cast<std::size_t>(got), 0) == 0);
}
#endif

/// Copies the extended attributes that belong to a file (see is_kept_attribute()), where the system has them (Linux):
/// the access lists last, for one can take away the right to write the others. @return false when one could not be
/// copied.
[[nodiscard]] bool keep_attributes(const int from, const int to, const bool same_owner) noexcept {
    bool all{true};
#if defined(__linux__)
    const ssize_t size{::flistxattr(from, nullptr, 0U)};
    if (size <= 0) {
        return true;  // none, or a file system without them
    }
    std::vector<char> names(static_cast<std::size_t>(size), '\0');
    const ssize_t got{::flistxattr(from, names.data(), names.size())};
    const std::string_view list{names.data(), (got > 0) ? static_cast<std::size_t>(got) : 0U};
    all = got >= 0;
    for (const bool access_lists : {false, true}) {
        std::size_t start{0U};
        for (std::size_t guard{0U}; (guard < list.size()) && (start < list.size()); ++guard) {
            const std::string name{list.substr(start, list.find('\0', start) - start)};
            start += name.size() + 1U;
            if (is_kept_attribute(name, same_owner) && ((name.compare(0U, 7U, "system.") == 0) == access_lists)) {
                all = copy_attribute(from, to, name.c_str()) && all;
            }
        }
    }
#else
    static_cast<void>(from);  // not used on this system
    static_cast<void>(to);  // not used on this system
    static_cast<void>(same_owner);  // not used on this system
#endif
    return all;
}

/// Gives @p to, the copy of the open file or directory @p from whose stat is @p source, what belongs to it besides its
/// contents: in a move the owner, always the access lists, the other attributes and the permissions. A file keeps
/// set-user-ID and set-group-ID only when owner and group are the same. The copy is good without all this, so what
/// cannot be kept is only noted.
void keep_properties(const int from, const int to, const struct stat& source, CopyState& state) noexcept {
    constexpr mode_t kSetIds{S_ISUID | S_ISGID};
    if ((state.copied != nullptr) && !keep_owner(to, source)) {
        state.lost |= kLostOwner;
    }
    struct stat copy{};
    const bool same_owner{(::fstat(to, &copy) == 0) && (copy.st_uid == source.st_uid) &&
                          (copy.st_gid == source.st_gid)};
    if (!keep_attributes(from, to, same_owner)) {
        state.lost |= kLostAttributes;
    }
    mode_t mode{source.st_mode & kPermissionMask};
    if (S_ISREG(source.st_mode) && !same_owner) {
        mode &= ~kSetIds;
    }
    if (::fchmod(to, mode) != 0) {
        state.lost |= kLostMode;
    }
}

/// The names of the @p lost bits, for the user.
[[nodiscard]] std::string lost_text(const std::uint32_t lost) noexcept {
    std::string text{};
    const auto name = [&text, lost](const std::uint32_t bit, const std::string_view what) {
        if ((lost & bit) != 0U) {
            text += text.empty() ? "" : ", ";
            text += what;
        }
    };
    name(kLostOwner, "owner");
    name(kLostAttributes, "attributes");
    name(kLostLinks, "hard links");
    name(kLostTimes, "times");
    name(kLostMode, "permissions");
    return text;
}

[[nodiscard]] bool is_zero(const char* const data, const std::size_t size) noexcept {
    return std::all_of(data, data + size, [](const char c) { return c == '\0'; });
}

/// write_all(), but leaves a hole for blocks of zeros. @p hole tells whether the data ended in one: the file still has
/// to be given its size then (end_hole()).
[[nodiscard]] takt::Status write_sparse(const int fd, const char* const data, const std::size_t size,
                                          bool& hole) noexcept {
    const auto block_end = [size](const std::size_t at) { return std::min(at + kHoleBlock, size); };
    std::size_t at{0U};
    for (std::size_t run{0U}; (run <= size) && (at < size); ++run) {
        std::size_t end{block_end(at)};
        hole = is_zero(data + at, end - at);
        while ((end < size) && (is_zero(data + end, block_end(end) - end) == hole)) {
            end = block_end(end);
        }
        hole = hole && (::lseek(fd, static_cast<off_t>(end - at), SEEK_CUR) >= 0);  // else the zeros are written
        if (!hole) {
            const takt::Status written{write_all(fd, data + at, end - at)};
            if (written != takt::Status::kOk) {
                return written;
            }
        }
        at = end;
    }
    return takt::Status::kOk;
}

/// Gives @p fd, whose data ended in a hole, its size. Where the file system cannot do that, the zeros are written.
/// @p buffer: for them; its contents are lost.
[[nodiscard]] takt::Status end_hole(const int fd, const std::uint64_t size, std::vector<char>& buffer,
                                      const OpContext& context) noexcept {
    struct stat info{};
    if (::ftruncate(fd, static_cast<off_t>(size)) == 0) {
        return takt::Status::kOk;
    }
    if ((::fstat(fd, &info) != 0) || (::lseek(fd, info.st_size, SEEK_SET) < 0)) {
        return map_errno(errno);
    }
    std::fill(buffer.begin(), buffer.end(), '\0');
    std::uint64_t at{static_cast<std::uint64_t>(info.st_size)};
    for (std::uint64_t writes{0U}; (writes < kMaxFileReads) && (at < size); ++writes) {
        if (cancelled(context)) {
            return takt::Status::kInterrupted;
        }
        const auto count{static_cast<std::size_t>(std::min<std::uint64_t>(size - at, buffer.size()))};
        const takt::Status written{write_all(fd, buffer.data(), count)};
        if (written != takt::Status::kOk) {
            return written;
        }
        at += count;
    }
    return (at >= size) ? takt::Status::kOk : takt::Status::kResourceLimit;
}

[[nodiscard]] takt::Status copy_regular(const int src_dir, const char* src_name, const int dst_dir,
                                          const char* dst_name, const std::string& shown,
                                          CopyState& state) noexcept {
    const FileDescriptor in{::openat(src_dir, src_name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK)};
    if (!in.valid()) {
        return map_errno(errno);
    }
    struct stat info{};
    if (::fstat(in.get(), &info) != 0) {
        return map_errno(errno);
    }
    if (!S_ISREG(info.st_mode)) {
        return takt::Status::kInvalidArgument;
    }
    FileDescriptor out{::openat(dst_dir, dst_name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)};
    if (!out.valid()) {
        return map_errno(errno);
    }
    // To the end of the file, not to the size it had: it may grow meanwhile, and some file systems say 0 (/proc).
    const bool sparse{(static_cast<std::uint64_t>(info.st_blocks) * 512U) < static_cast<std::uint64_t>(info.st_size)};
    bool hole{false};
    std::uint64_t size{0U};
    takt::Status status{takt::Status::kResourceLimit};
    for (std::uint64_t reads{0U}; reads < kMaxFileReads; ++reads) {
        if (cancelled(*state.context)) {
            status = takt::Status::kInterrupted;
            break;
        }
        const ssize_t got{::read(in.get(), state.buffer.data(), state.buffer.size())};
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            status = map_errno(errno);
            break;
        }
        if (got == 0) {
            status = takt::Status::kOk;
            break;
        }
        const auto count{static_cast<std::size_t>(got)};
        const takt::Status written{sparse ? write_sparse(out.get(), state.buffer.data(), count, hole)
                                            : write_all(out.get(), state.buffer.data(), count)};
        if (written != takt::Status::kOk) {
            status = written;
            break;
        }
        size += count;
        state.done += count;
        report(*state.context, state.done, shown);
    }
    if ((status == takt::Status::kOk) && hole) {
        status = end_hole(out.get(), size, state.buffer, *state.context);
    }
    struct stat copy_info{};
    if (status == takt::Status::kOk) {
        keep_properties(in.get(), out.get(), info, state);
        keep_time(out.get(), info.st_mtim, state);
        static_cast<void>(::fstat(out.get(), &copy_info));  // an empty copy_info matches no file
        status = out.close_checked();
    }
    if (status != takt::Status::kOk) {
        out.reset(-1);
        static_cast<void>(::unlinkat(dst_dir, dst_name, 0));  // cleaning up: the first error is the one to tell
        return status;
    }
    if (info.st_nlink > 1U) {
        const std::string copy{state.target + shown.substr(state.display.size())};
        state.links.insert_or_assign(std::pair{info.st_dev, info.st_ino}, FirstLink{copy, copy_info, info});
    }
    if (state.copied != nullptr) {
        state.copied->add(shown, info);
    }
    return status;
}

/// Gives the copy of a file that has another name in the tree, and was copied under that already, the new name
/// @p dst_name too. @return false when it has not been copied, or cannot be linked: then it is copied again. So is one
/// that is not as it was: it has changed, or it is another file with the inode number of one that is gone.
[[nodiscard]] bool link_copy(const int dst_dir, const char* const dst_name, const struct stat& info,
                             const std::string& shown, CopyState& state) noexcept {
    const auto first{state.links.find(std::pair{info.st_dev, info.st_ino})};
    if (first == state.links.end()) {
        return false;
    }
    const struct stat& then{first->second.source_info};
    const bool unchanged{(info.st_size == then.st_size) && same_time(info.st_mtim, then.st_mtim) &&
                         same_time(info.st_ctim, then.st_ctim)};
    struct stat linked{};
    if (!unchanged || (::linkat(AT_FDCWD, first->second.copy.c_str(), dst_dir, dst_name, 0) != 0)) {
        state.lost |= kLostLinks;
        return false;
    }
    if ((::fstatat(dst_dir, dst_name, &linked, AT_SYMLINK_NOFOLLOW) != 0) ||
        !same_file(linked, first->second.copy_info)) {
        static_cast<void>(::unlinkat(dst_dir, dst_name, 0));  // somebody changed the path to the first copy
        state.lost |= kLostLinks;
        return false;
    }
    if (state.copied != nullptr) {
        state.copied->add(shown, first->second.source_info);  // what is in the copy, not what the file is now
    }
    return true;
}

/// Copies a symbolic link. @return kNotSupported when the target's file system has none (FAT).
[[nodiscard]] takt::Status copy_link(const int src_dir, const char* src_name, const int dst_dir,
                                       const char* dst_name, const struct stat& info, const std::string& shown,
                                       CopyState& state) noexcept {
    std::vector<char> target(kMaxLinkTarget + 1U, '\0');
    const ssize_t length{::readlinkat(src_dir, src_name, target.data(), kMaxLinkTarget)};
    if (length < 0) {
        return map_errno(errno);
    }
    target[static_cast<std::size_t>(length)] = '\0';
    if (::symlinkat(target.data(), dst_dir, dst_name) != 0) {
        const bool none_here{(errno == EPERM) || (errno == EOPNOTSUPP) || (errno == ENOSYS)};
        return none_here ? takt::Status::kNotSupported : map_errno(errno);
    }
    if (state.copied != nullptr) {
        // As keep_owner().
        const bool kept{(::fchownat(dst_dir, dst_name, info.st_uid, info.st_gid, AT_SYMLINK_NOFOLLOW) == 0) ||
                        (::fchownat(dst_dir, dst_name, static_cast<uid_t>(-1), info.st_gid, AT_SYMLINK_NOFOLLOW) == 0)};
        state.lost |= (!kept && (::geteuid() == 0U)) ? kLostOwner : 0U;
        state.copied->add(shown, info);
    }
    const std::array<timespec, 2> times{{{0, UTIME_OMIT}, info.st_mtim}};
    if (::utimensat(dst_dir, dst_name, times.data(), AT_SYMLINK_NOFOLLOW) != 0) {
        state.lost |= kLostTimes;
    }
    return takt::Status::kOk;
}

/// Copies one entry that is not a directory. @return kNotSupported for what cannot be copied: a FIFO, a device, a
/// socket, or a symbolic link where there are none.
[[nodiscard]] takt::Status copy_leaf(const int src_dir, const char* src_name, const int dst_dir,
                                       const char* dst_name, const struct stat& info, const std::string& shown,
                                       CopyState& state) noexcept {
    if (S_ISREG(info.st_mode)) {
        return ((info.st_nlink > 1U) && link_copy(dst_dir, dst_name, info, shown, state))
                   ? takt::Status::kOk
                   : copy_regular(src_dir, src_name, dst_dir, dst_name, shown, state);
    }
    return S_ISLNK(info.st_mode) ? copy_link(src_dir, src_name, dst_dir, dst_name, info, shown, state)
                                 : takt::Status::kNotSupported;
}

/// Opens the source directory @p name, whose full path is @p shown, and creates and opens its copy; checks that it is
/// the directory @p info saw.
[[nodiscard]] takt::Status begin_copy_dir(const int src_parent, const int dst_parent, const char* name,
                                            const char* dst_name, const struct stat& info, const std::string& shown,
                                            const CopyState& state, CopyFrame& frame) noexcept {
    const takt::Status status{frame.src.open_at(src_parent, name)};
    if (status != takt::Status::kOk) {
        return status;
    }
    struct stat opened{};
    if (::fstat(frame.src.fd(), &opened) != 0) {
        return map_errno(errno);
    }
    if (!same_file(opened, info)) {
        return takt::Status::kSystemError;  // swapped while we ran
    }
    if (::mkdirat(dst_parent, dst_name, 0700) != 0) {
        return map_errno(errno);
    }
    frame.dst.reset(::openat(dst_parent, dst_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (!frame.dst.valid()) {
        return map_errno(errno);
    }
    frame.name = name;
    frame.info = info;
    if (state.copied != nullptr) {
        state.copied->add(shown, info);
    }
    return takt::Status::kOk;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity): the explicit-stack walk; splitting it would hide the algorithm
[[nodiscard]] takt::Status copy_tree(const int src_parent, const char* src_name, const int dst_parent,
                                       const char* dst_name, const struct stat& root_info, CopyState& state) noexcept {
    const OpContext& context{*state.context};
    if (context.max_depth == 0U) {
        return takt::Status::kResourceLimit;
    }
    std::vector<CopyFrame> stack{};
    {
        CopyFrame root{};
        const takt::Status began{
            begin_copy_dir(src_parent, dst_parent, src_name, dst_name, root_info, state.display, state, root)};
        if (began != takt::Status::kOk) {
            return began;
        }
        stack.push_back(std::move(root));
    }
    struct stat own{};  // the copy: a mount can show the walk where it writes
    if (::fstat(stack.front().dst.get(), &own) != 0) {
        return map_errno(errno);
    }
    for (std::uint64_t step{0U}; step < kMaxWalkSteps; ++step) {
        if (stack.empty()) {
            return takt::Status::kOk;
        }
        if (cancelled(context)) {
            return takt::Status::kInterrupted;
        }
        CopyFrame& top{stack.back()};
        const dirent* entry{top.src.next()};
        if (entry == nullptr) {
            if (errno != 0) {
                return map_errno(errno);
            }
            // Only now: a default access list would pass on to what is created in it, and it may be read-only.
            keep_properties(top.src.fd(), top.dst.get(), top.info, state);
            keep_time(top.dst.get(), top.info.st_mtim, state);
            stack.pop_back();
            continue;
        }
        const std::string entry_name{static_cast<const char*>(entry->d_name)};
        if (is_dot_or_dotdot(entry_name.c_str())) {
            continue;
        }
        struct stat info{};
        if (::fstatat(top.src.fd(), entry_name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0) {
            if (errno == ENOENT) {
                continue;
            }
            return map_errno(errno);
        }
        const std::string shown{frame_path(state.display, stack, entry_name.c_str())};
        if (S_ISDIR(info.st_mode)) {
            if (same_file(info, own)) {
                return takt::Status::kInvalidArgument;  // into itself
            }
            if (!state.root.contains(top.src.fd(), entry_name.c_str(), info)) {
                report(context, state.done, "skipped: " + shown);
                continue;
            }
            if (stack.size() >= context.max_depth) {
                return takt::Status::kResourceLimit;
            }
            CopyFrame child{};
            const takt::Status began{begin_copy_dir(top.src.fd(), top.dst.get(), entry_name.c_str(),
                                                      entry_name.c_str(), info, shown, state, child)};
            if (began != takt::Status::kOk) {
                return began;
            }
            stack.push_back(std::move(child));
            continue;
        }
        const takt::Status copied{
            copy_leaf(top.src.fd(), entry_name.c_str(), top.dst.get(), entry_name.c_str(), info, shown, state)};
        if ((copied == takt::Status::kNotSupported) && !S_ISREG(info.st_mode)) {
            report(context, state.done, "skipped: " + shown);
        } else if (copied != takt::Status::kOk) {
            return copied;
        } else {
            // It is there.
        }
    }
    return takt::Status::kResourceLimit;
}

// ---------------------------------------------------------------------------------------------------------------
// trash

[[nodiscard]] takt::Status make_directories(const std::string& path, const mode_t mode) noexcept {
    std::size_t pos{1U};
    for (std::size_t guard{0U}; guard < kMaxPathComponents; ++guard) {
        if (pos > path.size()) {
            break;
        }
        std::size_t slash{path.find('/', pos)};
        if (slash == std::string::npos) {
            slash = path.size();
        }
        const std::string prefix{path.substr(0U, slash)};
        if ((::mkdir(prefix.c_str(), mode) != 0) && (errno != EEXIST)) {
            return map_errno(errno);
        }
        pos = slash + 1U;
    }
    struct stat info{};
    if (::stat(path.c_str(), &info) != 0) {
        return map_errno(errno);
    }
    return S_ISDIR(info.st_mode) ? takt::Status::kOk : takt::Status::kInvalidArgument;
}

[[nodiscard]] std::string percent_encode(const std::string& path) {
    static constexpr std::string_view kHex{"0123456789ABCDEF"};
    std::string out{};
    for (const char c : path) {
        const bool plain{is_digit(c) || ((c >= 'a') && (c <= 'z')) || ((c >= 'A') && (c <= 'Z')) || (c == '-') ||
                         (c == '_') || (c == '.') || (c == '~') || (c == '/')};
        if (plain) {
            out.push_back(c);
        } else {
            const auto byte{static_cast<unsigned char>(c)};
            out.push_back('%');
            out.push_back(kHex[byte >> 4U]);
            out.push_back(kHex[byte & 0x0FU]);
        }
    }
    return out;
}

[[nodiscard]] std::string deletion_date() {
    // Deviation (AGENTS.md "Wall-clock time"): the .trashinfo format of the XDG trash specification needs the local
    // date of the deletion as file metadata, so this one wall-clock read is made here and not through app's clock.
    const std::time_t now{std::time(nullptr)};
    std::tm local{};
    if (::localtime_r(&now, &local) == nullptr) {
        return "1970-01-01T00:00:00";
    }
    std::array<char, 32> text{};
    const int length{std::snprintf(text.data(), text.size(), "%04d-%02d-%02dT%02d:%02d:%02d", local.tm_year + 1900,
                                   local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec)};
    return (length > 0) ? std::string{text.data()} : std::string{"1970-01-01T00:00:00"};
}

[[nodiscard]] std::string trash_directory() {
    // Single-threaded use of the environment is the caller's contract; see bord/fs/file_ops.hpp (workers only).
    const char* data_home{std::getenv("XDG_DATA_HOME")};  // NOLINT(concurrency-mt-unsafe): nobody writes the environment
    if ((data_home != nullptr) && (data_home[0] == '/')) {
        return normalize(join(data_home, "Trash"));
    }
    return normalize(join(home_directory(), ".local/share/Trash"));
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// Text paths

std::string join(const std::string_view directory, const std::string_view name) noexcept {
    std::string_view dir{directory};
    while (!dir.empty() && (dir.back() == '/')) {
        dir.remove_suffix(1U);
    }
    std::string_view rest{name};
    while (!rest.empty() && (rest.front() == '/')) {
        rest.remove_prefix(1U);
    }
    if (directory.empty()) {
        return std::string{rest};
    }
    std::string out{dir};
    out.push_back('/');
    out.append(rest);
    return out;
}

std::string parent(const std::string_view path) noexcept {
    std::string_view p{path};
    while ((p.size() > 1U) && (p.back() == '/')) {
        p.remove_suffix(1U);
    }
    const std::size_t slash{p.rfind('/')};
    if (slash == std::string_view::npos) {
        return ".";
    }
    if (slash == 0U) {
        return "/";
    }
    return std::string{p.substr(0U, slash)};
}

std::string normalize(const std::string_view path, const std::string_view base) noexcept {
    std::string combined{};
    if (!path.empty() && (path.front() == '/')) {
        combined.assign(path);
    } else {
        if (base.empty() || (base.front() != '/')) {
            combined.push_back('/');
        }
        combined.append(base);
        combined.push_back('/');
        combined.append(path);
    }
    std::vector<std::string_view> parts{};
    const std::string_view view{combined};
    std::size_t start{0U};
    for (std::size_t guard{0U}; guard <= view.size(); ++guard) {
        std::size_t end{view.find('/', start)};
        if (end == std::string_view::npos) {
            end = view.size();
        }
        const std::string_view part{view.substr(start, end - start)};
        if (part == "..") {
            if (!parts.empty()) {
                parts.pop_back();
            }
        } else if (!part.empty() && (part != ".")) {
            parts.push_back(part);
        }
        if (end >= view.size()) {
            break;
        }
        start = end + 1U;
    }
    std::string out{};
    for (const std::string_view part : parts) {
        out.push_back('/');
        out.append(part);
    }
    if (out.empty()) {
        out = "/";
    }
    return out;
}

std::string current_directory() noexcept {
    std::vector<char> buffer(static_cast<std::size_t>(PATH_MAX) + 1U, '\0');
    if (::getcwd(buffer.data(), buffer.size()) == nullptr) {
        return "/";
    }
    return std::string{buffer.data()};
}

std::string home_directory() noexcept {
    // The environment is read by workers and the main thread only; nothing here changes it.
    const char* home{std::getenv("HOME")};  // NOLINT(concurrency-mt-unsafe): nobody writes the environment
    if ((home != nullptr) && (home[0] != '\0')) {
        return std::string{home};
    }
    passwd entry{};
    passwd* found{nullptr};  // NOLINT(misc-const-correctness): getpwuid_r takes passwd**
    std::vector<char> buffer(16384U, '\0');
    if ((::getpwuid_r(::getuid(), &entry, buffer.data(), buffer.size(), &found) == 0) && (found != nullptr) &&
        (entry.pw_dir != nullptr) && (entry.pw_dir[0] != '\0')) {
        return std::string{entry.pw_dir};
    }
    return "/";
}

// ---------------------------------------------------------------------------------------------------------------
// Listing

takt::Status list_directory(const std::string& directory, const bool include_hidden, std::vector<Entry>& out,
                               const std::size_t max_entries) noexcept {
    out.clear();
    DirStream dir{};
    const takt::Status opened{dir.open_path(directory.c_str())};
    if (opened != takt::Status::kOk) {
        return opened;
    }
    TAKT_ASSERT(dir.fd() >= 0);  // it is open; clang-tidy 21 cannot tell
    for (std::size_t scanned{0U}; scanned < kMaxDirScan; ++scanned) {
        const dirent* raw{dir.next()};
        if (raw == nullptr) {
            return (errno == 0) ? takt::Status::kOk : map_errno(errno);
        }
        const std::string name{static_cast<const char*>(raw->d_name)};
        if (is_dot_or_dotdot(name.c_str()) || (!include_hidden && (name.front() == '.'))) {
            continue;
        }
        struct stat info{};
        if (::fstatat(dir.fd(), name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0) {
            continue;  // gone since it was listed
        }
        if (out.size() >= max_entries) {
            return takt::Status::kResourceLimit;
        }
        Entry entry{};
        entry.name = name;
        if (S_ISDIR(info.st_mode)) {
            entry.type = EntryType::kDirectory;
        } else if (S_ISREG(info.st_mode)) {
            entry.type = EntryType::kFile;
        } else if (S_ISLNK(info.st_mode)) {
            entry.type = EntryType::kSymlink;
            struct stat target{};
            entry.link_to_directory = (::fstatat(dir.fd(), name.c_str(), &target, 0) == 0) && S_ISDIR(target.st_mode);
        } else {
            entry.type = EntryType::kOther;
        }
        entry.size = static_cast<std::uint64_t>(info.st_size);
        entry.modified = static_cast<std::int64_t>(info.st_mtim.tv_sec);
        entry.mode = info.st_mode & kPermissionMask;
        entry.executable = S_ISREG(info.st_mode) && ((info.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0);
        out.push_back(std::move(entry));
    }
    return takt::Status::kResourceLimit;
}

void sort_entries(std::vector<Entry>& entries, const SortKey key, const bool descending) noexcept {
    std::sort(entries.begin(), entries.end(), [key, descending](const Entry& a, const Entry& b) {
        const bool a_dir{is_directory_like(a)};
        const bool b_dir{is_directory_like(b)};
        if (a_dir != b_dir) {
            return a_dir;
        }
        const int cmp{compare_entries(a, b, key)};
        return descending ? (cmp > 0) : (cmp < 0);
    });
}

// ---------------------------------------------------------------------------------------------------------------
// Preview

// NOLINTNEXTLINE(readability-function-cognitive-complexity): open, read and a UTF-8 scan in one place
takt::Status read_head(const std::string& path, const std::size_t max_bytes, std::string& out,
                         bool& binary) noexcept {
    out.clear();
    binary = false;
    const FileDescriptor fd{::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC)};
    if (!fd.valid()) {
        return map_errno(errno);
    }
    struct stat info{};
    if (::fstat(fd.get(), &info) != 0) {
        return map_errno(errno);
    }
    if (!S_ISREG(info.st_mode)) {
        return takt::Status::kInvalidArgument;
    }
    std::vector<char> chunk(kReadChunk, '\0');
    const std::size_t limit{(max_bytes / kReadChunk) + 1U + static_cast<std::size_t>(kMaxIntrRetries)};
    for (std::size_t iteration{0U}; (iteration < limit) && (out.size() < max_bytes); ++iteration) {
        const std::size_t want{std::min(kReadChunk, max_bytes - out.size())};
        const ssize_t got{::read(fd.get(), chunk.data(), want)};
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            return map_errno(errno);
        }
        if (got == 0) {
            break;
        }
        out.append(chunk.data(), static_cast<std::size_t>(got));
    }
    // Binary: a NUL, or more than 10% bytes that are not valid UTF-8 (a sequence cut by max_bytes is not counted).
    std::size_t invalid{0U};
    const std::size_t size{out.size()};
    std::size_t i{0U};
    for (std::size_t guard{0U}; (guard < size) && (i < size); ++guard) {
        const auto byte{static_cast<unsigned char>(out[i])};
        if (byte == 0U) {
            binary = true;
            return takt::Status::kOk;
        }
        std::size_t need{0U};
        bool lead_ok{true};
        if (byte < 0x80U) {
            need = 0U;
        } else if ((byte >= 0xC2U) && (byte <= 0xDFU)) {
            need = 1U;
        } else if ((byte >= 0xE0U) && (byte <= 0xEFU)) {
            need = 2U;
        } else if ((byte >= 0xF0U) && (byte <= 0xF4U)) {
            need = 3U;
        } else {
            lead_ok = false;
        }
        if (!lead_ok) {
            ++invalid;
            ++i;
            continue;
        }
        std::size_t present{0U};
        while ((present < need) && ((i + 1U + present) < size) &&
               ((static_cast<unsigned char>(out[i + 1U + present]) & 0xC0U) == 0x80U)) {
            ++present;
        }
        if (present == need) {
            i += 1U + need;
        } else if ((i + 1U + present) >= size) {
            break;  // cut by the end of the head
        } else {
            ++invalid;
            ++i;
        }
    }
    // A NUL later in the head is found by the scan above only up to the point it reaches: check the rest.
    if (out.find('\0') != std::string::npos) {
        binary = true;
    } else {
        binary = (invalid * 10U) > size;
    }
    return takt::Status::kOk;
}

// ---------------------------------------------------------------------------------------------------------------
// Changing files

takt::Status make_directory(const std::string& path) noexcept {
    if (::mkdir(path.c_str(), 0777) != 0) {
        return map_errno(errno);
    }
    return takt::Status::kOk;
}

namespace {

/// Whether link() failed with @p error because there are no hard links here, not because of these paths.
[[nodiscard]] bool no_hard_links(const int error) noexcept {
    return (error == EPERM) || (error == ENOSYS) || (error == EOPNOTSUPP) || (error == EMLINK);
}

/// Renames a file (not a directory) without ever replacing one, where the system offers no call for that: takes the new
/// name first with an empty file, which must not exist yet, and renames over that. @return 0 or the errno.
[[nodiscard]] int rename_to_taken_name(const std::string& from, const std::string& to) noexcept {
    const FileDescriptor taken{::open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)};
    if (!taken.valid()) {
        return errno;
    }
    if (::rename(from.c_str(), to.c_str()) == 0) {
        return 0;
    }
    const int error{errno};
    struct stat own{};
    struct stat there{};
    if ((::fstat(taken.get(), &own) == 0) && (::lstat(to.c_str(), &there) == 0) && same_file(own, there)) {
        static_cast<void>(::unlink(to.c_str()));  // cleaning up: the first error is the one to tell
    }
    return error;
}

}  // namespace

// NOLINTNEXTLINE(readability-function-cognitive-complexity): the documented fallback paths of the rename
takt::Status rename_entry(const std::string& from, const std::string& to) noexcept {
    int error{0};
    bool fallback{true};
#ifdef SYS_renameat2
    // glibc may not declare renameat2, so the system call is made directly.
    if (::syscall(SYS_renameat2, AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), kRenameNoReplace) == 0) {
        return takt::Status::kOk;
    }
    error = errno;
    fallback = (error == ENOSYS) || (error == EINVAL);
#else
    static_cast<void>(kRenameNoReplace);  // not used on this system
#endif
    if (fallback) {
        struct stat info{};
        if (::fstatat(AT_FDCWD, from.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0) {
            return map_errno(errno);
        }
        if (S_ISDIR(info.st_mode)) {
            struct stat existing{};
            if (::fstatat(AT_FDCWD, to.c_str(), &existing, AT_SYMLINK_NOFOLLOW) == 0) {
                return takt::Status::kAlreadyExists;
            }
            if (errno != ENOENT) {
                return map_errno(errno);
            }
            if (::renameat(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str()) != 0) {
                error = errno;
            } else {
                return takt::Status::kOk;
            }
        } else {
            if (::linkat(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), 0) != 0) {
                error = errno;
                if (no_hard_links(error)) {
                    error = rename_to_taken_name(from, to);
                    if (error == 0) {
                        return takt::Status::kOk;
                    }
                }
            } else {
                if (::unlinkat(AT_FDCWD, from.c_str(), 0) != 0) {
                    error = errno;
                    // Ignored: cleaning up: the first error is the one to tell.
                    static_cast<void>(::unlinkat(AT_FDCWD, to.c_str(), 0));
                } else {
                    return takt::Status::kOk;
                }
            }
        }
    }
    if ((error == EEXIST) || (error == ENOTEMPTY)) {
        return takt::Status::kAlreadyExists;
    }
    return map_errno(error);
}

bool is_mount_point(const std::string& path) noexcept {
    const std::string full{absolute(path)};
    if (full == "/") {
        return true;
    }
    std::string directory{};
    std::string base{};
    split_path(full, directory, base);
    FileDescriptor parent_fd{};
    struct stat info{};
    return (open_directory_fd(directory, parent_fd) == takt::Status::kOk) &&
           (::fstatat(parent_fd.get(), base.c_str(), &info, AT_SYMLINK_NOFOLLOW) == 0) &&
           mounted_at(parent_fd.get(), base.c_str(), info);
}

namespace {

/// copy_entry(), which takes note in @p copied (unless nullptr) of what it copied.
[[nodiscard]] takt::Status copy_path(const std::string& from, const std::string& to, const OpContext& context,
                                       CopiedEntries* const copied) noexcept {
    const std::string from_path{absolute(from)};
    const std::string to_path{absolute(to)};
    if ((from_path == "/") || (to_path == "/")) {
        return takt::Status::kInvalidArgument;
    }
    std::string from_dir{};
    std::string from_base{};
    std::string to_dir{};
    std::string to_base{};
    split_path(from_path, from_dir, from_base);
    split_path(to_path, to_dir, to_base);
    FileDescriptor from_fd{};
    FileDescriptor to_fd{};
    takt::Status status{open_directory_fd(from_dir, from_fd)};
    if (status != takt::Status::kOk) {
        return status;
    }
    status = open_directory_fd(to_dir, to_fd);
    if (status != takt::Status::kOk) {
        return status;
    }
    struct stat existing{};
    if (::fstatat(to_fd.get(), to_base.c_str(), &existing, AT_SYMLINK_NOFOLLOW) == 0) {
        return takt::Status::kAlreadyExists;
    }
    if (errno != ENOENT) {
        return map_errno(errno);
    }
    struct stat info{};
    if (::fstatat(from_fd.get(), from_base.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0) {
        return map_errno(errno);
    }
    CopyState state{};
    state.context = &context;
    state.buffer.assign(kCopyChunk, '\0');
    state.root = Boundary::of(from_fd.get(), from_base.c_str(), info);
    if (copied != nullptr) {
        state.root.leave_out_home();  // it is not deleted afterwards, so it is not copied either
    }
    state.display = from_path;
    state.target = to_path;
    state.copied = copied;
    if (S_ISDIR(info.st_mode)) {
        if ((to_path.compare(0U, from_path.size() + 1U, from_path + "/") == 0) || holds_directory(info, to_dir)) {
            return takt::Status::kInvalidArgument;  // into itself, by its own path or by another
        }
        status = copy_tree(from_fd.get(), from_base.c_str(), to_fd.get(), to_base.c_str(), info, state);
    } else if (cancelled(context)) {
        status = takt::Status::kInterrupted;
    } else {
        status = copy_leaf(from_fd.get(), from_base.c_str(), to_fd.get(), to_base.c_str(), info, from_path, state);
    }
    if ((status == takt::Status::kOk) && (state.lost != 0U)) {
        report(context, state.done, "not kept: " + lost_text(state.lost) + ": " + from_path);
    }
    return status;
}

/// The entry that a delete, a trash or a move takes away from its directory.
struct RemovalTarget final {
    std::string full{};       ///< its absolute, normalised path
    std::string base{};       ///< the last component of it
    FileDescriptor parent{};  ///< the directory that holds it
    struct stat info{};       ///< its lstat
};

/// Looks up @p path, and refuses what must never be taken away: a path with ".." (kInvalidArgument), "/", the user's
/// home directory and those that hold it, whatever path names them, and a mount point (kPermissionDenied).
[[nodiscard]] takt::Status find_removal_target(const std::string& path, RemovalTarget& out) noexcept {
    if (has_dotdot(path)) {
        return takt::Status::kInvalidArgument;
    }
    out.full = absolute(path);
    // By its path too: a link on the way to the home directory is no directory that holds it, but the path ends with it.
    const std::string home{normalize(home_directory())};
    if ((out.full == "/") || (out.full == home) || (home.compare(0U, out.full.size() + 1U, out.full + "/") == 0)) {
        return takt::Status::kPermissionDenied;
    }
    std::string directory{};
    split_path(out.full, directory, out.base);
    const takt::Status status{open_directory_fd(directory, out.parent)};
    if (status != takt::Status::kOk) {
        return status;
    }
    if (::fstatat(out.parent.get(), out.base.c_str(), &out.info, AT_SYMLINK_NOFOLLOW) != 0) {
        return map_errno(errno);
    }
    const bool holds_home{S_ISDIR(out.info.st_mode) && holds_directory(out.info, home_directory())};
    return (holds_home || mounted_at(out.parent.get(), out.base.c_str(), out.info)) ? takt::Status::kPermissionDenied
                                                                                    : takt::Status::kOk;
}

/// remove_entry(); with @p copied (the end of a move) only what it covers is deleted.
[[nodiscard]] takt::Status remove_path(const std::string& path, const OpContext& context,
                                         const CopiedEntries* const copied) noexcept {
    RemovalTarget entry{};
    const takt::Status status{find_removal_target(path, entry)};
    if (status != takt::Status::kOk) {
        return status;
    }
    if (cancelled(context)) {
        return takt::Status::kInterrupted;
    }
    const int parent_fd{entry.parent.get()};
    const bool covered{(copied == nullptr) || copied->covers(entry.full, entry.info)};
    if (covered && S_ISDIR(entry.info.st_mode)) {
        Boundary boundary{Boundary::of(parent_fd, entry.base.c_str(), entry.info)};
        boundary.leave_out_home();
        return remove_tree(parent_fd, entry.base, boundary, context, entry.full, copied);
    }
    if (covered && (::unlinkat(parent_fd, entry.base.c_str(), 0) == 0)) {
        report(context, 1U, entry.full);
        return takt::Status::kOk;
    }
    if (copied == nullptr) {
        return map_errno(errno);
    }
    report(context, 0U, "kept: " + entry.full);
    return takt::Status::kPermissionDenied;
}

}  // namespace

takt::Status copy_entry(const std::string& from, const std::string& to, const OpContext& context) noexcept {
    return copy_path(from, to, context, nullptr);
}

takt::Status move_entry(const std::string& from, const std::string& to, const OpContext& context) noexcept {
    RemovalTarget source{};
    takt::Status status{find_removal_target(from, source)};
    if (status != takt::Status::kOk) {
        return status;
    }
    const takt::Status renamed{rename_entry(from, to)};
    if (renamed != takt::Status::kNotSupported) {
        return renamed;
    }
    // Another file system: a copy and a delete. What could not be deleted afterwards is not copied in the first place.
    if (::faccessat(source.parent.get(), ".", W_OK | X_OK, AT_EACCESS) != 0) {
        return map_errno(errno);
    }
    CopiedEntries copied{};
    status = copy_path(from, to, context, &copied);
    return (status == takt::Status::kOk) ? remove_path(from, context, &copied) : status;
}

takt::Status remove_entry(const std::string& path, const OpContext& context) noexcept {
    return remove_path(path, context, nullptr);
}

namespace {

constexpr std::string_view kTrashInfoSuffix{".trashinfo"};

/// The name in the trash of @p base at the @p attempt: with " (2)" and so on after the first, and with its end cut off
/// (between two characters of UTF-8) where the name and ".trashinfo" would be longer than @p longest bytes.
[[nodiscard]] std::string trash_name(const std::string& base, const std::int32_t attempt,
                                     const std::size_t longest) noexcept {
    constexpr std::size_t kMaxContinuationBytes{3U};
    const std::string suffix{(attempt == 1) ? std::string{} : (" (" + std::to_string(attempt) + ")")};
    const std::size_t taken{suffix.size() + kTrashInfoSuffix.size()};
    const std::size_t room{(longest > taken) ? (longest - taken) : 1U};
    std::size_t size{std::min(base.size(), room)};
    if (size < base.size()) {
        const auto continues = [&base](const std::size_t at) {
            return (static_cast<std::uint8_t>(base[at]) & 0xC0U) == 0x80U;
        };
        std::size_t cut{size};
        for (std::size_t back{0U}; (back < kMaxContinuationBytes) && (cut > 1U) && continues(cut); ++back) {
            --cut;
        }
        size = continues(cut) ? size : cut;  // not UTF-8: any byte is as good as another
    }
    return base.substr(0U, size) + suffix;
}

}  // namespace

takt::Status move_to_trash(const std::string& path, std::string& trashed_name) noexcept {
    trashed_name.clear();
    RemovalTarget entry{};
    takt::Status status{find_removal_target(path, entry)};
    if (status != takt::Status::kOk) {
        return status;  // not kNotSupported for a mount point: nobody should offer to delete it instead
    }
    const std::string& full{entry.full};
    const std::string trash{trash_directory()};
    const std::string files{join(trash, "files")};
    const std::string infos{join(trash, "info")};
    status = make_directories(trash, 0700);
    if (status == takt::Status::kOk) {
        status = make_directories(files, 0700);
    }
    if (status == takt::Status::kOk) {
        status = make_directories(infos, 0700);
    }
    if (status != takt::Status::kOk) {
        return status;
    }
    struct stat parent_info{};
    struct stat trash_info{};
    if ((::fstat(entry.parent.get(), &parent_info) != 0) || (::stat(files.c_str(), &trash_info) != 0)) {
        return map_errno(errno);
    }
    if (parent_info.st_dev != trash_info.st_dev) {
        return takt::Status::kNotSupported;
    }
    const std::string& base{entry.base};
    const std::string content{"[Trash Info]\nPath=" + percent_encode(full) + "\nDeletionDate=" + deletion_date() +
                              "\n"};
    const long name_max{::pathconf(infos.c_str(), _PC_NAME_MAX)};  // less than NAME_MAX on some encrypted folders
    const std::size_t longest{(name_max > 0) ? static_cast<std::size_t>(name_max) : std::size_t{NAME_MAX}};
    for (std::int32_t attempt{1}; attempt <= kMaxTrashTries; ++attempt) {
        const std::string candidate{trash_name(base, attempt, longest)};
        const std::string info_path{join(infos, candidate + std::string{kTrashInfoSuffix})};
        FileDescriptor info_fd{::open(info_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)};
        if (!info_fd.valid()) {
            if (errno == EEXIST) {
                continue;
            }
            return map_errno(errno);
        }
        takt::Status step{write_all(info_fd.get(), content.data(), content.size())};
        if (step == takt::Status::kOk) {
            step = info_fd.close_checked();
        }
        if (step == takt::Status::kOk) {
            step = rename_entry(full, join(files, candidate));
        }
        if (step == takt::Status::kOk) {
            trashed_name = candidate;
            return takt::Status::kOk;
        }
        info_fd.reset(-1);
        // Ignored: cleaning up: the first error is the one to tell.
        static_cast<void>(::unlinkat(AT_FDCWD, info_path.c_str(), 0));
        if (step != takt::Status::kAlreadyExists) {
            return step;
        }
    }
    return takt::Status::kResourceLimit;
}

std::string format_size(const std::uint64_t bytes) noexcept {
    if (bytes < 1024U) {
        return std::to_string(bytes) + " B";
    }
    static constexpr std::array<const char*, 5> kUnits{"B", "KiB", "MiB", "GiB", "TiB"};
    std::uint32_t shift{10U};
    std::size_t unit{1U};
    while ((unit < 4U) && ((bytes >> (shift + 10U)) != 0U)) {
        shift += 10U;
        ++unit;
    }
    const std::uint64_t whole{bytes >> shift};
    const std::uint64_t rest{bytes & ((static_cast<std::uint64_t>(1U) << shift) - 1U)};
    const std::uint64_t tenth{(rest * 10U) >> shift};
    return std::to_string(whole) + "." + std::to_string(tenth) + " " + kUnits[unit];
}

takt::Status follow_links(const std::string& path, std::string& target) noexcept {
    constexpr std::size_t kMaxLinks{40U};  // as Linux
    std::vector<char> buffer(kMaxLinkTarget, '\0');
    target = path;
    for (std::size_t followed{0U}; followed <= kMaxLinks; ++followed) {
        const ssize_t size{::readlink(target.c_str(), buffer.data(), buffer.size())};
        if (size < 0) {
            // EINVAL: no link. What does not exist yet is an end too: the caller is about to create it.
            const bool at_end{(errno == EINVAL) || (errno == ENOENT)};
            return at_end ? takt::Status::kOk : map_errno(errno);
        }
        const std::string_view next{buffer.data(), static_cast<std::size_t>(size)};
        const bool absolute{!next.empty() && (next.front() == '/')};
        target = absolute ? std::string{next} : join(parent(target), next);
    }
    return takt::Status::kInvalidArgument;
}

DirectoryLock::DirectoryLock(const std::string& directory, const takt::Duration timeout) noexcept {
    constexpr std::chrono::milliseconds kPoll{2};
    FileDescriptor fd{::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
    const takt::TimePoint until{takt::MonotonicClock::now() + timeout};
    bool waiting{fd.valid()};
    for (std::uint64_t round{0U}; waiting && (round <= static_cast<std::uint64_t>(timeout / kPoll)); ++round) {
        if (::flock(fd.get(), LOCK_EX | LOCK_NB) == 0) {
            fd_ = fd.release();
            waiting = false;
        } else {
            waiting = ((errno == EWOULDBLOCK) || (errno == EINTR)) && (takt::MonotonicClock::now() < until);
            if (waiting) {
                std::this_thread::sleep_for(kPoll);
            }
        }
    }
}

DirectoryLock::~DirectoryLock() {
    if (fd_ >= 0) {
        static_cast<void>(::close(fd_));  // gives the lock back
    }
}

}  // namespace bord::fs
