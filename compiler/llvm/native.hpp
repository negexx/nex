// The interface of the native backend (slice 10). No LLVM type appears here, so the driver can
// include it without LLVM's headers.
#pragma once

#include "ir/ir.hpp"
#include "support/diagnostic.hpp"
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
    bool entry{};             // the C main that runs Module::entry; other functions become internal
    std::string path_prefix;  // cut from source paths in traps
    std::vector<Probe> probes;
    bool trace_calls{};  // report each function that is entered, for tests only
};

// A limit of this compiler: a construct that has IR but no native code.
inline constexpr DiagnosticCode kNotSupported = DiagnosticCode::code<1002>();

// What of a module that ir::verify accepts cannot be built natively: String, the operations of a
// Vec that are not emitted yet, expect and the failure of a test, a value of more than 2^31-1
// bytes, a constant of more than 64 MiB and a function with more than 512 MiB of slots. One
// kNotSupported for each function that has any of these, at the first one, in the order of the
// functions. A type counts also where it is only led to by a reference or a view, and what no
// function uses is not looked at. A function without a body has its report from the lowering. No
// constant is expanded.
[[nodiscard]] std::vector<Diagnostic> unsupported(const ir::Module& module);

// The code of a module that ir::verify accepts, whose spans are of the source map. Each of its
// exports is a C function of that name, as ir::c_signature has it. The error is a fault of the
// compiler, not of the program: a construct that is not lowered yet, an entry that is asked for and
// not there, or LLVM IR that LLVM's verifier refuses. A fatal error inside LLVM ends the process
// with status 70.
[[nodiscard]] std::expected<std::vector<std::byte>, std::string>
emit(const ir::Module& module, const SourceMap& sources, const Options& options);

}  // namespace nex::native
