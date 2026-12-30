#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>

#include "bord/cli/manifest.hpp"
#include "bord/host/registry.hpp"
#include "takt/core/status.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view text{(size > 0U) ? reinterpret_cast<const char*>(data) : "", size};
    std::unique_ptr<bord::host::Registry> registry{};
    std::string error{};
    const takt::Status status{bord::cli::parse_manifest(text, registry, error)};
    if (takt::is_ok(status) == (registry == nullptr)) {
        std::abort();  // a registry exactly when the parser says so
    }
    if (!takt::is_ok(status) && error.empty()) {
        std::abort();  // the author of the manifest is told why
    }
    double number{0.0};
    static_cast<void>(bord::cli::first_number(text, number));  // it only must not crash
    return 0;
}
