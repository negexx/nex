#include "analysis/constraints.hpp"

#include "analysis/context.hpp"
#include "names/resolution.hpp"

namespace nex::analysis::detail {

const ParamConstraints& constraints_of(Context& context, names::SymbolId generic_param) {
    const auto [at, added] = context.constraints.try_emplace(generic_param);
    if (!added) {
        return at->second;
    }
    for (const names::SymbolId written : context.queries.constraints_of(generic_param)) {
        const names::Symbol& named = names::symbol(context.resolution, written);
        if (named.kind == names::SymbolKind::interface) {
            at->second.interfaces.push_back(written);
        } else if (named.kind == names::SymbolKind::constraint) {
            // The built-in constraints are Copy and Ordered, and no other.
            at->second.copy = at->second.copy || named.name == "Copy";
            at->second.ordered = at->second.ordered || named.name == "Ordered";
        }
    }
    return at->second;
}

}  // namespace nex::analysis::detail
