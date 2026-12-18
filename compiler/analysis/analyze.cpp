// The stages of the checker, in order.
#include "analysis/analysis.hpp"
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
    detail::declare_types(context);
    // Plan decision D6: after a diagnostic at a signature place, no body, module constant or
    // comptime assert is checked.
    if (!context.result.signatures_rejected) {
        detail::declare_constant_types(context);
        walker.check_package();
    }
    return detail::finish(std::move(context));
}

}  // namespace nex::analysis
