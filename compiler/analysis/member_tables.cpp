// The signatures of the built-in members, and the methods that constraints give (slice 5 spec,
// Built-in members; slice 6 spec, Inside a generic body).
#include "analysis/member_tables.hpp"

#include "analysis/analysis.hpp"
#include "analysis/conformance.hpp"
#include "analysis/constraints.hpp"
#include "analysis/context.hpp"
#include "names/builtins.hpp"
#include "names/resolution.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::SymbolId;
using names::SymbolKind;

[[nodiscard]] const BuiltinShape* shape_named(std::string_view name) noexcept {
    const auto found = std::ranges::find(kBuiltinShapes, name, &BuiltinShape::name);
    return found == kBuiltinShapes.end() ? nullptr : &*found;
}

}  // namespace

TypeRef result_type(TypeTable& types, TypeRef success, TypeRef failure) {
    if (types.get(success).kind == TypeKind::error || types.get(failure).kind == TypeKind::error) {
        return types.of(TypeKind::error);
    }
    return types.intern(TypeData{.kind = TypeKind::result,
                                 .arguments = types.list(std::array{success, failure}),
                                 .length = {},
                                 .symbol = {}});
}

TypeRef builtin_type(TypeTable& types, TypeRef receiver, std::string_view name) {
    const auto element = [&types, receiver] {
        return types.arity(receiver) == 0 ? types.of(TypeKind::error) : types.argument(receiver, 0);
    };
    if (name == "T") {
        return element();
    }
    if (name == "View<T>") {
        const ListRef list = types.list(std::array{element()});
        return types.intern(
            TypeData{.kind = TypeKind::view, .arguments = list, .length = {}, .symbol = {}});
    }
    const BuiltinShape* shape = shape_named(name);
    return types.of(shape == nullptr ? TypeKind::error : shape->kind);
}

MemberTables::MemberTables(Context& context) : context_{context} {}

// In the built-in table, T is the element of the receiver, View<T> a view of it, and a result with
// an element is made of it.
const BuiltinSignature& MemberTables::builtin_signature(TypeRef receiver,
                                                        const names::BuiltinMember& member) {
    const auto [at, added] = signatures_.try_emplace({receiver, member.name});
    if (!added) {
        return at->second;
    }
    Context& context = context_;
    TypeTable& types = context.result.types;
    const auto named = [&types, receiver](std::string_view name) {
        return builtin_type(types, receiver, name);
    };
    const BuiltinShape* made = shape_named(member.result);
    TypeRef result{};
    if (made != nullptr && !member.element.empty()) {
        const ListRef element = types.list(std::array{named(member.element)});
        result = types.intern(
            TypeData{.kind = made->kind, .arguments = element, .length = {}, .symbol = {}});
    } else {
        result = named(member.result);
    }
    if (!member.error.empty()) {
        result = result_type(types, result, named(member.error));
    }
    at->second.result = result;
    for (const std::string_view param : member.params) {
        at->second.params.push_back(named(param));
    }
    return at->second;
}

namespace {

// Adds a method of the name to what the constraints before it gave: the first stays, and another
// with a signature that differs from it makes a conflict.
void note_method(Context& context, ConstraintLookup& lookup, SymbolId method) {
    if (!lookup.found) {
        lookup.found = method;
    } else if (*lookup.found != method && !same_signature(context, *lookup.found, method)) {
        lookup.conflict = true;
    }
}

// The method of the name, static or not, that the interfaces give, in the order written: each is
// asked for the one member of that name.
ConstraintLookup search_constraints(Context& context, std::span<const SymbolId> interfaces,
                                    std::string_view name, bool is_static) {
    ConstraintLookup lookup;
    for (const SymbolId interface : interfaces) {
        // A signature that repeats a name is no member.
        const std::optional<SymbolId> method = context.queries.member_of(interface, name);
        if (!method) {
            continue;
        }
        const names::Symbol& named = names::symbol(context.resolution, *method);
        if (named.kind == SymbolKind::method && named.is_static == is_static) {
            note_method(context, lookup, *method);
        }
    }
    return lookup;
}

// The same answers as search_constraints gives, for every name, from one reading of the methods.
ConstraintMethods constraint_methods(Context& context, std::span<const SymbolId> interfaces) {
    ConstraintMethods methods;
    for (const SymbolId interface : interfaces) {
        for (const SymbolId method : context.queries.interface_methods(interface)) {
            const names::Symbol& named = names::symbol(context.resolution, method);
            const std::pair key{std::string_view{named.name}, named.is_static};
            note_method(context, methods[key], method);
        }
    }
    return methods;
}

}  // namespace

// A name is looked for in each constraint, which costs the number of constraints, and the answer is
// kept. Once that has cost a parameter more than its constraints have methods, those are listed
// and every later name is found in the list. So a parameter costs at most about twice the cheaper
// of the two, whether it has many constraints and asks for many names, or has one large interface
// and asks for one.
ConstraintLookup MemberTables::constraint_lookup(SymbolId parameter, std::string_view name,
                                                 bool is_static) {
    Context& context = context_;
    const std::vector<SymbolId>& interfaces = constraints_of(context, parameter).interfaces;
    const auto [state, first] = constraint_scans_.try_emplace(parameter);
    ConstraintScans& scans = state->second;
    if (first) {
        for (const SymbolId interface : interfaces) {
            const auto [size, uncounted] = interface_sizes_.try_emplace(interface);
            if (uncounted) {
                size->second = context.queries.interface_methods(interface).size();
            }
            scans.methods += size->second;
        }
    }
    if (!scans.listed && scans.scanned > scans.methods) {
        scans.listed = constraint_methods(context, interfaces);
    }
    if (scans.listed) {
        const auto found = scans.listed->find(std::pair{name, is_static});
        return found == scans.listed->end() ? ConstraintLookup{} : found->second;
    }
    const auto [kept, added] = constrained_.try_emplace(std::tuple{parameter, name, is_static});
    if (added) {
        kept->second = search_constraints(context, interfaces, name, is_static);
        scans.scanned += interfaces.size();
    }
    return kept->second;
}

}  // namespace nex::analysis::detail
