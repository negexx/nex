// Which types are Copy (reference, Copy types).
#include "analysis/copy_types.hpp"

#include "analysis/analysis.hpp"
#include "analysis/constraints.hpp"
#include "analysis/context.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

CopyTypes::CopyTypes(Context& context)
    : context_{context}, payload_free_(context.resolution.get().symbols.size()) {}

// What is found is kept for every part, so that a type is looked at once however many types hold
// it.
bool CopyTypes::is_copy(TypeRef type) {
    if (const auto found = copy_.find(type); found != copy_.end()) {
        return found->second;  // before the stack, which allocates
    }
    Context& context = context_;
    const TypeTable& types = context.result.types;
    std::vector<TypeRef> stack{type};
    while (!stack.empty()) {
        const TypeRef at = stack.back();
        if (copy_.contains(at)) {
            stack.pop_back();
            continue;
        }
        const TypeData& data = types.get(at);
        bool copy = true;
        bool waits = false;
        switch (data.kind) {
            case TypeKind::view_mut:
            case TypeKind::array:
            case TypeKind::buffer:
            case TypeKind::string:
            case TypeKind::file:
            case TypeKind::structure:  // no struct is Copy until @derive(Copy) exists
                copy = false;
                break;
            case TypeKind::enumeration:
                copy = data.symbol && payload_free(*data.symbol);
                break;
            case TypeKind::generic_param:
                // A type parameter is Copy exactly where it declares Copy.
                copy = data.symbol && constraints_of(context, *data.symbol).copy;
                break;
            case TypeKind::option:
            case TypeKind::result:
                // An Option and a Result have at most two.
                for (std::size_t index = 0; index < types.arity(at); ++index) {
                    const TypeRef part = types.argument(at, index);
                    if (const auto found = copy_.find(part); found != copy_.end()) {
                        copy = copy && found->second;
                    } else {
                        stack.push_back(part);
                        waits = true;
                    }
                }
                break;
            default:
                break;  // the scalars, void, str, View, the error types and what is not known
        }
        if (!waits) {
            copy_.emplace(at, copy);
            stack.pop_back();
        }
    }
    return copy_.at(type);
}

bool CopyTypes::payload_free(names::SymbolId enumeration) {
    std::optional<bool>& known = payload_free_[enumeration.index];
    if (!known) {
        const Context& context = context_;
        const names::Symbol& named = names::symbol(context.resolution, enumeration);
        const auto* id = std::get_if<EnumId>(&named.site);
        if (!named.module || id == nullptr) {
            return false;
        }
        const SyntaxTree& declaring = tree(context, *named.module);
        known = std::ranges::all_of(declaring.list(declaring.enum_decl(*id).cases),
                                    [&declaring](const EnumCase enum_case) {
                                        return declaring.list(enum_case.payload).empty();
                                    });
    }
    return *known;
}

}  // namespace nex::analysis::detail
