/// @file settings.hpp
/// @brief What bordwerk remembers between sessions: settings (the user's choices) and state (progress, history).

#ifndef BORD_APP_SETTINGS_HPP
#define BORD_APP_SETTINGS_HPP

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "takt/core/status.hpp"

namespace bord::app {

enum class Animations : std::uint8_t { kFull, kReduced, kOff };

/// $XDG_CONFIG_HOME/bordwerk/<app>/settings.json
struct Settings final {
    std::string theme{"classic"};
    Animations animations{Animations::kFull};
    bool badges{true};          ///< show badges and milestone toasts (DESIGN.md D-7)
    bool show_title{true};      ///< start with the title screen
    bool show_hidden{false};    ///< the file manager shows dot files
    bool mouse{true};
    bool log_panel{true};       ///< show the log panel in the lower half of the screen (when the host allows it)
    std::vector<std::string> bookmarks{};   ///< absolute paths
    std::vector<std::string> dashboard{};   ///< metric names in tile order; empty: every metric in registry order
};

/// $XDG_STATE_HOME/bordwerk/<app>/state.json
struct State final {
    std::map<std::string, std::uint64_t> command_runs{};  ///< successful runs per command name
    std::map<std::string, double> milestone_best{};        ///< best value seen per milestone (metric kinds)
    std::vector<std::string> unlocked{};                   ///< milestone names, in unlock order
    std::string last_directory{};                          ///< the file manager's last folder
};

/// The directory for @p app_name's files of @p kind ("config" or "state"): $XDG_CONFIG_HOME or ~/.config,
/// $XDG_STATE_HOME or ~/.local/state, then "/bordwerk/<app_name>" with @p app_name lower-cased and every character
/// other than [a-z0-9-_] replaced by '-'. @return kNotFound when neither the XDG variable nor HOME is set.
[[nodiscard]] takt::Status data_directory(const std::string& app_name, const char* kind, std::string& out) noexcept;

[[nodiscard]] bool operator==(const Settings& a, const Settings& b) noexcept;
[[nodiscard]] bool operator==(const State& a, const State& b) noexcept;

/// Reads @p path. A missing file gives the defaults and kOk; unknown keys are ignored; a key of the wrong type keeps
/// its default. @return kOk, or kInvalidArgument for a file that is not JSON (the defaults are kept), or why it could
/// not be read. @param[out] problem unless nullptr, on an error: what is wrong, for the user ("line 4 is not valid
/// JSON", "permission denied").
[[nodiscard]] takt::Status load_settings(const std::string& path, Settings& out,
                                           std::string* problem = nullptr) noexcept;
[[nodiscard]] takt::Status load_state(const std::string& path, State& out, std::string* problem = nullptr) noexcept;

/// What to write when another bordwerk may have written the file since: @p saved, which is in the file now, with what was
/// changed here from @p base (as it was read, or last written) to @p now. Of the lists, what was added and what was
/// taken away; runs are added up, and of two best values of a milestone the better one counts (of one that is new in
/// both, the one from here: which is better cannot be told).
[[nodiscard]] Settings merge_settings(const Settings& base, const Settings& now, const Settings& saved) noexcept;
[[nodiscard]] State merge_state(const State& base, const State& now, const State& saved) noexcept;

/// Gives a file that cannot be read another name, so that it is not overwritten: "<path>.bad", or ".bad2" and so on
/// when there is one. @param[out] name the new path.
/// @return kOk; kAlreadyExists when all of 100 names are taken; others.
[[nodiscard]] takt::Status set_aside(const std::string& path, std::string& name) noexcept;

/// Writes @p now to @p path, unless it is still @p known (what was read or written here last): together with what
/// another bordwerk has written there since (merge_settings()), and after giving a file that cannot be read another name
/// (set_aside()). Instances that end at the same time do it one after the other. On kOk @p known is @p now.
/// @param[out] aside unless nullptr: that other name, or empty. When nothing could be written the file has its own name
/// again, so that the next start tells about it.
[[nodiscard]] takt::Status update_settings(const std::string& path, const Settings& now, Settings& known,
                                             std::string* aside = nullptr) noexcept;
[[nodiscard]] takt::Status update_state(const std::string& path, const State& now, State& known,
                                          std::string* aside = nullptr) noexcept;

/// Writes atomically (a temporary file in the same directory, then rename), creating the directories.
[[nodiscard]] takt::Status save_settings(const std::string& path, const Settings& settings) noexcept;
[[nodiscard]] takt::Status save_state(const std::string& path, const State& state) noexcept;

}  // namespace bord::app

#endif  // BORD_APP_SETTINGS_HPP
