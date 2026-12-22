// Stage 5 (slice 4 spec, Check stages): the names in headers, fields, payloads, constraints,
// conformances, impl heads, alias targets and constant annotations; the methods that each impl adds
// to its type; and the attributes. Internal to nex_names.
#pragma once

#include "frontend/syntax.hpp"
#include "names/generic_scope.hpp"
#include "names/resolution.hpp"
#include "names/types.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace nex::names::detail {

// What the body of a function or method is resolved with.
struct FnInfo {
    SymbolId symbol;  // the function or method
    // In the order written, so a parameter's index is its position. A later parameter with the name
    // of an earlier one is listed too, but it is not resolved: stage 7 must not bind it.
    std::vector<SymbolId> params;
    TypeScope types;  // the generics of the enclosing type, then those of the function
    std::optional<SymbolId> self_type;   // the struct of the body, or the target base of the impl
    std::optional<SymbolId> self_value;  // the self symbol; set for a method with a receiver
};

// An array length of a signature, which is resolved with the bodies.
struct PendingLength {
    ModuleId module;
    ExprId length;
    Placement placement{};
    std::uint32_t scope{};  // read it with length_scope
};

void resolve_signatures(Context& context);

// nullopt: not a function of the package, or a duplicate method, which is not resolved. The
// information stays in the tables, and a copy would copy the generic scope of the function.
[[nodiscard]] std::optional<std::reference_wrapper<const FnInfo>>
fn_info(const Context& context, ModuleId module, FnId fn) noexcept;
[[nodiscard]] std::optional<std::reference_wrapper<const FnInfo>>
fn_info(const Tables& tables, ModuleId module, FnId fn) noexcept;

[[nodiscard]] std::span<const PendingLength> pending_lengths(const Context& context) noexcept;

// The generic parameters in scope where a pending length is written.
[[nodiscard]] const TypeScope& length_scope(const Context& context,
                                            const PendingLength& pending) noexcept;

// The base type of the target of an impl, aliases followed; nullopt when it does not resolve.
[[nodiscard]] std::optional<SymbolId> impl_target(const Context& context, ModuleId module,
                                                  ImplId impl) noexcept;
[[nodiscard]] std::optional<SymbolId> impl_target(const Tables& tables, ModuleId module,
                                                  ImplId impl) noexcept;

// Whether only impls with type arguments, or of an array type, supply a method of that name for a
// base type.
[[nodiscard]] bool generic_impl_supplies(const Context& context, SymbolId type,
                                         std::string_view name);
[[nodiscard]] bool generic_impl_supplies(const Tables& tables, SymbolId type,
                                         std::string_view name);

}  // namespace nex::names::detail
