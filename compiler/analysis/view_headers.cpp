// The view rules of declarations and written types. What a type holds is found once for each type,
// and a written type is walked once, so the work is linear in the source. Every walk is iterative.
#include "analysis/view_headers.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/constraints.hpp"
#include "analysis/context.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "names/queries.hpp"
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
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::ModuleId;
using names::SymbolId;
using names::SymbolKind;

// What a type holds. A struct or an enum holds no view here: one with a view in a field or a
// payload is reported there, and not again where it is named.
struct ViewFacts {
    bool view{};        // contains a view (reference, Views stored in structs)
    bool borrowable{};  // contains borrowable storage (reference, Borrowable storage)
    bool misplaced{};   // has a view in an array, a Buffer or the error of a Result, at any depth
    bool refused{};     // has a type argument that is NX0602
};

// A view that a parameter or a receiver is, or that it holds in an Option or a Result.
struct PassedView {
    bool mut{};      // a ViewMut
    bool wrapped{};  // in an Option or a Result
};

// What is wrong with the mode of a view that is passed, or nullopt. `take` is never right, and a
// ViewMut needs `edit`, written as `edit_form`. A wrapped ViewMut has no mode that is accepted, so
// `edit` is not offered for one.
[[nodiscard]] std::optional<std::string> mode_error(PassedView passed, bool taken, bool edited,
                                                    std::string_view edit_form) {
    if (passed.mut && passed.wrapped) {
        return "holds a `ViewMut` in an `Option` or a `Result`, which cannot be passed: use a "
               "`View`";
    }
    if (passed.mut && !edited) {
        return std::format("is a `ViewMut` without `edit`: write `{}`, or use a `View`", edit_form);
    }
    if (taken) {
        return "holds a view: a view is not owned, so read it";
    }
    return std::nullopt;
}

class ViewRules {
public:
    ViewRules(Context& context, HeldByValue held_by_value)
        : context_{context}, held_by_value_{std::move(held_by_value)} {
        for (const Report& reported : context.reports) {
            reported_.emplace_back(reported.module.index, reported.at.begin);
        }
        std::ranges::sort(reported_);
    }

    void check_declarations(ModuleId module);
    // The written types that no other written type is a part of.
    void check_written_types(ModuleId module);
    void check_inferred_constants(ModuleId module);

private:
    // A signature, and the receiver that it has: the word before the fn, or nullopt for a free
    // function, and its type, or nullopt for that of an interface.
    struct Header {
        const FnSignature* signature{};
        std::optional<Receiver> receiver;
        std::optional<TypeRef> self;
    };

    [[nodiscard]] const ViewFacts& facts(TypeRef type);
    // The facts of a type from those of its type arguments, which are found.
    [[nodiscard]] ViewFacts facts_from_parts(TypeRef type, std::span<const TypeRef> parts);

    // Whether something was reported in the span before these rules looked.
    [[nodiscard]] bool is_reported(ModuleId module, Span at) const;
    [[nodiscard]] Span span_of(ModuleId module, TypeId type) const;
    [[nodiscard]] std::string spell(TypeRef type) const;
    [[nodiscard]] std::optional<TypeRef> known_type(ModuleId module, TypeId type) const;

    // What the written type holds, for the rules of its place. A view that is misplaced in it is
    // reported, and then, or where it is wrong already, there is no answer.
    [[nodiscard]] std::optional<ViewFacts> judge(ModuleId module, TypeId type, Placement placement);
    void report_misplaced(ModuleId module, TypeId type, Placement placement);

    void check_struct(ModuleId module, StructId id);
    void check_enum(ModuleId module, EnumId id);
    void check_impl(ModuleId module, ImplId id);
    void check_signature(ModuleId module, const Header& header);
    // What the view, or the Option or Result of one, is; nullopt for any other type.
    [[nodiscard]] std::optional<PassedView> passed_view(TypeRef type) const;
    // False where the receiver, or the parameter, is wrong.
    [[nodiscard]] bool check_receiver(ModuleId module, const Header& header);
    [[nodiscard]] bool check_param(ModuleId module, const Param& param);
    // A result with a ViewMut: rule 4 of the origins.
    void check_origin(ModuleId module, const Header& header, TypeId result);
    [[nodiscard]] EligibleOrigins eligible_origins(ModuleId module, const Header& header);

    std::reference_wrapper<Context> context_;
    HeldByValue held_by_value_;
    std::map<TypeRef, ViewFacts> facts_;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> reported_;  // module and begin, sorted
};

// ----- What a type holds -----

const ViewFacts& ViewRules::facts(TypeRef type) {
    const TypeTable& types = context_.get().result.types;
    std::vector<TypeRef> work{type};
    while (!work.empty()) {
        const TypeRef next = work.back();
        if (facts_.contains(next)) {
            work.pop_back();
            continue;
        }
        const std::vector<TypeRef> parts = types.arguments(next);
        const std::size_t before = work.size();
        std::ranges::copy_if(parts, std::back_inserter(work),
                             [this](TypeRef part) { return !facts_.contains(part); });
        if (work.size() == before) {
            facts_.emplace(next, facts_from_parts(next, parts));
            work.pop_back();
        }
    }
    return facts_.at(type);
}

ViewFacts ViewRules::facts_from_parts(TypeRef type, std::span<const TypeRef> parts) {
    Context& context = context_;
    const TypeData& data = context.result.types.get(type);
    ViewFacts found;
    ViewFacts all;  // of the parts together
    for (const TypeRef part : parts) {
        const ViewFacts& held = facts_.at(part);
        found.misplaced = found.misplaced || held.misplaced;
        found.refused = found.refused || held.refused;
        all.view = all.view || held.view;
        all.borrowable = all.borrowable || held.borrowable;
    }
    switch (data.kind) {
        case TypeKind::view:
        case TypeKind::view_mut:
        case TypeKind::str:
            found.view = true;
            found.borrowable = true;
            break;
        case TypeKind::string:
            found.borrowable = true;
            break;
        case TypeKind::array:
        case TypeKind::buffer:
            found.view = all.view;
            found.borrowable = true;
            found.misplaced = found.misplaced || all.view;
            break;
        case TypeKind::option:
        case TypeKind::result:
            found.view = all.view;
            found.borrowable = all.borrowable;
            found.misplaced =
                found.misplaced || (data.kind == TypeKind::result && facts_.at(parts.back()).view);
            break;
        case TypeKind::structure:
        case TypeKind::enumeration: {
            if (!data.symbol) {
                break;
            }
            const SymbolId symbol = *data.symbol;
            found.refused = found.refused || view_bearing(context, data.arguments);
            found.borrowable = context.declared.borrowable_holders.contains(symbol);
            for (std::size_t at = 0; at < parts.size() && !found.borrowable; ++at) {
                found.borrowable = facts_.at(parts[at]).borrowable && held_by_value_(symbol, at);
            }
            break;
        }
        default:
            break;
    }
    return found;
}

// ----- Written types -----

bool ViewRules::is_reported(ModuleId module, Span at) const {
    const auto first = std::ranges::lower_bound(reported_, std::pair{module.index, at.begin});
    return first != reported_.end() && *first < std::pair{module.index, at.end};
}

Span ViewRules::span_of(ModuleId module, TypeId type) const {
    const SyntaxTree& syntax = tree(context_, module);
    return syntax.span(syntax.type(type).span);
}

std::string ViewRules::spell(TypeRef type) const {
    const Context& context = context_;
    return context.result.types.spell(type, context.resolution);
}

std::optional<TypeRef> ViewRules::known_type(ModuleId module, TypeId type) const {
    const Context& context = context_;
    const std::optional<TypeRef> typed = context.declared.written[module.index][type.index];
    if (!typed || context.result.types.has_error(*typed) ||
        context.result.types.has_handed_off(*typed)) {
        return std::nullopt;
    }
    return typed;
}

std::optional<ViewFacts> ViewRules::judge(ModuleId module, TypeId type, Placement placement) {
    const std::optional<TypeRef> typed = known_type(module, type);
    if (!typed || is_reported(module, span_of(module, type))) {
        return std::nullopt;
    }
    const ViewFacts found = facts(*typed);
    if (found.refused) {
        return std::nullopt;
    }
    if (found.misplaced) {
        report_misplaced(module, type, placement);
        return std::nullopt;
    }
    return found;
}

// Reports each part that has a view in the wrong place itself, and not what holds such a part. An
// alias is judged where its target is written.
void ViewRules::report_misplaced(ModuleId module, TypeId type, Placement placement) {
    Context& context = context_;
    const TypeTable& types = context.result.types;
    const SyntaxTree& syntax = tree(context, module);
    std::vector<TypeId> work{type};
    while (!work.empty()) {
        const TypeId part = work.back();
        work.pop_back();
        const auto& written = syntax.type(part).data;
        if (const auto* array = std::get_if<ArrayType>(&written)) {
            work.push_back(array->element);
        } else if (const auto* named = std::get_if<NamedType>(&written)) {
            const std::optional<SymbolId> symbol = context.queries.written_type(module, part);
            if (symbol &&
                names::symbol(context.resolution, *symbol).kind == SymbolKind::type_alias) {
                continue;
            }
            std::ranges::copy(syntax.list(named->type_args), std::back_inserter(work));
        }
        const std::optional<TypeRef> typed = known_type(module, part);
        if (!typed) {
            continue;
        }
        const TypeKind kind = types.get(*typed).kind;
        const bool is_result = kind == TypeKind::result;
        if (!is_result && kind != TypeKind::array && kind != TypeKind::buffer) {
            continue;
        }
        const TypeRef held = types.argument(*typed, is_result ? 1 : 0);
        const ViewFacts& found = facts(held);
        if (found.view && !found.misplaced) {
            report(context, module, kHeldView, span_of(module, part),
                   std::format("`{}` holds a view, which {} cannot", spell(held),
                               is_result ? "the error type of a `Result`"
                                         : "an element of an array or a `Buffer`"),
                   placement);
        }
    }
}

// ----- Declarations -----

void ViewRules::check_declarations(ModuleId module) {
    const SyntaxTree& syntax = tree(context_, module);
    for (const DeclId item : syntax.items()) {
        const auto& data = syntax.decl(syntax.declaration_of(item)).data;
        if (const auto* fn = std::get_if<FnId>(&data)) {
            check_signature(module, Header{.signature = &syntax.fn(*fn).signature,
                                           .receiver = std::nullopt,
                                           .self = std::nullopt});
        } else if (const auto* structure = std::get_if<StructId>(&data)) {
            check_struct(module, *structure);
        } else if (const auto* enumeration = std::get_if<EnumId>(&data)) {
            check_enum(module, *enumeration);
        } else if (const auto* interface = std::get_if<InterfaceId>(&data)) {
            for (const SigId sig : syntax.list(syntax.interface_decl(*interface).sigs)) {
                const MethodSig& method = syntax.sig(sig).data;
                check_signature(module, Header{.signature = &method.signature,
                                               .receiver = method.receiver,
                                               .self = std::nullopt});
            }
        } else if (const auto* impl = std::get_if<ImplId>(&data)) {
            check_impl(module, *impl);
        } else if (const auto* alias = std::get_if<TypeAlias>(&data)) {
            (void)judge(module, alias->type, Placement::signature);
        }
    }
}

void ViewRules::check_struct(ModuleId module, StructId id) {
    Context& context = context_;
    const SyntaxTree& syntax = tree(context, module);
    const StructDecl& declaration = syntax.struct_decl(id);
    const std::optional<SymbolId> symbol =
        context.queries.declared(module, SymbolKind::struct_type, id);
    const std::optional<TypeRef> self =
        symbol ? context.declared.symbols[symbol->index] : std::nullopt;
    for (const MemberId member : syntax.list(declaration.members)) {
        const MemberData& data = syntax.member(member).data;
        if (const auto* method = std::get_if<MethodDecl>(&data)) {
            if (self) {
                check_signature(module, Header{.signature = &syntax.fn(method->fn).signature,
                                               .receiver = method->receiver,
                                               .self = self});
            }
            continue;
        }
        const auto* field = std::get_if<Field>(&data);
        if (field == nullptr) {
            continue;
        }
        const std::optional<ViewFacts> found = judge(module, field->type, Placement::signature);
        if (!found) {
            continue;
        }
        if (found->view) {
            const Span at = syntax.span(field->name);
            report(
                context, module, kHeldView, at,
                std::format("the field `{}` holds a view, which a struct cannot: pass the view, or "
                            "store the owner",
                            spelling(context, at)),
                Placement::signature);
        }
    }
}

void ViewRules::check_enum(ModuleId module, EnumId id) {
    const SyntaxTree& syntax = tree(context_, module);
    for (const EnumCase enum_case : syntax.list(syntax.enum_decl(id).cases)) {
        for (const TypeId payload : syntax.list(enum_case.payload)) {
            const std::optional<ViewFacts> found = judge(module, payload, Placement::signature);
            if (found && found->view) {
                report(context_, module, kHeldView, span_of(module, payload),
                       std::format("the payload of `{}` holds a view, which an enum cannot",
                                   spelling(context_, enum_case.name)),
                       Placement::signature);
            }
        }
    }
}

void ViewRules::check_impl(ModuleId module, ImplId id) {
    const SyntaxTree& syntax = tree(context_, module);
    const ImplDecl& declaration = syntax.impl_decl(id);
    if (!judge(module, declaration.type, Placement::signature)) {
        return;
    }
    const std::optional<TypeRef> self = known_type(module, declaration.type);
    for (const MemberId member : syntax.list(declaration.methods)) {
        if (const auto* method = std::get_if<MethodDecl>(&syntax.member(member).data)) {
            check_signature(module, Header{.signature = &syntax.fn(method->fn).signature,
                                           .receiver = method->receiver,
                                           .self = self});
        }
    }
}

// ----- Signatures -----

void ViewRules::check_signature(ModuleId module, const Header& header) {
    Context& context = context_;
    const SyntaxTree& syntax = tree(context, module);
    const FnSignature& signature = *header.signature;
    // Each part is judged, and what is wrong in one of them is all that is said of the signature.
    bool sound = check_receiver(module, header);
    for (const Param param : syntax.list(signature.params)) {
        sound = check_param(module, param) && sound;
    }
    if (signature.result) {
        const std::optional<ViewFacts> found =
            judge(module, *signature.result, Placement::signature);
        sound = sound && found;
    }
    if (signature.throws) {
        const std::optional<ViewFacts> found =
            judge(module, *signature.throws, Placement::signature);
        sound = sound && found && !found->view;
        if (found && found->view) {
            report(context, module, kHeldView, span_of(module, *signature.throws),
                   "the error type of `throws` holds a view", Placement::signature);
        }
    }
    if (sound && signature.result) {
        check_origin(module, header, *signature.result);
    }
}

std::optional<PassedView> ViewRules::passed_view(TypeRef type) const {
    const TypeTable& types = context_.get().result.types;
    PassedView passed;
    TypeKind kind = types.get(type).kind;
    while (kind == TypeKind::option || kind == TypeKind::result) {
        passed.wrapped = true;
        type = types.argument(type, 0);
        kind = types.get(type).kind;
    }
    if (kind != TypeKind::view && kind != TypeKind::view_mut && kind != TypeKind::str) {
        return std::nullopt;
    }
    passed.mut = kind == TypeKind::view_mut;
    return passed;
}

bool ViewRules::check_receiver(ModuleId module, const Header& header) {
    if (!header.receiver || !header.self || *header.receiver == Receiver::static_fn) {
        return true;
    }
    Context& context = context_;
    const Span name = tree(context, module).span(header.signature->name);
    const ViewFacts found = facts(*header.self);
    // Before the rule of `edit`, so that a wrapped ViewMut has one message in every mode.
    if (const std::optional<PassedView> passed = passed_view(*header.self)) {
        const std::string_view method = spelling(context, name);
        const std::optional<std::string> wrong =
            mode_error(*passed, *header.receiver == Receiver::take,
                       *header.receiver == Receiver::edit, std::format("edit fn {}", method));
        if (wrong) {
            report(context, module, kHeldView, name,
                   std::format("the receiver of `{}` {}", method, *wrong), Placement::signature);
            return false;
        }
    }
    if (*header.receiver == Receiver::edit && found.view &&
        context.result.types.get(*header.self).kind != TypeKind::view_mut) {
        report(context, module, kHeldView, name,
               std::format("the `edit` receiver of `{}` holds a view", spelling(context, name)),
               Placement::signature);
        return false;
    }
    return true;
}

bool ViewRules::check_param(ModuleId module, const Param& param) {
    Context& context = context_;
    const std::optional<ViewFacts> found = judge(module, param.type, Placement::signature);
    if (!found) {
        return false;
    }
    const std::optional<TypeRef> type = known_type(module, param.type);
    // Before the rule of `edit`, so that a wrapped ViewMut has one message in every mode.
    if (const std::optional<PassedView> passed = type ? passed_view(*type) : std::nullopt) {
        const std::string_view name = spelling(context, param.name);
        const std::optional<std::string> wrong =
            mode_error(*passed, param.mode == AccessMode::take, param.mode == AccessMode::edit,
                       std::format("edit {}", name));
        if (wrong) {
            report(context, module, kHeldView, param.name,
                   std::format("the parameter `{}` {}", name, *wrong), Placement::signature);
            return false;
        }
    }
    if (param.mode == AccessMode::edit && found->view && type &&
        context.result.types.get(*type).kind != TypeKind::view_mut) {
        report(context, module, kHeldView, param.name,
               std::format("the `edit` parameter `{}` holds a view: read it, or use a `ViewMut`",
                           spelling(context, param.name)),
               Placement::signature);
        return false;
    }
    return true;
}

EligibleOrigins ViewRules::eligible_origins(ModuleId module, const Header& header) {
    EligibleOrigins eligible;
    for (const Param param : tree(context_, module).list(header.signature->params)) {
        const std::optional<TypeRef> type = known_type(module, param.type);
        eligible.parameters.push_back(param.mode != AccessMode::take && type &&
                                      facts(*type).borrowable);
    }
    // The receiver of an interface method is always eligible (ADR 0017).
    eligible.self = header.receiver && *header.receiver != Receiver::take &&
                    *header.receiver != Receiver::static_fn &&
                    (!header.self || facts(*header.self).borrowable);
    return eligible;
}

void ViewRules::check_origin(ModuleId module, const Header& header, TypeId result) {
    Context& context = context_;
    const TypeTable& types = context.result.types;
    std::optional<TypeRef> success = known_type(module, result);
    while (success && (types.get(*success).kind == TypeKind::option ||
                       types.get(*success).kind == TypeKind::result)) {
        success = types.argument(*success, 0);
    }
    if (!success || types.get(*success).kind != TypeKind::view_mut) {
        return;
    }
    const SyntaxTree& syntax = tree(context, module);
    const auto params = syntax.list(header.signature->params);
    const std::optional<Origin> origin =
        effective_origin(context, module, *header.signature, eligible_origins(module, header));
    const bool edited =
        origin && (origin->self ? header.receiver == Receiver::edit
                                : params[origin->parameter].mode == AccessMode::edit);
    if (edited) {
        return;
    }
    std::string message{"a `ViewMut` result needs one `edit` parameter or receiver as its origin"};
    if (origin) {
        message =
            std::format("a `ViewMut` result needs an `edit` origin, and `{}` is read",
                        origin->self ? "self" : spelling(context, params[origin->parameter].name));
    }
    const Span name = syntax.span(header.signature->name);
    const std::uint32_t before =
        params.empty() ? name.end : span_of(module, params.back().type).end;
    const Span gap{.file = name.file, .begin = before, .end = span_of(module, result).begin};
    report(context, module, kReturnedOrigin, token_in(context, gap, TokenKind::arrow),
           std::move(message), Placement::signature);
}

// ----- Bodies and constants -----

void ViewRules::check_written_types(ModuleId module) {
    const SyntaxTree& syntax = tree(context_, module);
    std::vector<bool> is_part(syntax.type_count());
    for (std::uint32_t index = 0; index < syntax.type_count(); ++index) {
        const auto& data = syntax.type(TypeId{.index = index}).data;
        if (const auto* array = std::get_if<ArrayType>(&data)) {
            is_part[array->element.index] = true;
        } else if (const auto* named = std::get_if<NamedType>(&data)) {
            for (const TypeId argument : syntax.list(named->type_args)) {
                is_part[argument.index] = true;
            }
        }
    }
    for (std::uint32_t index = 0; index < syntax.type_count(); ++index) {
        if (!is_part[index]) {
            (void)judge(module, TypeId{.index = index}, Placement::other);
        }
    }
}

void ViewRules::check_inferred_constants(ModuleId module) {
    Context& context = context_;
    const SyntaxTree& syntax = tree(context, module);
    const auto check = [&](std::optional<SymbolId> symbol, ExprId init) {
        const std::optional<TypeRef> type =
            symbol ? context.declared.symbols[symbol->index] : std::nullopt;
        const Span at = syntax.span(syntax.expr(init).span);
        if (!type || context.result.types.has_error(*type) || is_reported(module, at)) {
            return;
        }
        const ViewFacts found = facts(*type);
        if (found.misplaced && !found.refused) {
            report(
                context, module, kHeldView, at,
                std::format("a constant cannot be `{}`, whose elements hold views", spell(*type)));
        }
    };
    for (const DeclId item : syntax.items()) {
        const DeclId id = syntax.declaration_of(item);
        const auto* constant = std::get_if<ConstDecl>(&syntax.decl(id).data);
        if (constant != nullptr && !constant->type) {
            check(context.queries.declared(module, SymbolKind::constant, id), constant->init);
        }
    }
    for (std::uint32_t index = 0; index < syntax.stmt_count(); ++index) {
        const StmtId id{.index = index};
        const auto* constant = std::get_if<ConstStmt>(&syntax.stmt(id).data);
        if (constant != nullptr && !constant->type) {
            check(context.queries.declared(module, SymbolKind::local, id), constant->init);
        }
    }
}

}  // namespace

std::optional<Origin> effective_origin(const Context& context, ModuleId module,
                                       const FnSignature& signature,
                                       const EligibleOrigins& eligible) {
    const SyntaxTree& syntax = tree(context, module);
    const auto params = syntax.list(signature.params);
    const auto count = static_cast<std::uint32_t>(params.size());
    if (signature.from) {
        if (signature.from->self) {
            return eligible.self ? std::optional{Origin{.parameter = 0, .self = true}}
                                 : std::nullopt;
        }
        const std::string_view named = spelling(context, syntax.span(signature.from->name));
        for (std::uint32_t index = 0; index < count; ++index) {
            if (eligible.parameters[index] && spelling(context, params[index].name) == named) {
                return Origin{.parameter = index, .self = false};
            }
        }
        return std::nullopt;
    }
    if (std::ranges::count(eligible.parameters, true) + (eligible.self ? 1 : 0) != 1) {
        return std::nullopt;
    }
    if (eligible.self) {
        return Origin{.parameter = 0, .self = true};
    }
    const auto only = std::ranges::find(eligible.parameters, true);
    return Origin{.parameter = static_cast<std::uint32_t>(only - eligible.parameters.begin()),
                  .self = false};
}

void check_view_headers(Context& context, const HeldByValue& held_by_value) {
    ViewRules rules{context, held_by_value};
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        rules.check_declarations(ModuleId{.index = index});
    }
}

void check_written_views(Context& context) {
    // No rule of a body asks what is borrowable, so no type argument is followed.
    ViewRules rules{context, [](SymbolId, std::size_t) { return false; }};
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        rules.check_written_types(ModuleId{.index = index});
        rules.check_inferred_constants(ModuleId{.index = index});
    }
}

}  // namespace nex::analysis::detail
