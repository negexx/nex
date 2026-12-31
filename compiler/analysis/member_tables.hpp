// What a built-in type and the constraints of a type parameter give by name: the signatures of
// built-in members and the methods of interfaces. Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "names/builtins.hpp"
#include "names/resolution.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

struct Context;

// The method of one name that the constraints of a type parameter give: none, one (the first where
// the constraints give it with one signature), or two with different signatures.
struct ConstraintLookup {
    std::optional<names::SymbolId> found;
    bool conflict{};
};

// The methods that the constraints of one type parameter give, by name and whether the method is
// static.
using ConstraintMethods = std::map<std::pair<std::string_view, bool>, ConstraintLookup>;

// What the lookups of one type parameter have cost, against what its constraints have (see
// MemberTables::constraint_lookup).
struct ConstraintScans {
    std::size_t scanned{};  // constraints looked at, for the names asked so far
    std::size_t methods{};  // that its constraints have in all
    std::optional<ConstraintMethods> listed;
};

// The parameters and the result of a built-in member, for one receiver type.
struct BuiltinSignature {
    std::vector<TypeRef> params;
    TypeRef result;
};

// Result<success, failure>, or error when either of them is.
[[nodiscard]] TypeRef result_type(TypeTable& types, TypeRef success, TypeRef failure);

// The type that a name in the built-in table stands for on the receiver (names::BuiltinMember).
[[nodiscard]] TypeRef builtin_type(TypeTable& types, TypeRef receiver, std::string_view name);

// It refers to the context, which must outlive it.
class MemberTables {
public:
    explicit MemberTables(Context& context);
    MemberTables(const MemberTables&) = delete;
    MemberTables(MemberTables&&) = delete;
    MemberTables& operator=(const MemberTables&) = delete;
    MemberTables& operator=(MemberTables&&) = delete;
    ~MemberTables() = default;

    // The signature of the built-in member on the receiver type. Made once for each, and never
    // moved, so a reference to it stays valid.
    [[nodiscard]] const BuiltinSignature& builtin_signature(TypeRef receiver,
                                                            const names::BuiltinMember& member);
    // The method of the name that the constraints of the parameter give, or none, or a conflict.
    [[nodiscard]] ConstraintLookup constraint_lookup(names::SymbolId parameter,
                                                     std::string_view name, bool is_static);

private:
    std::reference_wrapper<Context> context_;
    std::map<std::pair<TypeRef, std::string_view>, BuiltinSignature> signatures_;
    // Of constraint_lookup: the names looked for in the constraints of a type parameter, by it,
    // name and whether the method is static, what that has cost each, and the methods of each
    // interface.
    std::map<std::tuple<names::SymbolId, std::string_view, bool>, ConstraintLookup> constrained_;
    std::map<names::SymbolId, ConstraintScans> constraint_scans_;
    std::map<names::SymbolId, std::size_t> interface_sizes_;
};

}  // namespace nex::analysis::detail
