#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>

#include "takt/core/status.hpp"
#include "takt/time/clock.hpp"
#include "bord/app/app.hpp"
#include "bord/app/scene.hpp"
#include "bord/host/command.hpp"
#include "bord/host/registry.hpp"
#include "bord/term/backend.hpp"
#include "bord/term/cell.hpp"
#include "bord/term/event.hpp"
#include "bord/ui/canvas.hpp"
#include "test_framework.hpp"

// The classes of bordwerk that a host derives from, in a program with RTTI and exceptions, the compiler's default (see
// CMakeLists.txt here above), while bordwerk's library is compiled without them. Such a class must have nothing that only
// the library has: the type information of a class is where its first function is that is neither pure nor inline, so
// the host's program could not be linked ("undefined reference to typeinfo for bord::app::Scene"). That this file links
// is most of the test.

namespace {

using namespace std::chrono_literals;

/// A scene that uses the defaults of all functions that have one.
class HostScene final : public bord::app::Scene {
public:
    [[nodiscard]] std::string_view title() const noexcept override { return "Of the host"; }
    bool on_event(bord::app::App& /*app*/, const bord::term::Event& event) noexcept override {
        return event.type == bord::term::EventType::kKey;
    }
    void draw(bord::app::App& app, bord::ui::Canvas& canvas) noexcept override {
        static_cast<void>(canvas.text(0U, 0U, "drawn by the host", app.theme().text));
    }
};

/// A terminal that keeps what is written to it.
class HostBackend final : public bord::term::Backend {
public:
    [[nodiscard]] takt::Status start() noexcept override { return takt::Status::kOk; }
    void stop() noexcept override {}
    [[nodiscard]] takt::Status read(std::string& /*out*/, takt::Duration /*timeout*/) noexcept override {
        return takt::Status::kOk;
    }
    [[nodiscard]] takt::Status write(const std::string_view bytes) noexcept override {
        written.append(bytes);
        return takt::Status::kOk;
    }
    [[nodiscard]] bord::term::Size size() const noexcept override { return bord::term::Size{80U, 24U}; }
    [[nodiscard]] bool take_resize() noexcept override { return false; }
    void wake() noexcept override {}

    std::string written{};
};

/// Where a command's output goes when the host runs it by itself.
class HostOutput final : public bord::host::Output {
public:
    void line(const std::string_view text) noexcept override { lines.append(text); }
    void progress(const float /*ratio*/, const std::string_view /*label*/) noexcept override {}

    std::string lines{};
};

}  // namespace

TEST_CASE(embed_a_scene_and_a_backend_of_a_host_with_rtti) {
    auto scene{std::make_unique<HostScene>()};
    const bord::app::Scene& base{*scene};
    CHECK(typeid(base) == typeid(HostScene));
    CHECK(dynamic_cast<const HostScene*>(&base) != nullptr);
    CHECK(!base.overlay());
    CHECK(!base.hides_log_panel());

    const bord::host::Registry registry{"Host", ""};
    HostBackend backend{};
    const bord::term::Backend& terminal{backend};
    CHECK(typeid(terminal) == typeid(HostBackend));
    CHECK(backend.set_mouse(true) == takt::Status::kNotSupported);  // the default of a backend without a mouse
    CHECK(backend.take_termination() == 0);

    bord::app::AppOptions options{};
    options.persist = false;
    bord::app::App app{registry, backend, std::move(options)};
    app.push(std::move(scene));
    REQUIRE(app.start() == takt::Status::kOk);
    REQUIRE(app.step(33ms) == takt::Status::kOk);
    CHECK(backend.written.find("drawn") != std::string::npos);  // the writer leaves out blanks that are there already
    CHECK(backend.written.find("Of the host") != std::string::npos);
    app.stop();
}

TEST_CASE(embed_an_output_of_a_host_with_rtti) {
    HostOutput output{};
    bord::host::Output& base{output};
    CHECK(typeid(base) == typeid(HostOutput));
    bord::host::CommandSpec command{};
    command.name = "hello";
    command.run = [](const bord::host::Invocation& /*invocation*/, bord::host::Output& out) {
        try {
            throw std::runtime_error{"caught by the host"};
        } catch (const std::exception& error) {
            out.line(error.what());
        }
        return takt::Status::kOk;
    };
    const bord::host::CancelToken cancel{};
    bord::host::Invocation invocation{};
    std::string error{};
    REQUIRE(bord::host::make_invocation(command, {}, cancel, invocation, error) == takt::Status::kOk);
    CHECK(command.run(invocation, base) == takt::Status::kOk);
    CHECK(output.lines == "caught by the host");
}
