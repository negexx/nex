#include "names/render.hpp"

#include "frontend/syntax.hpp"
#include "names/alias_chain.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::names {

namespace {

constexpr std::string_view kItemIndent{"  "};
constexpr std::string_view kMemberIndent{"    "};

// The word before "fn", with the space that follows it. A method that only reads its receiver
// writes none.
[[nodiscard]] constexpr std::string_view receiver_word(Receiver receiver) noexcept {
    switch (receiver) {
        using enum Receiver;
        case none:
        case read:
            return "";
        case edit:
            return "edit ";
        case take:
            return "take ";
        case static_fn:
            return "static ";
    }
    std::unreachable();
}

// The same for the mode of a parameter: read is not written.
[[nodiscard]] constexpr std::string_view mode_word(AccessMode mode) noexcept {
    switch (mode) {
        using enum AccessMode;
        case implicit_read:
        case read:
            return "";
        case edit:
            return "edit ";
        case take:
            return "take ";
    }
    std::unreachable();
}

// What the printing of one module reads.
struct ModuleView {
    std::reference_wrapper<const Resolution> resolution;
    std::reference_wrapper<const Package> package;
    std::reference_wrapper<const SourceMap> map;
    ModuleId module;
    std::reference_wrapper<const OriginOf> origin_of;
};

[[nodiscard]] const SyntaxTree& tree_of(const ModuleView& view) noexcept {
    return view.package.get().modules[view.module.index].tree;
}

// The source text of a span of the module's file.
[[nodiscard]] std::string_view text_of(const ModuleView& view, Span span) {
    const std::string_view file = view.map.get().text(span.file).value_or(std::string_view{});
    return file.substr(span.begin, span.end - span.begin);
}

[[nodiscard]] std::string_view text_of(const ModuleView& view, LocalSpan local) {
    return text_of(view, tree_of(view).span(local));
}

// A dotted path, as it is written.
void append_written(std::string& out, const ModuleView& view, const Path& path) {
    std::string_view separator;
    for (const Span segment : tree_of(view).list(path.segments)) {
        out += separator;
        out += text_of(view, segment);
        separator = ".";
    }
}

// What the last segment of a path resolved to; nullopt for a path that was left to a later slice.
[[nodiscard]] std::optional<SymbolId> path_symbol(const ModuleView& view, const Path& path) {
    const Span last = tree_of(view).list(path.segments).back();
    const std::optional<NameUse> use =
        use_at(view.resolution.get().modules[view.module.index], last.begin);
    if (!use) {
        return std::nullopt;
    }
    const auto* resolved = std::get_if<Resolved>(&use->outcome);
    return resolved != nullptr ? std::optional{resolved->symbol} : std::nullopt;
}

// A built-in name and a generic parameter are bare. A declaration of the package has its module in
// front, and a type of std.fs has "std.fs".
void append_symbol(std::string& out, const Resolution& resolution, SymbolId id) {
    const Symbol& named = symbol(resolution, id);
    if (named.kind != SymbolKind::generic_param) {
        if (named.module) {
            std::format_to(std::back_inserter(out), "{}.",
                           resolution.modules[named.module->index].path);
        } else if (named.parent) {
            std::format_to(std::back_inserter(out), "{}.", symbol(resolution, *named.parent).name);
        }
    }
    out += named.name;
}

// The path of a type, a constraint or an interface: by what it resolved to, else as written.
void append_path(std::string& out, const ModuleView& view, const Path& path) {
    if (const std::optional<SymbolId> named = path_symbol(view, path)) {
        append_symbol(out, view.resolution, *named);
    } else {
        append_written(out, view, path);
    }
}

// What is left to write of a type: a type, the length of an array, or a piece of punctuation.
using TypePiece = std::variant<TypeId, ExprId, std::string_view>;

// Types nest to any depth, so they are written with a stack. What is pushed last is written first,
// so the pieces of a type are pushed from its end to its start.
void append_type(std::string& out, const ModuleView& view, TypeId root) {
    const SyntaxTree& syntax = tree_of(view);
    // A name with no type argument, which most types are, needs no stack.
    if (const auto* named = std::get_if<NamedType>(&syntax.type(root).data);
        named != nullptr && syntax.list(named->type_args).empty()) {
        append_path(out, view, named->path);
        return;
    }
    std::vector<TypePiece> work{root};
    while (!work.empty()) {
        const TypePiece piece = work.back();
        work.pop_back();
        if (const auto* text = std::get_if<std::string_view>(&piece)) {
            out += *text;
            continue;
        }
        if (const auto* length = std::get_if<ExprId>(&piece)) {
            out += text_of(view, syntax.expr(*length).span);
            continue;
        }
        const TypeData& data = syntax.type(*std::get_if<TypeId>(&piece)).data;
        if (const auto* named = std::get_if<NamedType>(&data)) {
            append_path(out, view, named->path);
            const auto arguments = syntax.list(named->type_args);
            if (arguments.empty()) {
                continue;
            }
            out += '<';
            work.emplace_back(std::string_view{">"});
            std::size_t left = arguments.size();
            for (const TypeId argument : arguments | std::views::reverse) {
                work.emplace_back(argument);
                if (--left > 0) {
                    work.emplace_back(std::string_view{", "});
                }
            }
        } else if (const auto* array = std::get_if<ArrayType>(&data)) {
            out += '[';
            work.emplace_back(std::string_view{"]"});
            work.emplace_back(array->length);
            work.emplace_back(std::string_view{"; "});
            work.emplace_back(array->element);
        }
    }
}

// "<T: A + B, U>", or nothing for a declaration with no generic parameter.
void append_generics(std::string& out, const ModuleView& view, GenericListId generics) {
    const SyntaxTree& syntax = tree_of(view);
    const auto parameters = syntax.list(generics);
    if (parameters.empty()) {
        return;
    }
    std::string_view separator{"<"};
    for (const GenericParam parameter : parameters) {
        out += separator;
        separator = ", ";
        out += text_of(view, parameter.name);
        std::string_view before{": "};
        for (const Path& constraint : syntax.list(parameter.constraints)) {
            out += before;
            before = " + ";
            append_path(out, view, constraint);
        }
    }
    out += '>';
}

// The name after `from`: the origin that the caller of the printer gives for the site, and the one
// written where no caller gives any.
[[nodiscard]] std::optional<std::string_view>
origin_name(const ModuleView& view, const FnSignature& signature, SymbolSite site) {
    if (!view.origin_of.get()) {
        return signature.from ? std::optional{text_of(view, signature.from->name)} : std::nullopt;
    }
    const std::optional<PrintedOrigin> origin = view.origin_of.get()(view.module, site);
    if (!origin) {
        return std::nullopt;
    }
    if (origin->static_data) {
        return "static";
    }
    if (origin->self) {
        return "self";
    }
    return text_of(view, tree_of(view).list(signature.params)[origin->parameter].name);
}

// The rest of a header line after "fn ": name, generics, parameters, result, from and throws.
void append_signature(std::string& out, const ModuleView& view, const FnSignature& signature,
                      SymbolSite site) {
    out += text_of(view, signature.name);
    append_generics(out, view, signature.generics);
    out += '(';
    std::string_view separator;
    for (const Param parameter : tree_of(view).list(signature.params)) {
        std::format_to(std::back_inserter(out), "{}{}{}: ", separator, mode_word(parameter.mode),
                       text_of(view, parameter.name));
        append_type(out, view, parameter.type);
        separator = ", ";
    }
    out += ") -> ";
    if (signature.result) {
        append_type(out, view, *signature.result);
    } else {
        out += "void";
    }
    if (const auto origin = origin_name(view, signature, site)) {
        std::format_to(std::back_inserter(out), " from {}", *origin);
    }
    if (signature.throws) {
        out += " throws(";
        append_type(out, view, *signature.throws);
        out += ')';
    }
}

// A method of a struct or of an impl, when it is public.
void append_method(std::string& out, const ModuleView& view, const MethodDecl& method) {
    const FnDecl& function = tree_of(view).fn(method.fn);
    if (!function.pub) {
        return;
    }
    std::format_to(std::back_inserter(out), "{}pub {}fn ", kMemberIndent,
                   receiver_word(method.receiver));
    append_signature(out, view, function.signature, method.fn);
    out += '\n';
}

// The public methods of an impl or an enum.
void append_methods(std::string& out, const ModuleView& view, std::span<const MemberId> methods) {
    for (const MemberId member : methods) {
        if (const auto* method = std::get_if<MethodDecl>(&tree_of(view).member(member).data)) {
            append_method(out, view, *method);
        }
    }
}

// "pub <kind> <name>[<generics>][: <path> + <path>]", the header of a struct or an enum.
void append_type_header(std::string& out, const ModuleView& view, std::string_view kind,
                        LocalSpan name, GenericListId generics,
                        std::span<const Path> conformances) {
    std::format_to(std::back_inserter(out), "{}pub {} {}", kItemIndent, kind, text_of(view, name));
    append_generics(out, view, generics);
    std::string_view separator{": "};
    for (const Path& conformance : conformances) {
        out += separator;
        separator = " + ";
        append_path(out, view, conformance);
    }
    out += '\n';
}

void append_struct(std::string& out, const ModuleView& view, const StructDecl& declaration) {
    if (!declaration.pub) {
        return;
    }
    const SyntaxTree& syntax = tree_of(view);
    append_type_header(out, view, "struct", declaration.name, declaration.generics,
                       syntax.list(declaration.conformances));
    for (const MemberId member : syntax.list(declaration.members)) {
        const MemberData& data = syntax.member(member).data;
        if (const auto* field = std::get_if<Field>(&data)) {
            if (field->pub) {
                std::format_to(std::back_inserter(out), "{}pub {}: ", kMemberIndent,
                               text_of(view, field->name));
                append_type(out, view, field->type);
                out += '\n';
            }
        } else if (const auto* method = std::get_if<MethodDecl>(&data)) {
            append_method(out, view, *method);
        } else {
            std::format_to(std::back_inserter(out), "{}drop\n", kMemberIndent);
        }
    }
}

void append_enum(std::string& out, const ModuleView& view, const EnumDecl& declaration) {
    if (!declaration.pub) {
        return;
    }
    const SyntaxTree& syntax = tree_of(view);
    append_type_header(out, view, "enum", declaration.name, declaration.generics,
                       syntax.list(declaration.conformances));
    for (const EnumCase enum_case : syntax.list(declaration.cases)) {
        out += kMemberIndent;
        out += text_of(view, enum_case.name);
        const auto payload = syntax.list(enum_case.payload);
        std::string_view separator{enum_case.from ? "(from " : "("};
        for (const TypeId type : payload) {
            out += separator;
            separator = ", ";
            append_type(out, view, type);
        }
        if (!payload.empty()) {
            out += ')';
        }
        out += '\n';
    }
    append_methods(out, view, syntax.list(declaration.methods));
}

void append_interface(std::string& out, const ModuleView& view, const InterfaceDecl& declaration) {
    if (!declaration.pub) {
        return;
    }
    const SyntaxTree& syntax = tree_of(view);
    std::format_to(std::back_inserter(out), "{}pub interface {}\n", kItemIndent,
                   text_of(view, declaration.name));
    for (const SigId sig : syntax.list(declaration.sigs)) {
        const MethodSig& method = syntax.sig(sig).data;
        std::format_to(std::back_inserter(out), "{}{}fn ", kMemberIndent,
                       receiver_word(method.receiver));
        append_signature(out, view, method.signature, sig);
        out += '\n';
    }
}

// A re-export, with its path and names as written.
void append_import(std::string& out, const ModuleView& view, const ImportDecl& import) {
    if (!import.pub) {
        return;
    }
    const SyntaxTree& syntax = tree_of(view);
    std::format_to(std::back_inserter(out), "{}pub import ", kItemIndent);
    append_written(out, view, import.path);
    if (const auto* alias = std::get_if<ImportAlias>(&import.tail)) {
        std::format_to(std::back_inserter(out), " as {}", text_of(view, alias->name));
    } else if (const auto* list = std::get_if<ImportList>(&import.tail)) {
        std::string_view separator{".{"};
        for (const auto [name, renamed] : syntax.list(list->items)) {
            out += separator;
            separator = ", ";
            out += text_of(view, name);
            if (renamed) {
                std::format_to(std::back_inserter(out), " as {}", text_of(view, *renamed));
            }
        }
        out += '}';
    }
    out += '\n';
}

// Whether the type that a symbol names is public, by symbol, so that a chain of aliases is followed
// once however many impls reach it.
using PublicTypes = std::map<SymbolId, bool>;

// The link of an alias for the public check: what its written target comes to. An array and a
// public named type are public.
[[nodiscard]] detail::ChainStep<bool> public_step(const ModuleView& view, SymbolId alias) {
    const std::optional<detail::AliasDeclaration> declared =
        detail::alias_declaration(symbol(view.resolution, alias));
    if (!declared) {
        return {};
    }
    ModuleView declaring = view;
    declaring.module = declared->module;
    const SyntaxTree& syntax = tree_of(declaring);
    const auto* written = std::get_if<TypeAlias>(&syntax.decl(declared->declaration).data);
    if (written == nullptr) {
        return {};
    }
    const TypeData& data = syntax.type(written->type).data;
    const auto* target = std::get_if<NamedType>(&data);
    if (target == nullptr) {
        return {.next = std::nullopt, .end = std::holds_alternative<ArrayType>(data)};
    }
    const std::optional<SymbolId> at = path_symbol(declaring, target->path);
    if (!at) {
        return {};
    }
    const Symbol& next = symbol(view.resolution, *at);
    if (detail::alias_declaration(next)) {
        return {.next = at};
    }
    return {.next = std::nullopt, .end = next.is_pub};
}

// Whether the type that the symbol names, aliases followed, is public. A built-in type and an array
// are. A cycle of aliases names no type.
[[nodiscard]] bool names_public_type(const ModuleView& view, SymbolId type, PublicTypes& known) {
    const Symbol& named = symbol(view.resolution, type);
    if (!detail::alias_declaration(named)) {
        return named.is_pub;
    }
    detail::ChainLinks links;
    return detail::follow_chain(
        known, links, type, [&view](SymbolId alias) { return public_step(view, alias); },
        [](bool& /*is_public*/, bool /*arguments*/) {});
}

// An impl is listed when its interface and its target are public. The target is the type that
// gets the methods, so its aliases are followed.
[[nodiscard]] bool is_public_impl(const ModuleView& view, const ImplDecl& declaration,
                                  PublicTypes& known) {
    const std::optional<SymbolId> contract = path_symbol(view, declaration.path);
    if (!contract || !symbol(view.resolution, *contract).is_pub) {
        return false;
    }
    const TypeData& data = tree_of(view).type(declaration.type).data;
    if (const auto* named = std::get_if<NamedType>(&data)) {
        const std::optional<SymbolId> target = path_symbol(view, named->path);
        return target && names_public_type(view, *target, known);
    }
    return std::holds_alternative<ArrayType>(data);
}

void append_impl(std::string& out, const ModuleView& view, const ImplDecl& declaration,
                 PublicTypes& known) {
    if (!is_public_impl(view, declaration, known)) {
        return;
    }
    const SyntaxTree& syntax = tree_of(view);
    std::format_to(std::back_inserter(out), "{}impl ", kItemIndent);
    append_path(out, view, declaration.path);
    out += " for ";
    append_type(out, view, declaration.type);
    out += '\n';
    append_methods(out, view, syntax.list(declaration.methods));
}

void append_alias(std::string& out, const ModuleView& view, const TypeAlias& alias) {
    if (!alias.pub) {
        return;
    }
    std::format_to(std::back_inserter(out), "{}pub type {} = ", kItemIndent,
                   text_of(view, alias.name));
    append_type(out, view, alias.type);
    out += '\n';
}

// A constant shows the type that it writes, if it writes one.
void append_constant(std::string& out, const ModuleView& view, const ConstDecl& constant) {
    if (!constant.pub) {
        return;
    }
    std::format_to(std::back_inserter(out), "{}pub const {}", kItemIndent,
                   text_of(view, constant.name));
    if (constant.type) {
        out += ": ";
        append_type(out, view, *constant.type);
    }
    out += '\n';
}

void append_function(std::string& out, const ModuleView& view, FnId id) {
    const FnDecl& function = tree_of(view).fn(id);
    if (!function.pub) {
        return;
    }
    std::format_to(std::back_inserter(out), "{}pub fn ", kItemIndent);
    append_signature(out, view, function.signature, id);
    out += '\n';
}

// One item, without its attributes. A private item, a test and a compile-time assert print nothing.
void append_item(std::string& out, const ModuleView& view, DeclId id, PublicTypes& known) {
    const SyntaxTree& syntax = tree_of(view);
    const DeclData& data = syntax.decl(id).data;
    if (const auto* import = std::get_if<ImportDecl>(&data)) {
        append_import(out, view, *import);
    } else if (const auto* alias = std::get_if<TypeAlias>(&data)) {
        append_alias(out, view, *alias);
    } else if (const auto* constant = std::get_if<ConstDecl>(&data)) {
        append_constant(out, view, *constant);
    } else if (const auto* fn = std::get_if<FnId>(&data)) {
        append_function(out, view, *fn);
    } else if (const auto* structure = std::get_if<StructId>(&data)) {
        append_struct(out, view, syntax.struct_decl(*structure));
    } else if (const auto* enumeration = std::get_if<EnumId>(&data)) {
        append_enum(out, view, syntax.enum_decl(*enumeration));
    } else if (const auto* contract = std::get_if<InterfaceId>(&data)) {
        append_interface(out, view, syntax.interface_decl(*contract));
    } else if (const auto* impl = std::get_if<ImplId>(&data)) {
        append_impl(out, view, syntax.impl_decl(*impl), known);
    }
}

}  // namespace

std::string render_interface(const SourceMap& map, const Package& package,
                             const Resolution& resolution, const OriginOf& origin_of) {
    std::string out;
    PublicTypes known;
    const auto count = static_cast<std::uint32_t>(package.modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        const ModuleView view{.resolution = resolution,
                              .package = package,
                              .map = map,
                              .module = ModuleId{.index = index},
                              .origin_of = origin_of};
        std::format_to(std::back_inserter(out), "module {}\n", package.modules[index].path);
        const SyntaxTree& syntax = tree_of(view);
        for (const DeclId item : syntax.items()) {
            append_item(out, view, syntax.declaration_of(item), known);
        }
    }
    return out;
}

std::string render_dependencies(const Package& package, const Resolution& resolution,
                                std::span<const std::pair<ModuleId, ModuleId>> impl_edges) {
    // The names of the imported modules of each module. They view the symbols of the resolution.
    std::vector<std::vector<std::string_view>> imported(package.modules.size());
    for (const DependencyEdge& edge : resolution.edges) {
        imported[edge.from.index].emplace_back(symbol(resolution, edge.to).name);
    }
    for (const auto& [from, to] : impl_edges) {
        imported[from.index].emplace_back(package.modules[to.index].path);
    }
    std::string out;
    for (auto&& [parsed, names] : std::views::zip(package.modules, imported)) {
        std::ranges::sort(names);
        const auto repeated = std::ranges::unique(names);
        names.erase(repeated.begin(), repeated.end());
        out += parsed.path;
        std::string_view separator{" -> "};
        for (const std::string_view name : names) {
            out += separator;
            out += name;
            separator = ", ";
        }
        out += '\n';
    }
    return out;
}

}  // namespace nex::names
