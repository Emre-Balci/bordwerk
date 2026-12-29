/// @file scene.hpp
/// @brief A screen of the application: title, hub, files, dashboard, a dialog... The App keeps a stack of them.

#ifndef BORD_APP_SCENE_HPP
#define BORD_APP_SCENE_HPP

#include <string>
#include <string_view>
#include <vector>

#include "takt/time/clock.hpp"
#include "bord/term/event.hpp"
#include "bord/ui/canvas.hpp"

namespace bord::app {

class App;

/// A key and what it does, for the bottom bar and the help overlay (e.g. {"Enter", "Open"}).
struct KeyHint final {
    std::string keys{};
    std::string action{};
};

/// All calls come on the UI thread, in this order per frame: on_event() for each event, update(), draw().
/// A scene never blocks: blocking work goes to App::workers(), whose results come back through Workers::post().
/// Everything of it is defined here: bordwerk is compiled without RTTI, so a host that has it (the compiler's default)
/// would miss the type information of a class whose functions are in bordwerk's library.
class Scene {
public:
    Scene() noexcept = default;
    virtual ~Scene() = default;
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;
    Scene(Scene&&) = delete;
    Scene& operator=(Scene&&) = delete;

    /// Shown in the HUD.
    [[nodiscard]] virtual std::string_view title() const noexcept = 0;
    /// When the scene becomes the top of the stack (pushed, or uncovered by a pop).
    virtual void on_enter(App& /*app*/) noexcept {}
    /// When the scene stops being the top (covered or removed).
    virtual void on_exit(App& /*app*/) noexcept {}
    /// @return true when the scene used the event. Unused events go to the App's global keys: Escape/q back (pop;
    /// quit from the last scene), '?' or F1 help, ':' or Ctrl+P the command palette, Ctrl+L redraw, Ctrl+C quit.
    /// The App takes some keys before the scene sees them: Ctrl+G or F9 (focus the log panel, or the scene again),
    /// Ctrl+T or F12 (show or hide the log panel), and every event while the log panel has the focus.
    virtual bool on_event(App& app, const term::Event& event) noexcept = 0;
    virtual void update(App& /*app*/, takt::Duration /*dt*/) noexcept {}
    /// Draws the whole of @p canvas (the area between the HUD bars, less the log panel's lower half when it is
    /// shown), every frame.
    virtual void draw(App& app, ui::Canvas& canvas) noexcept = 0;
    /// The scene's keys for the bottom bar, most important first.
    virtual void key_hints(std::vector<KeyHint>& /*out*/) const noexcept {}
    /// All of its keys, for the help overlay; the ones of the bottom bar unless the scene has more.
    virtual void help_keys(std::vector<KeyHint>& out) const noexcept { key_hints(out); }
    /// An overlay (dialog, palette, help) is drawn over the scene below it, which is drawn first and gets no events.
    [[nodiscard]] virtual bool overlay() const noexcept { return false; }
    /// true: the log panel is not shown while this scene is the one drawn (the title screen; the Log scene, which
    /// shows the log full size).
    [[nodiscard]] virtual bool hides_log_panel() const noexcept { return false; }
};

}  // namespace bord::app

#endif  // BORD_APP_SCENE_HPP
