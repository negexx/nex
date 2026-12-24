// The result of name resolution, and what slice 5 reads: the symbols, the outcome of every name
// use, the deferred lookups, the dependency edges and the diagnostics. Every ID is a dense index,
// never a pointer into storage that grows. The tables of the namespaces stay with the result, and
// queries.hpp reads them.
#pragma once

#include "frontend/syntax.hpp"
#include "support/compact_optional.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <compare>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace nex::names {

namespace detail {
struct Tables;  // context.hpp
}  // namespace detail

// An index into Package::modules.
struct ModuleId {
    std::uint32_t index{};

    friend bool operator==(const ModuleId&, const ModuleId&) = default;
    friend std::strong_ordering operator<=>(const ModuleId&, const ModuleId&) = default;
};

// An index into Resolution::symbols.
struct SymbolId {
    std::uint32_t index{};

    friend bool operator==(const SymbolId&, const SymbolId&) = default;
    friend std::strong_ordering operator<=>(const SymbolId&, const SymbolId&) = default;
};

enum class SymbolKind : std::uint8_t {
    module,
    function,
    method,
    struct_type,
    enum_type,
    interface,
    type_alias,
    constant,
    field,
    enum_case,
    generic_param,
    param,
    local,
    self_value,
    import_binding,
    builtin_type,
    constraint,
    attribute,
    test_context,
};

// The node that declares a symbol, in the tree of its module. The site alone is not a key: a
// function and its parameters share an FnId, for example.
using SymbolSite = std::variant<std::monostate, DeclId, FnId, StructId, EnumId, InterfaceId, ImplId,
                                MemberId, SigId, StmtId, ExprId, PatternId>;

struct Symbol {
    SymbolKind kind{SymbolKind::module};
    std::string name;                  // the spelling; a module's dotted path
    CompactOptional<ModuleId> module;  // the declaring module; nullopt for built-ins and std.fs
    std::optional<Span> name_span;     // nullopt for built-ins, package modules and self
    bool is_pub{};                     // built-ins: true
    bool is_static{};                  // a method with no receiver
    // The type of a field, method or case; the function, method, struct or enum of a parameter or a
    // generic parameter; the method of a self; std.fs for File and IoError.
    CompactOptional<SymbolId> parent;
    SymbolSite site;        // monostate for modules and built-ins
    std::uint32_t index{};  // position in its list (parameter, generic, case, import item)
    // import_binding: the declaration bound, chains followed; nullopt: poisoned.
    CompactOptional<SymbolId> target;
};

// Why a name was left to a later slice.
enum class DeferReason : std::uint8_t {
    unknown_receiver,
    leading_dot_case,
    generic_type,
    result_value,
    wrong_kind,
    library_member,
    later_rule,
};

struct Resolved {
    SymbolId symbol;

    friend bool operator==(const Resolved&, const Resolved&) = default;
};

struct Deferred {
    DeferReason reason{};

    friend bool operator==(const Deferred&, const Deferred&) = default;
};

// Reported, or a poisoned binding: nothing more to say.
struct Failed {
    friend bool operator==(const Failed&, const Failed&) = default;
};

using Outcome = std::variant<Resolved, Deferred, Failed>;

enum class UseKind : std::uint8_t {
    path,
    member,
    context_case,
    literal_field,
    constraint,
    import_path,
    import_item,
    attribute,
    self_value,
};

struct NameUse {
    UseKind kind{};
    Span name;  // the name token; (module, name.begin) is unique
    Outcome outcome;
};

// The node of a deferred lookup; monostate: a constraint path.
using DeferredNode = std::variant<std::monostate, ExprId, PatternId>;

struct DeferredLookup {
    ModuleId module;
    DeferredNode node;  // the PathExpr, Member, ContextCase, StructLiteral or CasePattern
    Span name;
    std::string member;  // the spelling of name
    DeferReason reason{};
};

struct DependencyEdge {
    ModuleId from;
    SymbolId to;    // a module symbol: a package module or std.fs
    DeclId import;  // the import declaration in from (inner, under attributes)
};

struct ModuleResolution {
    std::string path;
    SymbolId symbol;              // the module's own symbol
    std::vector<SymbolId> scope;  // the module namespace in source order, duplicates left out
    std::vector<NameUse> uses;    // ascending name.begin after resolve
};

struct Resolution {
    std::vector<Symbol> symbols;
    std::vector<ModuleResolution> modules;  // parallel to Package::modules
    std::vector<DeferredLookup> deferred;   // module order, then name.begin
    std::vector<DependencyEdge> edges;      // module order, then source order of the imports
    bool signatures_rejected{};             // stage 6 stopped before the bodies
    std::vector<Diagnostic> diagnostics;    // ordered and limited
    // Set by resolve and never changed after it, so the copies of a result share it.
    std::shared_ptr<const detail::Tables> tables;
};

// The use whose name begins at that offset of the module's file. The uses must be in order, as
// resolve leaves them.
[[nodiscard]] std::optional<NameUse> use_at(const ModuleResolution& module,
                                            std::uint32_t begin) noexcept;

// The symbol of an ID of this resolution.
[[nodiscard]] const Symbol& symbol(const Resolution& resolution, SymbolId id) noexcept;

}  // namespace nex::names
