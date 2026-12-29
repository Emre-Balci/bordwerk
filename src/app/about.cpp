#include "bord/app/about.hpp"

#include <cstdint>
#include <string>
#include <string_view>

#include "bord/version.hpp"
#include "letter/render/canvas.hpp"
#include "letter/text/banner.hpp"
#include "takt/core/status.hpp"

namespace bord::app {

std::string_view version() noexcept {
    return std::string_view{BORD_VERSION_STRING};
}

takt::Status banner(const std::string_view text, std::string& out) noexcept {
    out.clear();
    letter::Canvas canvas;
    const takt::Status status{letter::render_banner(text, letter::BannerOptions{}, canvas)};
    if (status != takt::Status::kOk) {
        return status;
    }
    std::string row;
    for (std::uint32_t y{0U}; y < canvas.rows(); ++y) {
        row.clear();
        letter::append_row_glyphs(canvas, y, row);
        const std::size_t last{row.find_last_not_of(' ')};
        row.erase(last == std::string::npos ? 0U : last + 1U);
        out += row;
        out += '\n';
    }
    return takt::Status::kOk;
}

}  // namespace bord::app
