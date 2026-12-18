// The stages of the checker, in order.
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <utility>

namespace nex::analysis {

Analysis analyze(const SourceMap& map, const names::Package& package,
                 const names::Resolution& resolution, const Options& options) {
    detail::Context context = detail::make_context(map, package, resolution, options);
    detail::Walker walker{context};
    context.computed_length = [&walker](names::ModuleId module, ExprId length,
                                        detail::Placement placement) {
        return walker.array_length(module, length, placement);
    };
    context.resolve_units = [&walker] { walker.resolve_lengths(); };
    detail::declare_types(context);
    // Plan decision D6: after a diagnostic at a signature place, no body, module constant or
    // comptime assert is checked.
    if (!context.result.signatures_rejected) {
        walker.check_package();
    }
    // No length that has no value goes unsaid.
    if (context.failed_length && context.reports.empty() && context.result.handoffs.empty()) {
        const auto& [module, at] = *context.failed_length;
        detail::report(context, module, detail::kNotConstant, at,
                       "this length cannot be evaluated");
    }
    return detail::finish(std::move(context));
}

}  // namespace nex::analysis
