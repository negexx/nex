#include "analysis/flow/modes.hpp"

#include "analysis/analysis.hpp"
#include "analysis/context.hpp"
#include "frontend/syntax.hpp"
#include "names/builtins.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::flow::detail {
namespace {

// The value of a type, found once for each type. leaf gives the value of a type that is decided by
// itself, and none where its arguments decide it: join over them, from empty. Iterative.
template <class Value, class Leaf, class Join>
[[nodiscard]] Value from_parts(const TypeTable& types, std::map<TypeRef, Value>& known,
                               TypeRef type, Value empty, Leaf leaf, Join join) {
    // Most types are asked for again and again, and then nothing has to wait.
    if (const auto found = known.find(type); found != known.end()) {
        return found->second;
    }
    std::vector<TypeRef> waiting{type};
    while (!waiting.empty()) {
        const TypeRef at = waiting.back();
        if (known.contains(at)) {
            waiting.pop_back();
            continue;
        }
        std::optional<Value> found = leaf(types.get(at));
        if (!found) {
            Value all = empty;
            bool waits = false;
            for (std::size_t index = 0; index < types.arity(at); ++index) {
                const TypeRef part = types.argument(at, index);
                if (const auto of_part = known.find(part); of_part != known.end()) {
                    all = join(all, of_part->second);
                } else {
                    waiting.push_back(part);
                    waits = true;
                }
            }
            if (waits) {
                continue;
            }
            found = all;
        }
        known.emplace(at, *found);
        waiting.pop_back();
    }
    return known.at(type);
}

// A part that is not Copy decides, then a part that is not known.
[[nodiscard]] constexpr Copyness both(Copyness left, Copyness right) noexcept {
    if (left == Copyness::no || right == Copyness::no) {
        return Copyness::no;
    }
    return left == Copyness::open || right == Copyness::open ? Copyness::open : Copyness::yes;
}

// The list of the generic parameters that a declaration writes.
[[nodiscard]] GenericListId generics_at(const SyntaxTree& tree,
                                        const names::SymbolSite& site) noexcept {
    if (const auto* fn = std::get_if<FnId>(&site)) {
        return tree.fn(*fn).signature.generics;
    }
    if (const auto* structure = std::get_if<StructId>(&site)) {
        return tree.struct_decl(*structure).generics;
    }
    if (const auto* enumeration = std::get_if<EnumId>(&site)) {
        return tree.enum_decl(*enumeration).generics;
    }
    if (const auto* signature = std::get_if<SigId>(&site)) {
        return tree.sig(*signature).data.signature.generics;
    }
    return {};
}

[[nodiscard]] constexpr ParamMode param_mode(AccessMode written) noexcept {
    switch (written) {
        case AccessMode::implicit_read:
        case AccessMode::read:
            return ParamMode::read;
        case AccessMode::edit:
            return ParamMode::edit;
        case AccessMode::take:
            return ParamMode::take;
    }
    std::unreachable();
}

// A method with no word reads its receiver, and a static one has none.
[[nodiscard]] constexpr std::optional<ParamMode> receiver_mode(Receiver written) noexcept {
    switch (written) {
        case Receiver::none:
        case Receiver::read:
            return ParamMode::read;
        case Receiver::edit:
            return ParamMode::edit;
        case Receiver::take:
            return ParamMode::take;
        case Receiver::static_fn:
            return std::nullopt;
    }
    std::unreachable();
}

[[nodiscard]] std::vector<ParamMode> param_modes(const SyntaxTree& tree, ParamListId params) {
    return tree.list(params) |
           std::views::transform([](const Param& written) { return param_mode(written.mode); }) |
           std::ranges::to<std::vector>();
}

// Of a method of a built-in type, both by name; none for a field and for what the table does not
// name.
[[nodiscard]] std::optional<CallModes> builtin_modes(std::string_view owner,
                                                     std::string_view name) {
    const std::optional<names::BuiltinMember> member = names::find_builtin_member(owner, name);
    if (!member || !member->method) {
        return std::nullopt;
    }
    const std::optional<ParamMode> receiver = receiver_mode(member->receiver);
    return CallModes{.receiver = receiver,
                     .params = builtin_params(owner, name, member->modes),
                     .origin = receiver ? std::optional{Origin{.self = true}} : std::nullopt};
}

// Of a built-in function, by name: the table lists modes only where they are not one read.
[[nodiscard]] CallModes function_modes(std::string_view name) {
    const auto found =
        std::ranges::find(names::builtin_functions(), name, &names::BuiltinFunction::name);
    if (found == names::builtin_functions().end() || found->modes.empty()) {
        return CallModes{.receiver = std::nullopt, .params = {ParamMode::read}};
    }
    return CallModes{.receiver = std::nullopt,
                     .params = found->modes | std::views::transform(param_mode) |
                               std::ranges::to<std::vector>()};
}

}  // namespace

std::vector<ParamMode> builtin_params(std::string_view owner, std::string_view name,
                                      std::span<const AccessMode> listed) {
    std::vector<ParamMode> params =
        listed | std::views::transform(param_mode) | std::ranges::to<std::vector>();
    // The table lists no parameter of expect.equal, which is checked by a rule of its own. The
    // signature that the reference describes marks neither of the two, so both are read.
    if (params.empty() && owner == "expect" && name == "equal") {
        params = {ParamMode::read, ParamMode::read};
    }
    return params;
}

std::string_view builtin_type_name(TypeKind kind) noexcept {
    if (kind == TypeKind::array) {
        return "[T; n]";
    }
    const auto found = std::ranges::find(analysis::detail::kBuiltinShapes, kind,
                                         &analysis::detail::BuiltinShape::kind);
    return found == analysis::detail::kBuiltinShapes.end() ? std::string_view{} : found->name;
}

Modes::Modes(const SourceMap& /*map*/, const names::Package& package,
             const names::Resolution& resolution, const Analysis& analysis)
    : package_{package}, resolution_{resolution}, types_{analysis.types},
      origins_{analysis.origins} {}

Copyness Modes::copyness(TypeRef type) {
    const auto leaf = [this](const TypeData& data) -> std::optional<Copyness> {
        using enum TypeKind;
        switch (data.kind) {
            case option:
            case result:
                return std::nullopt;
            case view_mut:
            case array:
            case vec:
            case string:
            case file:
            case structure:  // no struct is Copy until @derive(Copy) exists
                return Copyness::no;
            case enumeration:
                return data.symbol && payload_free(*data.symbol) ? Copyness::yes : Copyness::no;
            case generic_param:
                return data.symbol && declared_copy(*data.symbol) ? Copyness::yes : Copyness::no;
            case error:
            case handed_off:
                return Copyness::open;
            default:
                return Copyness::yes;  // the scalars, void, str, View, the error types, untyped
        }
    };
    return from_parts(types_.get(), copy_, type, Copyness::yes, leaf, both);
}

bool Modes::holds_view(TypeRef type) {
    const auto leaf = [](const TypeData& data) -> std::optional<bool> {
        using enum TypeKind;
        switch (data.kind) {
            case view:
            case view_mut:
            case str:
                return true;
            default:
                return std::nullopt;  // its arguments decide, and one with none holds no view
        }
    };
    return from_parts(types_.get(), view_, type, false, leaf,
                      [](bool left, bool right) { return left || right; });
}

std::optional<CallModes> Modes::call_modes(const Target& target, std::string_view owner) const {
    if (target.kind == TargetKind::builtin_function) {
        return function_modes(names::symbol(resolution_.get(), *target.symbol).name);
    }
    if (target.kind == TargetKind::builtin_member) {
        return builtin_modes(owner, target.builtin_member);
    }
    if ((target.kind != TargetKind::function && target.kind != TargetKind::method) ||
        !target.symbol) {
        return std::nullopt;
    }
    const names::Symbol& callee = names::symbol(resolution_.get(), *target.symbol);
    if (!callee.module) {
        return std::nullopt;
    }
    const SyntaxTree& tree = package_.get().modules[callee.module->index].tree;
    if (const auto* fn = std::get_if<FnId>(&callee.site)) {
        return CallModes{.receiver = std::nullopt,
                         .params = param_modes(tree, tree.fn(*fn).signature.params),
                         .origin = origin_of(*target.symbol)};
    }
    if (const auto* signature = std::get_if<SigId>(&callee.site)) {
        const auto& declared = tree.sig(*signature).data;
        return CallModes{.receiver = receiver_mode(declared.receiver),
                         .params = param_modes(tree, declared.signature.params),
                         .origin = origin_of(*target.symbol)};
    }
    if (const auto* member = std::get_if<MemberId>(&callee.site)) {
        if (const auto* method = std::get_if<MethodDecl>(&tree.member(*member).data)) {
            return CallModes{.receiver = receiver_mode(method->receiver),
                             .params = param_modes(tree, tree.fn(method->fn).signature.params),
                             .origin = origin_of(*target.symbol)};
        }
    }
    return std::nullopt;
}

std::optional<Origin> Modes::origin_of(names::SymbolId callee) const {
    const auto found = origins_.get().find(callee);
    return found == origins_.get().end() ? std::nullopt : std::optional{found->second};
}

bool Modes::payload_free(names::SymbolId enumeration) {
    const auto [found, added] = payload_free_.try_emplace(enumeration, false);
    if (added) {
        const names::Symbol& named = names::symbol(resolution_.get(), enumeration);
        const auto* declared = std::get_if<EnumId>(&named.site);
        if (named.module && declared != nullptr) {
            const SyntaxTree& tree = package_.get().modules[named.module->index].tree;
            found->second = std::ranges::all_of(tree.list(tree.enum_decl(*declared).cases),
                                                [&tree](const EnumCase& enum_case) {
                                                    return tree.list(enum_case.payload).empty();
                                                });
        }
    }
    return found->second;
}

bool Modes::declared_copy(names::SymbolId parameter) const {
    const names::Symbol& named = names::symbol(resolution_.get(), parameter);
    if (!named.module) {
        return false;
    }
    const std::uint32_t module = named.module->index;
    const SyntaxTree& tree = package_.get().modules[module].tree;
    const GenericParam written = tree.list(generics_at(tree, named.site))[named.index];
    return std::ranges::any_of(tree.list(written.constraints), [&](const Path& constraint) {
        const Span last = tree.list(constraint.segments).back();
        const std::optional<names::NameUse> use =
            names::use_at(resolution_.get().modules[module], last.begin);
        if (!use) {
            return false;
        }
        const auto* resolved = std::get_if<names::Resolved>(&use->outcome);
        if (resolved == nullptr) {
            return false;
        }
        const names::Symbol& constrained = names::symbol(resolution_.get(), resolved->symbol);
        return constrained.kind == names::SymbolKind::constraint && constrained.name == "Copy";
    });
}

}  // namespace nex::analysis::flow::detail
