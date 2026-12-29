// A C++ program that includes the header that nex build writes for payload_export.nex, with the
// strict warnings of the project. It links only where the names have C linkage.
#include "payload_export.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

static_assert(std::is_same_v<decltype(&nex_payload_size),
                             std::int32_t (*)(const std::uint8_t*, std::size_t, std::size_t*)>);

int main() {
    constexpr std::array<std::uint8_t, 3> kInput{2, 7, 8};
    std::size_t out = 0;
    const std::int32_t status = nex_payload_size(kInput.data(), kInput.size(), &out);
    return status == 0 && out == 2 ? 0 : 1;
}
