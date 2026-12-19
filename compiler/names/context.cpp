#include "names/context.hpp"

#include "frontend/diagnostic_list.hpp"
#include "frontend/syntax.hpp"
#include "frontend/syntax_codes.hpp"
#include "names/builtins.hpp"
#include "names/missing_name.hpp"
#include "names/name_codes.hpp"
#include "names/package.hpp"
#include "names/pending.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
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

[[nodiscard]] std::optional<SymbolId> find_name(const NameTable& table, std::string_view name) {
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

// Every diagnostic of the resolver has a span.
[[nodiscard]] Location primary_of(const Report& report) {
    if (const auto* pending = std::get_if<Pending>(&report.what)) {
        return pending->primary;
    }
    return std::get<Diagnostic>(report.what).primary;
}

[[nodiscard]] std::uint32_t begin_offset(const Report& report) noexcept {
    if (const auto* pending = std::get_if<Pending>(&report.what)) {
        return pending->primary.begin;
    }
    // A report is a Pending or a Diagnostic; get_if cannot throw, as std::get would.
    const Diagnostic* diagnostic = std::get_if<Diagnostic>(&report.what);
    const Span* span = diagnostic != nullptr ? std::get_if<Span>(&diagnostic->primary) : nullptr;
    return span != nullptr ? span->begin : 0;
}

[[nodiscard]] Diagnostic with_declared_here(Diagnostic diagnostic, const Context& context,
                                            SymbolId declared) {
    if (const std::optional<Span> span = symbol(context.result, declared).name_span) {
        diagnostic.related.push_back(
            RelatedLocation{.span = *span, .message = "declared here without pub"});
    }
    return diagnostic;
}

[[nodiscard]] Diagnostic format_duplicate(const Context& context, const Pending& pending) {
    const Symbol& repeated = symbol(context.result, pending.owner);
    // A member belongs to its type and not to a scope.
    const bool is_member = repeated.kind == SymbolKind::field ||
                           repeated.kind == SymbolKind::method ||
                           repeated.kind == SymbolKind::enum_case;
    // The first declaration of a member is the one that holds the name once every stage is done:
    // an impl method in an earlier place replaces the member that held it when the repeat was
    // found, and the repeat must not name one that is itself a duplicate by then.
    SymbolId first = pending.subject;
    if (is_member && repeated.parent) {
        if (const std::optional<SymbolId> holder =
                member_of(context, *repeated.parent, repeated.name)) {
            first = *holder;
        }
    }
    const Symbol& kept = symbol(context.result, first);
    std::vector<RelatedLocation> related;
    if (kept.name_span) {
        related.push_back(
            RelatedLocation{.span = *kept.name_span, .message = "first declared here"});
    }
    std::string message =
        is_member && repeated.parent
            ? std::format("`{}` is already a member of `{}`", repeated.name,
                          symbol(context.result, *repeated.parent).name)
            : std::format("`{}` is already declared in this scope", repeated.name);
    return error(kDuplicateDeclaration, std::move(message), pending.primary, std::move(related));
}

// The message of a pending diagnostic. Each is the text that the code which found it used to build
// at once.
[[nodiscard]] Diagnostic format_pending(const Context& context, const Pending& pending) {
    using enum PendingKind;
    const std::string_view text = pending.text;
    const Span at = pending.primary;
    const auto owner = [&context, &pending] -> const std::string& {
        return symbol(context.result, pending.owner).name;
    };
    switch (pending.kind) {
        case needs_value_of_type:
            return error(kUnresolvedName,
                         std::format("`{}` needs a value of type `{}`", text, owner()), at);
        case no_static_or_case:
            return error(kUnresolvedName,
                         std::format("`{}` has no static fn or case `{}`", owner(), text), at);
        case not_a_module:
            return error(kUnresolvedName,
                         std::format("`{}` is not a module, so it has no `{}`", owner(), text), at);
        case no_module_item:
            return error(kUnresolvedName,
                         std::format("module `{}` has no item `{}`", owner(), text), at);
        case no_case:
            return error(kUnresolvedName, std::format("`{}` has no case `{}`", owner(), text), at);
        case no_member:
            return error(kUnresolvedName, std::format("`{}` has no member `{}`", owner(), text),
                         at);
        case is_a_case:
            return error(kUnresolvedName, std::format("`{}` is a case and needs its type", text),
                         at);
        case is_static_fn:
            return error(kUnresolvedName,
                         std::format("`{}` is a static fn and takes no receiver", text), at);
        case not_declared:
            return error(kUnresolvedName, std::format("`{}` is not declared", text), at);
        case not_declared_method:
            return error(kUnresolvedName, std::format("`{}` is not declared", text), at, {},
                         std::format("write self.{}() to call the method", text));
        case self_outside_method:
            return error(kUnresolvedName, "`self` is declared only in a method with a receiver",
                         at);
        case no_module_path:
            return error(kUnresolvedName, std::format("module `{}` does not exist", text), at);
        case unknown_attribute:
            return error(kUnresolvedName, std::format("unknown attribute `@{}`", text), at);
        case not_a_type:
            return error(kUnresolvedName, std::format("`{}` is not a type", text), at);
        case private_member:
            return with_declared_here(
                error(kPrivateItem, std::format("`{}` is private to its module", owner()), at),
                context, pending.owner);
        case private_module_item:
            return with_declared_here(
                error(kPrivateItem, std::format("`{}` is private to module `{}`", text, owner()),
                      at),
                context, pending.subject);
        case duplicate:
            return format_duplicate(context, pending);
    }
    return error(kUnresolvedName, std::string{}, at);
}

[[nodiscard]] Diagnostic not_reported_note(std::size_t left_out, const Location& first_left_out) {
    return Diagnostic{
        .code = kErrorsNotReported,
        .severity = Severity::note,
        .message = left_out == 1 ? std::string{"1 further error was not reported"}
                                 : std::format("{} further errors were not reported", left_out),
        .primary = first_left_out,
        .related = {},
        .help = std::nullopt,
    };
}

void order_diagnostics(Context& context, std::size_t max_diagnostics) {
    std::ranges::sort(context.reports, {}, [](const Report& report) noexcept {
        return std::tuple{report.module, begin_offset(report), report.sequence};
    });
    // A missing name was kept once for each module, at its first mention in diagnostic order, as
    // the reports were made (see report). Only the ones that the limit keeps become messages.
    std::vector<Diagnostic>& diagnostics = context.result.diagnostics;
    std::size_t left_out = 0;
    std::optional<Location> first_left_out;
    for (Report& report : context.reports) {
        if (max_diagnostics == kNoDiagnosticLimit || diagnostics.size() < max_diagnostics) {
            if (const auto* pending = std::get_if<Pending>(&report.what)) {
                diagnostics.push_back(format_pending(context, *pending));
            } else {
                diagnostics.push_back(std::move(std::get<Diagnostic>(report.what)));
            }
            continue;
        }
        if (!first_left_out) {
            first_left_out = primary_of(report);
        }
        ++left_out;
    }
    if (first_left_out) {
        diagnostics.push_back(not_reported_note(left_out, *first_left_out));
    }
    context.reports.clear();
    context.tables->missing_reports.clear();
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
    context.reports.push_back(Report{
        .module = module, .sequence = context.reports_made++, .what = std::move(diagnostic)});
}

void report(Context& context, ModuleId module, const Pending& pending, Placement placement) {
    // The gate of rejected signatures reads every report, retained or not.
    context.signature_rejected = context.signature_rejected || placement == Placement::signature;
    const std::uint64_t sequence = context.reports_made++;
    const std::optional<Missing> missing = missing_of(pending);
    if (!missing) {
        context.reports.push_back(Report{.module = module, .sequence = sequence, .what = pending});
        return;
    }
    // A missing name is reported at its first mention in its module. The order of finding is not
    // the source order, so a mention that comes earlier in the source replaces the one retained.
    // When two have the same offset the one found first is retained, as the order of reports says.
    const auto [at, added] = context.tables->missing_reports.try_emplace(
        std::pair{module, *missing}, context.reports.size());
    if (added) {
        context.reports.push_back(Report{.module = module, .sequence = sequence, .what = pending});
        return;
    }
    Report& retained = context.reports[at->second];
    if (pending.primary.begin < begin_offset(retained)) {
        retained = Report{.module = module, .sequence = sequence, .what = pending};
    }
}

std::string_view keep_module_path(const Context& context, std::string path) {
    // A set node never moves, so the view stays valid as paths are added. Of equal paths the first
    // is kept, and kept is its node whether or not this one was new.
    const auto [kept, inserted] = context.tables->module_paths.insert(std::move(path));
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
    const auto [at, added] = tables_of(context).module_names[module.index].try_emplace(
        symbol(context.result, symbol_id).name, symbol_id);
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
    order_diagnostics(context, max_diagnostics);
    for (ModuleResolution& resolution : context.result.modules) {
        std::ranges::sort(resolution.uses, {},
                          [](const NameUse& use) noexcept { return use.name.begin; });
    }
    std::ranges::sort(context.result.deferred, {}, [](const DeferredLookup& lookup) noexcept {
        return std::pair{lookup.module, lookup.name.begin};
    });
}

}  // namespace nex::names::detail
