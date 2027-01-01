// Lowers the bodies of a package to the typed Nex IR (slice 9), which nex check does for --emit=ir
// only. Also gives the rules of @export, which every check asks for (check_exports).
#pragma once

#include "analysis/analysis.hpp"
#include "frontend/diagnostic_list.hpp"
#include "ir/ir.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <expected>
#include <string>
#include <vector>

namespace nex::lower {

struct Options {
    std::size_t max_diagnostics{kDefaultMaxDiagnostics};  // kNoDiagnosticLimit keeps all
    // Lowers what nex build makes code of: the test blocks are left out, and main is found and
    // checked, as are the exports for C.
    bool for_build{};
};

// NOLINTNEXTLINE(bugprone-exception-escape): an ir::Module holds a std::map
struct Lowered {
    // Every function whose signature has an IR type, those that are not lowered without a body.
    ir::Module module;
    // With for_build, first the reports of each @export in the source: a kInvalidExport where it
    // breaks a rule, or a kNotLowered for what is not built yet. The others are in module.exports.
    // Then the kInvalidMain reports: each main after the first, a main beside a library module, or
    // else a wrong signature. Then module.entry is not set. One kNotLowered for each function with
    // a construct that is not lowered yet, at the first one in the source, and a note where the
    // limit left some out.
    std::vector<Diagnostic> diagnostics;
};

// The package must have passed the ownership check, and the analysis must be one that was made
// with Options::keep_constants. The error is a fault of the compiler, and no fault of the program:
// a value that the analysis lacks, or IR that does not verify.
[[nodiscard]] std::expected<Lowered, std::string>
lower(const SourceMap& map, const names::Package& package, const names::Resolution& resolution,
      const analysis::Analysis& analysis, const Options& options = {});

// The reports of each @export that breaks a rule (ADR 0035), those that a build gives, for
// nex check. One that is only not built yet is none of them. The package must have passed the
// ownership check. The error is a fault of the compiler.
[[nodiscard]] std::expected<std::vector<Diagnostic>, std::string>
check_exports(const SourceMap& map, const names::Package& package,
              const names::Resolution& resolution, const analysis::Analysis& analysis,
              std::size_t max_diagnostics = kDefaultMaxDiagnostics);
}  // namespace nex::lower
