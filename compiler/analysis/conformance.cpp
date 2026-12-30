// Declared conformances (slice 6 spec, Conformance). Every walk is iterative.
#include "analysis/conformance.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/constraints.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "frontend/syntax.hpp"
#include "names/builtins.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::ModuleId;
using names::SymbolId;
using names::SymbolKind;

// A method as conformance sees it: its signature, its own generic parameters in order, and where
// it is declared. A built-in member has no symbol and no generic parameter. The signature of a
// declared method is not copied: it is seen where Context holds it, in a FnTable or a std::map,
// which keep it in its place. Take it after the last call that adds declarations.
struct Method {
    // A declared method: the signature in Context. A built-in one: its own, which no other holds.
    std::variant<std::reference_wrapper<const FnTypes>, FnTypes> signature;
    std::vector<SymbolId> generics;
    std::optional<SymbolId> symbol;
    std::string_view built_in;  // the name of a built-in member
};

[[nodiscard]] const FnTypes& types_of(const Method& method) noexcept {
    const auto* own = std::get_if<FnTypes>(&method.signature);
    return own != nullptr
               ? *own
               : std::get_if<std::reference_wrapper<const FnTypes>>(&method.signature)->get();
}

// The method of that name that a type has, or why it has none.
struct Lookup {
    std::optional<Method> method;
    std::string_view why;
};

// A method with no receiver word reads its receiver, and a parameter with no mode reads (S13).
[[nodiscard]] constexpr Receiver normal(Receiver receiver) noexcept {
    return receiver == Receiver::none ? Receiver::read : receiver;
}

[[nodiscard]] constexpr AccessMode normal(AccessMode mode) noexcept {
    return mode == AccessMode::implicit_read ? AccessMode::read : mode;
}

[[nodiscard]] std::string_view receiver_name(Receiver receiver) noexcept {
    switch (normal(receiver)) {
        case Receiver::edit:
            return "edit";
        case Receiver::take:
            return "take";
        case Receiver::static_fn:
            return "static";
        case Receiver::none:
        case Receiver::read:
            break;
    }
    return "read";
}

// The generic parameters that the method writes, in order.
[[nodiscard]] std::vector<SymbolId> generics_of(const Context& context, SymbolId method) {
    const names::Symbol& named = names::symbol(context.resolution, method);
    std::vector<SymbolId> found;
    if (!named.module) {
        return found;
    }
    const SyntaxTree& syntax = tree(context, *named.module);
    GenericListId generics;
    names::SymbolSite site;
    if (const auto* sig = std::get_if<SigId>(&named.site)) {
        generics = syntax.sig(*sig).data.signature.generics;
        site = *sig;
    } else if (const auto* fn = std::get_if<FnId>(&named.site)) {
        generics = syntax.fn(*fn).signature.generics;
        site = *fn;
    } else if (const auto* member = std::get_if<MemberId>(&named.site)) {
        const auto* declared = std::get_if<MethodDecl>(&syntax.member(*member).data);
        if (declared == nullptr) {
            return found;
        }
        generics = syntax.fn(declared->fn).signature.generics;
        site = declared->fn;
    } else {
        return found;
    }
    const auto count = static_cast<std::uint32_t>(syntax.list(generics).size());
    for (std::uint32_t index = 0; index < count; ++index) {
        if (const auto own =
                context.queries.declared(*named.module, SymbolKind::generic_param, site, index)) {
            found.push_back(*own);
        }
    }
    return found;
}

[[nodiscard]] std::optional<Method> user_method(const Context& context, SymbolId symbol,
                                                const FnTypes& types) {
    return Method{.signature = std::cref(types),
                  .generics = generics_of(context, symbol),
                  .symbol = symbol,
                  .built_in = {}};
}

// The signature of a built-in member for one receiver type, in the terms of FnTypes. "T" is the
// element of the receiver, and a result with an element is made of it (see
// MemberTables::builtin_signature).
[[nodiscard]] Method built_in_method(Context& context, TypeRef receiver,
                                     const names::BuiltinMember& member) {
    TypeTable& types = context.result.types;
    const auto shape_of = [](std::string_view name) {
        return std::ranges::find(kBuiltinShapes, name, &BuiltinShape::name);
    };
    const auto named = [&](std::string_view name) {
        if (name == "T") {
            return types.arity(receiver) == 0 ? types.of(TypeKind::error)
                                              : types.argument(receiver, 0);
        }
        const auto shape = shape_of(name);
        return types.of(shape == kBuiltinShapes.end() ? TypeKind::error : shape->kind);
    };
    FnTypes signature{.params = {},
                      .modes = {},
                      .result = types.of(TypeKind::void_type),
                      .throws = std::nullopt,
                      .owner = std::nullopt,
                      .receiver = member.receiver};
    const auto made = shape_of(member.result);
    if (made != kBuiltinShapes.end() && !member.element.empty()) {
        const ListRef element = types.list(std::array{named(member.element)});
        signature.result = types.intern(
            TypeData{.kind = made->kind, .arguments = element, .length = {}, .symbol = {}});
    } else {
        signature.result = named(member.result);
    }
    if (!member.error.empty()) {
        signature.throws = named(member.error);
    }
    for (const std::string_view param : member.params) {
        signature.params.push_back(named(param));
    }
    signature.modes.assign(member.modes.begin(), member.modes.end());
    return Method{.signature = std::move(signature),
                  .generics = {},
                  .symbol = std::nullopt,
                  .built_in = member.name};
}

[[nodiscard]] Lookup lookup(Context& context, TypeRef type, std::string_view name) {
    const std::optional<SymbolId> owner = type_owner(context, type);
    const std::optional<SymbolId> member =
        owner ? context.queries.member_of(*owner, name) : std::nullopt;
    if (!member) {
        return {.method = std::nullopt, .why = "has no such method"};
    }
    const names::Symbol& named = names::symbol(context.resolution, *member);
    if (named.kind != SymbolKind::method) {
        return {.method = std::nullopt, .why = "has a field or a case of that name, not a method"};
    }
    if (!named.module) {
        // A built-in member: a field of the table satisfies no method (G5).
        const auto built_in =
            names::find_builtin_member(names::symbol(context.resolution, *owner).name, name);
        if (!built_in || !built_in->method) {
            return {.method = std::nullopt, .why = "has a field of that name, not a method"};
        }
        // A member that gives the element out needs a Copy one (G5).
        if (built_in->element == "T" && context.result.types.arity(type) != 0 &&
            !(context.walker &&
              context.walker->get().copyable(context.result.types.argument(type, 0)))) {
            return {.method = std::nullopt, .why = "needs an element that is `Copy`"};
        }
        return {.method = built_in_method(context, type, *built_in), .why = {}};
    }
    if (const auto types = fn_types(context, *member)) {
        return {.method = user_method(context, *member, types->get()), .why = {}};
    }
    return {.method = std::nullopt, .why = "has no such method"};
}

// Whether two generic parameters stand for each other: those of the methods by position, any other
// one by being the same.
[[nodiscard]] bool same_parameter(const Context& context, const TypeData& a, const TypeData& b,
                                  const Method& wanted_method, const Method& given_method) {
    if (!a.symbol || !b.symbol) {
        return false;
    }
    const names::Symbol& x = names::symbol(context.resolution, *a.symbol);
    const names::Symbol& y = names::symbol(context.resolution, *b.symbol);
    if (wanted_method.symbol && x.parent == wanted_method.symbol) {
        return given_method.symbol && y.parent == given_method.symbol && x.index == y.index;
    }
    return a.symbol == b.symbol;
}

// Whether the two types are one, where the generic parameters of the two methods stand for each
// other by position, and what is not known stands for any type. A type shares its parts, so each
// pair is looked at once.
[[nodiscard]] bool same_type(const Context& context, TypeRef wanted, TypeRef given,
                             const Method& wanted_method, const Method& given_method) {
    if (wanted == given) {
        return true;
    }
    const TypeTable& types = context.result.types;
    std::vector<std::pair<TypeRef, TypeRef>> stack{{wanted, given}};
    std::set<std::pair<TypeRef, TypeRef>> seen;
    while (!stack.empty()) {
        const auto [left, right] = stack.back();
        stack.pop_back();
        if (left == right || !seen.emplace(left, right).second) {
            continue;
        }
        const TypeData& a = types.get(left);
        const TypeData& b = types.get(right);
        if (is_unknown(a.kind) || is_unknown(b.kind)) {
            continue;
        }
        if (a.kind != b.kind || a.length != b.length) {
            return false;
        }
        if (a.kind == TypeKind::generic_param) {
            if (!same_parameter(context, a, b, wanted_method, given_method)) {
                return false;
            }
            continue;
        }
        if (a.symbol != b.symbol || types.arity(left) != types.arity(right)) {
            return false;
        }
        const std::vector<TypeRef> left_parts = types.arguments(left);
        const std::vector<TypeRef> right_parts = types.arguments(right);
        for (std::size_t at = 0; at < left_parts.size(); ++at) {
            stack.emplace_back(left_parts[at], right_parts[at]);
        }
    }
    return true;
}

// What a returned view of the method is borrowed from. A built-in method that gives a view gives
// one of its receiver.
[[nodiscard]] std::optional<Origin> origin_of(Context& context, const Method& method) {
    if (!method.symbol) {
        if (!view_bearing(context, types_of(method).result)) {
            return std::nullopt;
        }
        return Origin{.parameter = 0, .self = true};
    }
    const auto found = context.result.origins.find(*method.symbol);
    if (found == context.result.origins.end()) {
        return std::nullopt;
    }
    return found->second;
}

// Why the method does not stand for the interface method, or nullopt where it does. Parameter names
// and attributes do not matter.
[[nodiscard]] std::optional<std::string> differs(Context& context, const Method& wanted,
                                                 const Method& given) {
    const FnTypes& want = types_of(wanted);
    const FnTypes& have = types_of(given);
    if (normal(want.receiver) != normal(have.receiver)) {
        return std::format("its receiver is `{}`, not `{}`", receiver_name(have.receiver),
                           receiver_name(want.receiver));
    }
    if (want.params.size() != have.params.size()) {
        return std::format("it takes {} parameters, not {}", have.params.size(),
                           want.params.size());
    }
    for (std::size_t at = 0; at < want.params.size(); ++at) {
        if (normal(want.modes[at]) != normal(have.modes[at]) ||
            !same_type(context, want.params[at], have.params[at], wanted, given)) {
            return std::format("parameter {} differs", at + 1);
        }
    }
    if (!same_type(context, want.result, have.result, wanted, given)) {
        return std::string{"its result differs"};
    }
    if (want.throws.has_value() != have.throws.has_value() ||
        (want.throws && !same_type(context, *want.throws, *have.throws, wanted, given))) {
        return std::string{"its `throws` differs"};
    }
    if (wanted.generics.size() != given.generics.size()) {
        return std::string{"its generic parameters differ in number"};
    }
    for (std::size_t at = 0; at < wanted.generics.size(); ++at) {
        const ParamConstraints& x = constraints_of(context, wanted.generics[at]);
        const ParamConstraints& y = constraints_of(context, given.generics[at]);
        if (x.copy != y.copy || x.ordered != y.ordered || x.interfaces != y.interfaces) {
            return std::string{"its generic parameters differ in their constraints"};
        }
    }
    // A method that borrows from nothing returns static data only, which every origin allows.
    if (const auto origin = origin_of(context, given);
        origin && origin != origin_of(context, wanted)) {
        return std::string{"its origin differs"};
    }
    return std::nullopt;
}

// Whether the signature says `from static`. A built-in method has none to say it in.
[[nodiscard]] bool says_static(const Context& context, const Method& method) {
    return method.symbol && analysis::says_static(context.result, *method.symbol);
}

// The signature of an interface method, as a method.
[[nodiscard]] std::optional<Method> wanted_method(const Context& context, SymbolId method) {
    const auto held = context.declared.interface_methods.find(method);
    if (held == context.declared.interface_methods.end()) {
        return std::nullopt;
    }
    return user_method(context, method, held->second);
}

// What the path of a conformance names: an interface, or Copy or Ordered; nullopt where it names
// neither (NX0401, reported with the deferred names). The symbol is that of the declaration.
[[nodiscard]] std::optional<SymbolId> named_by(const Context& context, ModuleId module,
                                               const Path& path, Span& at) {
    at = tree(context, module).list(path.segments).back();
    for (const names::NameUse& use : uses_within(context, module, at)) {
        if (use.kind != names::UseKind::constraint) {
            continue;
        }
        const auto* resolved = std::get_if<names::Resolved>(&use.outcome);
        if (resolved == nullptr) {
            return std::nullopt;
        }
        SymbolId symbol = resolved->symbol;
        for (;;) {
            const names::Symbol& named = names::symbol(context.resolution, symbol);
            if (named.kind != SymbolKind::import_binding || !named.target) {
                break;
            }
            symbol = *named.target;
        }
        return symbol;
    }
    return std::nullopt;
}

// Notes one declaration. The declarations come in the order of the modules (sorted by path) and of
// the source, and the later of two declarations of one interface for one type is the repeated one.
// A cut impl (NX0606) stops the bodies, so what it repeats is never asked for.
void note(Context& context, DeclaredConformance declaration) {
    Conformances& held = context.conformances;
    if (declaration.named && !declaration.built_in) {
        if (declaration.exact) {
            held.exact.emplace(*declaration.named, declaration.type);
        } else if (const auto owner = type_owner(context, declaration.type)) {
            declaration.repeated = !held.whole.emplace(*declaration.named, *owner).second;
        }
    }
    held.declared.push_back(declaration);
}

// Notes the conformance that a path declares for a type.
void declare_one(Context& context, ModuleId module, const Path& path, std::optional<TypeRef> type,
                 bool exact) {
    Span at{};
    const std::optional<SymbolId> named = named_by(context, module, path, at);
    if (!type) {
        return;
    }
    const bool built_in =
        named && names::symbol(context.resolution, *named).kind == SymbolKind::constraint;
    const bool interface =
        named && names::symbol(context.resolution, *named).kind == SymbolKind::interface;
    note(context, DeclaredConformance{.module = module,
                                      .at = at,
                                      .named = built_in || interface ? named : std::nullopt,
                                      .built_in = built_in,
                                      .type = *type,
                                      .exact = exact,
                                      .repeated = false});
}

// The conformance clause of a struct or an enum, which declares each for all the instances.
template <typename Id>
void declare_clause(Context& context, ModuleId module, SymbolKind kind, Id id,
                    std::span<const Path> conformances) {
    if (conformances.empty()) {
        return;
    }
    const auto symbol = context.queries.declared(module, kind, id);
    for (const Path& conformance : conformances) {
        declare_one(context, module, conformance,
                    symbol ? declared_type(context, *symbol) : std::nullopt, false);
    }
}

// Finds the declarations of one module, in the order of the source.
void declare_in(Context& context, ModuleId module) {
    const SyntaxTree& syntax = tree(context, module);
    for (const DeclId item : syntax.items()) {
        const DeclData& data = syntax.decl(syntax.declaration_of(item)).data;
        if (const auto* structure = std::get_if<StructId>(&data)) {
            declare_clause(context, module, SymbolKind::struct_type, *structure,
                           syntax.list(syntax.struct_decl(*structure).conformances));
        } else if (const auto* enumeration = std::get_if<EnumId>(&data)) {
            declare_clause(context, module, SymbolKind::enum_type, *enumeration,
                           syntax.list(syntax.enum_decl(*enumeration).conformances));
        } else if (const auto* impl = std::get_if<ImplId>(&data)) {
            const ImplDecl& declaration = syntax.impl_decl(*impl);
            const TypeRef target =
                type_of_written(context, module, declaration.type, Placement::other);
            declare_one(context, module, declaration.path, target,
                        is_exact_target(context.result.types, target));
        }
    }
}

// Finds the declarations once, in the order of the modules and of the source.
void build(Context& context) {
    if (context.conformances.built) {
        return;
    }
    context.conformances.built = true;
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        declare_in(context, ModuleId{.index = index});
    }
}

void check_one(Context& context, const DeclaredConformance& declaration) {
    // A target with an error part has been reported where it is written: what it lacks is not said
    // again.
    if (!declaration.named || context.result.types.has_error(declaration.type)) {
        return;
    }
    const SymbolId interface = *declaration.named;
    const std::string_view interface_name = names::symbol(context.resolution, interface).name;
    const std::string type = context.result.types.spell(declaration.type, context.resolution);
    for (const SymbolId wanted_symbol : context.queries.interface_methods(interface)) {
        const std::optional<Method> wanted = wanted_method(context, wanted_symbol);
        if (!wanted) {
            continue;
        }
        const std::string_view name = names::symbol(context.resolution, wanted_symbol).name;
        const Lookup found = lookup(context, declaration.type, name);
        std::optional<std::string> reason;
        if (!found.method) {
            reason = std::string{found.why};
        } else {
            reason = differs(context, *wanted, *found.method);
            // Not a part of differs, which also compares two interface methods: to a caller,
            // `from static` and no origin are the same.
            if (!reason && says_static(context, *wanted) && !says_static(context, *found.method)) {
                reason = "its interface says `from static`, so it must too";
            }
        }
        if (reason) {
            report(context, declaration.module, kNotConforming, declaration.at,
                   std::format("`{}` does not implement `{}` of `{}`: {}", type, name,
                               interface_name, *reason));
        } else if (found.method->symbol &&
                   !context.queries.is_visible(*found.method->symbol, declaration.module)) {
            report(context, declaration.module, kPrivateName, declaration.at,
                   std::format("`{}` of `{}` is private to its module, so it cannot implement `{}` "
                               "here",
                               name, type, interface_name));
        }
    }
}

}  // namespace

bool conforms(Context& context, TypeRef type, SymbolId interface) {
    const TypeData& data = context.result.types.get(type);
    if (data.kind == TypeKind::generic_param) {
        return data.symbol &&
               std::ranges::contains(constraints_of(context, *data.symbol).interfaces, interface);
    }
    build(context);
    const Conformances& held = context.conformances;
    const std::optional<SymbolId> owner = type_owner(context, type);
    return held.exact.contains({interface, type}) ||
           (owner && held.whole.contains({interface, *owner}));
}

std::optional<Target> implementation(Context& context, TypeRef type, SymbolId interface_method) {
    const auto [at, added] =
        context.conformances.implemented.try_emplace({type, interface_method}, std::nullopt);
    if (!added) {
        return at->second;
    }
    const std::optional<Method> wanted = wanted_method(context, interface_method);
    if (!wanted) {
        return at->second;
    }
    const Lookup found =
        lookup(context, type, names::symbol(context.resolution, interface_method).name);
    if (!found.method || differs(context, *wanted, *found.method)) {
        return at->second;
    }
    at->second = found.method->symbol ? Target{.kind = TargetKind::method,
                                               .symbol = found.method->symbol,
                                               .builtin_member = {},
                                               .type = {}}
                                      : Target{.kind = TargetKind::builtin_member,
                                               .symbol = std::nullopt,
                                               .builtin_member = found.method->built_in,
                                               .type = {}};
    return at->second;
}

bool same_signature(Context& context, SymbolId first, SymbolId second) {
    const std::optional<Method> a = wanted_method(context, first);
    const std::optional<Method> b = wanted_method(context, second);
    // Neither interface method stands for the other, so their origins must be equal.
    return !a || !b ||
           (!differs(context, *a, *b).has_value() &&
            origin_of(context, *a) == origin_of(context, *b));
}

void check_conformances(Context& context) {
    build(context);
    for (std::size_t at = 0; at < context.conformances.declared.size(); ++at) {
        const DeclaredConformance declaration = context.conformances.declared[at];
        if (!declaration.named) {
            continue;
        }
        if (declaration.built_in) {
            // Copy and Ordered hold for the built-in types alone (G6 and the Ordered ruling).
            report(context, declaration.module, kBuiltinConformance, declaration.at,
                   std::format("`{}` cannot be declared for a type",
                               names::symbol(context.resolution, *declaration.named).name));
        } else if (declaration.repeated) {
            report(context, declaration.module, kDuplicateName, declaration.at,
                   std::format("`{}` is already declared for `{}`",
                               names::symbol(context.resolution, *declaration.named).name,
                               context.result.types.spell(declaration.type, context.resolution)));
        } else {
            check_one(context, declaration);
        }
    }
}

}  // namespace nex::analysis::detail
