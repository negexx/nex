// The type checker of slice 5: the types it gives, the tables it records for slice 7 and its
// diagnostics. Types are interned, so two types are the same exactly when their IDs are equal.
// The tables are keyed by syntax IDs, and the trees are not changed.
#pragma once

#include "analysis/binding_table.hpp"  // IWYU pragma: export
#include "analysis/constant_table.hpp"
#include "analysis/persistent_arrays.hpp"
#include "analysis/sparse_runs.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/compact_optional.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace nex::analysis {

// error: already reported, or not handled yet, and silent from then on. handed_off: the placeholder
// of inference, a type that a generic use has not solved yet. It lives only while the outermost use
// around it is being solved: the fill pass gives it a type, or the use reports NX0405 and it is
// closed to error, so no recorded type holds it once a package is checked without an error. The
// untyped kinds are those of the initializer of an unannotated constant.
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
    vec,
    array,
    option,
    result,
    alloc_error,
    file,
    io_error,
    allocator,
    structure,
    enumeration,
    generic_param,
};

// The most bytes of a type that spell writes before it cuts the text with "...".
inline constexpr std::size_t kMaxSpelledLength = 200;

// The type arguments of a type: a list in its TypeTable. Equal lists have one handle, and the
// default is the empty one.
struct ListRef {
    std::uint32_t index{};

    friend auto operator<=>(const ListRef&, const ListRef&) = default;
};

struct TypeData {
    TypeKind kind{TypeKind::error};
    ListRef arguments;                      // element; success then error; generic arguments
    std::optional<std::uint64_t> length;    // array
    std::optional<names::SymbolId> symbol;  // structure, enumeration, generic_param
    bool open_length{};                     // array: never set since slice 6

    friend auto operator<=>(const TypeData&, const TypeData&) = default;
};

// Whether a type names an array of any length, which only an expected type does: a literal that
// is indexed or spread is asked for one. hint: arrays and views alone lead to it.
enum class Openness : std::uint8_t { closed, hint, mixed };

// One node of an argument list: types at height 0, above it the lists that it is made of. A list
// of up to kFanout types is one node, and lists that are equal in a part share the node of it.
struct ListNode {
    std::uint32_t size{};  // the types of the list
    std::uint8_t height{};
    std::uint8_t count{};  // the items in use
    std::array<std::uint32_t, kFanout> items{};
};

// The type at a place of a node of height 0.
[[nodiscard]] inline TypeRef value_at(const ListNode& node, std::size_t at) noexcept {
    return TypeRef{.index = std::span{node.items}[at]};
}

// The list at a place of a node above height 0.
[[nodiscard]] inline ListRef child_at(const ListNode& node, std::size_t at) noexcept {
    return ListRef{.index = std::span{node.items}[at]};
}

// The interner. Numbers of types and of list nodes are given in the order of their first
// interning.
// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::deque allocate when moved
class TypeTable {
public:
    TypeRef intern(TypeData data);
    // The type of a kind that needs nothing else, such as a scalar or error.
    TypeRef of(TypeKind kind);
    // The list of these types. O(arguments).
    ListRef list(std::span<const TypeRef> arguments);
    // A node of the shape of like with other items, for a walk that rebuilds a list node by node:
    // the items are types at height 0, and above it lists of the sizes of those of like.
    ListRef rebuilt(const ListNode& like, std::span<const std::uint32_t> items);

    // The reference stays valid for as long as the table.
    [[nodiscard]] const TypeData& get(TypeRef type) const noexcept;

    // The numbers in use are those below it.
    [[nodiscard]] std::size_t size() const noexcept { return types_.size(); }

    // The list nodes, that of the empty list among them.
    [[nodiscard]] std::size_t lists() const noexcept { return arguments_.count(); }

    [[nodiscard]] std::size_t arity(TypeRef type) const noexcept;
    // O(log arity).
    [[nodiscard]] TypeRef argument(TypeRef type, std::size_t at) const noexcept;
    // The type at the position of a list that has it. O(log size).
    [[nodiscard]] TypeRef element(ListRef list, std::size_t at) const noexcept;
    // All of them, in O(arity): for declared types, the dump and the tests, never per instance.
    [[nodiscard]] std::vector<TypeRef> arguments(TypeRef type) const;
    // For work over many instances: what is kept by ListRef is found once for a shared part.
    [[nodiscard]] ListNode list_node(ListRef list) const noexcept;

    // Whether the type, or a type of the list, is a generic parameter or holds one. Found when it
    // is made.
    [[nodiscard]] bool mentions_generic(TypeRef type) const noexcept {
        return holds(type, kGeneric);
    }

    [[nodiscard]] bool mentions_generic(ListRef list) const noexcept {
        return holds(list, kGeneric);
    }

    // Whether the two are one type, where error and handed_off stand for any type at every depth
    // (D2), and an open length may be any. Parts that are equal are not walked,
    // and the answer for each other pair of list nodes is kept. Iterative.
    [[nodiscard]] bool compatible(TypeRef left, TypeRef right);

    // Whether an open length (none is made since slice 6) is in the type, at any depth. Found when
    // the type is interned.
    [[nodiscard]] bool has_open_length(TypeRef type) const noexcept {
        return holds(type, kOpenLength);
    }

    // type, with each open length replaced by the one that known has at the
    // same place, where known has one. known goes with type, so no other part of the two differs
    // but where one of them is error or handed_off. Where types are joined, each one is then
    // compared with every length that those before it know, and not only with the first of them.
    [[nodiscard]] TypeRef with_lengths(TypeRef type, TypeRef known);

    // As with_lengths, and each part of type that is handed_off takes the part of known at the
    // same place. It is what the values of a join say together, and is the type of nothing.
    [[nodiscard]] TypeRef filled(TypeRef type, TypeRef known);

    // As filled, but a part that is handed_off takes what known has there, error included: it is
    // what a use has given an expression that was typed before that was known.
    [[nodiscard]] TypeRef solved(TypeRef type, TypeRef known);

    // Each part of type that is handed_off made error, the rest as it is: what a use that fixes
    // nothing there gives. Iterative.
    [[nodiscard]] TypeRef closed(TypeRef type);

    // Whether handed_off is in the type, at any depth. Found when the type is interned.
    [[nodiscard]] bool has_handed_off(TypeRef type) const noexcept {
        return holds(type, kHandedOff);
    }

    [[nodiscard]] bool has_handed_off(ListRef list) const noexcept {
        return holds(list, kHandedOff);
    }

    // Whether error is in the type, or in a type of the list, at any depth: what is wrong with it
    // is reported where it is written. Found when the type is interned.
    [[nodiscard]] bool has_error(TypeRef type) const noexcept { return holds(type, kError); }

    [[nodiscard]] bool has_error(ListRef list) const noexcept { return holds(list, kError); }

    // Whether a type that a literal has when nothing gives it one, i64, u64, f64 or an untyped
    // kind, is in the type, at any depth. Found when the type is interned.
    [[nodiscard]] bool has_literal_type(TypeRef type) const noexcept {
        return holds(type, kLiteral);
    }

    // Found when the type is interned.
    [[nodiscard]] Openness openness(TypeRef type) const noexcept {
        if (holds(type, kMixed)) {
            return Openness::mixed;
        }
        return holds(type, kAnyLength) ? Openness::hint : Openness::closed;
    }

    // Whether the type is that of a constant made of literals: an untyped kind, or an array or an
    // Option of such a type. Found when the type is interned.
    [[nodiscard]] bool is_untyped(TypeRef type) const noexcept { return holds(type, kUntyped); }

    // As the reference writes it, for messages, cut at kMaxSpelledLength: a type that shares its
    // parts spells each of them again, so the whole text can be exponentially long. Iterative.
    // qualified: the name of a struct or enum is written after the path of its module.
    [[nodiscard]] std::string spell(TypeRef type, const names::Resolution& resolution,
                                    bool qualified = false) const;
    // The types of a list between < and >, cut as spell is, and nothing for the empty list. A list
    // that is long is read as far as the cut and no further.
    [[nodiscard]] std::string spell_arguments(ListRef list, const names::Resolution& resolution,
                                              bool qualified = false) const;

private:
    // What a part of the first type of a join takes from the second.
    enum class Takes : std::uint8_t { lengths, handed_off, solved, closed };

    // A pair of types, or of list nodes, that with_lengths or filled has yet to join.
    struct Lengthening {
        std::uint32_t type{};
        std::uint32_t known{};
        bool list{};
    };

    // The flags of a type, and of a list node: those of all that it holds, in one byte.
    static constexpr std::uint32_t kGeneric = 1U << 0U;     // a generic parameter
    static constexpr std::uint32_t kOpenLength = 1U << 1U;  // an open length
    static constexpr std::uint32_t kHandedOff = 1U << 2U;   // handed_off
    static constexpr std::uint32_t kError = 1U << 3U;       // error
    static constexpr std::uint32_t kLiteral = 1U << 4U;     // a type of literals
    static constexpr std::uint32_t kUntyped = 1U << 5U;     // as is_untyped; of a list, no meaning
    static constexpr std::uint32_t kAnyLength = 1U << 6U;   // an array of any length: not closed
    static constexpr std::uint32_t kMixed = 1U << 7U;       // kAnyLength, and not by a hint alone

    [[nodiscard]] bool holds(TypeRef type, std::uint32_t flag) const noexcept {
        return (type_flags_[type.index] & flag) != 0;
    }

    [[nodiscard]] bool holds(ListRef list, std::uint32_t flag) const noexcept {
        return (list_flags_[list.index] & flag) != 0;
    }

    // The flags of a type that is being made, from those of its arguments.
    [[nodiscard]] std::uint32_t flags_of(const TypeData& data) const noexcept;

    // The slot of the table that holds the type, or else the free one where it goes. The slots are
    // a power of two in number, and not all taken.
    [[nodiscard]] std::size_t slot_of(const TypeData& data) const noexcept;
    void grow_slots();

    // Records what each list node that has been made since the last call holds.
    void note_lists();

    // What with_lengths or filled gives. Iterative.
    [[nodiscard]] TypeRef join(TypeRef type, TypeRef known, Takes takes);
    // That, where nothing under the pair is walked, or was walked already.
    [[nodiscard]] std::optional<TypeRef> lengthened(TypeRef type, TypeRef known, Takes takes) const;
    [[nodiscard]] std::optional<ListRef> lengthened(ListRef list, ListRef known, Takes takes) const;
    // The join of a pair from what is under it; where something under it is not joined yet, that
    // is added to waiting.
    void lengthen_type(TypeRef type, TypeRef known, Takes takes, std::vector<Lengthening>& waiting);
    void lengthen_list(ListRef list, ListRef known, Takes takes, std::vector<Lengthening>& waiting);

    // A deque, so that interning a type invalidates no reference that get has given.
    std::deque<TypeData> types_;
    // The number of a type plus 1 in the slot that its hash probes to, or 0 where free.
    std::vector<std::uint32_t> slots_;
    // By TypeKind: the type that of gives, once it has given it.
    std::array<CompactOptional<TypeRef>, std::to_underlying(TypeKind::generic_param) + 1> plain_;
    PersistentArrays arguments_;               // of TypeRef indexes
    std::vector<std::uint8_t> type_flags_;     // by TypeRef
    std::vector<std::uint8_t> list_flags_{0};  // by list node, that of the empty list first
    TypeRef error_;                            // that of closed, interned by its first call
    std::map<std::pair<ListRef, ListRef>, bool> compatible_lists_;  // of compatible
    // Of with_lengths and filled.
    std::map<std::tuple<TypeRef, TypeRef, Takes>, TypeRef> lengthened_types_;
    std::map<std::tuple<ListRef, ListRef, Takes>, ListRef> lengthened_lists_;
};

struct ExprInfo {
    TypeRef type;
    CompactOptional<TypeRef> converted;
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
    CompactOptional<names::SymbolId> symbol;  // none for a built-in member or a conversion
    std::string_view builtin_member;          // views the built-in table
    TypeRef type;                             // of a conversion: the target type
};

struct SegmentInfo {
    std::optional<Target> target;
    TypeRef type;
};

// The type arguments of one use of a generic declaration (spec, What slice 7 sees).
struct GenericUse {
    names::SymbolId declaration;  // a function, method, struct, enum, or an interface method
                                  // called through a constraint
    ListRef type_arguments;  // of the struct or enum that declares the method or case, or of the
                             // struct or enum itself; through a constraint, the one receiver type;
                             // empty for a function
    ListRef arguments;       // the declaration's own, in the order of its <...>
};

// The targets of the expressions of a module, by ExprId.index. Most expressions have none.
class TargetTable {
public:
    TargetTable() = default;

    explicit TargetTable(std::size_t expressions) : runs_(expressions) {}

    // The target of the expression, or none. It stays where it is while others are set.
    [[nodiscard]] const std::optional<Target>& operator[](std::size_t expr) const noexcept {
        const std::span<const std::optional<Target>> found = runs_.find(expr);
        return found.empty() ? kNone : found.front();
    }

    void set(std::size_t expr, const Target& target) {
        runs_.claim(expr, 1, std::nullopt).front() = target;
    }

    void reset(std::size_t expr) noexcept { runs_.erase(expr); }

    // A bound of the expressions that have a target: none is at it or above.
    [[nodiscard]] std::size_t size() const noexcept { return runs_.keys(); }

private:
    static constexpr std::optional<Target> kNone = std::nullopt;

    SparseRuns<std::optional<Target>> runs_;
};

// The tables of one module.
// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::deque allocate when moved
struct ModuleTypes {
    std::vector<std::optional<ExprInfo>> expressions;  // by ExprId.index
    TargetTable targets;                               // calls, members, cases, literals
    std::vector<std::optional<Target>> patterns;       // by PatternId.index: the case named
    SparseRuns<SegmentInfo> paths;                     // by ExprId.index of a PathExpr
    BindingTable bindings;
    // By ExprId.index: a call, a struct literal, a case.
    std::map<std::uint32_t, GenericUse> generic_uses;
    // By TypeId.index: a written type of a generic struct or enum, aliases included.
    std::map<std::uint32_t, GenericUse> generic_types;
};

// An instance of a generic declaration that the package reaches: a function, a method, or a struct
// or enum (spec, Instances). type_arguments are those of the struct or enum of a method, or of the
// struct or enum itself, and empty for a function. arguments are the declaration's own.
struct Instance {
    names::SymbolId declaration;
    ListRef type_arguments;
    ListRef arguments;
};

// The most instances that the step lists; the use that would add the next one is NX0605.
inline constexpr std::size_t kMaxInstances = 10'000;

// The parameter that a returned view is borrowed from: the receiver where self is set.
struct Origin {
    std::uint32_t parameter{};  // in the order written
    bool self{};

    friend bool operator==(const Origin&, const Origin&) = default;
};

// What the declarations say of what a struct or an enum holds, for StorageFacts (storage.hpp).
// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::set allocates when moved
struct StorageHolders {
    // The structs and enums that contain borrowable storage (reference, Borrowable storage): a
    // view, a str, an array, a Vec or a String in a field or payload, directly or through
    // Option, Result, a struct or enum, or a type argument that is held by value. A bare T holds
    // none.
    std::set<names::SymbolId> borrowable;
    // The generic parameters that a struct or enum holds by value, by their position in it.
    std::set<std::pair<names::SymbolId, std::size_t>> parameters;
};

// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::deque allocate when moved
struct Analysis {
    TypeTable types;
    std::vector<ModuleTypes> modules;  // parallel to Package::modules
    // The arms of a match that no value reaches, by module index and the ExprId.index of the arm's
    // body (slice 7).
    std::set<std::pair<std::uint32_t, std::uint32_t>> unreached_arms;
    // By SymbolId, the type of a parameter, a self, a field, an annotated constant, an alias
    // target, a struct or an enum, as declared, and, once bodies are typed, that of a local and the
    // type that an unannotated constant got from its value; nullopt for none. So an entry does not
    // say that the type is written.
    std::vector<std::optional<TypeRef>> declared;
    // By the SymbolId of a function or method with a body: the type of the value it returns, its
    // result or, for throws(E), Result<result, E>.
    std::map<names::SymbolId, TypeRef> returned;
    // By the symbol of a function, a method or a method of an interface: what the view in its
    // result is borrowed from, named by `from` or inferred. A signature with a view in its result
    // and no entry gives static data to every caller. One that is rejected has no entry either.
    std::map<names::SymbolId, Origin> origins;
    // By SymbolId.index, whether the signature says `from static`; empty where none does, so that
    // it costs no allocation then. Such a signature has no entry in origins, so to a caller and to
    // the ownership checker its result is static data; conformance asks what was written.
    std::vector<bool> static_results;
    StorageHolders storage;
    // The types of the structs with a drop block (ADR 0057), each instance of a generic one and the
    // struct over its own parameters included. Sorted.
    std::vector<TypeRef> with_drop_block;
    bool signatures_rejected{};
    // The instances that the roots reach, in the order first reached. Empty where a diagnostic was
    // reported before the step, or the package has no generic use.
    std::vector<Instance> instances;
    // The values of the constants, module constants and those of blocks. One that has no value, as
    // it is reported or depends on what is, has no entry. Empty without Options::keep_constants.
    ConstantTable constants;
    // By enum case, the types of its values as declared, in order: those of a generic enum over its
    // own parameters. A built-in case has no entry.
    std::map<names::SymbolId, std::vector<TypeRef>> payloads;
    std::vector<Diagnostic> diagnostics;  // ordered and limited
    // (from, to): the module from relies on an impl of the module to (ADR 0041). The imports do
    // not say this, so --emit=deps adds these edges.
    std::vector<std::pair<names::ModuleId, names::ModuleId>> impl_edges;  // sorted
    // The checked interface of each module, in the order of Package::modules: every fact that a
    // rule lets a caller depend on (ADR 0041). Empty without Options::keep_interface.
    std::vector<std::string> checked_interface;
};

// Whether the signature of the function or method says `from static`.
[[nodiscard]] inline bool says_static(const Analysis& analysis, names::SymbolId symbol) noexcept {
    return symbol.index < analysis.static_results.size() && analysis.static_results[symbol.index];
}

inline constexpr std::uint64_t kMatchWorkLimit = 100'000;

struct Options {
    std::size_t max_diagnostics{kDefaultMaxDiagnostics};  // kNoDiagnosticLimit keeps all
    std::uint64_t match_work_limit{kMatchWorkLimit};
    bool keep_constants{};  // fills Analysis::constants, which only lowering reads
    bool keep_interface{};  // fills Analysis::checked_interface
};

// Types the package. The resolution must be one of this package with no error diagnostic. When a
// signature is rejected, no body, module constant or comptime assert is checked.
[[nodiscard]] Analysis analyze(const SourceMap& map, const names::Package& package,
                               const names::Resolution& resolution, const Options& options = {});

// The lines of --emit=instances (spec, Instances): one for each instance, module-qualified, sorted
// by text, each ending in '\n'. Instances whose lines are equal, as arguments are cut at
// kMaxSpelledLength, are numbered ` #1`, ` #2` in the order they were reached.
[[nodiscard]] std::string render_instances(const Analysis& analysis,
                                           const names::Resolution& resolution);

}  // namespace nex::analysis
