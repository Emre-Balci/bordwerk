/// @file file_ops.hpp
/// @brief Listing, previewing and changing files for the file manager (POSIX). Blocking: call from workers only.
///
/// Safety (AGENTS.md "Safety rules"): nothing here follows a symbolic link when deleting, moving or copying a tree
/// (a link is copied or removed as a link); tree walks never cross into another file system; trees are walked with
/// an explicit stack (no recursion) relative to open directory descriptors (openat/unlinkat with O_NOFOLLOW), so a
/// path swapped for a link while it runs cannot redirect the walk. Nothing is overwritten: an existing target is
/// kAlreadyExists. A mount point is never deleted, trashed or moved. A move deletes nothing that is not in its copy.
/// Asking the user is the caller's job; these functions do what they are told.

#ifndef BORD_FS_FILE_OPS_HPP
#define BORD_FS_FILE_OPS_HPP

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"

namespace bord::fs {

static_assert(std::atomic<bool>::is_always_lock_free);

enum class EntryType : std::uint8_t { kFile, kDirectory, kSymlink, kOther };

struct Entry final {
    std::string name{};
    EntryType type{EntryType::kOther};  ///< lstat's type: a link is kSymlink
    bool link_to_directory{false};      ///< kSymlink whose target is a directory (stat), for navigation
    std::uint64_t size{0U};             ///< bytes (lstat)
    std::int64_t modified{0};           ///< seconds since the epoch
    std::uint32_t mode{0U};             ///< permission bits (07777)
    bool executable{false};             ///< a regular file with any x bit
};

enum class SortKey : std::uint8_t { kName, kSize, kModified, kExtension };

/// Joins a directory and a name with exactly one '/'.
[[nodiscard]] std::string join(std::string_view directory, std::string_view name) noexcept;
/// The parent directory of an absolute normalised path ("/" for "/" and "/x").
[[nodiscard]] std::string parent(std::string_view path) noexcept;
/// Makes @p path absolute against @p base (when relative) and removes ".", "..", repeated and trailing '/'.
/// Text only: no file system access, links are not resolved.
[[nodiscard]] std::string normalize(std::string_view path, std::string_view base = "/") noexcept;
/// The process's working directory, "/" when unknown.
[[nodiscard]] std::string current_directory() noexcept;
/// $HOME, or the passwd entry's home, or "/".
[[nodiscard]] std::string home_directory() noexcept;

/// The entries of @p directory except "." and "..", dot files only when @p include_hidden, unsorted.
/// @return kOk; kResourceLimit when it holds more than @p max_entries (the first max_entries are listed);
/// kNotFound, kPermissionDenied, kInvalidArgument (not a directory), kSystemError.
[[nodiscard]] takt::Status list_directory(const std::string& directory, bool include_hidden,
                                            std::vector<Entry>& out, std::size_t max_entries = 100000U) noexcept;

/// Directories (and links to directories) first, then by @p key; names compare case-insensitively with digit runs
/// as numbers ("file2" < "file10"); ties by name. @p descending reverses the order within each of the two groups.
void sort_entries(std::vector<Entry>& entries, SortKey key, bool descending) noexcept;

/// Up to @p max_bytes from the start of the regular file @p path (refuses FIFOs, devices: kInvalidArgument, so a
/// preview never blocks). @p binary is set when the bytes hold a NUL or are not valid UTF-8 for the most part.
[[nodiscard]] takt::Status read_head(const std::string& path, std::size_t max_bytes, std::string& out,
                                       bool& binary) noexcept;

/// Progress of a long operation: bytes done of total (total 0 when unknown), and the path being worked on.
using ProgressFunction = std::function<void(std::uint64_t done, std::uint64_t total, std::string_view current)>;

/// What a tree operation needs besides its paths. cancel may be null; progress may be empty.
struct OpContext final {
    const std::atomic<bool>* cancel{nullptr};
    ProgressFunction progress{};
    std::size_t max_depth{256U};  ///< deeper directories fail the operation with kResourceLimit
};

/// mkdir (mode 0777 & ~umask). kAlreadyExists if anything is there.
[[nodiscard]] takt::Status make_directory(const std::string& path) noexcept;

/// Renames within one file system, never replacing an existing target: with renameat2 RENAME_NOREPLACE where the
/// kernel and the file system have it; elsewhere files with link()+unlink() or, without hard links, over an empty file
/// that takes the new name first, and directories with a checked rename(). kAlreadyExists; kNotSupported across file
/// systems (EXDEV: use move_entry).
[[nodiscard]] takt::Status rename_entry(const std::string& from, const std::string& to) noexcept;

/// Whether something is mounted at @p path: another file system on a directory or, where the mount can be known (on
/// Linux), also a bind mount of the same one or a mounted file. Deleting such a directory would empty what is mounted
/// there and leave the directory.
[[nodiscard]] bool is_mount_point(const std::string& path) noexcept;

/// Copies @p from (file, link or tree) to the new path @p to: regular files to their end, whatever their size says (0
/// in /proc), holes as holes; links as links; the names of one file as names of one copy; directories walked on
/// @p from's file system only (mount points inside, bind mounts of the same device included where the mount can be
/// known, are skipped and reported through progress as "skipped: <path>"); FIFOs, sockets and devices in a tree are
/// skipped likewise, and links where the target has none (FAT).
///
/// The modification time, the permissions, and on Linux the access lists and other extended attributes are kept, but
/// not the labels of security modules. The set-user-ID and set-group-ID bits (and capabilities) of a file are kept only
/// when its copy has the same owner and group: otherwise the program would run with the rights of whoever copied it.
/// What the target cannot keep does not fail the copy: progress gets one line "not kept: <what, ...>: <from>".
/// @return kOk; kAlreadyExists if @p to exists; kInvalidArgument for a directory that is to be copied into itself,
/// whatever path leads there (when a mount does, only after some of it has been copied); kNotSupported when @p from is
/// itself something that would be skipped; kInterrupted when cancelled (what was copied stays); others.
[[nodiscard]] takt::Status copy_entry(const std::string& from, const std::string& to,
                                        const OpContext& context) noexcept;

/// rename_entry(), or across file systems copy_entry() (keeping the owner too, where that is allowed) and then deleting
/// the source, but only what is in the copy: what copy_entry() skips, and what is new or has another size or time than
/// when its copy began, stays where it is with its parent directories. So does what cannot be deleted. Each is reported
/// through progress as "kept: <path>".
/// Not every change can be told: not one between the last look at a file and its deletion, not a second one of the same
/// size within one tick of the file system's clock, and not one through a memory mapping that has set no time yet.
/// @return kOk when all of it has moved; kPermissionDenied when something was kept (the rest has moved), or without any
/// such report when nothing has moved: for what remove_entry() refuses (a path with ".." is kInvalidArgument), and
/// across file systems also for a source whose directory may not be written to and for what may not be read;
/// kInterrupted when cancelled (nothing is deleted before everything is copied); others.
[[nodiscard]] takt::Status move_entry(const std::string& from, const std::string& to,
                                        const OpContext& context) noexcept;

/// Deletes @p path permanently: a file or link with unlink, a tree bottom-up without following links and without
/// leaving its file system: a mount point inside (a bind mount of the same device too, as copy_entry() tells it) is
/// skipped (left in place with its parents) and the call then returns kPermissionDenied after deleting the rest. So is
/// the user's home directory, should a mount show it there.
/// Refuses "/", the user's home directory and those that hold it, whatever path names them, and a mount point
/// (kPermissionDenied), and a path with ".." (kInvalidArgument); nothing is deleted then. kInterrupted when cancelled
/// (what was deleted is gone).
[[nodiscard]] takt::Status remove_entry(const std::string& path, const OpContext& context) noexcept;

/// Moves @p path to the XDG trash of the user ($XDG_DATA_HOME/Trash or ~/.local/share/Trash, files/ and info/ with
/// a .trashinfo holding Path and DeletionDate) when @p path is on the same file system as the trash.
/// @param[out] trashed_name the name it got in files/ (a suffix " (2)" etc. on clashes; the end cut off
/// where ".trashinfo" would make it too long: the whole name stays in Path).
/// @return kOk; kNotSupported when on another file system (the caller may offer remove_entry instead); what
/// remove_entry() refuses is refused here with the same status; others.
[[nodiscard]] takt::Status move_to_trash(const std::string& path, std::string& trashed_name) noexcept;

/// Human-readable size: "512 B", "1.5 KiB", "3.2 MiB", "1.0 GiB", "2.3 TiB" (one decimal from KiB up).
[[nodiscard]] std::string format_size(std::uint64_t bytes) noexcept;

/// Follows @p path while it is a symbolic link, also to a file that does not exist yet, so that replacing the file by
/// a rename replaces what the link points to and not the link. Links in the directories above stay as they are.
/// @param[out] target the path at the end; @p path itself when that is no link or does not exist.
/// @return kOk; kInvalidArgument for a ring of links or too many; the error that reading a link gave.
[[nodiscard]] takt::Status follow_links(const std::string& path, std::string& target) noexcept;

/// A lock on a directory, for a file in it that is read, changed and written again: held while this object lives, by
/// one at a time of those who ask for it (other programs are not kept from the directory). It ends with its process.
class DirectoryLock final {
public:
    /// Waits for another holder at most @p timeout.
    DirectoryLock(const std::string& directory, takt::Duration timeout) noexcept;
    ~DirectoryLock();
    DirectoryLock(const DirectoryLock&) = delete;
    DirectoryLock& operator=(const DirectoryLock&) = delete;
    DirectoryLock(DirectoryLock&&) = delete;
    DirectoryLock& operator=(DirectoryLock&&) = delete;

    /// false when it could not be had: no such directory, a file system without locks, or it took too long.
    [[nodiscard]] bool held() const noexcept { return fd_ >= 0; }

private:
    int fd_{-1};
};

}  // namespace bord::fs

#endif  // BORD_FS_FILE_OPS_HPP
