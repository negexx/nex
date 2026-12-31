// The types of declarations: every written type, the signatures of functions and methods, the
// fields, payloads and alias targets, and the cycles of containment and of aliases (slice 5 spec,
// R8, R14 and E4a). Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flat_map.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

struct Context;
struct LengthUnit;
enum class Placement : std::uint8_t;

// The signature of a function or method that has a body.
struct FnTypes {
    std::vector<TypeRef> params;    // in the order written
    std::vector<AccessMode> modes;  // of the parameters
    TypeRef result;                 // void when no result is written
    std::optional<TypeRef> throws;
    // Of a method that is declared in the body of a struct: the struct.
    std::optional<names::SymbolId> owner = std::nullopt;
    // The word before the fn: none where there is none, which reads the receiver, and for a
    // function that is not a method. Conformance compares it (slice 6, S13).
    Receiver receiver = Receiver::none;
};

// The signatures of the functions and methods with a body, sorted by symbol. The symbols are given
// when the table is made, so a signature stays where it is while others are set.
class FnTable {
public:
    FnTable() = default;

    // functions: each one once, in ascending order.
    explicit FnTable(std::vector<names::SymbolId> functions)
        : functions_{std::move(functions)}, types_(functions_.size()) {}

    // The signature, or nullopt for a symbol that has none, or none yet.
    [[nodiscard]] auto find(this auto&& self, names::SymbolId function) noexcept {
        using Types = std::remove_reference_t<decltype(*self.types_.front())>;
        const std::size_t place = self.place_of(function);
        std::optional<std::reference_wrapper<Types>> found;
        if (place < self.types_.size()) {
            if (auto& held = self.types_[place]) {
                found.emplace(*held);
            }
        }
        return found;
    }

    // Gives the function its signature, in place of one that it had. Throws std::out_of_range for a
    // symbol that the table was not made for.
    void set(names::SymbolId function, FnTypes types) {
        types_.at(place_of(function)) = std::move(types);
    }

private:
    // The place of the function, or the number of them where it is not one.
    [[nodiscard]] std::size_t place_of(names::SymbolId function) const noexcept {
        const auto found = std::ranges::lower_bound(functions_, function);
        return found != functions_.end() && *found == function
                   ? static_cast<std::size_t>(found - functions_.begin())
                   : functions_.size();
    }

    std::vector<names::SymbolId> functions_;
    std::vector<std::optional<FnTypes>> types_;  // parallel to functions_
};

// What the declarations say, for the later stages.
// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::deque allocate when moved
struct DeclaredTypes {
    // The type of every written type typed so far, by module and TypeId.
    std::vector<std::vector<std::optional<TypeRef>>> written;
    // By SymbolId: a parameter, a field, a self, a constant annotation, the target of a type
    // alias, and a struct or enum itself (generic ones over their own parameters).
    std::vector<std::optional<TypeRef>> symbols;
    FnTable functions;
    std::map<names::SymbolId, std::vector<TypeRef>> payloads;  // by enum case
    // The case that ? wraps an error into, by the numbers of its enum and of the error type.
    FlatMap<2, names::SymbolId> from_cases;
    // The signatures of the methods of interfaces, by the method symbol. They have no body, so they
    // are not in functions: a call of one is not a call of an implementation.
    std::map<names::SymbolId, FnTypes> interface_methods;
    // The structs and enums with a view in a field or a payload, directly or through what they
    // hold. Each such field or payload is reported where it is written.
    std::set<names::SymbolId> view_holders;
    // The structs and enums with a Vec, a String or an Allocator in a field or a payload, likewise
    // (ADR 0050, row 9). None where a package has none of the three, which costs no allocation.
    std::optional<std::set<names::SymbolId>> owner_holders;
};

// The type of a written type, a body annotation included: the one function that types them, so R14
// and E4a hold everywhere. It is typed once, and what is wrong with it is reported then, with the
// placement. It is iterative. A type with an error in it is error. An array whose length reads
// what has no type is handed_off.
[[nodiscard]] TypeRef type_of_written(Context& context, names::ModuleId module, TypeId type,
                                      Placement placement);

// Whether an impl cannot have this target (NX0606): it has type arguments or is an array, and is
// known. One that names a parameter of its type is not judged.
[[nodiscard]] bool is_exact_target(const TypeTable& types, TypeRef target);

// Types the aliases, then every signature, field, payload and impl target, and reports the cycles.
void declare_types(Context& context);

// Types the written type of the unit, once what its length needs is typed, and gives it to what
// takes it.
void resolve_unit(Context& context, const LengthUnit& unit);

// The type of the symbol as DeclaredTypes::symbols says; nullopt for one with no declared type,
// such as a constant without an annotation or a local.
[[nodiscard]] std::optional<TypeRef> declared_type(const Context& context, names::SymbolId symbol);
// The signature of a function or method that has a body.
[[nodiscard]] std::optional<std::reference_wrapper<const FnTypes>>
fn_types(const Context& context, names::SymbolId function);
// The symbol whose namespace holds the members of a type: the struct or enum itself, the built-in
// type of the kind, and a single one for every array. nullopt for a type with no members.
[[nodiscard]] std::optional<names::SymbolId> type_owner(const Context& context, TypeRef type);
// The payload types of an enum case, in order; empty for a case with none.
[[nodiscard]] std::span<const TypeRef> payload_types(const Context& context,
                                                     names::SymbolId enum_case);

}  // namespace nex::analysis::detail
