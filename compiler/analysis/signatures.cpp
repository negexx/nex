// The signatures of generic declarations: which parameters a declaration has, and what the types of
// its arguments and its result say of them.
#include "analysis/signatures.hpp"

#include "analysis/analysis.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/member_tables.hpp"
#include "frontend/syntax.hpp"
#include "names/builtins.hpp"
#include "names/resolution.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::SymbolKind;

// The declaration of a function or of a method.
[[nodiscard]] std::optional<FnId> declaring_fn(const SyntaxTree& syntax,
                                               const names::Symbol& named) {
    if (const auto* id = std::get_if<FnId>(&named.site)) {
        return *id;
    }
    if (const auto* member = std::get_if<MemberId>(&named.site)) {
        if (const auto* method = std::get_if<MethodDecl>(&syntax.member(*member).data)) {
            return method->fn;
        }
    }
    return std::nullopt;
}

// What a function, a method or the method signature of an interface writes: its types, the site of
// its declaration, and the number of generic parameters of its own.
struct WrittenFunction {
    const FnTypes* types;
    names::SymbolSite site;
    std::size_t count;
};

// nullopt for one whose types are not known. A signature of an interface has no body, so its types
// are kept apart from those of the functions that a call names.
[[nodiscard]] std::optional<WrittenFunction>
written_function(const Context& context, const names::Symbol& named, names::SymbolId declared) {
    if (!named.module) {
        return std::nullopt;
    }
    const SyntaxTree& declaring = tree(context, *named.module);
    if (const auto* sig = std::get_if<SigId>(&named.site)) {
        const auto held = context.declared.interface_methods.find(declared);
        if (held == context.declared.interface_methods.end()) {
            return std::nullopt;
        }
        return WrittenFunction{
            .types = &held->second,
            .site = *sig,
            .count = declaring.list(declaring.sig(*sig).data.signature.generics).size()};
    }
    const std::optional<FnId> fn = declaring_fn(declaring, named);
    const auto types = fn_types(context, declared);
    if (!fn || !types) {
        return std::nullopt;
    }
    return WrittenFunction{.types = &types->get(),
                           .site = *fn,
                           .count = declaring.list(declaring.fn(*fn).signature.generics).size()};
}

// Whether the arguments of the owner are given, by a receiver or an alias, and not inferred. A
// method with a receiver is only called on one.
[[nodiscard]] bool owner_given(const names::Symbol& named, bool is_case, bool owner_fixed) {
    if (is_case) {
        return owner_fixed;
    }
    return named.kind == SymbolKind::method && (owner_fixed || !named.is_static);
}

}  // namespace

Signatures::Signatures(Context& context) : context_{context} {}

std::optional<std::reference_wrapper<const GenericSignature>>
Signatures::of(names::SymbolId declared, bool owner_fixed) {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, declared);
    if (named.kind == SymbolKind::struct_type || named.kind == SymbolKind::enum_type) {
        return of_nominal(declared);
    }
    const bool is_case = named.kind == SymbolKind::enum_case && named.parent;
    if (!named.module && named.kind == SymbolKind::method && named.is_static && !owner_fixed) {
        const Key key{declared, false};
        if (const auto found = signatures_.find(key); found != signatures_.end()) {
            return found->second;
        }
        return keep(key, made_builtin(named, declared));
    }
    if (!named.module && named.kind == SymbolKind::function && named.name == "replace") {
        const Key key{declared, false};
        if (const auto found = signatures_.find(key); found != signatures_.end()) {
            return found->second;
        }
        return keep(key, made_replace(declared));
    }
    if (!named.module ||
        (named.kind != SymbolKind::function && named.kind != SymbolKind::method && !is_case)) {
        return std::nullopt;
    }
    const Key key{declared, owner_given(named, is_case, owner_fixed)};
    if (const auto found = signatures_.find(key); found != signatures_.end()) {
        return found->second;
    }
    return keep(key, made(named, declared, key.second));
}

std::optional<std::reference_wrapper<const GenericSignature>>
Signatures::of_nominal(names::SymbolId nominal) {
    const Key key{nominal, false};
    if (const auto found = signatures_.find(key); found != signatures_.end()) {
        return found->second;
    }
    return keep(key, made_nominal(nominal));
}

std::optional<std::reference_wrapper<const GenericSignature>>
Signatures::keep(const Key& key, std::optional<GenericSignature> signature) {
    return signatures_.emplace(key, std::move(signature)).first->second;
}

std::optional<GenericSignature> Signatures::made_nominal(names::SymbolId nominal) {
    Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, nominal);
    if (!named.module) {
        return std::nullopt;
    }
    const SyntaxTree& declaring = tree(context, *named.module);
    std::size_t count = 0;
    if (const auto* structure = std::get_if<StructId>(&named.site)) {
        count = declaring.list(declaring.struct_decl(*structure).generics).size();
    } else if (const auto* enumeration = std::get_if<EnumId>(&named.site)) {
        count = declaring.list(declaring.enum_decl(*enumeration).generics).size();
    }
    if (count == 0) {
        return std::nullopt;
    }
    GenericSignature signature{};
    signature.symbol = nominal;
    declare_parameters(signature, *named.module, named.site, count);
    // The parameters of a struct or enum are those of an owner, also for its own members.
    signature.owner_count = static_cast<std::uint32_t>(count);
    signature.declared_owner = signature.declared;
    signature.declared = context.result.types.list({});
    return signature;
}

std::optional<GenericSignature> Signatures::made_builtin(const names::Symbol& named,
                                                         names::SymbolId declared) {
    Context& context = context_;
    TypeTable& types = context.result.types;
    if (!named.parent) {
        return std::nullopt;
    }
    const std::string_view owner = names::symbol(context.resolution, *named.parent).name;
    const auto shape = std::ranges::find(kBuiltinShapes, owner, &BuiltinShape::name);
    const auto member = names::find_builtin_member(owner, named.name);
    if (shape == kBuiltinShapes.end() || shape->arguments != 1 || !member) {
        return std::nullopt;
    }
    const TypeRef element = types.intern(
        TypeData{.kind = TypeKind::generic_param, .arguments = {}, .length = {}, .symbol = {}});
    GenericSignature signature{};
    signature.symbol = declared;
    signature.declared_owner = types.list({});
    signature.declared = types.list(std::array{element});
    signature.own = {element};
    signature.index = {0};
    // No parameter of one mentions the element, so only what is expected fixes it.
    signature.generic.assign(member->params.size(), false);
    signature.in_result = true;
    signature.result_unfixed = true;
    signature.built_in = true;
    return signature;
}

GenericSignature Signatures::made_replace(names::SymbolId declared) {
    Context& context = context_;
    TypeTable& types = context.result.types;
    const TypeRef element = types.intern(
        TypeData{.kind = TypeKind::generic_param, .arguments = {}, .length = {}, .symbol = {}});
    GenericSignature signature{};
    signature.symbol = declared;
    signature.declared_owner = types.list({});
    signature.declared = types.list(std::array{element});
    signature.own = {element};
    signature.index = {0};
    signature.built_in = true;
    signature.replaces = true;
    classify_parameters(signature, std::array{element, element}, element, false);
    return signature;
}

std::optional<GenericSignature> Signatures::made(const names::Symbol& named,
                                                 names::SymbolId declared, bool fixed) {
    Context& context = context_;
    TypeTable& types = context.result.types;
    // A case takes its payload and makes its enum, whose parameters are all that it has.
    const bool is_case = named.kind == SymbolKind::enum_case;
    std::span<const TypeRef> params;
    TypeRef result{};
    std::optional<names::SymbolId> parent;
    std::optional<names::SymbolSite> site;  // of the function, where it has generics of its own
    std::size_t count = 0;
    if (is_case) {
        parent = named.parent;
        params = payload_types(context, declared);
        result = declared_type(context, *named.parent).value_or(types.of(TypeKind::error));
    } else {
        const std::optional<WrittenFunction> function = written_function(context, named, declared);
        if (!function) {
            return std::nullopt;
        }
        site = function->site;
        count = function->count;
        const FnTypes& written = *function->types;
        parent = written.owner;
        params = written.params;
        result =
            written.throws ? result_type(types, written.result, *written.throws) : written.result;
    }
    const auto owner = parent ? of_nominal(*parent) : std::nullopt;
    if (count == 0 && !owner) {
        return std::nullopt;
    }

    GenericSignature signature{};
    signature.symbol = declared;
    signature.of_type = is_case;
    signature.declared_owner = types.list({});
    signature.declared = signature.declared_owner;
    if (owner) {
        signature.owner = owner;
        signature.owner_count = owner->get().owner_count;
        signature.declared_owner = owner->get().declared_owner;
    }
    if (site) {
        declare_parameters(signature, *named.module, *site, count);
    }
    classify_parameters(signature, params, result, fixed);
    return signature;
}

// Fills the lists, and the parameters in their sorted order, of a signature whose declaration has
// these parameters of its own, in the order declared.
void Signatures::declare_parameters(GenericSignature& signature, names::ModuleId module,
                                    names::SymbolSite site, std::size_t count) {
    Context& context = context_;
    TypeTable& types = context.result.types;
    std::vector<TypeRef> by_position;
    std::vector<std::pair<TypeRef, std::uint32_t>> declared_at;
    by_position.reserve(count);
    declared_at.reserve(count);
    for (std::uint32_t index = 0; index < count; ++index) {
        by_position.push_back(types.intern(TypeData{
            .kind = TypeKind::generic_param,
            .arguments = {},
            .length = {},
            .symbol = context.queries.declared(module, SymbolKind::generic_param, site, index)}));
        declared_at.emplace_back(by_position.back(), index);
    }
    signature.declared = types.list(by_position);
    std::ranges::sort(declared_at);
    for (const auto& [parameter, index] : declared_at) {
        signature.own.push_back(parameter);
        signature.index.push_back(index);
    }
}

void Signatures::classify_parameters(GenericSignature& signature, std::span<const TypeRef> params,
                                     TypeRef result, bool fixed) {
    // Whether a use infers the parameter: one of the owner is not where its arguments are given.
    const auto inferred = [&signature, fixed](TypeRef part) {
        return fixed ? std::ranges::binary_search(signature.own, part) : is_own(signature, part);
    };
    std::map<TypeRef, std::vector<std::uint32_t>> positions;
    std::uint32_t position = 0;
    for (const TypeRef param : params) {
        bool generic = false;
        for (const TypeRef part : mentioned(param)) {
            if (inferred(part)) {
                generic = true;
                positions[part].push_back(position);
            }
        }
        signature.generic.push_back(generic);
        ++position;
    }
    signature.wraps = !inferred(result);
    std::set<std::vector<std::uint32_t>> groups;
    for (const TypeRef part : mentioned(result)) {
        if (!inferred(part)) {
            continue;
        }
        signature.in_result = true;
        if (const auto group = positions.find(part); group != positions.end()) {
            groups.insert(group->second);
        } else {
            signature.result_unfixed = true;
        }
    }
    signature.groups.assign(groups.begin(), groups.end());
}

// The result mentions every parameter of the struct, so what is found here costs what the fields
// mention, and not the arity of the struct.
const Constructor& Signatures::constructor(names::SymbolId structure,
                                           std::span<const names::SymbolId> fields) {
    const auto [at, added] = constructors_.try_emplace(
        std::pair{structure, std::vector<names::SymbolId>(fields.begin(), fields.end())});
    Constructor& made = at->second;
    if (!added) {
        return made;
    }
    Context& context = context_;
    TypeTable& types = context.result.types;
    const auto found = of_nominal(structure);
    if (!found) {
        return made;  // not reached: only a generic struct has a literal that is inferred
    }
    const GenericSignature& nominal = found->get();
    GenericSignature& signature = made.signature;
    signature.symbol = structure;
    signature.owner = nominal;
    signature.owner_count = nominal.owner_count;
    signature.declared_owner = nominal.declared_owner;
    signature.declared = types.list({});
    signature.in_result = true;
    signature.wraps = true;
    signature.of_type = true;
    signature.variant = static_cast<std::uint32_t>(constructors_.size());
    std::map<TypeRef, std::vector<std::uint32_t>> positions;
    for (const names::SymbolId field : fields) {
        const TypeRef param = declared_type(context, field).value_or(types.of(TypeKind::error));
        bool generic = false;
        for (const TypeRef part : mentioned(param)) {
            if (is_own(signature, part)) {
                generic = true;
                positions[part].push_back(static_cast<std::uint32_t>(made.params.size()));
            }
        }
        made.params.push_back(param);
        signature.generic.push_back(generic);
    }
    signature.result_unfixed = positions.size() < signature.owner_count;
    std::set<std::vector<std::uint32_t>> groups;
    for (const auto& [parameter, group] : positions) {
        groups.insert(group);
    }
    signature.groups.assign(groups.begin(), groups.end());
    made.result = declared_type(context, structure).value_or(types.of(TypeKind::error));
    return made;
}

const std::vector<TypeRef>& Signatures::mentioned(TypeRef type) {
    const auto [at, added] = mentioned_.try_emplace(type);
    if (!added) {
        return at->second;
    }
    const Context& context = context_;
    const TypeTable& types = context.result.types;
    std::vector<TypeRef> stack{type};
    std::set<TypeRef> seen;  // a type shares its parts
    while (!stack.empty()) {
        const TypeRef part = stack.back();
        stack.pop_back();
        if (!types.mentions_generic(part) || !seen.insert(part).second) {
            continue;
        }
        const TypeData& data = types.get(part);
        if (data.kind == TypeKind::generic_param) {
            at->second.push_back(part);
        }
        const std::vector<TypeRef> arguments = types.arguments(part);
        stack.insert(stack.end(), arguments.begin(), arguments.end());
    }
    std::ranges::sort(at->second);
    return at->second;
}

}  // namespace nex::analysis::detail
