// Declared types (slice 4 spec, Declared types and Dot lookup, value rows): the known type of a
// written type and of an expression, and the member of a value. This is what stage 7 asks of them.
// Internal to nex_names.
#pragma once

#include "frontend/syntax.hpp"
#include "names/context.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::names::detail {

// What stage 7 has found in the bodies of one module.
struct BodyFacts {
    std::vector<std::optional<KnownType>> expr_types;  // by ExprId.index of the module's tree
    // What a PathExpr (its last segment), a Member, a self or a StructLiteral (the struct) resolved
    // to.
    std::vector<std::optional<SymbolId>> expr_symbols;
};

[[nodiscard]] std::optional<KnownType> type_of_written(const Context& context, ModuleId module,
                                                       TypeId type);

// Called when the walker leaves an expression, after its children.
[[nodiscard]] std::optional<KnownType> type_of_expression(const Context& context, ModuleId module,
                                                          const BodyFacts& facts, ExprId expr);

// The member of a value (spec, Dot lookup, value rows). Reports NX0301 or NX0302 itself; the caller
// records the use (or the deferral) from the outcome. The name is the text of name_span, and a
// diagnostic keeps a view of it.
[[nodiscard]] Outcome lookup_value_member(Context& context, ModuleId module,
                                          const std::optional<KnownType>& receiver,
                                          std::string_view name, Span name_span,
                                          Placement placement);

// Module constants in an order where a constant comes after the one its initializer's type depends
// on, each once.
[[nodiscard]] std::vector<std::pair<ModuleId, DeclId>> constant_order(const Context& context);

// Gives every constant without an annotation the type of its initializer, so that a walk finds it
// wherever it uses the constant. order is that of constant_order, and facts has one entry for each
// module, which is left as it was. It reports nothing and records no use.
void infer_constant_types(Context& context, std::span<const std::pair<ModuleId, DeclId>> order,
                          std::span<BodyFacts> facts);

}  // namespace nex::names::detail
