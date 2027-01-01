#include "analysis/constant_blocks.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/constants.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::ModuleId;
using names::SymbolId;
using names::SymbolKind;

// A type parameter of a struct or enum, by its position.
using Parameter = std::pair<SymbolId, std::size_t>;

// A type argument of a struct literal that may hold a struct with a block. In the defaults of the
// struct, its parameter stands for it.
struct Argument {
    Parameter parameter;
    SymbolId block;
};

// The self of the block is the only one that a struct is the parent of.
[[nodiscard]] bool is_self_of_block(const std::vector<names::Symbol>& symbols,
                                    const names::Symbol& symbol) {
    return symbol.kind == SymbolKind::self_value && symbol.parent &&
           symbols[symbol.parent->index].kind == SymbolKind::struct_type;
}

class BlockSearch {
public:
    BlockSearch(Context& context, const Evaluator& evaluator)
        : context_{context}, evaluator_{evaluator} {
        const std::vector<names::Symbol>& symbols = context.resolution.get().symbols;
        for (std::uint32_t at = 0; at < symbols.size(); ++at) {
            const names::Symbol& symbol = symbols[at];
            if (!symbol.parent) {
                continue;
            }
            if (is_self_of_block(symbols, symbol)) {
                with_block_.insert(*symbol.parent);
            } else if (symbol.kind == SymbolKind::field || symbol.kind == SymbolKind::enum_case) {
                members_[*symbol.parent].push_back({.index = at});
            }
        }
        find_held();
    }

    void check(ModuleId module, ExprId root) {
        std::vector<Part> left{{.module = module, .expr = root}};
        std::vector<Visit> visits;  // that were added to clean_
        while (!left.empty()) {
            const Part part = std::move(left.back());
            left.pop_back();
            if (const std::optional<SymbolId> made = look(part, left, visits)) {
                say(part, *made);
                // What was on the way may lead to it again.
                std::ranges::for_each(visits, [this](const Visit& visit) { clean_.erase(visit); });
                return;
            }
        }
    }

private:
    struct Place {
        ModuleId module;
        ExprId expr;
    };

    struct Part {
        ModuleId module;
        ExprId expr;
        // Of a part of a default: the literal of the constant that leaves it out.
        std::optional<Place> literal = std::nullopt;
        // Of a part of a default: the one argument of its struct that is looked at.
        std::optional<Argument> argument = std::nullopt;
    };

    // Of the default of a field, for an argument of its struct. What a default may hold for two
    // arguments is what it may hold for either, so each is searched by itself. That is a search for
    // each parameter at most, and not for each set of them.
    using Visit = std::pair<SymbolId, std::optional<std::size_t>>;

    // A type that a struct or enum holds in a field or a payload, in a Vec too.
    struct Holding {
        SymbolId holder;
        TypeRef type;
    };

    // By struct and enum: those that hold it.
    using Holders = std::map<SymbolId, std::vector<SymbolId>>;
    // By parameter: the arguments for it that wait until it is known to be held.
    using Waiting = std::map<Parameter, std::vector<Holding>>;

    // Finds what each struct and enum holds: a struct with a block, and its own parameters. A type
    // that is an argument waits until its parameter is known to be held, so each is read once for
    // each holder.
    void find_held() {
        std::vector<Holding> left = member_types();
        Holders held_by;
        Waiting waiting;
        std::set<std::pair<SymbolId, TypeRef>> seen;
        while (!left.empty()) {
            const Holding next = left.back();
            left.pop_back();
            if (seen.emplace(next.holder, next.type).second) {
                read_holding(next, left, held_by, waiting);
            }
        }
        find_held_blocks(held_by);
    }

    // The type of each field and payload.
    [[nodiscard]] std::vector<Holding> member_types() const {
        const Context& context = context_;
        std::vector<Holding> found;
        for (const auto& [holder, members] : members_) {
            for (const SymbolId member : members) {
                if (const std::optional<TypeRef>& type = context.declared.symbols[member.index]) {
                    found.push_back({.holder = holder, .type = *type});
                }
                for (const TypeRef type : payload_types(context, member)) {
                    found.push_back({.holder = holder, .type = type});
                }
            }
        }
        return found;
    }

    void read_holding(const Holding& read, std::vector<Holding>& left, Holders& held_by,
                      Waiting& waiting) {
        const Context& context = context_;
        const TypeTable& types = context.result.types;
        const TypeData& data = types.get(read.type);
        if (data.kind == TypeKind::generic_param && data.symbol) {
            const Parameter parameter{read.holder,
                                      names::symbol(context.resolution, *data.symbol).index};
            if (held_parameters_.insert(parameter).second) {
                left.append_range(waiting[parameter]);
            }
            return;
        }
        const std::optional<SymbolId> nominal = nominal_of(data);
        if (nominal) {
            held_by[*nominal].push_back(read.holder);
        }
        for (std::size_t at = 0; at < types.arity(read.type); ++at) {
            const Holding argument{.holder = read.holder, .type = types.argument(read.type, at)};
            if (holds_argument(data, at)) {
                left.push_back(argument);
            } else if (nominal) {
                waiting[{*nominal, at}].push_back(argument);
            }
        }
    }

    // Goes from each struct with a block to all that hold it.
    void find_held_blocks(Holders& held_by) {
        std::vector<std::pair<SymbolId, SymbolId>> holders;  // and the struct that each holds
        holders.reserve(with_block_.size());
        for (const SymbolId made : with_block_) {
            holders.emplace_back(made, made);
        }
        while (!holders.empty()) {
            const auto [holder, block] = holders.back();
            holders.pop_back();
            if (held_block_.try_emplace(holder, block).second) {
                for (const SymbolId outer : held_by[holder]) {
                    holders.emplace_back(outer, block);
                }
            }
        }
    }

    // The struct or enum that the type is an instance of.
    [[nodiscard]] static std::optional<SymbolId> nominal_of(const TypeData& data) noexcept {
        return data.kind == TypeKind::structure || data.kind == TypeKind::enumeration
                   ? data.symbol
                   : std::nullopt;
    }

    // Whether a value of the type may hold one of its argument at the position.
    [[nodiscard]] bool holds_argument(const TypeData& data, std::size_t at) const {
        if (const std::optional<SymbolId> nominal = nominal_of(data)) {
            return held_parameters_.contains({*nominal, at});
        }
        return data.kind != TypeKind::view && data.kind != TypeKind::view_mut;
    }

    // The struct with a block that the node itself makes, or may make where it is no constant form.
    // Else adds what it is made of.
    [[nodiscard]] std::optional<SymbolId> look(const Part& part, std::vector<Part>& left,
                                               std::vector<Visit>& visits) {
        const Context& context = context_;
        const std::optional<ExprInfo>& info =
            context.result.modules[part.module.index].expressions[part.expr.index];
        std::vector<ExprId> parts;
        if (!evaluator_.get().is_constant_form(part.module, part.expr, parts)) {
            return info ? held_block(info->type, part.argument) : std::nullopt;
        }
        for (const ExprId each : parts | std::views::reverse) {
            left.push_back({.module = part.module,
                            .expr = each,
                            .literal = part.literal,
                            .argument = part.argument});
        }
        const auto* literal =
            std::get_if<StructLiteral>(&tree(context, part.module).expr(part.expr).data);
        if (literal == nullptr || !info) {
            return std::nullopt;
        }
        const std::optional<SymbolId> made = context.result.types.get(info->type).symbol;
        if (!made) {
            return std::nullopt;
        }
        if (with_block_.contains(*made)) {
            return made;
        }
        add_defaults(part, *literal, info->type, *made, left, visits);
        return std::nullopt;
    }

    // The defaults of the fields that the literal leaves out.
    void add_defaults(const Part& part, const StructLiteral& literal, TypeRef type, SymbolId made,
                      std::vector<Part>& left, std::vector<Visit>& visits) {
        const Context& context = context_;
        const auto members = members_.find(made);
        if (members == members_.end()) {
            return;
        }
        // Of a literal without such an argument, one search for none.
        std::vector<std::optional<Argument>> arguments;
        const TypeTable& types = context.result.types;
        for (std::size_t at = 0; at < types.arity(type); ++at) {
            if (const std::optional<SymbolId> block =
                    held_block(types.argument(type, at), part.argument)) {
                arguments.emplace_back(Argument{.parameter = {made, at}, .block = *block});
            }
        }
        if (arguments.empty()) {
            arguments.emplace_back(std::nullopt);
        }
        const FieldInitList given = tree(context, part.module).list(literal.fields);
        for (const SymbolId field : members->second) {
            const names::Symbol& named = names::symbol(context.resolution, field);
            const auto* id = std::get_if<MemberId>(&named.site);
            if (!named.module || id == nullptr ||
                std::ranges::any_of(given, [&context, &named](const FieldInit& one) {
                    return spelling(context, one.name) == named.name;
                })) {
                continue;
            }
            const auto* declared =
                std::get_if<Field>(&tree(context, *named.module).member(*id).data);
            if (declared == nullptr || !declared->default_value) {
                continue;
            }
            for (const std::optional<Argument>& argument : arguments) {
                const Visit visit{field, argument ? std::optional{argument->parameter.second}
                                                  : std::nullopt};
                if (clean_.insert(visit).second) {
                    visits.push_back(visit);
                    left.push_back({.module = *named.module,
                                    .expr = *declared->default_value,
                                    .literal = part.literal.value_or(
                                        Place{.module = part.module, .expr = part.expr}),
                                    .argument = argument});
                }
            }
        }
    }

    // A struct with a block that a value of the type may hold, in a Vec too.
    [[nodiscard]] std::optional<SymbolId>
    held_block(TypeRef root, const std::optional<Argument>& argument) const {
        const Context& context = context_;
        const TypeTable& types = context.result.types;
        std::vector<TypeRef> left{root};
        std::set<TypeRef> seen;
        while (!left.empty()) {
            const TypeRef type = left.back();
            left.pop_back();
            if (!seen.insert(type).second) {
                continue;
            }
            const TypeData& data = types.get(type);
            if (data.kind == TypeKind::generic_param && data.symbol && argument) {
                const names::Symbol& named = names::symbol(context.resolution, *data.symbol);
                if (named.parent == argument->parameter.first &&
                    named.index == argument->parameter.second) {
                    return argument->block;
                }
            }
            if (const std::optional<SymbolId> nominal = nominal_of(data)) {
                if (const auto held = held_block_.find(*nominal); held != held_block_.end()) {
                    return held->second;
                }
            }
            for (std::size_t at = 0; at < types.arity(type); ++at) {
                if (holds_argument(data, at)) {
                    left.push_back(types.argument(type, at));
                }
            }
        }
        return std::nullopt;
    }

    void say(const Part& part, SymbolId made) {
        Context& context = context_;
        const Place at = part.literal.value_or(Place{.module = part.module, .expr = part.expr});
        const SyntaxTree& syntax = tree(context, at.module);
        report(context, at.module, kNotConstant, syntax.span(syntax.expr(at.expr).span),
               std::format("a constant cannot build `{}`, which has a `drop` block{}",
                           names::symbol(context.resolution, made).name,
                           part.literal ? ": the default of a field does" : ""));
    }

    std::reference_wrapper<Context> context_;
    std::reference_wrapper<const Evaluator> evaluator_;
    std::set<SymbolId> with_block_;
    std::map<SymbolId, std::vector<SymbolId>> members_;  // the fields and cases of a type
    std::set<Parameter> held_parameters_;
    std::map<SymbolId, SymbolId> held_block_;  // of a type that holds one: a struct with a block
    std::set<Visit> clean_;  // the defaults that make none, or that are being looked at
};

}  // namespace

void check_constant_blocks(Context& context, const Evaluator& evaluator) {
    const std::vector<names::Symbol>& symbols = context.resolution.get().symbols;
    if (std::ranges::none_of(symbols, [&symbols](const names::Symbol& symbol) {
            return is_self_of_block(symbols, symbol);
        })) {
        return;
    }
    BlockSearch search{context, evaluator};
    std::vector<std::pair<ModuleId, ExprId>> evaluated = evaluator.evaluated();
    std::ranges::sort(evaluated);
    const auto repeated = std::ranges::unique(evaluated);
    evaluated.erase(repeated.begin(), repeated.end());
    for (const auto& [module, expr] : evaluated) {
        search.check(module, expr);
    }
}

}  // namespace nex::analysis::detail
