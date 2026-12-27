// The interface of the native backend (slice 10). No LLVM type appears here, so the driver can
// include it without LLVM's headers.
#pragma once

#include "ir/ir.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <vector>

namespace nex::native {

// How a program is built: debug without optimization, release with it.
enum class Profile : std::uint8_t { debug, release };

// What emit gives: a COFF object, or assembly or LLVM IR as text.
enum class Form : std::uint8_t { object, assembly, llvm_ir };

// A function that the tests call through an extra symbol. For tests only.
struct Probe {
    ir::FunctionId function;
    std::string symbol;
};

struct Options {
    Profile profile{};
    Form form{};
    bool entry{};             // the C main adapter; other functions become internal
    std::string path_prefix;  // cut from source paths in traps
    std::vector<Probe> probes;
    bool trace_calls{};  // report each function that is entered, for tests only
};

// The code of a module that ir::verify accepts, whose spans are of the source map. The error is a
// fault of the compiler, not of the program: a construct that is not lowered yet, or LLVM IR that
// LLVM's verifier refuses. A fatal error inside LLVM ends the process with status 70.
[[nodiscard]] std::expected<std::vector<std::byte>, std::string>
emit(const ir::Module& module, const SourceMap& sources, const Options& options);

}  // namespace nex::native
