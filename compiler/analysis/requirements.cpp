// Required constants: the module constants and field defaults, typed and evaluated in the order
// that they need each other, then array lengths and comptime assert (spec, Constants; R12). What a
// constant needs is read from the names that its initializer uses, and the walk of that graph is
// iterative, so a chain of constants costs no depth.
#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/components.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/handling.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::ModuleId;
using names::SymbolId;
using names::SymbolKind;

}  // namespace

std::optional<Walker::Required> Walker::required(SymbolId symbol) const {
    const Context& context = context_;
    const names::Symbol& named = names::symbol(context.resolution, symbol);
    if (!named.module) {
        return std::nullopt;
    }
    const ModuleId module = *named.module;
    if (const auto* id = std::get_if<DeclId>(&named.site);
        id != nullptr && named.kind == SymbolKind::constant) {
        const auto* constant = std::get_if<ConstDecl>(&tree(context, module).decl(*id).data);
        if (constant != nullptr) {
            return Required{
                .module = module, .value = constant->init, .annotation = constant->type};
        }
    } else if (const auto* member = std::get_if<MemberId>(&named.site);
               member != nullptr && named.kind == SymbolKind::field) {
        const auto* field = std::get_if<Field>(&tree(context, module).member(*member).data);
        if (field != nullptr && field->default_value) {
            return Required{.module = module, .value = *field->default_value, .field = *member};
        }
    }
    return std::nullopt;
}

void Walker::check_constants() {
    const Context& context = context_;
    const auto count = static_cast<std::uint32_t>(context.package.get().modules.size());
    std::vector<SymbolId> roots;  // in diagnostic order
    for (std::uint32_t index = 0; index < count; ++index) {
        const ModuleId module{.index = index};
        const SyntaxTree& syntax_tree = tree(context, module);
        for (const DeclId item : syntax_tree.items()) {
            const DeclId id = syntax_tree.declaration_of(item);
            const DeclData& data = syntax_tree.decl(id).data;
            if (std::holds_alternative<ConstDecl>(data)) {
                if (const auto symbol =
                        context.queries.declared(module, SymbolKind::constant, id)) {
                    roots.push_back(*symbol);
                }
            } else if (const auto* structure = std::get_if<StructId>(&data)) {
                for (const MemberId member :
                     syntax_tree.list(syntax_tree.struct_decl(*structure).members)) {
                    const auto* field = std::get_if<Field>(&syntax_tree.member(member).data);
                    if (field == nullptr || !field->default_value) {
                        continue;
                    }
                    if (const auto symbol =
                            context.queries.declared(module, SymbolKind::field, member)) {
                        roots.push_back(*symbol);
                    }
                }
            }
        }
    }
    require_constants(roots);
}

// What the roots need and no one has typed yet is found first, and then typed a component at a
// time, each after what it needs. A length that is evaluated on the way finds its constants done,
// or in a cycle, where they have no value.
void Walker::require_constants(std::span<const SymbolId> roots) {
    std::vector<SymbolId> nodes;
    std::map<SymbolId, std::uint32_t> numbers;
    const auto number_of = [&](SymbolId symbol) -> std::optional<std::uint32_t> {
        if (const auto found = numbers.find(symbol); found != numbers.end()) {
            return found->second;
        }
        if (required_values_[symbol.index] || !required(symbol)) {
            return std::nullopt;
        }
        required_values_[symbol.index] = true;
        const auto number = static_cast<std::uint32_t>(nodes.size());
        numbers.emplace(symbol, number);
        nodes.push_back(symbol);
        return number;
    };
    for (const SymbolId root : roots) {
        static_cast<void>(number_of(root));
    }
    Graph graph;
    std::vector<SymbolId> named;
    for (std::size_t at = 0; at < nodes.size(); ++at) {
        const std::optional<Required> node = required(nodes[at]);
        named.clear();
        if (node) {
            add_dependencies(node->module, node->value, named);
            if (node->annotation) {
                add_type_dependencies(node->module, *node->annotation, named);
            }
        }
        std::vector<std::uint32_t> arcs;
        for (const SymbolId symbol : named) {
            if (const std::optional<std::uint32_t> to = number_of(symbol)) {
                arcs.push_back(*to);
            }
        }
        graph.push_back(std::move(arcs));
    }
    for (const std::vector<std::uint32_t>& component : strongly_connected(graph)) {
        process_component(graph, component, nodes);
    }
}

// R12: a cycle of constants is NX0701 once, at the initializer of the first constant on it in
// diagnostic order. Its constants have no value, and one without annotation has no type, so that
// nothing else says it. A cycle of defaults alone is none: a default is evaluated only where a
// constant reads it.
void Walker::process_component(const Graph& graph, std::span<const std::uint32_t> component,
                               std::span<const SymbolId> nodes) {
    Context& context = context_;
    std::optional<std::tuple<std::uint32_t, std::uint32_t, SymbolId>> first;
    const bool cyclic = is_cycle(graph, component);
    for (const std::uint32_t at : component) {
        const std::optional<Required> node = required(nodes[at]);
        if (!cyclic || !node || node->field) {
            continue;
        }
        const Span value =
            tree(context, node->module).span(tree(context, node->module).expr(node->value).span);
        const std::tuple place{node->module.index, value.begin, nodes[at]};
        if (!first || place < *first) {
            first = place;
        }
    }
    if (first) {
        const SymbolId symbol = std::get<SymbolId>(*first);
        const std::optional<Required> node = required(symbol);
        const SyntaxTree& syntax_tree = tree(context, node->module);
        detail::report(context, node->module, kNotConstant,
                       syntax_tree.span(syntax_tree.expr(node->value).span),
                       std::format("`{}` is in a cycle of constants",
                                   names::symbol(context.resolution, symbol).name));
        for (const std::uint32_t at : component) {
            const std::optional<Required> member = required(nodes[at]);
            if (member && !member->field && !member->annotation) {
                context.declared.symbols[nodes[at].index] = of(TypeKind::error);
            }
        }
    }
    for (const std::uint32_t at : component) {
        const std::optional<Required> node = required(nodes[at]);
        if (!node) {
            continue;
        }
        if (!node->field) {
            check_constant(nodes[at], !first);
            continue;
        }
        check_field_default(node->module, *node->field, node->value);
    }
}

// An annotated constant is checked against its annotation, and one without takes the type of its
// initializer. One with a mistake has no value, so that the mistake is reported once.
void Walker::check_constant(SymbolId constant, bool evaluated) {
    Context& context = context_;
    const std::optional<Required> node = required(constant);
    if (!node) {
        return;
    }
    if (node->annotation) {
        context.declared.symbols[constant.index] =
            type_of_written(context, node->module, *node->annotation, Placement::other);
    }
    const std::size_t reports = context.reports.size();
    body_ = Body{.module = node->module,
                 .result = of(TypeKind::void_type),
                 .self_type = std::nullopt,
                 .kind = BodyKind::constant};
    std::optional<TypeRef> declared = declared_type(context, constant);
    if (node->annotation) {
        const TypeRef expected = declared.value_or(of(TypeKind::error));
        push(node->value, expected);
        run();
        require(type_of(node->value), expected, span_of(node->value), kTypeMismatch);
    } else {
        push_sources(std::array{node->value});
        run();
        push(node->value, untyped_expected(node->value));
        run();
        if (!declared) {
            declared = type_of(node->value);
            context.declared.symbols[constant.index] = *declared;
        }
    }
    check_handling(context_, node->module, FnBody{node->value});
    evaluator_.define(constant, evaluated && reports == context.reports.size()
                                    ? evaluator_.evaluate(node->module, node->value,
                                                          declared.value_or(of(TypeKind::error)))
                                    : std::nullopt);
}

// The names that the source of the expression uses, which are in the order of their offsets, and
// the defaults that its struct literals leave to be.
void Walker::add_dependencies(ModuleId module, ExprId expr, std::vector<SymbolId>& out) {
    const Context& context = context_;
    const SyntaxTree& syntax_tree = tree(context, module);
    const Span range = syntax_tree.span(syntax_tree.expr(expr).span);
    for (const names::NameUse& use : uses_within(context, module, range)) {
        const auto* resolved = std::get_if<names::Resolved>(&use.outcome);
        if (resolved != nullptr &&
            names::symbol(context.resolution, resolved->symbol).kind == SymbolKind::constant) {
            out.push_back(resolved->symbol);
        }
    }

    auto& literals = literals_[module.index];
    if (!literals) {
        literals.emplace();
        for (std::uint32_t index = 0; index < syntax_tree.expr_count(); ++index) {
            const ExprNode& node = syntax_tree.expr(ExprId{.index = index});
            if (std::holds_alternative<StructLiteral>(node.data)) {
                literals->emplace_back(node.span.begin, ExprId{.index = index});
            }
        }
        std::ranges::sort(*literals);
    }
    for (auto at = std::ranges::lower_bound(*literals, std::pair{range.begin, ExprId{}});
         at != literals->end() && at->first < range.end; ++at) {
        const auto& literal = std::get<StructLiteral>(syntax_tree.expr(at->second).data);
        const Span name = syntax_tree.list(literal.path.segments).back();
        const auto use = names::use_at(context.resolution.get().modules[module.index], name.begin);
        const auto* found = use ? std::get_if<names::Resolved>(&use->outcome) : nullptr;
        const std::optional<SymbolId> type =
            found != nullptr ? context.queries.unaliased(found->symbol) : std::nullopt;
        if (!type || names::symbol(context.resolution, *type).kind != SymbolKind::struct_type) {
            continue;
        }
        std::vector<SymbolId> given;
        for (const FieldInit field : syntax_tree.list(literal.fields)) {
            if (const auto member =
                    context.queries.member_of(*type, spelling(context, field.name))) {
                given.push_back(*member);
            }
        }
        std::ranges::sort(given);
        const names::Symbol& structure = names::symbol(context.resolution, *type);
        const auto* id = std::get_if<StructId>(&structure.site);
        if (!structure.module || id == nullptr) {
            continue;
        }
        const SyntaxTree& declaring = tree(context, *structure.module);
        for (const MemberId member : declaring.list(declaring.struct_decl(*id).members)) {
            const auto* field = std::get_if<Field>(&declaring.member(member).data);
            if (field == nullptr || !field->default_value) {
                continue;
            }
            const auto symbol =
                context.queries.declared(*structure.module, SymbolKind::field, member);
            if (symbol && !std::ranges::binary_search(given, *symbol)) {
                out.push_back(*symbol);
            }
        }
    }
}

void Walker::add_type_dependencies(ModuleId module, TypeId type, std::vector<SymbolId>& out) {
    const SyntaxTree& syntax_tree = tree(context_, module);
    std::vector<TypeId> work{type};
    while (!work.empty()) {
        const TypeId next = work.back();
        work.pop_back();
        const auto& data = syntax_tree.type(next).data;
        if (const auto* array = std::get_if<ArrayType>(&data)) {
            add_dependencies(module, array->length, out);
            work.push_back(array->element);
        } else if (const auto* named = std::get_if<NamedType>(&data)) {
            std::ranges::copy(syntax_tree.list(named->type_args), std::back_inserter(work));
        }
    }
}

std::optional<std::uint64_t> Walker::array_length(ModuleId module, ExprId length,
                                                  Placement placement) {
    Context& context = context_;
    std::vector<SymbolId> named;
    add_dependencies(module, length, named);
    require_constants(named);
    // In a body, the statement has typed the length, and this is in the middle of its walk.
    const Body outer = body_;
    body_ = Body{.module = module,
                 .result = of(TypeKind::void_type),
                 .self_type = outer.self_type,
                 .kind = BodyKind::constant};
    const std::size_t reports = context.reports.size();
    if (!tables().expressions[length.index]) {
        push_sources(std::array{length});
        run();
        push(length, of(TypeKind::usize));
        run();
    }
    const TypeRef type = type_of(length);
    require(type, of(TypeKind::usize), span_of(length), kTypeMismatch);
    check_handling(context_, module, FnBody{length});
    std::optional<std::uint64_t> result;
    if (goes_with(type, of(TypeKind::usize))) {
        if (const auto value = evaluator_.evaluate(module, length, of(TypeKind::usize))) {
            result = evaluator_.as_unsigned(*value);
        }
    }
    // What is wrong with a length in a signature is wrong with the signature (plan decision D6).
    if (placement == Placement::signature && context.reports.size() != reports) {
        context.result.signatures_rejected = true;
    }
    body_ = outer;
    return result;
}

bool Walker::awaits_lengths(const StmtWork& work, TypeId written) {
    const Context& context = context_;
    std::vector<ExprId> lengths;
    std::vector<TypeId> types{written};
    while (!types.empty()) {
        const TypeId type = types.back();
        types.pop_back();
        if (context.declared.written[body_.module.index][type.index]) {
            continue;
        }
        const auto& data = syntax().type(type).data;
        if (const auto* array = std::get_if<ArrayType>(&data)) {
            types.push_back(array->element);
            const ExprData& length = syntax().expr(without_parentheses(array->length)).data;
            const auto* literal = std::get_if<Literal>(&length);
            const bool written_out = literal != nullptr && literal->kind == LiteralKind::integer;
            if (!written_out && !tables().expressions[array->length.index]) {
                lengths.push_back(array->length);
            }
        } else if (const auto* named = std::get_if<NamedType>(&data)) {
            std::ranges::copy(syntax().list(named->type_args), std::back_inserter(types));
        }
    }
    if (lengths.empty()) {
        return false;
    }
    work_.emplace_back(work);
    for (const ExprId length : lengths) {
        push(length, of(TypeKind::usize));
    }
    return true;
}

void Walker::check_assert(ModuleId module, DeclId id, const ComptimeAssert& asserted) {
    Context& context = context_;
    const std::size_t reports = context.reports.size();
    body_ = Body{.module = module,
                 .result = of(TypeKind::void_type),
                 .self_type = std::nullopt,
                 .kind = BodyKind::constant};
    push_sources(std::array{asserted.condition});
    run();
    push(asserted.condition, of(TypeKind::boolean));
    run();
    require_condition(asserted.condition);
    check_handling(context_, module, FnBody{asserted.condition});
    if (reports == context.reports.size()) {
        verify_assert(asserted.condition, syntax().span(syntax().decl(id).span));
    }
}

// NX0703 at the comptime that begins the assert.
void Walker::verify_assert(ExprId condition, Span at) {
    const auto value = evaluator_.evaluate(body_.module, condition, of(TypeKind::boolean));
    if (value && evaluator_.is_false(*value)) {
        constexpr std::uint32_t kKeywordLength = 8;  // comptime
        report(kAssertFalse,
               Span{.file = at.file, .begin = at.begin, .end = at.begin + kKeywordLength},
               "the condition of this `comptime assert` is false");
    }
}

}  // namespace nex::analysis::detail
