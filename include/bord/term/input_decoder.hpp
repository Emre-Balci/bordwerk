/// @file input_decoder.hpp
/// @brief Turns the bytes a terminal sends into events.

#ifndef BORD_TERM_INPUT_DECODER_HPP
#define BORD_TERM_INPUT_DECODER_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "bord/term/event.hpp"

namespace bord::term {

/// Decodes xterm-style input: UTF-8 text; C0 controls (CR/LF -> kEnter, HT -> kTab, DEL/BS -> kBackspace,
/// Ctrl+A..Z -> kChar + kCtrl); ESC + key -> that key + kAlt; CSI and SS3 sequences for cursor, editing and
/// function keys, with xterm modifier parameters ("ESC [1;5A" = Ctrl+Up), "ESC [Z" = Shift+Tab; SGR mouse
/// ("ESC [<b;x;yM/m", 1-based on the wire, 0-based in events); bracketed paste ("ESC [200~ ... ESC [201~", one
/// kPaste event, cut at kMaxPasteBytes); focus ("ESC [I", "ESC [O"). Unknown sequences are dropped whole.
///
/// A lone ESC is ambiguous until more bytes come or none do: feed() keeps it pending, and the caller calls flush()
/// when no byte has arrived for its escape timeout (about 25 ms), which turns it into kEscape. The rest of a sequence
/// or of a paste may take much longer, over a slow connection for instance: unless what is pending is ambiguous(), the
/// caller waits for seconds before it calls flush().
///
/// The text of a paste must not act as keys. What still comes of a paste that flush() has ended is therefore dropped,
/// however late it comes, until its end marker. If that was lost, the user brings the keys back: a lone ESC, the next
/// paste, or bytes that are nothing but whole sequences (of cursor and function keys, the mouse) are no text.
class InputDecoder final {
public:
    InputDecoder() noexcept = default;

    /// Decodes @p bytes, appending every complete event to @p out. An incomplete sequence at the end is kept for the
    /// next call; a CSI sequence longer than kMaxSequence bytes is dropped whole: its first kMaxSequence bytes at
    /// once, the rest as it comes, up to and including its final byte, or up to a byte no CSI sequence holds (that
    /// byte is decoded).
    void feed(std::string_view bytes, std::vector<Event>& out) noexcept;

    /// Ends what is pending as if no more bytes will follow: a lone ESC becomes kEscape, ESC + an incomplete
    /// sequence is dropped, the skipping of an overlong CSI sequence ends. An unterminated paste is delivered as it is.
    /// Bytes that turn out to be the rest of a paste marker after all, when the next feed() brings them, are taken so.
    void flush(std::vector<Event>& out) noexcept;

    /// @return true when bytes came that wait for more: the caller should call flush() after a time without any, see
    /// ambiguous().
    [[nodiscard]] bool pending() const noexcept {
        return !flushed_ && (!pending_.empty() || (paste_state_ == PasteState::kOpen) || skip_csi_);
    }

    /// @return true when what is pending may be all there is: ESC, or what Alt+[ and Alt+O send. The caller then waits
    /// for its escape timeout, otherwise for seconds: the rest is on its way. In an open paste nothing is ambiguous.
    [[nodiscard]] bool ambiguous() const noexcept;

    /// @return true from the start marker of a paste to its end, also after flush() delivered what there was of it.
    [[nodiscard]] bool pasting() const noexcept { return paste_state_ != PasteState::kNone; }

    static constexpr std::size_t kMaxSequence{64U};

private:
    enum class PasteState : std::uint8_t {
        kNone,
        kOpen,      ///< Between the markers.
        kDropping,  ///< flush() delivered the paste before its end marker came: the rest of it is dropped.
    };

    /// Takes the text of the open paste at the start of @p text, with its end marker if it is there (the paste is over
    /// then). @return how many bytes were taken: all but the marker's possible beginning when it is not there.
    [[nodiscard]] std::size_t take_paste(std::string_view text, std::vector<Event>& out) noexcept;

    std::string pending_{};
    std::string paste_{};
    std::string given_up_{};  ///< The beginning of a paste marker that the last flush() took for a key or dropped.
    PasteState paste_state_{PasteState::kNone};
    bool skip_csi_{false};  ///< The rest of an overlong CSI sequence is being dropped.
    bool flushed_{false};   ///< Nothing has come since the last flush().
};

}  // namespace bord::term

#endif  // BORD_TERM_INPUT_DECODER_HPP
