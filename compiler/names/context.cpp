#include "names/context.hpp"

#include "frontend/syntax.hpp"
#include "names/builtins.hpp"
#include "names/messages.hpp"
#include "names/package.hpp"
#include "names/pending.hpp"
#include "names/report_list.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace nex::names::detail {

namespace {

constexpr std::string_view kStdFs{"std.fs"};
constexpr std::string_view kTestContext{"expect"};

// The tables of a context, const when the context is: unique_ptr does not carry const through.
[[nodiscard]] auto& tables_of(auto& context) noexcept {
    using Target = std::remove_reference_t<decltype(context)>;
    std::conditional_t<std::is_const_v<Target>, const Tables, Tables>& tables = *context.tables;
    return tables;
}

template <typename Table>
[[nodiscard]] std::optional<SymbolId> find_name(const Table& table, std::string_view name) {
    const auto found = table.find(name);
    if (found == table.end()) {
        return std::nullopt;
    }
    return found->second;
}

// A built-in symbol: public, with no module, name span or site.
[[nodiscard]] Symbol built_in(SymbolKind kind, std::string_view name,
                              std::optional<SymbolId> parent = std::nullopt) {
    return Symbol{.kind = kind,
                  .name = std::string{name},
                  .module = std::nullopt,
                  .name_span = std::nullopt,
                  .is_pub = true,
                  .is_static = false,
                  .parent = parent,
                  .site = std::monostate{},
                  .index = 0,
                  .target = std::nullopt};
}

void add_modules(Context& context) {
    for (const ParsedModule& parsed : context.package.get().modules) {
        const ModuleId id{.index = static_cast<std::uint32_t>(context.result.modules.size())};
        Symbol own = built_in(SymbolKind::module, parsed.path);
        own.module = id;
        const SymbolId symbol = add_symbol(context, std::move(own));
        context.result.modules.push_back(
            ModuleResolution{.path = parsed.path, .symbol = symbol, .scope = {}, .uses = {}});
        tables_of(context).module_names.emplace_back();
        tables_of(context).type_symbols.emplace_back(parsed.tree.type_count());
        tables_of(context).functions.emplace_back(parsed.tree.fn_count());
        tables_of(context).impl_targets.emplace_back(parsed.tree.impl_count());
    }
}

void add_built_in_type(Context& context, const BuiltinType& type) {
    const std::optional<SymbolId> home =
        type.home == BuiltinHome::std_fs ? std::optional{tables_of(context).std_fs} : std::nullopt;
    const SymbolId id = add_symbol(context, built_in(SymbolKind::builtin_type, type.name, home));
    tables_of(context).builtin_names.emplace(type.name, id);
    if (type.home == BuiltinHome::prelude) {
        tables_of(context).prelude_names.emplace(type.name, id);
    }
    // The names of the table are unique, so no member clashes.
    for (const BuiltinMember& member : type.members) {
        const SymbolKind kind = member.method ? SymbolKind::method : SymbolKind::field;
        Symbol symbol = built_in(kind, member.name, id);
        symbol.is_static = member.is_static;
        tables_of(context).member_names[id].emplace(member.name,
                                                    add_symbol(context, std::move(symbol)));
    }
    for (const std::string_view name : type.cases) {
        tables_of(context).member_names[id].emplace(
            name, add_symbol(context, built_in(SymbolKind::enum_case, name, id)));
    }
}

void add_built_ins(Context& context) {
    tables_of(context).std_fs = add_symbol(context, built_in(SymbolKind::module, kStdFs));
    for (const BuiltinType& type : builtin_types()) {
        add_built_in_type(context, type);
    }
    for (const BuiltinFunction& function : builtin_functions()) {
        tables_of(context).prelude_names.emplace(
            function.name, add_symbol(context, built_in(SymbolKind::function, function.name)));
    }
    for (const std::string_view name : builtin_constraints()) {
        tables_of(context).prelude_names.emplace(
            name, add_symbol(context, built_in(SymbolKind::constraint, name)));
    }
    // An attribute is not a name of the prelude: only "@" reaches it.
    for (const std::string_view name : builtin_attributes()) {
        tables_of(context).attribute_names.emplace(
            name, add_symbol(context, built_in(SymbolKind::attribute, name)));
    }
    tables_of(context).test_context =
        add_symbol(context, built_in(SymbolKind::test_context, kTestContext));
}

// Moves what the limit keeps of the reports into the result as diagnostics, then the note that
// counts the others. Only those are written as messages.
void emit_diagnostics(Context& context, std::size_t max_diagnostics) {
    Selection selected = context.reports.take(max_diagnostics);
    std::vector<Diagnostic>& diagnostics = context.result.diagnostics;
    for (Report& report : selected.kept) {
        if (const auto* pending = std::get_if<Pending>(&report.what)) {
            diagnostics.push_back(format_pending(context, *pending));
        } else {
            diagnostics.push_back(
                std::move(selected.messages[std::get<Formatted>(report.what).index]));
        }
    }
    if (selected.first_left_out) {
        diagnostics.push_back(not_reported_note(selected.left_out, *selected.first_left_out));
    }
}

}  // namespace

Context make_context(const SourceMap& map, const Package& package) {
    Context context{.map = map, .package = package, .reports = {}, .symbol_types = {}};
    add_modules(context);
    add_built_ins(context);
    return context;
}

const SyntaxTree& tree(const Context& context, ModuleId module) noexcept {
    return context.package.get().modules[module.index].tree;
}

Span span_in(const Context& context, ModuleId module, LocalSpan local) noexcept {
    return tree(context, module).span(local);
}

std::string_view spelling(const Context& context, ModuleId module, LocalSpan local) {
    return spelling(context, span_in(context, module, local));
}

std::string_view spelling(const Context& context, Span span) {
    // The trees of a package are parses of files of the map.
    const std::string_view text = context.map.get().text(span.file).value_or(std::string_view{});
    return text.substr(span.begin, span.end - span.begin);
}

SymbolId add_symbol(Context& context, Symbol symbol) {
    const SymbolId id{.index = static_cast<std::uint32_t>(context.result.symbols.size())};
    if (symbol.module && !std::holds_alternative<std::monostate>(symbol.site)) {
        tables_of(context).declarations.emplace(DeclarationKey{.module = *symbol.module,
                                                               .kind = symbol.kind,
                                                               .site = symbol.site,
                                                               .index = symbol.index},
                                                id);
    }
    context.result.symbols.push_back(std::move(symbol));
    context.symbol_types.emplace_back();
    return id;
}

Symbol source_symbol(const Context& context, ModuleId module, SymbolKind kind, Span name,
                     SymbolSite site, bool is_pub) {
    return Symbol{.kind = kind,
                  .name = std::string{spelling(context, name)},
                  .module = module,
                  .name_span = name,
                  .is_pub = is_pub,
                  .is_static = false,
                  .parent = std::nullopt,
                  .site = site,
                  .index = 0,
                  .target = std::nullopt};
}

std::optional<SymbolId> declared_symbol(const Context& context, ModuleId module, SymbolKind kind,
                                        SymbolSite site, std::uint32_t index) {
    return declared_symbol(tables_of(context), module, kind, site, index);
}

std::optional<SymbolId> declared_symbol(const Tables& tables, ModuleId module, SymbolKind kind,
                                        SymbolSite site, std::uint32_t index) {
    const auto found = tables.declarations.find(
        DeclarationKey{.module = module, .kind = kind, .site = site, .index = index});
    if (found == tables.declarations.end()) {
        return std::nullopt;
    }
    return found->second;
}

Diagnostic error(DiagnosticCode code, std::string message, Span primary,
                 std::vector<RelatedLocation> related, std::optional<std::string> help) {
    return Diagnostic{
        .code = code,
        .severity = Severity::error,
        .message = std::move(message),
        .primary = primary,
        .related = std::move(related),
        .help = std::move(help),
    };
}

void report(Context& context, ModuleId module, Diagnostic diagnostic, Placement placement) {
    context.signature_rejected = context.signature_rejected || placement == Placement::signature;
    context.reports.add(module, std::move(diagnostic));
}

void report(Context& context, ModuleId module, const Pending& pending, Placement placement) {
    // The gate of rejected signatures reads every report, retained or not.
    context.signature_rejected = context.signature_rejected || placement == Placement::signature;
    context.reports.add(module, pending);
}

std::string_view keep_module_path(ModulePaths& paths, std::string path) {
    // A set node never moves, so the view stays valid as paths are added. Of equal paths the first
    // is kept, and kept is its node whether or not this one was new.
    const auto [kept, inserted] = paths.insert(std::move(path));
    return *kept;
}

void report_duplicate(Context& context, ModuleId module, SymbolId first, SymbolId second,
                      Placement placement) {
    report(context, module,
           Pending{.kind = PendingKind::duplicate,
                   .primary = symbol(context.result, second).name_span.value_or(Span{}),
                   .owner = second,
                   .subject = first,
                   .text = {}},
           placement);
}

void record_use(Context& context, ModuleId module, UseKind kind, Span name, Outcome outcome) {
    context.result.modules[module.index].uses.push_back(
        NameUse{.kind = kind, .name = name, .outcome = outcome});
}

void defer(Context& context, ModuleId module, UseKind kind, DeferredNode node, Span name,
           DeferReason reason) {
    record_use(context, module, kind, name, Deferred{reason});
    context.result.deferred.push_back(DeferredLookup{.module = module,
                                                     .node = node,
                                                     .name = name,
                                                     .member = std::string{spelling(context, name)},
                                                     .reason = reason});
}

bool holds_name(const Context& context, ModuleId module, SymbolId symbol_id) {
    return module_binding(context, module, symbol(context.result, symbol_id).name) == symbol_id;
}

std::optional<SymbolId> live_member(const Context& context, SymbolId type, ModuleId module,
                                    SymbolKind kind, SymbolSite site, std::uint32_t index) {
    const std::optional<SymbolId> own = declared_symbol(context, module, kind, site, index);
    if (!own || member_of(context, type, symbol(context.result, *own).name) != own) {
        return std::nullopt;
    }
    return own;
}

std::optional<SymbolId> module_binding(const Context& context, ModuleId module,
                                       std::string_view name) {
    return find_name(tables_of(context).module_names[module.index], name);
}

std::optional<SymbolId> bind_module_name(Context& context, ModuleId module, SymbolId symbol_id) {
    const std::optional<Span> declared = symbol(context.result, symbol_id).name_span;
    if (!declared) {
        return std::nullopt;  // only what a source declares binds a name of its module
    }
    // The key views the source and not the name of the symbol, which moves as the symbols grow.
    const auto [at, added] = tables_of(context).module_names[module.index].try_emplace(
        spelling(context, *declared), symbol_id);
    if (!added) {
        return at->second;
    }
    context.result.modules[module.index].scope.push_back(symbol_id);
    return std::nullopt;
}

std::optional<SymbolId> member_of(const Context& context, SymbolId type, std::string_view name) {
    return member_of(tables_of(context), type, name);
}

std::optional<SymbolId> member_of(const Tables& tables, SymbolId type, std::string_view name) {
    const auto found = tables.member_names.find(type);
    if (found == tables.member_names.end()) {
        return std::nullopt;
    }
    return find_name(found->second, name);
}

std::optional<SymbolId> add_member(Context& context, SymbolId type, SymbolId member) {
    const auto [at, added] = tables_of(context).member_names[type].try_emplace(
        symbol(context.result, member).name, member);
    if (!added) {
        return at->second;
    }
    return std::nullopt;
}

void replace_member(Context& context, SymbolId type, SymbolId member) {
    tables_of(context).member_names[type].insert_or_assign(symbol(context.result, member).name,
                                                           member);
}

std::optional<SymbolId> prelude(const Context& context, std::string_view name, bool in_test) {
    if (in_test && name == kTestContext) {
        return tables_of(context).test_context;
    }
    return find_name(tables_of(context).prelude_names, name);
}

std::optional<SymbolId> builtin(const Context& context, std::string_view type_name) {
    return builtin(tables_of(context), type_name);
}

std::optional<SymbolId> builtin(const Tables& tables, std::string_view type_name) {
    return find_name(tables.builtin_names, type_name);
}

std::optional<SymbolId> attribute(const Context& context, std::string_view name) {
    return find_name(tables_of(context).attribute_names, name);
}

std::optional<SymbolId> std_module(const Context& context, std::string_view path) {
    if (path != kStdFs) {
        return std::nullopt;
    }
    return tables_of(context).std_fs;
}

std::optional<ModuleId> find_module(const Context& context, std::string_view path) {
    const std::vector<ParsedModule>& modules = context.package.get().modules;
    const auto found = std::ranges::lower_bound(modules, path, {}, &ParsedModule::path);
    if (found == modules.end() || found->path != path) {
        return std::nullopt;
    }
    return ModuleId{.index = static_cast<std::uint32_t>(found - modules.begin())};
}

bool earlier(const Context& context, SymbolId first, SymbolId second) noexcept {
    // Built-ins have no module, so they come before the first module.
    const auto place = [&context](SymbolId id) noexcept {
        const Symbol& named = symbol(context.result, id);
        return std::pair{named.module, named.name_span ? named.name_span->begin : 0U};
    };
    return place(first) < place(second);
}

bool has_signature_error(const Context& context) noexcept { return context.signature_rejected; }

void finish(Context& context, std::size_t max_diagnostics) {
    emit_diagnostics(context, max_diagnostics);
    for (ModuleResolution& resolution : context.result.modules) {
        std::ranges::sort(resolution.uses, {},
                          [](const NameUse& use) noexcept { return use.name.begin; });
    }
    std::ranges::sort(context.result.deferred, {}, [](const DeferredLookup& lookup) noexcept {
        return std::pair{lookup.module, lookup.name.begin};
    });
}

}  // namespace nex::names::detail
