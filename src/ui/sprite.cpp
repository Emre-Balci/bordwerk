#include "bord/ui/sprite.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "letter/app/animation.hpp"
#include "letter/app/convert.hpp"
#include "letter/render/canvas.hpp"
#include "letter/text/banner.hpp"
#include "bord/term/utf8.hpp"

namespace bord::ui {

namespace {

bool transparent(const term::Cell& cell) noexcept {
    return (cell.width == 0U) || ((cell.ch == U' ') && (cell.style.bg.kind == term::Color::Kind::kDefault));
}

/// Copies letterwerk's canvas into @p buffer. Blank cells stay blank (transparent); lit cells of a banner take
/// @p banner_style when not null, else the cell's own colours as truecolour.
takt::Status to_buffer(const letter::Canvas& art, const term::Style* const banner_style,
                         term::CellBuffer& buffer) noexcept {
    if ((art.columns() > term::kMaxColumns) || (art.rows() > term::kMaxRows)) {
        return takt::Status::kResourceLimit;
    }
    const takt::Status status{
        buffer.resize(static_cast<std::uint16_t>(art.columns()), static_cast<std::uint16_t>(art.rows()))};
    if (status != takt::Status::kOk) {
        return status;
    }
    for (std::uint32_t y{0U}; y < art.rows(); ++y) {
        for (std::uint32_t x{0U}; x < art.columns(); ++x) {
            const letter::Cell& cell{art.at(x, y)};
            if (letter::is_blank(cell)) {
                continue;
            }
            term::Style style{};
            if (banner_style != nullptr) {
                style = *banner_style;
            } else {
                style.fg = term::Color::rgb(cell.foreground.r, cell.foreground.g, cell.foreground.b);
                if (cell.has_background) {
                    style.bg = term::Color::rgb(cell.background.r, cell.background.g, cell.background.b);
                }
            }
            // Ignored: what is outside is cut off.
            static_cast<void>(buffer.put(static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y), cell.glyph,
                                         style));
        }
    }
    return takt::Status::kOk;
}

}  // namespace

takt::Status Sprite::add_frame_from_text(const std::string_view art, const term::Style& style) noexcept {
    std::string_view rest{art};
    if (!rest.empty() && (rest.back() == '\n')) {
        rest.remove_suffix(1U);
    }
    if (art.empty()) {
        return takt::Status::kInvalidArgument;
    }
    std::size_t widest{0U};
    std::size_t rows{0U};
    std::size_t pos{0U};
    // Each pass consumes one line and its '\n'.
    while (pos <= rest.size()) {
        const std::size_t end{rest.find('\n', pos)};
        const std::size_t stop{(end == std::string_view::npos) ? rest.size() : end};
        widest = std::max(widest, term::text_width(rest.substr(pos, stop - pos)));
        ++rows;
        pos = stop + 1U;
    }
    if (widest == 0U) {
        return takt::Status::kInvalidArgument;
    }
    if ((widest > term::kMaxColumns) || (rows > term::kMaxRows)) {
        return takt::Status::kResourceLimit;
    }
    const std::uint16_t w{static_cast<std::uint16_t>(widest)};
    const std::uint16_t h{static_cast<std::uint16_t>(rows)};
    term::CellBuffer frame;
    const takt::Status status{frame.resize(w, h)};
    if (status != takt::Status::kOk) {
        return status;
    }
    std::uint16_t y{0U};
    pos = 0U;
    while ((pos <= rest.size()) && (y < h)) {
        const std::size_t end{rest.find('\n', pos)};
        const std::size_t stop{(end == std::string_view::npos) ? rest.size() : end};
        static_cast<void>(frame.put_text(0U, y, rest.substr(pos, stop - pos), style));  // what is outside is cut off
        ++y;
        pos = stop + 1U;
    }
    return add_frame(frame);
}

takt::Status Sprite::add_frame(const term::CellBuffer& frame) noexcept {
    if ((frame.columns() == 0U) || (frame.rows() == 0U)) {
        return takt::Status::kInvalidArgument;
    }
    if (!frames_.empty() && ((frame.columns() != width_) || (frame.rows() != height_))) {
        return takt::Status::kInvalidArgument;
    }
    frames_.push_back(frame);
    width_ = frame.columns();
    height_ = frame.rows();
    return takt::Status::kOk;
}

void Sprite::clear() noexcept {
    frames_.clear();
    width_ = 0U;
    height_ = 0U;
}

const term::CellBuffer* Sprite::frame(const std::size_t index) const noexcept {
    return frames_.empty() ? nullptr : &frames_[index % frames_.size()];
}

void Sprite::draw(Canvas& canvas, const std::uint16_t x, const std::uint16_t y, const std::size_t index,
                  const term::Color* const tint) const noexcept {
    const term::CellBuffer* const buffer{frame(index)};
    if (buffer == nullptr) {
        return;
    }
    for (std::uint16_t row{0U}; row < height_; ++row) {
        const std::uint32_t py{static_cast<std::uint32_t>(y) + row};
        if (py >= canvas.height()) {
            break;
        }
        for (std::uint16_t col{0U}; col < width_; ++col) {
            const std::uint32_t px{static_cast<std::uint32_t>(x) + col};
            if (px >= canvas.width()) {
                break;
            }
            const term::Cell* const cell{buffer->cell(col, row)};
            if ((cell == nullptr) || transparent(*cell)) {
                continue;
            }
            term::Cell tinted{*cell};
            if (tint != nullptr) {
                tinted.style.fg = *tint;
            }
            // Ignored: what is outside is cut off.
            static_cast<void>(canvas.put(static_cast<std::uint16_t>(px), static_cast<std::uint16_t>(py), tinted));
        }
    }
}

takt::Status sprite_from_banner(const std::string_view text, const BannerFont font, const term::Style& style,
                                  Sprite& out) noexcept {
    if (std::any_of(text.begin(), text.end(), [](const char c) { return static_cast<unsigned char>(c) >= 0x80U; })) {
        return takt::Status::kNotSupported;
    }
    letter::BannerOptions options{};
    options.ink = U'█';
    options.spacing = 1U;
    options.compact = (font == BannerFont::kCompact);
    letter::Canvas art;
    takt::Status status{letter::render_banner(text, options, art)};
    if (status != takt::Status::kOk) {
        return status;
    }
    term::CellBuffer frame;
    status = to_buffer(art, &style, frame);
    if (status != takt::Status::kOk) {
        return status;
    }
    Sprite result;
    status = result.add_frame(frame);
    if (status == takt::Status::kOk) {
        out = std::move(result);
    }
    return status;
}

namespace {

/// Gives @p options the size that keeps @p image within @p fit (cells are twice as high as wide). Rows stay 0, "from the
/// picture", unless even one column would make it too high.
void fit_size(const letter::Image& image, const ImageFit& fit, letter::ConvertOptions& options) noexcept {
    options.columns = fit.columns;
    options.rows = 0U;
    if ((fit.rows > 0U) && (image.width() > 0U) && (image.height() > 0U)) {
        const std::uint64_t limit{(std::uint64_t{fit.rows} * 2U * image.width()) / image.height()};
        const std::uint64_t columns{std::min<std::uint64_t>(fit.columns, std::max<std::uint64_t>(limit, 1U))};
        options.columns = static_cast<std::uint32_t>(columns);
        options.rows = (limit == 0U) ? fit.rows : 0U;
    }
}

}  // namespace

takt::Status sprite_from_image(const char* const path, const std::uint16_t columns, Sprite& out) noexcept {
    ImageFit fit{};
    fit.columns = columns;
    return sprite_from_image(path, fit, out);
}

takt::Status sprite_from_image(const char* const path, const ImageFit& fit, Sprite& out) noexcept {
    std::vector<letter::AnimationFrame> frames;
    takt::Status status{takt::Status::kOk};
    if (fit.first_frame_only) {
        frames.emplace_back();
        status = letter::load_image(path, frames.front().image);
    } else {
        status = letter::load_animation(path, frames);
    }
    if (status != takt::Status::kOk) {
        return status;
    }
    letter::ConvertOptions options{};
    options.cell_aspect = 0.5F;
    options.mode = letter::Mode::kBlocks;
    if (!frames.empty()) {
        fit_size(frames.front().image, fit, options);
    }
    Sprite result;
    for (const letter::AnimationFrame& source : frames) {
        letter::Canvas art;
        status = letter::convert(source.image, options, art);
        if (status != takt::Status::kOk) {
            return status;
        }
        term::CellBuffer frame;
        status = to_buffer(art, nullptr, frame);
        if (status != takt::Status::kOk) {
            return status;
        }
        status = result.add_frame(frame);
        if (status != takt::Status::kOk) {
            return status;
        }
    }
    if (result.frame_count() == 0U) {
        return takt::Status::kInvalidArgument;
    }
    out = std::move(result);
    return takt::Status::kOk;
}

}  // namespace bord::ui
