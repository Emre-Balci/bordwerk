/// @file scenes.hpp
/// @brief The built-in scenes. Hosts normally need none of these: run() starts with the title (or hub) and the hub
/// opens the rest. They are public so a host can open one directly (e.g. `mytool tui files /var/log`).

#ifndef BORD_APP_SCENES_HPP
#define BORD_APP_SCENES_HPP

#include <memory>
#include <string>

#include "bord/app/scene.hpp"
#include "bord/host/command.hpp"

namespace bord::app {

/// The host's name as an animated banner, its tagline, "Press any key". Any key replaces it with the hub.
[[nodiscard]] std::unique_ptr<Scene> make_title_scene() noexcept;
/// Cards: one per command group (or ungrouped command), then Files, Dashboard, Log, Settings; badges row.
[[nodiscard]] std::unique_ptr<Scene> make_hub_scene() noexcept;
/// The commands of @p group as a list (opened from a hub card of several commands).
[[nodiscard]] std::unique_ptr<Scene> make_group_scene(std::string group) noexcept;
/// The two-pane file manager, starting in @p directory (empty: State::last_directory, else the working directory).
[[nodiscard]] std::unique_ptr<Scene> make_files_scene(std::string directory = {}) noexcept;
[[nodiscard]] std::unique_ptr<Scene> make_dashboard_scene() noexcept;
/// The form of @p command's parameters, then its run: live output, progress, Cancel, result. @p command must
/// outlive the scene (it is the registry's).
[[nodiscard]] std::unique_ptr<Scene> make_runner_scene(const host::CommandSpec& command) noexcept;
[[nodiscard]] std::unique_ptr<Scene> make_log_scene() noexcept;
[[nodiscard]] std::unique_ptr<Scene> make_settings_scene() noexcept;
/// An overlay listing the key hints of the scene below it, and the global keys.
[[nodiscard]] std::unique_ptr<Scene> make_help_scene() noexcept;
/// An overlay: type to filter every command, scene and file action; Enter opens it.
[[nodiscard]] std::unique_ptr<Scene> make_palette_scene() noexcept;

}  // namespace bord::app

#endif  // BORD_APP_SCENES_HPP
