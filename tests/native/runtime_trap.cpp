// Ends as a native program ends through nex_rt, for the tests nex_native_rt_*. The first argument
// is the number of a trap kind, or "error" for a failed main. With "closed" after it, standard
// error is closed first.
#include "runtime/nex_rt.hpp"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <span>
#include <string_view>
#include <system_error>

namespace {

// Neither text ends where its length says, as the runtime is given no final NUL.
constexpr const char* kPath = "demo/add.nex, and more";
constexpr const char* kError = "OpenError.missing, and more";

constexpr RtSite kSite{.path = kPath,
                       .path_length = 12,
                       .begin_line = 1,
                       .begin_column = 10,
                       .end_line = 205,
                       .end_column = 4'294'967'295};

}  // namespace

int main(int argc, char** argv) {
    const std::span arguments{argv, static_cast<std::size_t>(argc)};
    if (arguments.size() < 2) {
        return 2;
    }
    if (arguments.size() > 2 &&
        (std::string_view{arguments[2]} != "closed" || std::fclose(stderr) != 0)) {
        return 2;
    }
    const std::string_view what{arguments[1]};
    if (what == "error") {
        nex_rt_report_error(kError, 17);
        return 1;
    }
    std::uint8_t kind = 0;
    if (std::from_chars(std::to_address(what.begin()), std::to_address(what.end()), kind).ec !=
        std::errc{}) {
        return 2;
    }
    nex_rt_trap(static_cast<RtTrap>(kind), &kSite);
}
