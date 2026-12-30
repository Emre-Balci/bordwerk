/// @file command.hpp
/// @brief A host command: its parameters, how it is invoked, and how it reports back.
///
/// Host code includes only bord/host/ (and taktwerk): it never sees the UI. Run functions are called on a worker
/// thread and may block; they report only through Output, and stop early when the CancelToken says so.

#ifndef BORD_HOST_COMMAND_HPP
#define BORD_HOST_COMMAND_HPP

#include <atomic>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "takt/containers/span.hpp"
#include "takt/core/status.hpp"

namespace bord::host {

static_assert(std::atomic<bool>::is_always_lock_free);

/// Whether @p text switches a flag on: "true", "1", "yes" or "on", in upper or lower case. The forms and the values
/// that a command receives are both read with this, so they cannot disagree.
[[nodiscard]] bool is_flag_on(std::string_view text) noexcept;

enum class ParamKind : std::uint8_t { kFlag, kInteger, kNumber, kText, kPath, kChoice };

/// One parameter of a command. bordwerk builds the command's form from these, so a host writes no UI code.
/// Values travel as text: "true"/"false" for flags, decimal for numbers, the choice itself for choices.
struct ParamSpec final {
    std::string name{};           ///< the key, as in the host's CLI (e.g. "root"); unique within the command
    std::string title{};          ///< the form's label (e.g. "Folder to scan")
    std::string help{};           ///< one line shown under the field
    ParamKind kind{ParamKind::kText};
    std::string default_value{};  ///< for a flag, empty is false
    /// kInteger (and kNumber, as whole numbers): the range, inclusive, when min < max. The smallest or the largest
    /// std::int64_t: no bound on that side.
    std::int64_t min{0};
    std::int64_t max{0};
    std::vector<std::string> choices{};  ///< kChoice: the allowed values, in display order
    bool required{false};         ///< kText, kPath: an empty value is refused
    /// kNumber: the range, inclusive, where it is not one of whole numbers; when one of these is finite, min and max do
    /// not count.
    double number_min{-std::numeric_limits<double>::infinity()};
    double number_max{std::numeric_limits<double>::infinity()};

    [[nodiscard]] static ParamSpec flag(std::string name, std::string title, bool default_on = false) noexcept;
    [[nodiscard]] static ParamSpec integer(std::string name, std::string title, std::int64_t default_value,
                                           std::int64_t min, std::int64_t max) noexcept;
    [[nodiscard]] static ParamSpec number(std::string name, std::string title, double default_value) noexcept;
    [[nodiscard]] static ParamSpec text(std::string name, std::string title, std::string default_value = {}) noexcept;
    [[nodiscard]] static ParamSpec path(std::string name, std::string title, std::string default_value = {}) noexcept;
    [[nodiscard]] static ParamSpec choice(std::string name, std::string title, std::vector<std::string> choices,
                                          std::string default_value = {}) noexcept;
};

/// Set by the UI (the user pressed Cancel, or bordwerk is quitting), polled by run functions. Thread-safe.
class CancelToken final {
public:
    CancelToken() noexcept = default;
    void cancel() noexcept { cancelled_.store(true, std::memory_order_release); }
    [[nodiscard]] bool cancelled() const noexcept { return cancelled_.load(std::memory_order_acquire); }
    /// The flag itself, for code that polls one and does not know this class (bord::fs::OpContext,
    /// bord::cli::ProcessOptions). It lives as long as the token.
    [[nodiscard]] const std::atomic<bool>& flag() const noexcept { return cancelled_; }

private:
    std::atomic<bool> cancelled_{false};
};

/// The validated parameter values of one run, every parameter present (defaults filled in).
class Invocation final {
public:
    Invocation() noexcept = default;

    /// The value of @p name as text; empty when there is no such parameter.
    [[nodiscard]] std::string_view text(std::string_view name) const noexcept;
    [[nodiscard]] bool flag(std::string_view name) const noexcept;
    /// 0 when absent or not an integer.
    [[nodiscard]] std::int64_t integer(std::string_view name) const noexcept;
    /// 0.0 when absent or not a number.
    [[nodiscard]] double number(std::string_view name) const noexcept;

    /// The values in the order of the command's parameters, as (name, value).
    [[nodiscard]] const std::vector<std::pair<std::string, std::string>>& values() const noexcept { return values_; }
    /// The values as CLI arguments: "--name=value" for each, "--name" for a set flag and nothing for a clear one.
    void to_arguments(std::vector<std::string>& out) const noexcept;

    [[nodiscard]] const CancelToken& cancel() const noexcept { return *cancel_; }

private:
    friend class InvocationBuilder;
    std::vector<std::pair<std::string, std::string>> values_{};
    std::vector<ParamKind> kinds_{};  ///< same order as values_; to_arguments() needs to know the flags
    const CancelToken* cancel_{&kNeverCancelled};
    static const CancelToken kNeverCancelled;
};

/// How a run reports. bordwerk's implementation queues everything to the UI thread; it is thread-safe. A run that writes
/// faster than the screen can follow waits in line() for the UI thread to draw: do not call it with a lock that a scene
/// of yours takes. Lines are UTF-8 without the line end (a '\n' inside splits them).
class Output {
public:
    Output(const Output&) = delete;
    Output& operator=(const Output&) = delete;
    Output(Output&&) = delete;
    Output& operator=(Output&&) = delete;

    virtual void line(std::string_view text) noexcept = 0;
    /// @p ratio in [0, 1] (clamped); negative: progress unknown (a spinner). @p label: what is being done now.
    virtual void progress(float ratio, std::string_view label = {}) noexcept = 0;
    /// Cancelled when the user has stopped the run, or bordwerk ends: for file actions, which get no Invocation. It lives
    /// as long as the run. nullptr where nobody can cancel (an Output of a host's own).
    [[nodiscard]] virtual const CancelToken* cancel() const noexcept { return nullptr; }

protected:
    Output() noexcept = default;
    ~Output() = default;
};

/// Run functions must not throw (bordwerk is built without exceptions) and return kOk or the reason they failed.
using RunFunction = std::function<takt::Status(const Invocation&, Output&)>;

struct CommandSpec final {
    std::string name{};     ///< unique, as in the host's CLI (e.g. "scan")
    std::string title{};    ///< shown on cards and in the palette (e.g. "Scan disks")
    std::string summary{};  ///< one line
    std::string group{};    ///< hub card the command belongs to; empty: a card of its own
    char32_t icon{0U};      ///< a glyph for its card (e.g. U'⌕'); 0: bordwerk picks one
    std::vector<ParamSpec> params{};
    bool confirm{false};    ///< ask "Run <title>?" before running (for commands that change things)
    RunFunction run{};
};

/// Builds a validated Invocation for @p spec from (name, value) pairs: unknown names are refused, missing ones take
/// their default, flags accept true/false/1/0/yes/no/on/off, integers must parse and be in range, choices must be
/// one of the choices, required text and paths must not be empty.
/// @return kOk; kNotFound for an unknown name (@p error names it); kInvalidArgument for a bad value (@p error says
/// which parameter and why, as a sentence for the form). @p cancel must outlive @p out.
[[nodiscard]] takt::Status make_invocation(const CommandSpec& spec,
                                             takt::Span<const std::pair<std::string, std::string>> values,
                                             const CancelToken& cancel, Invocation& out, std::string& error) noexcept;

/// Fills an Invocation (bordwerk's own code, and tests, through make_invocation()).
class InvocationBuilder final {
public:
    /// @p kinds: the kind of each value, same order (missing entries count as kText).
    static void set(Invocation& invocation, std::vector<std::pair<std::string, std::string>> values,
                    const CancelToken& cancel, std::vector<ParamKind> kinds = {}) noexcept;
};

}  // namespace bord::host

#endif  // BORD_HOST_COMMAND_HPP
