// The type checker of slice 5: the types it gives, the tables it records for slice 7 and its
// diagnostics. Types are interned, so two types are the same exactly when their IDs are equal.
// The tables are keyed by syntax IDs, and the trees are not changed.
#pragma once

#include "frontend/diagnostic_list.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace nex::analysis {

// error: already reported, or not handled yet, and silent from then on. handed_off: left to slice
// 6. The untyped kinds are those of the initializer of an unannotated constant.
enum class TypeKind : std::uint8_t {
    error,
    handed_off,
    untyped_integer,
    untyped_float,
    void_type,
    boolean,
    i8,
    i16,
    i32,
    i64,
    u8,
    u16,
    u32,
    u64,
    isize,
    usize,
    f32,
    f64,
    str,
    string,
    view,
    view_mut,
    buffer,
    array,
    option,
    result,
    alloc_error,
    file,
    io_error,
    structure,
    enumeration,
    generic_param,
};

// The most bytes of a type that spell writes before it cuts the text with "...".
inline constexpr std::size_t kMaxSpelledLength = 200;

// An index into a TypeTable.
struct TypeRef {
    std::uint32_t index{};

    friend auto operator<=>(const TypeRef&, const TypeRef&) = default;
};

struct TypeData {
    TypeKind kind{TypeKind::error};
    std::vector<TypeRef> arguments;         // element; success then error; generic arguments
    std::optional<std::uint64_t> length;    // array
    std::optional<names::SymbolId> symbol;  // structure, enumeration, generic_param
    bool open_length{};                     // array: its length is left to slice 6, and unknown

    friend auto operator<=>(const TypeData&, const TypeData&) = default;
};

// Whether a type names an array of any length, which only an expected type does: a literal that
// is indexed or spread is asked for one. hint: arrays and views alone lead to it.
enum class Openness : std::uint8_t { closed, hint, mixed };

// The interner. Numbers are given in the order of the first interning.
// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::deque allocate when moved
class TypeTable {
public:
    TypeRef intern(TypeData data);
    // The type of a kind that needs nothing else, such as a scalar or error.
    TypeRef of(TypeKind kind);
    // The reference stays valid for as long as the table.
    [[nodiscard]] const TypeData& get(TypeRef type) const noexcept;

    // The numbers in use are those below it.
    [[nodiscard]] std::size_t size() const noexcept { return types_.size(); }

    // Found when the type is interned.
    [[nodiscard]] Openness openness(TypeRef type) const noexcept { return openness_[type.index]; }

    // Whether the type is that of a constant made of literals: an untyped kind, or an array or an
    // Option of such a type. Found when the type is interned.
    [[nodiscard]] bool is_untyped(TypeRef type) const noexcept { return untyped_[type.index]; }

    // As the reference writes it, for messages, cut at kMaxSpelledLength: a type that shares its
    // parts spells each of them again, so the whole text can be exponentially long. Iterative.
    [[nodiscard]] std::string spell(TypeRef type, const names::Resolution& resolution) const;

private:
    // A deque, so that interning a type invalidates no reference that get has given.
    std::deque<TypeData> types_;
    std::map<TypeData, TypeRef> refs_;
    std::vector<Openness> openness_;  // by TypeRef
    std::vector<bool> untyped_;       // by TypeRef
};

struct ExprInfo {
    TypeRef type;
    std::optional<TypeRef> converted;
};

enum class TargetKind : std::uint8_t {
    function,
    method,
    builtin_function,
    builtin_member,
    conversion,
    enum_case,
    field,
    constant,
    binding,
};

struct Target {
    TargetKind kind{};
    std::optional<names::SymbolId> symbol;  // none for a built-in member or a conversion
    std::string_view builtin_member;        // views the built-in table
    TypeRef type;                           // of a conversion: the target type
};

struct ParameterSite {
    FnId fn;
    std::uint32_t index{};

    friend auto operator<=>(const ParameterSite&, const ParameterSite&) = default;
};

using BindingSite = std::variant<StmtId, PatternId, ExprId, ParameterSite>;

struct SegmentInfo {
    std::optional<Target> target;
    TypeRef type;
};

// The tables of one module.
// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::deque allocate when moved
struct ModuleTypes {
    std::vector<std::optional<ExprInfo>> expressions;         // by ExprId.index
    std::vector<std::optional<Target>> targets;               // calls, members, cases, literals
    std::vector<std::optional<Target>> patterns;              // by PatternId.index: the case named
    std::map<std::uint32_t, std::vector<SegmentInfo>> paths;  // by ExprId.index of a PathExpr
    std::map<BindingSite, TypeRef> bindings;
};

enum class HandoffReason : std::uint8_t {
    generic_operation,
    generic_member,
    generic_impl_member,
    generic_literal,
    unfixed_parameter,
    unchecked_interface,
    // An array length or a comptime assert that is not evaluated: what it reads is handed off.
    unevaluated_constant,
};

struct Handoff {
    names::ModuleId module;
    // Of a member or a case that is looked up, its name alone; where the path goes through a type
    // parameter, from that parameter to the name. Of the rest, what is left open: an expression, a
    // call or the name of an interface.
    Span at;
    HandoffReason reason{};
};

// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::deque allocate when moved
struct Analysis {
    TypeTable types;
    std::vector<ModuleTypes> modules;  // parallel to Package::modules
    std::vector<Handoff> handoffs;     // module order, then offset
    bool signatures_rejected{};
    std::vector<Diagnostic> diagnostics;  // ordered and limited
};

inline constexpr std::uint64_t kMatchWorkLimit = 100'000;

struct Options {
    std::size_t max_diagnostics{kDefaultMaxDiagnostics};  // kNoDiagnosticLimit keeps all
    std::uint64_t match_work_limit{kMatchWorkLimit};
};

// Types the package. The resolution must be one of this package with no error diagnostic. When a
// signature is rejected, no body, module constant or comptime assert is checked.
[[nodiscard]] Analysis analyze(const SourceMap& map, const names::Package& package,
                               const names::Resolution& resolution, const Options& options = {});

}  // namespace nex::analysis
