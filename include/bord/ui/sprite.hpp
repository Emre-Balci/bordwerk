/// @file sprite.hpp
/// @brief Cell art with frames: banners, pictures and hand-drawn art that scenes animate.

#ifndef BORD_UI_SPRITE_HPP
#define BORD_UI_SPRITE_HPP

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "takt/core/status.hpp"
#include "bord/term/cell.hpp"
#include "bord/term/cell_buffer.hpp"
#include "bord/ui/canvas.hpp"

namespace bord::ui {

/// Frames of the same size. A cell whose glyph is ' ' with a default background is transparent when drawn.
class Sprite final {
public:
    Sprite() noexcept = default;

    /// One frame from UTF-8 lines separated by '\n', in @p style; the width is the widest line.
    /// @return kOk; kInvalidArgument for empty art; kResourceLimit above term::kMaxColumns x term::kMaxRows.
    [[nodiscard]] takt::Status add_frame_from_text(std::string_view art, const term::Style& style) noexcept;
    /// One frame copied from @p frame. The first frame sets the size; later ones must match (kInvalidArgument).
    [[nodiscard]] takt::Status add_frame(const term::CellBuffer& frame) noexcept;
    void clear() noexcept;

    [[nodiscard]] std::uint16_t width() const noexcept { return width_; }
    [[nodiscard]] std::uint16_t height() const noexcept { return height_; }
    [[nodiscard]] std::size_t frame_count() const noexcept { return frames_.size(); }
    /// The frame @p index (modulo frame_count()), nullptr when there are none.
    [[nodiscard]] const term::CellBuffer* frame(std::size_t index) const noexcept;

    /// Draws frame @p index at (@p x, @p y) of @p canvas, clipped, skipping transparent cells. When
    /// @p tint is not null, each drawn cell takes its foreground colour (for flashes and themes).
    void draw(Canvas& canvas, std::uint16_t x, std::uint16_t y, std::size_t index,
              const term::Color* tint = nullptr) const noexcept;

private:
    std::vector<term::CellBuffer> frames_{};
    std::uint16_t width_{0U};
    std::uint16_t height_{0U};
};

enum class BannerFont : std::uint8_t {
    kBlock,    ///< letterwerk's 5x7 font, 7 rows per line, ink '█'
    kCompact,  ///< the same with half blocks, 4 rows per line
};

/// A one-frame sprite of @p text drawn with letterwerk's built-in font in @p style.
/// @return kNotSupported for text with letters outside ASCII, which the font does not have ('?' would stand for them);
/// render_banner()'s status otherwise (kInvalidArgument for empty text or control characters).
[[nodiscard]] takt::Status sprite_from_banner(std::string_view text, BannerFont font, const term::Style& style,
                                                Sprite& out) noexcept;

/// The room a picture gets, and how much of it is loaded.
struct ImageFit final {
    std::uint16_t columns{80U};    ///< as wide as this, or less where rows is reached first
    std::uint16_t rows{0U};        ///< at most as high as this; 0: as high as the width asks for
    bool first_frame_only{false};  ///< of an animated GIF; a long one, which is kResourceLimit else, can be loaded so
};

/// A sprite of the picture in the file @p path (PNM, BMP, PNG, JPEG, GIF: every frame of an animated GIF), converted
/// by letterwerk to the size @p fit allows (cell aspect 0.5) in half blocks with truecolour; colours are later downgraded
/// by Screen. @return the decoder's or converter's status (kNotFound, kInvalidArgument, ...).
[[nodiscard]] takt::Status sprite_from_image(const char* path, const ImageFit& fit, Sprite& out) noexcept;
/// The same, @p columns wide, with every frame.
[[nodiscard]] takt::Status sprite_from_image(const char* path, std::uint16_t columns, Sprite& out) noexcept;

}  // namespace bord::ui

#endif  // BORD_UI_SPRITE_HPP
