// The stages of the checker, in order.
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/conditions.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/needs.hpp"
#include "analysis/view_headers.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <utility>

namespace nex::analysis {

Analysis analyze(const SourceMap& map, const names::Package& package,
                 const names::Resolution& resolution, const Options& options) {
    // Typing is the authority on what a constant or a length needs. Where it reads what the needs
    // did not put first, what read it is typed again in the same try once that is typed, and the
    // try is then dropped with all that it found: the next one has that need from the start. A
    // try that is dropped has learnt a need, and there are only so many.
    detail::Learned learned;
    for (;;) {
        detail::Context context = detail::make_context(map, package, resolution, options);
        detail::Walker walker{context, learned};
        context.computed_length = [&walker](names::ModuleId module, ExprId length,
                                            detail::Placement placement) {
            return walker.array_length(module, length, placement);
        };
        context.resolve_units = [&walker] { walker.resolve_lengths(); };
        context.copyable = [&walker](TypeRef type) { return walker.copyable(type); };
        detail::declare_types(context);
        // Plan decision D6: after a diagnostic at a signature place, no body, module constant or
        // comptime assert is checked.
        // A try that has missed a need goes on to the constants, to learn theirs too.
        if (!context.result.signatures_rejected || walker.missed_a_need()) {
            walker.check_constants();
        }
        if (walker.missed_a_need()) {
            continue;
        }
        if (!context.result.signatures_rejected) {
            walker.check_bodies();
            detail::solve_conditions(context);
            // A constant without an annotation has its type only now.
            detail::check_written_views(context);
            walker.list_instances();
        }
        // No length that has no value goes unsaid.
        if (context.failed_length && context.reports.empty()) {
            const auto& [module, at] = *context.failed_length;
            detail::report(context, module, detail::kNotConstant, at,
                           "this length cannot be evaluated");
        }
        if (options.keep_constants) {
            context.result.constants = walker.constants();
        }
        return detail::finish(std::move(context));
    }
}

}  // namespace nex::analysis
