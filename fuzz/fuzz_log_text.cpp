#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

#include "bord/log/level.hpp"
#include "bord/log/text.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view text{(size > 0U) ? reinterpret_cast<const char*>(data) : "", size};
    std::string shown{};
    bord::log::sanitize(text, shown);
    if (!bord::log::is_sanitized(shown)) {
        std::abort();  // what goes to the terminal must not control it
    }
    const std::size_t cut{bord::log::utf8_prefix_bytes(shown, shown.size() / 2U)};
    if (cut > (shown.size() / 2U)) {
        std::abort();
    }
    static_cast<void>(bord::log::detect_level(text, bord::log::Level::kInfo));  // it only must not crash
    return 0;
}
