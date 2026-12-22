// The working state of one resolution, which the stages share: the result being built, the
// diagnostics before they are ordered, and the tables of the namespaces. Internal to nex_names.
#pragma once

#include "frontend/syntax.hpp"
#include "names/generic_scope.hpp"
#include "names/package.hpp"
#include "names/pending.hpp"
#include "names/report_list.hpp"
#include "names/resolution.hpp"
#include "names/signatures.hpp"
#include "names/types.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::names::detail {

// Where a diagnostic sits: at a place whose failure rejects a signature (a parameter, a result or
// throws type, a field or a payload), or anywhere else.
enum class Placement : std::uint8_t { other, signature };

// What tells one declared symbol of a module from every other.
struct DeclarationKey {
    ModuleId module;
    SymbolKind kind{};
    SymbolSite site;
    std::uint32_t index{};

    friend auto operator<=>(const DeclarationKey&, const DeclarationKey&) = default;
};

// One namespace.
using NameTable = std::map<std::string, SymbolId, std::less<>>;

// The namespace of a module, keyed by views of the source, which outlives the tables, so that no
// name is copied for it.
using ModuleNames = std::map<std::string_view, SymbolId>;

// A written type of a module.
struct WrittenType {
    ModuleId module;
    TypeId node;
};

// The type of a value, as far as the declarations say it.
struct KnownType {
    SymbolId type;                       // struct, enum, interface, built-in type or generic_param,
                                         // aliases followed
    std::optional<WrittenType> written;  // the type as written, to read T of Result<T, E>
    // Read from an interface signature, where nothing substitutes a generic parameter, so no T of
    // it, however deep, is one.
    bool of_signature{};
};

// Module paths that stay where they are, so that a view of one stays valid.
using ModulePaths = std::set<std::string, std::less<>>;

// The namespaces, the index of the declarations and what stage 5 leaves for the later ones. No map
// or set here is iterated for output. resolve moves them into its result, so nothing here may point
// into the context: finish has ordered and written the reports before that.
struct Tables {
    std::map<DeclarationKey, SymbolId> declarations;
    std::vector<ModuleNames> module_names;  // by ModuleId::index
    std::map<SymbolId, NameTable> member_names;
    NameTable prelude_names;  // prelude types, constraints and functions
    NameTable builtin_names;  // every built-in type, hidden ones included
    SymbolId std_fs;          // the module std.fs
    SymbolId test_context;    // expect
    NameTable attribute_names;
    // Stage 5. Each outer vector is by ModuleId::index, each inner one by the index of the ID.
    std::vector<std::vector<std::optional<SymbolId>>> type_symbols;  // by TypeId
    std::vector<std::vector<std::optional<FnInfo>>> functions;       // by FnId
    std::vector<std::vector<std::optional<SymbolId>>> impl_targets;  // by ImplId
    std::map<SymbolId, std::optional<AliasEnd>> alias_ends;          // of every type alias
    std::map<SymbolId, std::set<std::string, std::less<>>> generic_impl_names;
    std::vector<PendingLength> pending_lengths;  // in the order that stage 5 finds them
    std::vector<TypeScope> length_scopes;        // the generics of the pending lengths
    GenericScopes generic_scopes;                // the frames that every TypeScope names
    // Stage 6 finds it, so that the lengths see the types of the constants, and stage 7 walks it.
    std::vector<std::pair<ModuleId, DeclId>> constant_order;
    // The module paths that the missing names view: a path is joined from its segments.
    ModulePaths module_paths;
};

struct Context {
    std::reference_wrapper<const SourceMap> map;
    std::reference_wrapper<const Package> package;
    Resolution result{};
    ReportList reports;  // finish orders them and writes the ones that it keeps
    std::vector<std::optional<KnownType>> symbol_types;  // by SymbolId::index
    // Behind a pointer, so that a Context moves without allocating: MSVC's std::map allocates
    // when it is moved.
    std::unique_ptr<Tables> tables = std::make_unique<Tables>();
    bool signature_rejected{};  // some report was about a place that rejects a signature
};

// A context with the module symbols, one ModuleResolution for each module, and the built-ins.
[[nodiscard]] Context make_context(const SourceMap& map, const Package& package);

[[nodiscard]] const SyntaxTree& tree(const Context& context, ModuleId module) noexcept;
[[nodiscard]] Span span_in(const Context& context, ModuleId module, LocalSpan local) noexcept;
// The text of a span. It views the source map, so it stays valid for as long as the map.
[[nodiscard]] std::string_view spelling(const Context& context, ModuleId module, LocalSpan local);
[[nodiscard]] std::string_view spelling(const Context& context, Span span);

// add_symbol also indexes (module, kind, site, index) when module and site are set. The site alone
// is not a key: a function and its parameters share an FnId, an enum and its cases an EnumId, a
// method and its self a MemberId, and the items of one import a DeclId.
SymbolId add_symbol(Context& context, Symbol symbol);
// A symbol that the source of a module declares, with its name at that span, which is its spelling.
[[nodiscard]] Symbol source_symbol(const Context& context, ModuleId module, SymbolKind kind,
                                   Span name, SymbolSite site, bool is_pub);
[[nodiscard]] std::optional<SymbolId> declared_symbol(const Context& context, ModuleId module,
                                                      SymbolKind kind, SymbolSite site,
                                                      std::uint32_t index = 0);
[[nodiscard]] std::optional<SymbolId> declared_symbol(const Tables& tables, ModuleId module,
                                                      SymbolKind kind, SymbolSite site,
                                                      std::uint32_t index = 0);

[[nodiscard]] Diagnostic error(DiagnosticCode code, std::string message, Span primary,
                               std::vector<RelatedLocation> related = {},
                               std::optional<std::string> help = std::nullopt);
// A diagnostic that is already a message, and one that is formatted when it is kept (pending.hpp).
// The placement says whether it rejects the signatures. Of the pending ones about a missing name,
// only the first in diagnostic order is retained for each module and name, so a repeat costs the
// comparison with that one and no allocation.
void report(Context& context, ModuleId module, Diagnostic diagnostic,
            Placement placement = Placement::other);
void report(Context& context, ModuleId module, const Pending& pending,
            Placement placement = Placement::other);
// The path of a module as a stable view: the store keeps one copy of each path that it is given.
[[nodiscard]] std::string_view keep_module_path(ModulePaths& paths, std::string path);
// NX0303 at the name of second, related at the name of first when first has one (a built-in has
// none). second must have a name span.
void report_duplicate(Context& context, ModuleId module, SymbolId first, SymbolId second,
                      Placement placement = Placement::other);

void record_use(Context& context, ModuleId module, UseKind kind, Span name, Outcome outcome);
// A use and its DeferredLookup.
void defer(Context& context, ModuleId module, UseKind kind, DeferredNode node, Span name,
           DeferReason reason);

// Whether the module's namespace holds the symbol by its name: a duplicate declaration is not held.
[[nodiscard]] bool holds_name(const Context& context, ModuleId module, SymbolId symbol);
// The symbol of a member that its type declares, when it holds its name there. A duplicate does
// not, and it is not resolved further.
[[nodiscard]] std::optional<SymbolId> live_member(const Context& context, SymbolId type,
                                                  ModuleId module, SymbolKind kind, SymbolSite site,
                                                  std::uint32_t index = 0);

// The module namespace.
[[nodiscard]] std::optional<SymbolId> module_binding(const Context& context, ModuleId module,
                                                     std::string_view name);
// Binds the name of symbol. On a clash it gives the symbol that has the name and changes nothing.
[[nodiscard]] std::optional<SymbolId> bind_module_name(Context& context, ModuleId module,
                                                       SymbolId symbol);

// The member namespace of a type.
[[nodiscard]] std::optional<SymbolId> member_of(const Context& context, SymbolId type,
                                                std::string_view name);
[[nodiscard]] std::optional<SymbolId> member_of(const Tables& tables, SymbolId type,
                                                std::string_view name);
// On a clash it gives the member that has the name and keeps it.
[[nodiscard]] std::optional<SymbolId> add_member(Context& context, SymbolId type, SymbolId member);
void replace_member(Context& context, SymbolId type, SymbolId member);

// A name of the prelude; "expect" is one of them in a test block only.
[[nodiscard]] std::optional<SymbolId> prelude(const Context& context, std::string_view name,
                                              bool in_test);
// Any built-in type, hidden ones included.
[[nodiscard]] std::optional<SymbolId> builtin(const Context& context, std::string_view type_name);
[[nodiscard]] std::optional<SymbolId> builtin(const Tables& tables, std::string_view type_name);
// An attribute that the first version knows, by its name without "@".
[[nodiscard]] std::optional<SymbolId> attribute(const Context& context, std::string_view name);
// "std.fs" only.
[[nodiscard]] std::optional<SymbolId> std_module(const Context& context, std::string_view path);
[[nodiscard]] std::optional<ModuleId> find_module(const Context& context, std::string_view path);

// Whether the name of first comes before the name of second in diagnostic order; built-ins first.
[[nodiscard]] bool earlier(const Context& context, SymbolId first, SymbolId second) noexcept;
[[nodiscard]] bool has_signature_error(const Context& context) noexcept;

// The stages of a resolution in their order, up to finish: what resolve does before it orders the
// diagnostics. Defined with resolve (resolve.cpp).
void run_stages(Context& context);

// Moves the reports into the result, ordered by module, begin offset and the order found, each
// missing name of a module once, and limited as resolve says. Puts the uses and the deferred
// lookups in order.
void finish(Context& context, std::size_t max_diagnostics);

}  // namespace nex::names::detail
