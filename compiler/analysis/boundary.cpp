// NX0307 and the impl edges (ADR 0041).
//
// A caller can name a type that is declared pub, or a struct or enum that a pub type alias stands
// for exactly. Types are interned and aliases are expanded, so "exactly" is one comparison.
#include "analysis/boundary.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/conformance.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::ModuleId;
using names::SymbolId;
using names::SymbolKind;

// The top-level declarations of every module, each under its attributes.
template <typename Visit> void for_each_item(Context& context, const Visit& visit) {
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        const ModuleId module{.index = index};
        const SyntaxTree& syntax = tree(context, module);
        for (const DeclId item : syntax.items()) {
            visit(module, syntax.declaration_of(item));
        }
    }
}

// What the last segment of a path resolved to.
[[nodiscard]] std::optional<SymbolId> path_symbol(const Context& context, ModuleId module,
                                                  const Path& path) {
    const Span last = tree(context, module).list(path.segments).back();
    const std::optional<names::NameUse> use =
        names::use_at(context.resolution.get().modules[module.index], last.begin);
    if (!use) {
        return std::nullopt;
    }
    const auto* resolved = std::get_if<names::Resolved>(&use->outcome);
    return resolved != nullptr ? std::optional{resolved->symbol} : std::nullopt;
}

[[nodiscard]] bool is_nominal(TypeKind kind) noexcept {
    return kind == TypeKind::structure || kind == TypeKind::enumeration;
}

class Boundary {
public:
    explicit Boundary(Context& context) : context_{context} {}

    void signatures() {
        collect_aliases();
        for_each_item(context_, [this](ModuleId module, DeclId id) { item(module, id); });
    }

    // The pub constants, which have a type only once they are typed. A constant is no signature
    // place, so this rejects nothing.
    void constants() {
        rejects_ = false;
        collect_aliases();
        for_each_item(context_, [this](ModuleId module, DeclId id) {
            const auto* found = std::get_if<ConstDecl>(&tree(context_, module).decl(id).data);
            if (found != nullptr) {
                constant(module, id, *found);
            }
        });
    }

private:
    [[nodiscard]] const names::Symbol& symbol(SymbolId id) const {
        return names::symbol(context_.get().resolution, id);
    }

    [[nodiscard]] std::optional<SymbolId> declared(ModuleId module, SymbolKind kind,
                                                   names::SymbolSite site,
                                                   std::uint32_t index = 0) const {
        return context_.get().queries.declared(module, kind, site, index);
    }

    [[nodiscard]] std::optional<TypeRef> type_of(std::optional<SymbolId> id) const {
        return id ? context_.get().declared.symbols[id->index] : std::nullopt;
    }

    // The written type that a TypeId of the module stands for.
    [[nodiscard]] std::optional<TypeRef> written(ModuleId module, TypeId type) const {
        const auto& typed = context_.get().declared.written[module.index];
        return type.index < typed.size() ? typed[type.index] : std::nullopt;
    }

    [[nodiscard]] Span span_of(ModuleId module, TypeId type) const {
        const SyntaxTree& syntax = tree(context_, module);
        return syntax.span(syntax.type(type).span);
    }

    // A built-in type, a pub one, or one that a pub alias stands for.
    [[nodiscard]] bool reachable(SymbolId type) const {
        const names::Symbol& named = symbol(type);
        return !named.module || named.is_pub || std::ranges::contains(aliased_types_, type);
    }

    void collect_aliases() {
        for_each_item(context_, [this](ModuleId module, DeclId id) {
            const auto* alias = std::get_if<TypeAlias>(&tree(context_, module).decl(id).data);
            if (alias == nullptr || !alias->pub) {
                return;
            }
            const std::optional<TypeRef> target =
                type_of(declared(module, SymbolKind::type_alias, id));
            if (!target) {
                return;
            }
            const TypeData& data = context_.get().result.types.get(*target);
            if (is_nominal(data.kind) && data.symbol) {
                aliases_.push_back(*target);
                aliased_types_.push_back(*data.symbol);
            }
        });
    }

    // The first struct or enum in the type that a caller cannot name, with the type as it stands
    // there. own: the type whose members are being checked, which its callers name already.
    [[nodiscard]] std::optional<TypeRef> unnameable(TypeRef root,
                                                    std::optional<TypeRef> own) const {
        const TypeTable& types = context_.get().result.types;
        // Most types are a scalar, which needs no walk.
        if (!is_nominal(types.get(root).kind) && types.arity(root) == 0) {
            return std::nullopt;
        }
        std::vector<TypeRef> pending{root};
        std::set<TypeRef> seen;
        while (!pending.empty()) {
            const TypeRef next = pending.back();
            pending.pop_back();
            if (next == own || !seen.insert(next).second) {
                continue;
            }
            const TypeData& data = types.get(next);
            if (is_nominal(data.kind) && data.symbol) {
                if (std::ranges::contains(aliases_, next)) {
                    continue;  // its arguments are checked at the alias
                }
                if (!symbol(*data.symbol).is_pub) {
                    return next;
                }
            }
            for (std::size_t at = types.arity(next); at-- > 0;) {
                pending.push_back(types.argument(next, at));
            }
        }
        return std::nullopt;
    }

    void report_private(ModuleId module, Span at, SymbolId hidden, const std::string& fix) {
        const names::Symbol& named = symbol(hidden);
        std::vector<RelatedLocation> related;
        if (named.name_span) {
            related.push_back(
                RelatedLocation{.span = *named.name_span,
                                .message = std::format("`{}` is declared here", named.name)});
        }
        report_related(
            context_, module, kUnnameableType, at,
            std::format("`{}` is private, but a public signature names it: {}", named.name, fix),
            std::move(related));
        if (rejects_) {
            context_.get().result.signatures_rejected = true;
        }
    }

    void check(ModuleId module, Span at, std::optional<TypeRef> type, std::optional<TypeRef> own) {
        if (!type) {
            return;
        }
        if (const std::optional<TypeRef> found = unnameable(*type, own)) {
            const Context& context = context_;
            const std::optional<SymbolId> hidden = context.result.types.get(*found).symbol;
            if (!hidden) {
                return;
            }
            report_private(module, at, *hidden,
                           std::format("declare it `pub`, or export `pub type Name = {}`",
                                       context.result.types.spell(*found, context.resolution)));
        }
    }

    // A constraint or a conformance: the interface that it names must be pub.
    void check_interface_path(ModuleId module, const Path& path) {
        const std::optional<SymbolId> named = path_symbol(context_, module, path);
        if (named && symbol(*named).kind == SymbolKind::interface && !symbol(*named).is_pub) {
            const Span last = tree(context_, module).list(path.segments).back();
            report_private(module, last, *named, "declare the interface `pub`");
        }
    }

    void check_generics(ModuleId module, GenericListId generics) {
        const SyntaxTree& syntax = tree(context_, module);
        for (const GenericParam parameter : syntax.list(generics)) {
            for (const Path& constraint : syntax.list(parameter.constraints)) {
                check_interface_path(module, constraint);
            }
        }
    }

    void check_signature(ModuleId module, const FnSignature& signature,
                         const std::optional<std::reference_wrapper<const FnTypes>>& types,
                         std::optional<TypeRef> own) {
        check_generics(module, signature.generics);
        if (!types) {
            return;
        }
        const FnTypes& typed = types->get();
        std::size_t at = 0;
        for (const Param parameter : tree(context_, module).list(signature.params)) {
            if (at < typed.params.size()) {
                check(module, span_of(module, parameter.type), typed.params[at], own);
            }
            ++at;
        }
        if (signature.result) {
            check(module, span_of(module, *signature.result), typed.result, own);
        }
        if (signature.throws) {
            check(module, span_of(module, *signature.throws), typed.throws, own);
        }
    }

    void function(ModuleId module, FnId id, std::optional<TypeRef> own) {
        const FnDecl& function = tree(context_, module).fn(id);
        if (!function.pub) {
            return;
        }
        const std::optional<names::Signature> found = context_.get().queries.function(module, id);
        if (found) {
            check_signature(module, function.signature, fn_types(context_, found->symbol), own);
        }
    }

    void structure(ModuleId module, StructId id, const StructDecl& declaration) {
        const std::optional<SymbolId> own_symbol = declared(module, SymbolKind::struct_type, id);
        if (!own_symbol || !reachable(*own_symbol)) {
            return;
        }
        const std::optional<TypeRef> own = type_of(own_symbol);
        // An alias gives one instance, so only a pub declaration can be given arguments.
        if (declaration.pub) {
            check_generics(module, declaration.generics);
        }
        const SyntaxTree& syntax = tree(context_, module);
        for (const Path& conformance : syntax.list(declaration.conformances)) {
            check_interface_path(module, conformance);
        }
        for (const MemberId member : syntax.list(declaration.members)) {
            const MemberData& data = syntax.member(member).data;
            if (const auto* field = std::get_if<Field>(&data)) {
                if (field->pub) {
                    check(module, span_of(module, field->type),
                          type_of(declared(module, SymbolKind::field, member)), own);
                }
            } else if (const auto* method = std::get_if<MethodDecl>(&data)) {
                function(module, method->fn, own);
            }
        }
    }

    void enumeration(ModuleId module, EnumId id, const EnumDecl& declaration) {
        const std::optional<SymbolId> own_symbol = declared(module, SymbolKind::enum_type, id);
        if (!own_symbol || !reachable(*own_symbol)) {
            return;
        }
        const std::optional<TypeRef> own = type_of(own_symbol);
        // An alias gives one instance, so only a pub declaration can be given arguments.
        if (declaration.pub) {
            check_generics(module, declaration.generics);
        }
        const SyntaxTree& syntax = tree(context_, module);
        for (const Path& conformance : syntax.list(declaration.conformances)) {
            check_interface_path(module, conformance);
        }
        for (const MemberId member : syntax.list(declaration.methods)) {
            if (const auto* method = std::get_if<MethodDecl>(&syntax.member(member).data)) {
                function(module, method->fn, own);
            }
        }
        if (!declaration.pub) {
            return;
        }
        std::uint32_t index = 0;
        for (const EnumCase enum_case : syntax.list(declaration.cases)) {
            const std::optional<SymbolId> symbol =
                declared(module, SymbolKind::enum_case, id, index++);
            if (!symbol) {
                continue;
            }
            const auto types = context_.get().declared.payloads.find(*symbol);
            if (types == context_.get().declared.payloads.end()) {
                continue;
            }
            std::size_t at = 0;
            for (const TypeId payload : syntax.list(enum_case.payload)) {
                if (at < types->second.size()) {
                    check(module, span_of(module, payload), types->second[at], own);
                }
                ++at;
            }
        }
    }

    void interface(ModuleId module, const InterfaceDecl& declaration) {
        if (!declaration.pub) {
            return;
        }
        const SyntaxTree& syntax = tree(context_, module);
        for (const SigId sig : syntax.list(declaration.sigs)) {
            const std::optional<SymbolId> method = declared(module, SymbolKind::method, sig);
            if (!method) {
                continue;
            }
            const auto& signatures = context_.get().declared.interface_methods;
            const auto found = signatures.find(*method);
            std::optional<std::reference_wrapper<const FnTypes>> types;
            if (found != signatures.end()) {
                types = found->second;
            }
            check_signature(module, syntax.sig(sig).data.signature, types, std::nullopt);
        }
    }

    void implementation_block(ModuleId module, ImplId id, const ImplDecl& declaration) {
        const std::optional<SymbolId> target = context_.get().queries.impl_target(module, id);
        if (!target || !reachable(*target)) {
            return;
        }
        // The header of an impl is no part of a signature: a package may keep an interface to
        // itself and still implement it for a public or a built-in type.
        const std::optional<TypeRef> own = written(module, declaration.type);
        const SyntaxTree& syntax = tree(context_, module);
        for (const MemberId member : syntax.list(declaration.methods)) {
            if (const auto* method = std::get_if<MethodDecl>(&syntax.member(member).data)) {
                function(module, method->fn, own);
            }
        }
    }

    // The target of a pub alias may be private, which is how a type is exported without its name,
    // but the types that it is given must be nameable.
    void alias(ModuleId module, DeclId id, const TypeAlias& declaration) {
        if (!declaration.pub) {
            return;
        }
        const std::optional<TypeRef> target = type_of(declared(module, SymbolKind::type_alias, id));
        if (!target) {
            return;
        }
        const TypeTable& types = context_.get().result.types;
        for (std::size_t at = 0; at < types.arity(*target); ++at) {
            check(module, span_of(module, declaration.type), types.argument(*target, at),
                  std::nullopt);
        }
    }

    void constant(ModuleId module, DeclId id, const ConstDecl& declaration) {
        if (!declaration.pub) {
            return;
        }
        const Span at = declaration.type ? span_of(module, *declaration.type)
                                         : tree(context_, module).span(declaration.name);
        check(module, at, type_of(declared(module, SymbolKind::constant, id)), std::nullopt);
    }

    void item(ModuleId module, DeclId id) {
        const SyntaxTree& syntax = tree(context_, module);
        const DeclData& data = syntax.decl(id).data;
        if (const auto* fn = std::get_if<FnId>(&data)) {
            function(module, *fn, std::nullopt);
        } else if (const auto* structure_id = std::get_if<StructId>(&data)) {
            structure(module, *structure_id, syntax.struct_decl(*structure_id));
        } else if (const auto* enum_id = std::get_if<EnumId>(&data)) {
            enumeration(module, *enum_id, syntax.enum_decl(*enum_id));
        } else if (const auto* interface_id = std::get_if<InterfaceId>(&data)) {
            interface(module, syntax.interface_decl(*interface_id));
        } else if (const auto* impl_id = std::get_if<ImplId>(&data)) {
            implementation_block(module, *impl_id, syntax.impl_decl(*impl_id));
        } else if (const auto* type_alias = std::get_if<TypeAlias>(&data)) {
            alias(module, id, *type_alias);
        }
    }

    std::reference_wrapper<Context> context_;
    bool rejects_{true};                   // whether a report stops the bodies
    std::vector<TypeRef> aliases_;         // the structs and enums that a pub alias stands for
    std::vector<SymbolId> aliased_types_;  // their declarations
};

// The modules whose impls a module relies on: it calls a method of one, or it gives a type to a
// parameter whose constraint the type meets through one.
class ImplEdges {
public:
    explicit ImplEdges(Context& context) : context_{context} {}

    void run() {
        collect_impls();
        if (methods_.empty() && impls_.empty()) {
            return;
        }
        collect_parameters();
        const auto count = static_cast<std::uint32_t>(context_.get().result.modules.size());
        for (std::uint32_t index = 0; index < count; ++index) {
            const ModuleId module{.index = index};
            calls(module);
            uses(module);
        }
        for_each_item(context_, [this](ModuleId module, DeclId id) { clause(module, id); });
    }

private:
    [[nodiscard]] const names::Symbol& symbol(SymbolId id) const {
        return names::symbol(context_.get().resolution, id);
    }

    void edge(ModuleId from, ModuleId to) {
        if (from != to) {
            auto& edges = context_.get().result.impl_edges;
            const std::pair found{from, to};
            const auto at = std::ranges::lower_bound(edges, found);
            if (at == edges.end() || *at != found) {
                edges.insert(at, found);
            }
        }
    }

    void collect_impls() {
        for_each_item(context_, [this](ModuleId module, DeclId id) {
            const SyntaxTree& syntax = tree(context_, module);
            const auto* impl = std::get_if<ImplId>(&syntax.decl(id).data);
            if (impl == nullptr) {
                return;
            }
            const ImplDecl& declaration = syntax.impl_decl(*impl);
            const auto contract = path_symbol(context_, module, declaration.path);
            const auto target = context_.get().queries.impl_target(module, *impl);
            if (contract && target) {
                impls_.emplace(std::pair{*contract, *target}, module);
            }
            for (const MemberId member : syntax.list(declaration.methods)) {
                if (const auto* method = std::get_if<MethodDecl>(&syntax.member(member).data)) {
                    if (const auto found = context_.get().queries.function(module, method->fn)) {
                        methods_.emplace(found->symbol, module);
                    }
                }
            }
        });
    }

    void collect_parameters() {
        const auto& symbols = context_.get().resolution.get().symbols;
        for (std::uint32_t index = 0; index < symbols.size(); ++index) {
            const names::Symbol& named = symbols[index];
            if (named.kind == SymbolKind::generic_param && named.parent) {
                parameters_.emplace(std::pair{*named.parent, named.index},
                                    SymbolId{.index = index});
            }
        }
    }

    void method_used(ModuleId module, const Target& target) {
        if (!target.symbol) {
            return;
        }
        if (const auto found = methods_.find(*target.symbol); found != methods_.end()) {
            edge(module, found->second);
        }
    }

    void calls(ModuleId module) {
        const ModuleTypes& records = context_.get().result.modules[module.index];
        for (std::size_t at = 0; at < records.targets.size(); ++at) {
            if (const auto& target = records.targets[at]) {
                method_used(module, *target);
            }
        }
        for (std::uint32_t at = 0; at < records.paths.keys(); ++at) {
            for (const SegmentInfo& segment : records.paths.find(at)) {
                if (segment.target) {
                    method_used(module, *segment.target);
                }
            }
        }
    }

    // A type that meets an interface: the impl that says so, and those whose methods do it.
    void met(ModuleId module, TypeRef type, SymbolId interface) {
        const std::optional<SymbolId> owner = type_owner(context_, type);
        if (!owner || !met_.emplace(module, type, interface).second) {
            return;
        }
        if (const auto found = impls_.find({interface, *owner}); found != impls_.end()) {
            edge(module, found->second);
        }
        for (const SymbolId wanted : context_.get().queries.interface_methods(interface)) {
            if (const auto given = implementation(context_, type, wanted)) {
                method_used(module, *given);
            }
        }
    }

    // The arguments that a use gives the parameters of a declaration.
    void bind(ModuleId module, SymbolId declaration, ListRef arguments) {
        const TypeTable& types = context_.get().result.types;
        if (arguments == ListRef{}) {
            return;
        }
        const std::uint32_t size = types.list_node(arguments).size;
        for (std::uint32_t at = 0; at < size; ++at) {
            const auto parameter = parameters_.find({declaration, at});
            if (parameter == parameters_.end()) {
                continue;
            }
            for (const SymbolId constraint :
                 context_.get().queries.constraints_of(parameter->second)) {
                if (symbol(constraint).kind == SymbolKind::interface) {
                    met(module, types.element(arguments, at), constraint);
                }
            }
        }
    }

    void use(ModuleId module, const GenericUse& found) {
        const names::Symbol& declaration = symbol(found.declaration);
        if (declaration.kind == SymbolKind::struct_type ||
            declaration.kind == SymbolKind::enum_type) {
            bind(module, found.declaration, found.type_arguments);
            return;
        }
        bind(module, found.declaration, found.arguments);
        if (declaration.kind == SymbolKind::method) {
            const auto signature = fn_types(context_, found.declaration);
            if (signature && signature->get().owner) {
                bind(module, *signature->get().owner, found.type_arguments);
            }
        }
    }

    void uses(ModuleId module) {
        const ModuleTypes& records = context_.get().result.modules[module.index];
        for (const auto& [at, found] : records.generic_uses) {
            use(module, found);
        }
        for (const auto& [at, found] : records.generic_types) {
            use(module, found);
        }
    }

    // A struct or enum that declares an interface may take a method of it from an impl.
    void clause(ModuleId module, DeclId id) {
        const SyntaxTree& syntax = tree(context_, module);
        const DeclData& data = syntax.decl(id).data;
        ConstraintListId conformances;
        std::optional<SymbolId> type;
        if (const auto* structure = std::get_if<StructId>(&data)) {
            conformances = syntax.struct_decl(*structure).conformances;
            type = context_.get().queries.declared(module, SymbolKind::struct_type, *structure);
        } else if (const auto* enumeration = std::get_if<EnumId>(&data)) {
            conformances = syntax.enum_decl(*enumeration).conformances;
            type = context_.get().queries.declared(module, SymbolKind::enum_type, *enumeration);
        }
        if (!type) {
            return;
        }
        const std::optional<TypeRef> self = context_.get().declared.symbols[type->index];
        for (const Path& conformance : syntax.list(conformances)) {
            const auto contract = path_symbol(context_, module, conformance);
            if (contract && self && symbol(*contract).kind == SymbolKind::interface) {
                met(module, *self, *contract);
            }
        }
    }

    std::reference_wrapper<Context> context_;
    std::map<SymbolId, ModuleId> methods_;                     // the methods that an impl declares
    std::map<std::pair<SymbolId, SymbolId>, ModuleId> impls_;  // by interface and base type
    std::map<std::pair<SymbolId, std::uint32_t>, SymbolId> parameters_;  // by declaration
    std::set<std::tuple<ModuleId, TypeRef, SymbolId>> met_;
};

}  // namespace

void check_public_signatures(Context& context) { Boundary{context}.signatures(); }

void check_public_constants(Context& context) { Boundary{context}.constants(); }

void record_impl_edges(Context& context) {
    bool has_impl = false;
    for_each_item(context, [&](ModuleId module, DeclId id) {
        has_impl = has_impl || std::holds_alternative<ImplId>(tree(context, module).decl(id).data);
    });
    if (has_impl) {
        ImplEdges{context}.run();
    }
}

}  // namespace nex::analysis::detail
