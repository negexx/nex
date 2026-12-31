// The view rules of declarations and written types. What a type holds is found once for each type,
// and a written type is walked once, so the work is linear in the source. Every walk is iterative.
#include "analysis/view_headers.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/constraints.hpp"
#include "analysis/context.hpp"
#include "analysis/storage.hpp"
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
#include <optional>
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
    bool view{};       // contains a view (reference, Views stored in structs)
    bool misplaced{};  // has a view in an array, a Vec or the error of a Result, at any depth
    bool refused{};    // has a type argument that is NX0602
    bool reported{};   // has a struct or an enum with a view in it, at any depth
    // Holds an owner: a Vec, a String or an Allocator, or a struct, an enum, an array, an Option
    // or a Result with one of them in it (ADR 0050, row 9). A File is none.
    bool owner{};
    // All of the above has been found: the entry of a type in the memo. A flag, and not an
    // optional around the struct, as tidy cannot follow the checks of an optional in a vector.
    bool found{};
};

// A view that a parameter or a receiver is, or that it holds in an Option or a Result.
struct PassedView {
    bool mut{};      // a ViewMut
    bool wrapped{};  // in an Option or a Result
};

// The parameters of a signature, in the order written, that a returned view may be borrowed from,
// and whether the receiver is one of them.
struct Lenders {
    std::vector<bool> parameters;
    bool self{};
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
    explicit ViewRules(Context& context) : context_{context}, storage_{context.result} {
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
    // A signature with its symbol, and the receiver that it has: the word before the fn, or nullopt
    // for a free function, and its type, or nullopt for that of an interface.
    struct Header {
        std::optional<SymbolId> symbol;
        const FnSignature* signature{};
        std::optional<Receiver> receiver;
        std::optional<TypeRef> self;
    };

    // Nothing is allocated for a type that was asked about before.
    [[nodiscard]] ViewFacts facts(TypeRef type);
    [[nodiscard]] bool is_known(TypeRef type) const noexcept;
    // Finds the facts of the type and of each part of it that has none.
    void find_facts(TypeRef type);
    // The facts of a type from those of its type arguments, which are found.
    [[nodiscard]] ViewFacts facts_from_parts(TypeRef type);
    // Whether a struct or an enum holds an owner, in a member or in an argument that it holds by
    // value. The facts of the arguments are found.
    [[nodiscard]] bool nominal_owner(TypeRef type, names::SymbolId declaration) const;

    // Whether something was reported in the span before these rules looked.
    [[nodiscard]] bool is_reported(ModuleId module, Span at) const;
    [[nodiscard]] Span span_of(ModuleId module, TypeId type) const;
    [[nodiscard]] std::string spell(TypeRef type) const;
    [[nodiscard]] std::optional<TypeRef> known_type(ModuleId module, TypeId type) const;

    // What the written type holds, for the rules of its place. A view that is misplaced in it is
    // reported, and then, or where it is wrong already, there is no answer.
    [[nodiscard]] std::optional<ViewFacts> judge(ModuleId module, TypeId type, Placement placement);
    void report_misplaced(ModuleId module, TypeId type, Placement placement);

    // The symbol of a function or a method with a body.
    [[nodiscard]] std::optional<SymbolId> symbol_of(ModuleId module, FnId fn) const;
    void check_struct(ModuleId module, StructId id);
    void check_enum(ModuleId module, EnumId id);
    void check_method(ModuleId module, const MethodDecl& method, std::optional<TypeRef> self);
    void check_impl(ModuleId module, ImplId id);
    void check_signature(ModuleId module, const Header& header);
    // What the view, or the Option or Result of one, is; nullopt for any other type.
    [[nodiscard]] std::optional<PassedView> passed_view(TypeRef type) const;
    // False where the receiver, or the parameter, is wrong.
    [[nodiscard]] bool check_receiver(ModuleId module, const Header& header);
    [[nodiscard]] bool check_param(ModuleId module, const Param& param);
    // The rules of the origins (reference, Origin of a returned view), for a signature that is
    // right but for them. Records the origin, where there is one.
    void report_several_origins(ModuleId module, const Header& header, TypeId result,
                                const std::vector<Origin>& origins);
    void record_static(SymbolId symbol);
    void check_origin(ModuleId module, const Header& header, TypeId result);
    // Where the result holds no view.
    void check_unviewed_origin(ModuleId module, const Header& header, TypeId result,
                               const ViewFacts& held);
    // The rules of a result that holds an owner and no view (ADR 0050, rows 6 to 8). They record
    // nothing: what `from` says there is not read by callers.
    void check_owner_origin(ModuleId module, const Header& header, TypeId result);
    // Whether `from` may describe an owner: `self`, or a parameter that is or holds an allocator,
    // an owner or a type parameter.
    [[nodiscard]] bool may_provide(ModuleId module, const Header& header, const FromClause& from);
    // Without `from`, two or more `Allocator` parameters leave it open which one the result is
    // from.
    void check_one_allocator(ModuleId module, const Header& header, TypeId result);
    // What `from` may name: what is not taken and may lend, so also what holds a type parameter by
    // value.
    [[nodiscard]] Lenders nameable(ModuleId module, const Header& header);
    // Every origin that the signature may have without `from`: the receiver, if it contains
    // borrowable storage, and the parameters that visibly hold data. A type parameter is no reason
    // to infer one.
    [[nodiscard]] std::vector<Origin> inferable(ModuleId module, const Header& header);
    // The one that `from` names. nullopt where it may not name that.
    // The origin that `from` names, or a report where it names none that can be borrowed from.
    [[nodiscard]] std::optional<Origin> written_origin(ModuleId module, const Header& header,
                                                       TypeId result, const FromClause& from);
    [[nodiscard]] std::string_view name_of(ModuleId module, const Header& header,
                                           Origin origin) const;
    // What is wrong with the origin of a ViewMut, or nullopt.
    [[nodiscard]] std::optional<std::string> view_mut_error(ModuleId module, const Header& header,
                                                            std::optional<Origin> origin) const;
    void report_origin(ModuleId module, const Header& header, TypeId result, std::string message);

    std::reference_wrapper<Context> context_;
    StorageFacts storage_;
    std::vector<ViewFacts> facts_;                                   // by TypeRef.index
    std::vector<std::pair<std::uint32_t, std::uint32_t>> reported_;  // module and begin, sorted
};

// ----- What a type holds -----

ViewFacts ViewRules::facts(TypeRef type) {
    if (!is_known(type)) {
        find_facts(type);
    }
    return facts_[type.index];
}

bool ViewRules::is_known(TypeRef type) const noexcept {
    return type.index < facts_.size() && facts_[type.index].found;
}

void ViewRules::find_facts(TypeRef type) {
    const TypeTable& types = context_.get().result.types;
    facts_.resize(types.size());  // every part of the type is below it
    std::vector<TypeRef> work{type};
    while (!work.empty()) {
        const TypeRef next = work.back();
        if (is_known(next)) {
            work.pop_back();
            continue;
        }
        const std::size_t before = work.size();
        const std::size_t arity = types.arity(next);
        for (std::size_t at = 0; at < arity; ++at) {
            if (const TypeRef part = types.argument(next, at); !is_known(part)) {
                work.push_back(part);
            }
        }
        if (work.size() == before) {
            facts_[next.index] = facts_from_parts(next);
            work.pop_back();
        }
    }
}

ViewFacts ViewRules::facts_from_parts(TypeRef type) {
    Context& context = context_;
    const TypeTable& types = context.result.types;
    const TypeData& data = types.get(type);
    const std::size_t arity = types.arity(type);
    ViewFacts whole{.found = true};
    bool view = false;   // in one of the parts
    bool owner = false;  // likewise
    for (std::size_t at = 0; at < arity; ++at) {
        const ViewFacts& held = facts_[types.argument(type, at).index];
        whole.misplaced = whole.misplaced || held.misplaced;
        whole.refused = whole.refused || held.refused;
        whole.reported = whole.reported || held.reported;
        view = view || held.view;
        owner = owner || held.owner;
    }
    switch (data.kind) {
        case TypeKind::view:
        case TypeKind::view_mut:
        case TypeKind::str:
            whole.view = true;
            break;
        case TypeKind::string:
        case TypeKind::allocator:
            whole.owner = true;
            break;
        case TypeKind::array:
        case TypeKind::vec:
            whole.view = view;
            whole.owner = owner || data.kind == TypeKind::vec;
            whole.misplaced = whole.misplaced || view;
            break;
        case TypeKind::option:
        case TypeKind::result:
            whole.view = view;
            whole.owner = owner;
            whole.misplaced =
                whole.misplaced || (data.kind == TypeKind::result &&
                                    facts_[types.argument(type, arity - 1).index].view);
            break;
        case TypeKind::structure:
        case TypeKind::enumeration:
            if (data.symbol) {
                whole.refused = whole.refused || view_bearing(context, data.arguments);
                whole.reported =
                    whole.reported || context.declared.view_holders.contains(*data.symbol);
                whole.owner = nominal_owner(type, *data.symbol);
            }
            break;
        default:
            break;
    }
    return whole;
}

bool ViewRules::nominal_owner(TypeRef type, names::SymbolId declaration) const {
    const Context& context = context_;
    const TypeTable& types = context.result.types;
    if (context.declared.owner_holders && context.declared.owner_holders->contains(declaration)) {
        return true;
    }
    for (std::size_t at = 0; at < types.arity(type); ++at) {
        if (context.result.storage.parameters.contains(std::pair{declaration, at}) &&
            facts_[types.argument(type, at).index].owner) {
            return true;
        }
    }
    return false;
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
        if (!is_result && kind != TypeKind::array && kind != TypeKind::vec) {
            continue;
        }
        const TypeRef held = types.argument(*typed, is_result ? 1 : 0);
        const ViewFacts found = facts(held);
        if (found.view && !found.misplaced) {
            report(context, module, kHeldView, span_of(module, part),
                   std::format("`{}` holds a view, which {} cannot", spell(held),
                               is_result ? "the error type of a `Result`"
                                         : "an element of an array or a `Vec`"),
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
            check_signature(module, Header{.symbol = symbol_of(module, *fn),
                                           .signature = &syntax.fn(*fn).signature,
                                           .receiver = std::nullopt,
                                           .self = std::nullopt});
        } else if (const auto* structure = std::get_if<StructId>(&data)) {
            check_struct(module, *structure);
        } else if (const auto* enumeration = std::get_if<EnumId>(&data)) {
            check_enum(module, *enumeration);
        } else if (const auto* interface = std::get_if<InterfaceId>(&data)) {
            for (const SigId sig : syntax.list(syntax.interface_decl(*interface).sigs)) {
                const MethodSig& method = syntax.sig(sig).data;
                check_signature(module, Header{.symbol = context_.get().queries.declared(
                                                   module, SymbolKind::method, sig),
                                               .signature = &method.signature,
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

std::optional<SymbolId> ViewRules::symbol_of(ModuleId module, FnId fn) const {
    return context_.get().queries.function(module, fn).transform([](const names::Signature& found) {
        return found.symbol;
    });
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
                check_method(module, *method, self);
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

void ViewRules::check_method(ModuleId module, const MethodDecl& method,
                             std::optional<TypeRef> self) {
    check_signature(module, Header{.symbol = symbol_of(module, method.fn),
                                   .signature = &tree(context_, module).fn(method.fn).signature,
                                   .receiver = method.receiver,
                                   .self = self});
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
    const std::optional<SymbolId> symbol =
        context_.get().queries.declared(module, SymbolKind::enum_type, id);
    const std::optional<TypeRef> self =
        symbol ? context_.get().declared.symbols[symbol->index] : std::nullopt;
    for (const MemberId member : syntax.list(syntax.enum_decl(id).methods)) {
        const auto* method = std::get_if<MethodDecl>(&syntax.member(member).data);
        if (method != nullptr && self) {
            check_method(module, *method, self);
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
            check_method(module, *method, self);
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
    // The one view that a receiver can be is a str: no impl is for a type with arguments (NX0606).
    const Receiver receiver = *header.receiver;
    if (context.result.types.get(*header.self).kind != TypeKind::str ||
        (receiver != Receiver::take && receiver != Receiver::edit)) {
        return true;
    }
    const Span name = tree(context, module).span(header.signature->name);
    report(context, module, kHeldView, name,
           receiver == Receiver::take
               ? std::format("the receiver of `{}` holds a view: a view is not owned, so read it",
                             spelling(context, name))
               : std::format("the `edit` receiver of `{}` holds a view", spelling(context, name)),
           Placement::signature);
    return false;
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

Lenders ViewRules::nameable(ModuleId module, const Header& header) {
    Lenders lenders;
    for (const Param param : tree(context_, module).list(header.signature->params)) {
        const std::optional<TypeRef> type = known_type(module, param.type);
        lenders.parameters.push_back(param.mode != AccessMode::take && type &&
                                     storage_.may_lend(*type));
    }
    // The receiver of an interface method always counts (ADR 0017).
    lenders.self = header.receiver && *header.receiver != Receiver::take &&
                   *header.receiver != Receiver::static_fn &&
                   (!header.self || storage_.may_lend(*header.self));
    return lenders;
}

std::vector<Origin> ViewRules::inferable(ModuleId module, const Header& header) {
    const Lenders lenders = nameable(module, header);
    std::vector<Origin> origins;
    if (lenders.self && (!header.self || storage_.holds_storage(*header.self))) {
        origins.push_back(Origin{.parameter = 0, .self = true});
    }
    const auto params = tree(context_, module).list(header.signature->params);
    for (std::uint32_t index = 0; index < params.size(); ++index) {
        const std::optional<TypeRef> type = known_type(module, params[index].type);
        if (lenders.parameters[index] && type && storage_.visibly_holds(*type)) {
            origins.push_back(Origin{.parameter = index, .self = false});
        }
    }
    return origins;
}

std::optional<Origin> ViewRules::written_origin(ModuleId module, const Header& header,
                                                TypeId result, const FromClause& from) {
    const Context& context = context_;
    const SyntaxTree& syntax = tree(context, module);
    const Lenders lenders = nameable(module, header);
    if (from.self && lenders.self) {
        return Origin{.parameter = 0, .self = true};
    }
    const std::string_view name = spelling(context, syntax.span(from.name));
    if (!from.self) {
        const auto params = syntax.list(header.signature->params);
        for (std::uint32_t index = 0; index < params.size(); ++index) {
            if (lenders.parameters[index] && spelling(context, params[index].name) == name) {
                return Origin{.parameter = index, .self = false};
            }
        }
    }
    report_origin(module, header, result,
                  std::format("`{}` cannot be an origin: `from` names a `read` or `edit` "
                              "parameter, or `self`, that contains borrowable storage or holds a "
                              "type parameter by value",
                              name));
    return std::nullopt;
}

std::string_view ViewRules::name_of(ModuleId module, const Header& header, Origin origin) const {
    const auto params = tree(context_, module).list(header.signature->params);
    return origin.self ? std::string_view{"self"}
                       : spelling(context_, params[origin.parameter].name);
}

std::optional<std::string> ViewRules::view_mut_error(ModuleId module, const Header& header,
                                                     std::optional<Origin> origin) const {
    if (!origin) {
        return "a `ViewMut` result needs an `edit` origin: borrow from an `edit` parameter or "
               "receiver, and name a struct or a type parameter with `from`";
    }
    const auto params = tree(context_, module).list(header.signature->params);
    if (origin->self ? header.receiver == Receiver::edit
                     : params[origin->parameter].mode == AccessMode::edit) {
        return std::nullopt;
    }
    return std::format("a `ViewMut` result needs an `edit` origin, and `{}` is read",
                       name_of(module, header, *origin));
}

void ViewRules::report_origin(ModuleId module, const Header& header, TypeId result,
                              std::string message) {
    const SyntaxTree& syntax = tree(context_, module);
    const auto params = syntax.list(header.signature->params);
    const Span name = syntax.span(header.signature->name);
    const std::uint32_t before =
        params.empty() ? name.end : span_of(module, params.back().type).end;
    const Span gap{.file = name.file, .begin = before, .end = span_of(module, result).begin};
    report(context_, module, kReturnedOrigin, token_in(context_, gap, TokenKind::arrow),
           std::move(message), Placement::signature);
}

void ViewRules::report_several_origins(ModuleId module, const Header& header, TypeId result,
                                       const std::vector<Origin>& origins) {
    std::string choices;
    for (const Origin choice : origins) {
        choices +=
            std::format("{}`{}`", choices.empty() ? "" : ", ", name_of(module, header, choice));
    }
    report_origin(module, header, result,
                  std::format("the result can borrow from more than one of {}: name one with "
                              "`from`",
                              choices));
}

void ViewRules::record_static(SymbolId symbol) {
    std::vector<bool>& said = context_.get().result.static_results;
    if (symbol.index >= said.size()) {
        said.resize(symbol.index + std::size_t{1});
    }
    said[symbol.index] = true;
}

void ViewRules::check_unviewed_origin(ModuleId module, const Header& header, TypeId result,
                                      const ViewFacts& held) {
    // The view of a struct or an enum is what is wrong, and is reported there.
    if (held.reported) {
        return;
    }
    if (held.owner) {
        check_owner_origin(module, header, result);
    } else if (header.signature->from) {
        report_origin(module, header, result,
                      "`from` names an origin, but the result holds no view and no owner");
    }
}

void ViewRules::check_origin(ModuleId module, const Header& header, TypeId result) {
    const std::optional<TypeRef> type = known_type(module, result);
    const std::optional<FromClause>& from = header.signature->from;
    if (!type) {
        return;
    }
    const ViewFacts held = facts(*type);
    if (!held.view) {
        check_unviewed_origin(module, header, result, held);
        return;
    }
    std::optional<Origin> origin;
    const std::optional<PassedView> returned = passed_view(*type);
    if (from && from->static_data) {
        if (returned && returned->mut) {
            report_origin(module, header, result,
                          "a `ViewMut` result needs an `edit` origin, and static data is never "
                          "edited");
        } else if (header.symbol) {
            record_static(*header.symbol);
        }
        return;
    }
    if (from) {
        origin = written_origin(module, header, result, *from);
        if (!origin) {
            return;
        }
    } else {
        const std::vector<Origin> origins = inferable(module, header);
        if (origins.size() > 1) {
            report_several_origins(module, header, result, origins);
            return;
        }
        if (!origins.empty()) {
            origin = origins.front();
        }
    }
    if (returned && returned->mut) {
        if (std::optional<std::string> wrong = view_mut_error(module, header, origin)) {
            report_origin(module, header, result, *std::move(wrong));
            return;
        }
    }
    if (origin && header.symbol) {
        context_.get().result.origins.insert_or_assign(*header.symbol, *origin);
    }
    if (!from && held.owner) {
        check_one_allocator(module, header, result);
    }
}

void ViewRules::check_owner_origin(ModuleId module, const Header& header, TypeId result) {
    const std::optional<FromClause>& from = header.signature->from;
    if (!from) {
        check_one_allocator(module, header, result);
    } else if (!from->static_data && !may_provide(module, header, *from)) {
        report_origin(module, header, result,
                      std::format("`{}` cannot be an origin of an owner: `from` names `static`, "
                                  "`self` or a parameter that is or holds an `Allocator`, an owner "
                                  "or a type parameter",
                                  spelling(context_, tree(context_, module).span(from->name))));
    }
}

bool ViewRules::may_provide(ModuleId module, const Header& header, const FromClause& from) {
    if (from.self) {
        return header.receiver && *header.receiver != Receiver::static_fn;
    }
    const SyntaxTree& syntax = tree(context_, module);
    const std::string_view name = spelling(context_, syntax.span(from.name));
    return std::ranges::any_of(syntax.list(header.signature->params), [&](const Param& param) {
        const std::optional<TypeRef> type = known_type(module, param.type);
        return type && spelling(context_, param.name) == name &&
               (facts(*type).owner || storage_.holds_parameter(*type));
    });
}

void ViewRules::check_one_allocator(ModuleId module, const Header& header, TypeId result) {
    const TypeTable& types = context_.get().result.types;
    std::size_t allocators = 0;
    for (const Param param : tree(context_, module).list(header.signature->params)) {
        const std::optional<TypeRef> type = known_type(module, param.type);
        allocators += type && types.get(*type).kind == TypeKind::allocator ? 1U : 0U;
    }
    if (allocators >= 2) {
        report_origin(module, header, result,
                      "the result holds an owner, and there are two or more `Allocator` "
                      "parameters: say with `from` which one it is from");
    }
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

void check_view_headers(Context& context) {
    ViewRules rules{context};
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        rules.check_declarations(ModuleId{.index = index});
    }
}

void check_written_views(Context& context) {
    ViewRules rules{context};
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        rules.check_written_types(ModuleId{.index = index});
        rules.check_inferred_constants(ModuleId{.index = index});
    }
}

}  // namespace nex::analysis::detail
