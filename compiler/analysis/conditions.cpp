// Results through type parameters (slice 6 spec, A Result as a type argument; plan decision S9).
//
// A body that drops a value of a type parameter T that a Result could be records a Drop
// (handling.cpp): a condition on T, that it must not be a Result. The conditions are solved over
// the uses that the walker recorded. A use that binds a conditioned parameter to another parameter
// that counts as a result puts the condition on that one too, and a use that binds one to a Result
// is NX0501.
//
// The seeds are taken in the order of their drops, and each claims every parameter that it reaches
// and that is not claimed yet, so that the witness of a parameter, the drop that is shown with the
// report, is the first in (module, offset) order of those that reach it. A parameter is claimed
// once, and each (use, conditioned position) pair is read once, whatever the cycles of calls.
// Nothing recurses.
#include "analysis/conditions.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/constraints.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "frontend/syntax.hpp"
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
#include <ranges>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::SymbolId;
using names::SymbolKind;

// A use that binds the parameters of the declaration `key`: the type arguments of a struct or enum,
// or the own arguments of a function or a method.
struct Binder {
    SymbolId key;
    names::ModuleId module;
    std::uint32_t at{};  // the ExprId of a use, or the TypeId of a written type
    ListRef list;        // what it binds the parameters to
    bool written{};      // a written type, else an expression
    bool owner{};        // list is of the struct or enum, else of the function or method
};

// A use that binds a parameter that must not be a Result to one, as a report of it.
struct Mistake {
    Span at;
    std::uint32_t position{};
    std::optional<TypeRef> parameter;  // nullopt: through a constraint, which conditions them all
    SymbolId declaration;              // the declaration whose parameter it is
    names::ModuleId module;
};

[[nodiscard]] bool earlier(const Mistake& left, const Mistake& right) noexcept {
    return std::tuple{left.at.begin, left.at.end, left.position} <
           std::tuple{right.at.begin, right.at.end, right.position};
}

class Solver {
public:
    explicit Solver(Context& context) : context_{context} {}

    void run();

private:
    [[nodiscard]] const TypeTable& types() const noexcept { return context_.get().result.types; }

    [[nodiscard]] const names::Symbol& symbol(SymbolId id) const {
        return names::symbol(context_.get().resolution, id);
    }

    [[nodiscard]] bool is_result(TypeRef type) const {
        return types().get(type).kind == TypeKind::result;
    }

    [[nodiscard]] Span span_of(names::ModuleId module, std::uint32_t at, bool written) const;
    void scan_constraint_uses();
    // Whether a Result is among the arguments of the list. A node of a list is read once, whichever
    // lists share it, and the parameters that count as results that it holds are put in
    // through_constraints_.
    [[nodiscard]] bool holds_result(ListRef root);
    void add_use(const GenericUse& use, names::ModuleId module, std::uint32_t at, bool written);
    void scan_uses();
    // Claims the parameter if nothing has, and then every parameter that its condition reaches.
    void spread(TypeRef seed, std::optional<Drop> witness);
    void visit(TypeRef parameter, std::vector<TypeRef>& pending);
    void note(const Binder& binder, std::uint32_t position, TypeRef parameter);
    void report_all();
    void report_own(const Mistake& mistake);
    void report_owner(const Mistake& mistake);

    std::reference_wrapper<Context> context_;
    // The claimed parameters, with the first drop that reaches each, if one does.
    std::map<TypeRef, std::optional<Drop>> claimed_;
    std::set<TypeRef> through_constraints_;  // the parameters that a constraint use binds
    std::vector<std::uint8_t>
        list_states_;              // of holds_result by list node: 0 not read, 1 no, 2 yes
    std::vector<Binder> binders_;  // sorted by key
    // Those uses that bind a parameter that must not be a Result to one: by (module, whether it is
    // a written type, ExprId or TypeId) for the own arguments of a declaration, and by (module,
    // struct or enum, type arguments) for those of a struct or enum, where only the first use in
    // the module is kept.
    std::map<std::tuple<std::uint32_t, bool, std::uint32_t>, Mistake> own_;
    std::map<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>, Mistake> owner_;
};

Span Solver::span_of(names::ModuleId module, std::uint32_t at, bool written) const {
    const SyntaxTree& syntax = tree(context_.get(), module);
    return written ? syntax.span(syntax.type(TypeId{.index = at}).span)
                   : syntax.span(syntax.expr(ExprId{.index = at}).span);
}

// A call of a method of an interface through a constraint cannot take a Result as a type argument:
// the implementation, which may drop it, is not known. Its parameters are all conditioned. A use
// that the signature refuses (NX0601 or NX0602) is not said again.
void Solver::scan_constraint_uses() {
    const Context& context = context_;
    list_states_.assign(types().lists(), 0);
    for (std::uint32_t index = 0; index < context.result.modules.size(); ++index) {
        const names::ModuleId module{.index = index};
        for (const auto& [at, use] : context.result.modules[index].generic_uses) {
            const names::Symbol& declaration = symbol(use.declaration);
            if (declaration.kind != SymbolKind::method || !declaration.parent ||
                symbol(*declaration.parent).kind != SymbolKind::interface ||
                use.arguments == ListRef{}) {
                continue;
            }
            if (holds_result(use.arguments) && takes_own_arguments(context_, use)) {
                const Mistake found{.at = span_of(module, at, false),
                                    .position = 0,
                                    .parameter = std::nullopt,
                                    .declaration = use.declaration,
                                    .module = module};
                own_.try_emplace({index, false, at}, found);
            }
        }
    }
}

bool Solver::holds_result(ListRef root) {
    const TypeTable& table = types();
    std::vector<std::uint8_t>& states = list_states_;
    std::vector<ListRef> stack{root};
    std::vector<ListRef> unread;
    while (!stack.empty()) {
        const ListRef at = stack.back();
        if (states[at.index] != 0) {
            stack.pop_back();
            continue;
        }
        const ListNode node = table.list_node(at);
        bool holds = false;
        unread.clear();
        for (std::size_t item = 0; item < node.count; ++item) {
            if (node.height == 0) {
                const TypeRef argument = value_at(node, item);
                if (is_result(argument)) {
                    holds = true;
                } else if (table.get(argument).kind == TypeKind::generic_param &&
                           counts_as_result(context_, argument)) {
                    through_constraints_.insert(argument);
                }
                continue;
            }
            const ListRef child = child_at(node, item);
            if (states[child.index] == 0) {
                unread.push_back(child);
            } else {
                holds = holds || states[child.index] == 2;
            }
        }
        if (unread.empty()) {
            states[at.index] = holds ? 2 : 1;
            stack.pop_back();
        } else {
            stack.insert(stack.end(), unread.begin(), unread.end());
        }
    }
    return states[root.index] == 2;
}

void Solver::add_use(const GenericUse& use, names::ModuleId module, std::uint32_t at,
                     bool written) {
    const Context& context = context_;
    const names::Symbol& declaration = symbol(use.declaration);
    const auto add = [&](SymbolId key, ListRef list, bool owner) {
        if (list != ListRef{}) {
            binders_.push_back(Binder{.key = key,
                                      .module = module,
                                      .at = at,
                                      .list = list,
                                      .written = written,
                                      .owner = owner});
        }
    };
    switch (declaration.kind) {
        case SymbolKind::struct_type:
        case SymbolKind::enum_type:
            add(use.declaration, use.type_arguments, true);
            break;
        case SymbolKind::function:
            add(use.declaration, use.arguments, false);
            break;
        case SymbolKind::method: {
            if (declaration.parent && symbol(*declaration.parent).kind == SymbolKind::interface) {
                break;  // through a constraint: scan_constraint_uses
            }
            add(use.declaration, use.arguments, false);
            if (use.type_arguments != ListRef{}) {
                if (const auto signature = fn_types(context, use.declaration);
                    signature && signature->get().owner) {
                    add(*signature->get().owner, use.type_arguments, true);
                }
            }
            break;
        }
        default:
            break;
    }
}

void Solver::scan_uses() {
    const Context& context = context_;
    for (std::uint32_t index = 0; index < context.result.modules.size(); ++index) {
        const names::ModuleId module{.index = index};
        const ModuleTypes& records = context.result.modules[index];
        for (const auto& [at, use] : records.generic_uses) {
            add_use(use, module, at, false);
        }
        for (const auto& [at, use] : records.generic_types) {
            add_use(use, module, at, true);
        }
    }
    // The uses of one declaration are together, and keep the order in which they were scanned.
    std::ranges::stable_sort(binders_, {}, [](const Binder& binder) { return binder.key; });
}

void Solver::spread(TypeRef seed, std::optional<Drop> witness) {
    if (!claimed_.try_emplace(seed, witness).second) {
        return;
    }
    std::vector<TypeRef> pending{seed};
    while (!pending.empty()) {
        const TypeRef next = pending.back();
        pending.pop_back();
        visit(next, pending);
    }
}

// Reads every use that binds the parameter, once.
void Solver::visit(TypeRef parameter, std::vector<TypeRef>& pending) {
    const TypeTable& table = types();
    const TypeData& data = table.get(parameter);
    if (!data.symbol) {
        return;
    }
    const names::Symbol& named = symbol(*data.symbol);
    if (!named.parent) {
        return;
    }
    const SymbolId key = *named.parent;
    const SymbolKind kind = symbol(key).kind;
    const bool owner = kind == SymbolKind::struct_type || kind == SymbolKind::enum_type;
    const std::optional<Drop> witness = claimed_.at(parameter);
    const auto uses = std::ranges::equal_range(binders_, key, {},
                                               [](const Binder& binder) { return binder.key; });
    for (const Binder& binder : uses) {
        if (binder.owner != owner || named.index >= table.list_node(binder.list).size) {
            continue;
        }
        const TypeRef argument = table.element(binder.list, named.index);
        if (is_result(argument)) {
            // Where it does not meet the constraints of the parameter, or holds a view, the use is
            // NX0601 or NX0602 already (check_use).
            if (meets_constraints(context_, argument, *data.symbol) &&
                !view_bearing(context_, argument)) {
                note(binder, named.index, parameter);
            }
        } else if (table.get(argument).kind == TypeKind::generic_param &&
                   counts_as_result(context_, argument) &&
                   claimed_.try_emplace(argument, witness).second) {
            pending.push_back(argument);
        }
    }
}

// The use binds the parameter to a Result.
void Solver::note(const Binder& binder, std::uint32_t position, TypeRef parameter) {
    const Span at = span_of(binder.module, binder.at, binder.written);
    const Mistake found{.at = at,
                        .position = position,
                        .parameter = parameter,
                        .declaration = binder.key,
                        .module = binder.module};
    if (binder.owner) {
        const auto [slot, added] =
            owner_.try_emplace({binder.module.index, binder.key.index, binder.list.index}, found);
        if (!added && earlier(found, slot->second)) {
            slot->second = found;
        }
        return;
    }
    const auto [slot, added] =
        own_.try_emplace({binder.module.index, binder.written, binder.at}, found);
    if (!added && found.position < slot->second.position) {
        slot->second = found;
    }
}

void Solver::report_own(const Mistake& mistake) {
    Context& context = context_;
    if (!mistake.parameter) {
        report(context, mistake.module, kUnhandledResult, mistake.at,
               std::format("`{}` is called through a constraint, so it cannot take a `Result` as a "
                           "type argument: its implementation is not known",
                           symbol(mistake.declaration).name));
        return;
    }
    const TypeRef type = *mistake.parameter;
    const std::optional<SymbolId> id = types().get(type).symbol;
    if (!id) {
        return;
    }
    const names::Symbol& parameter = symbol(*id);
    const std::optional<Drop>& witness = claimed_.at(type);
    std::vector<RelatedLocation> related;
    if (witness) {
        related.push_back(RelatedLocation{
            .span = witness->at,
            .message = std::format("`{}` is dropped here without being handled", parameter.name)});
    }
    report_related(
        context, mistake.module, kUnhandledResult, mistake.at,
        std::format("`{}` is bound to a `Result` here, and `{}` does not handle its `{}`",
                    parameter.name, symbol(mistake.declaration).name, parameter.name),
        std::move(related));
}

void Solver::report_owner(const Mistake& mistake) {
    Context& context = context_;
    if (!mistake.parameter) {
        return;
    }
    const TypeRef type = *mistake.parameter;
    const std::optional<SymbolId> id = types().get(type).symbol;
    if (!id) {
        return;
    }
    const names::Symbol& parameter = symbol(*id);
    const std::optional<Drop>& witness = claimed_.at(type);
    std::vector<RelatedLocation> related;
    if (witness) {
        related.push_back(RelatedLocation{
            .span = witness->at,
            .message = std::format("`{}` is dropped here without being handled", parameter.name)});
    }
    report_related(
        context, mistake.module, kUnhandledResult, mistake.at,
        std::format("`{}` does not handle its `{}`, so a `Result` cannot be its type argument",
                    symbol(mistake.declaration).name, parameter.name),
        std::move(related));
}

void Solver::report_all() {
    for (const Mistake& mistake : std::views::values(own_)) {
        report_own(mistake);
    }
    for (const Mistake& mistake : std::views::values(owner_)) {
        report_owner(mistake);
    }
}

void Solver::run() {
    const Context& context = context_;
    scan_constraint_uses();
    if (context.drops.empty() && through_constraints_.empty() && own_.empty()) {
        return;
    }
    // The seeds, in the order of their drops, and then those that no drop conditions.
    std::vector<Drop> seeds = context.drops;
    std::ranges::stable_sort(seeds, {}, [](const Drop& drop) {
        return std::tuple{drop.module.index, drop.at.begin, drop.at.end};
    });
    if (!seeds.empty() || !through_constraints_.empty()) {
        scan_uses();
    }
    for (const Drop& drop : seeds) {
        spread(drop.parameter, drop);
    }
    for (const TypeRef parameter : through_constraints_) {
        spread(parameter, std::nullopt);
    }
    report_all();
    for (const auto& [parameter, witness] : claimed_) {
        if (const std::optional<SymbolId> id = types().get(parameter).symbol) {
            context_.get().conditioned.push_back(*id);
        }
    }
}

}  // namespace

bool counts_as_result(Context& context, TypeRef parameter) {
    const TypeData& data = context.result.types.get(parameter);
    if (!data.symbol) {
        return false;
    }
    return !constraints_of(context, *data.symbol).ordered;
}

void solve_conditions(Context& context) { Solver{context}.run(); }

}  // namespace nex::analysis::detail
