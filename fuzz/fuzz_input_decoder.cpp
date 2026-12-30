#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <vector>

#include "bord/term/event.hpp"
#include "bord/term/input_decoder.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view text{(size > 0U) ? reinterpret_cast<const char*>(data) : "", size};
    // The first byte says how the rest is cut in two, as reads of a terminal cut it, and whether a silence follows.
    if (text.empty()) {
        return 0;
    }
    const std::string_view bytes{text.substr(1U)};
    const std::size_t first{bytes.empty() ? 0U : (static_cast<std::size_t>(data[0U] & 0x7FU) % (bytes.size() + 1U))};
    bord::term::InputDecoder decoder{};
    std::vector<bord::term::Event> events{};
    decoder.feed(bytes.substr(0U, first), events);
    if ((data[0U] & 0x80U) != 0U) {
        decoder.flush(events);
    }
    decoder.feed(bytes.substr(first), events);
    decoder.flush(events);
    if (decoder.pending()) {
        std::abort();  // flush() leaves nothing to wait for
    }
    return 0;
}
