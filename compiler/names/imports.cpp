#include "names/imports.hpp"

#include "frontend/syntax.hpp"
#include "names/context.hpp"
#include "names/lookup.hpp"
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
#include <variant>
#include <vector>

namespace nex::names::detail {

namespace {

// How far the target of an import binding is known.
enum class LinkState : std::uint8_t { unresolved, in_progress, resolved, poisoned };

// One step of a chain of re-exports. next is the import binding that an unresolved binding names.
struct Link {
    LinkState state{LinkState::unresolved};
    SymbolId next;
};

// The use of an item's name, recorded once the chains are followed.
struct ItemUse {
    ModuleId module;
    Span name;
    SymbolId binding;
};

// The NX0302 of an item that is a private import binding of another module. Whether it is reported
// depends on that binding: a binding whose import failed is poisoned and its uses say nothing, and
// it is not known to be poisoned until the chains are followed, which may come after this use (the
// supplying module can sort after the consuming one). So the report waits for the chains.
struct PrivateImportUse {
    ModuleId module;
    Pending report;  // its subject is the private import binding
};

struct Imports {
    std::vector<Link> links;  // by SymbolId::index; set for the import bindings only
    std::vector<SymbolId> bindings;
    std::vector<ItemUse> items;
    std::vector<PrivateImportUse> private_imports;
    bool std_is_ambiguous{};  // the package has a module std or std.*
};

// One import declaration, under its attributes, and the module it names, if it names one.
struct Import {
    ModuleId module;
    DeclId id;
    std::optional<SymbolId> from;
};

// The module path std, or one that starts with it.
[[nodiscard]] constexpr bool is_under_std(std::string_view path) noexcept {
    return path == "std" || path.starts_with("std.");
}

[[nodiscard]] std::string dotted(const Context& context, ModuleId module, const Path& path) {
    std::string text;
    for (const Span segment : tree(context, module).list(path.segments)) {
        if (!text.empty()) {
            text += '.';
        }
        text += spelling(context, segment);
    }
    return text;
}

// The module symbol that the path names; reports NX0301 or NX0305 when it names none.
[[nodiscard]] std::optional<SymbolId> resolve_path(Context& context, const Imports& imports,
                                                   ModuleId module, DeclId id, const Path& path) {
    const SyntaxTree& syntax = tree(context, module);
    const std::string name = dotted(context, module, path);
    if (imports.std_is_ambiguous && is_under_std(name)) {
        report(context, module,
               error(kAmbiguousRoot,
                     std::format(
                         "`{}` could be a module of this package or of the standard library", name),
                     syntax.span(syntax.decl(id).span)));
        return std::nullopt;
    }
    if (const std::optional<SymbolId> standard = std_module(context, name)) {
        return standard;
    }
    if (!context.package.get().standalone) {
        if (const std::optional<ModuleId> found = find_module(context, name)) {
            return context.result.modules[found->index].symbol;
        }
    }
    const auto segments = syntax.list(path.segments);
    Span whole = segments.front();
    whole.end = segments.back().end;
    report(context, module,
           Pending{.kind = PendingKind::no_module_path,
                   .primary = whole,
                   .owner = {},
                   .subject = {},
                   .text = keep_module_path(context.tables->module_paths, name)});
    return std::nullopt;
}

void set_target(Context& context, Imports& imports, SymbolId binding,
                std::optional<SymbolId> target) {
    context.result.symbols[binding.index].target = target;
    imports.links[binding.index].state = target ? LinkState::resolved : LinkState::poisoned;
}

// The binding of an item: its declaration, or the next step of the chain. Reports NX0301 and
// NX0302.
void link_item(Context& context, Imports& imports, const Import& import, SymbolId from,
               SymbolId binding, Span item) {
    const std::string_view name = spelling(context, item);
    const ModuleMember member = module_member(context, from, name, import.module);
    // The name is another import binding: the next step of a chain when it can be seen, and the
    // use of a private import when it cannot.
    const bool is_import = member.binding && symbol(context.result, *member.binding).kind ==
                                                 SymbolKind::import_binding;
    if (member.access == Access::found && member.binding) {
        if (is_import) {
            imports.links[binding.index].next = *member.binding;
        } else {
            set_target(context, imports, binding, member.binding);
        }
        return;
    }
    set_target(context, imports, binding, std::nullopt);
    // A name that is bound but not visible from here is private. Otherwise the module has none.
    const Pending refusal{.kind = member.binding ? PendingKind::private_module_item
                                                 : PendingKind::no_module_item,
                          .primary = item,
                          .owner = from,
                          .subject = member.binding.value_or(SymbolId{}),
                          .text = name};
    if (is_import) {
        imports.private_imports.push_back(
            PrivateImportUse{.module = import.module, .report = refusal});
        return;
    }
    report(context, import.module, refusal);
}

// The symbol of the binding at that position of an import, and whether its module's namespace holds
// it. A duplicate is not held, and it is not resolved further.
struct Binding {
    SymbolId symbol;
    bool live{};
};

[[nodiscard]] std::optional<Binding> binding_at(const Context& context, Imports& imports,
                                                const Import& import, std::uint32_t index) {
    const std::optional<SymbolId> id =
        declared_symbol(context, import.module, SymbolKind::import_binding, import.id, index);
    if (!id) {
        return std::nullopt;
    }
    imports.bindings.push_back(*id);
    const std::string& name = symbol(context.result, *id).name;
    return Binding{.symbol = *id, .live = module_binding(context, import.module, name) == id};
}

void resolve_import(Context& context, Imports& imports, ModuleId module, DeclId id,
                    const ImportDecl& declaration) {
    const SyntaxTree& syntax = tree(context, module);
    const Import import{
        .module = module,
        .id = id,
        .from = resolve_path(context, imports, module, id, declaration.path),
    };
    const Span last = syntax.list(declaration.path.segments).back();
    record_use(context, module, UseKind::import_path, last,
               import.from ? Outcome{Resolved{*import.from}} : Outcome{Failed{}});
    if (import.from) {
        context.result.edges.push_back(
            DependencyEdge{.from = module, .to = *import.from, .import = id});
    }

    const auto* list = std::get_if<ImportList>(&declaration.tail);
    if (list == nullptr) {
        if (const auto binding = binding_at(context, imports, import, 0)) {
            set_target(context, imports, binding->symbol,
                       binding->live ? import.from : std::nullopt);
        }
        return;
    }
    std::uint32_t index = 0;
    for (const auto [name, alias] : syntax.list(list->items)) {
        const auto binding = binding_at(context, imports, import, index++);
        if (!binding) {
            continue;
        }
        imports.items.push_back(
            ItemUse{.module = module, .name = name, .binding = binding->symbol});
        if (binding->live && import.from) {
            link_item(context, imports, import, *import.from, binding->symbol, name);
        } else {
            set_target(context, imports, binding->symbol, std::nullopt);
        }
    }
}

// Follows the chain from start to a binding whose target is known and gives every binding on the
// way the same one. A chain that comes back to a binding in progress runs through an import cycle,
// which report_cycles reports, so it poisons them all and says nothing.
void follow_chain(Context& context, Imports& imports, SymbolId start,
                  std::vector<SymbolId>& chain) {
    chain.clear();
    SymbolId at = start;
    while (imports.links[at.index].state == LinkState::unresolved) {
        imports.links[at.index].state = LinkState::in_progress;
        chain.push_back(at);
        at = imports.links[at.index].next;
    }
    const std::optional<SymbolId> target = imports.links[at.index].state == LinkState::resolved
                                               ? symbol(context.result, at).target
                                               : std::nullopt;
    for (const SymbolId binding : chain) {
        set_target(context, imports, binding, target);
    }
}

}  // namespace

void resolve_imports(Context& context) {
    const Package& package = context.package.get();
    Imports imports{
        .links = std::vector<Link>(context.result.symbols.size()),
        .bindings = {},
        .items = {},
        .private_imports = {},
        .std_is_ambiguous = !package.standalone &&
                            std::ranges::any_of(package.modules, is_under_std, &ParsedModule::path),
    };
    const std::size_t count = context.result.modules.size();
    for (std::uint32_t index = 0; index < count; ++index) {
        const ModuleId module{.index = index};
        const SyntaxTree& syntax = tree(context, module);
        for (const DeclId item : syntax.items()) {
            const DeclId id = syntax.declaration_of(item);
            if (const auto* declaration = std::get_if<ImportDecl>(&syntax.decl(id).data)) {
                resolve_import(context, imports, module, id, *declaration);
            }
        }
    }

    // The chains can be followed only now that every binding has its first step.
    std::vector<SymbolId> chain;
    for (const SymbolId binding : imports.bindings) {
        follow_chain(context, imports, binding, chain);
    }
    // A private import binding that stands for an item is private to its module; one that is
    // poisoned stands for nothing, and its failure was reported where it happened.
    for (const PrivateImportUse& use : imports.private_imports) {
        if (symbol(context.result, use.report.subject).target) {
            report(context, use.module, use.report);
        }
    }
    for (const ItemUse& use : imports.items) {
        const std::optional<SymbolId> target = symbol(context.result, use.binding).target;
        record_use(context, use.module, UseKind::import_item, use.name,
                   target ? Outcome{Resolved{*target}} : Outcome{Failed{}});
    }
}

}  // namespace nex::names::detail
