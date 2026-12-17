// A stub: no type is known yet, a member of a value is deferred, and the constants keep their
// source order.
#include "names/declared_types.hpp"

#include "frontend/syntax.hpp"
#include "names/context.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::names::detail {

std::optional<KnownType> type_of_written(const Context& /*context*/, ModuleId /*module*/,
                                         TypeId /*type*/) {
    return std::nullopt;
}

std::optional<KnownType> type_of_expression(const Context& /*context*/, ModuleId /*module*/,
                                            const BodyFacts& /*facts*/, ExprId /*expr*/) {
    return std::nullopt;
}

Outcome lookup_value_member(Context& /*context*/, ModuleId /*module*/,
                            const std::optional<KnownType>& /*receiver*/, std::string_view /*name*/,
                            Span /*name_span*/, Placement /*placement*/) {
    return Deferred{DeferReason::unknown_receiver};
}

std::vector<std::pair<ModuleId, DeclId>> constant_order(const Context& context) {
    std::vector<std::pair<ModuleId, DeclId>> order;
    const auto count = static_cast<std::uint32_t>(context.result.modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        const ModuleId module{.index = index};
        const SyntaxTree& syntax = tree(context, module);
        for (const DeclId item : syntax.items()) {
            const DeclId id = syntax.declaration_of(item);
            if (std::holds_alternative<ConstDecl>(syntax.decl(id).data)) {
                order.emplace_back(module, id);
            }
        }
    }
    return order;
}

}  // namespace nex::names::detail
