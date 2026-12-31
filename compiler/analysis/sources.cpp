// Where the type of an expression can come from: one post-order pass over its parts, and over the
// initializers of the unannotated constants that it names, memoized for the whole package.
#include "analysis/analysis.hpp"
#include "analysis/block_endings.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/integer.hpp"
#include "analysis/literals.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::SymbolKind;

// Option.none, Result.ok and Result.err, whose type arguments only the context gives.
[[nodiscard]] bool needs_context(const names::Symbol& named) noexcept {
    return named.kind == SymbolKind::enum_case && !named.module && named.name != "some";
}

// An alias before a case gives the type arguments of the case (aggregates.cpp, path_case).
[[nodiscard]] bool given_by_alias(const Context& context, names::ModuleId module,
                                  const PathExpr& path);

// Option.some, whose T is the type of its argument when nothing else gives one.
[[nodiscard]] bool is_some(const names::Symbol& named) noexcept {
    return named.kind == SymbolKind::enum_case && !named.module && named.name == "some";
}

[[nodiscard]] constexpr bool of_literals(Source source) noexcept {
    return source == Source::integers || source == Source::floats;
}

[[nodiscard]] constexpr Source literal_source(LiteralKind kind) noexcept {
    if (kind == LiteralKind::integer) {
        return Source::integers;
    }
    return kind == LiteralKind::floating ? Source::floats : Source::itself;
}

// The mark of one expression, by module.
using SourceMarks = std::vector<std::vector<SourceMark>>;

[[nodiscard]] const SourceMark& mark_in(const SourceMarks& marks, ExprRef at) {
    return marks[at.module.index][at.expr.index];
}

// What parts that are put together give: the source of the strongest, and what one of them is or
// has.
struct Combined {
    Source source{Source::integers};
    bool literals{};  // literals give a type in it
    bool wide{};
    bool array{};
    bool wraps{};
};

[[nodiscard]] Combined combined(std::span<const ExprRef> parts, const SourceMarks& marks) {
    Combined all;
    for (const ExprRef part : parts) {
        const SourceMark& mark = mark_in(marks, part);
        all.source = std::max(all.source, source_in(mark));
        all.literals = all.literals || mark.literals;
        all.wide = all.wide || mark.wide;
        all.array = all.array || mark.array;
        all.wraps = all.wraps || mark.wraps;
    }
    return all;
}

// The source of the weakest group, or the base when that is weaker. A group that literals alone fix
// makes the whole one that literals give a type, whatever the other groups need.
[[nodiscard]] Combined of_groups(Source base, std::span<const ExprRef> parts,
                                 std::span<const std::size_t> groups, const SourceMarks& marks) {
    Combined all{.source = base};
    std::size_t begin = 0;
    for (const std::size_t end : groups) {
        const Combined group = combined(parts.subspan(begin, end - begin), marks);
        all.source = std::min(all.source, group.source);
        all.literals = all.literals || (group.source != Source::itself && group.literals);
        all.wide = all.wide || group.wide;
        all.array = all.array || group.array;
        all.wraps = all.wraps || group.wraps;
        begin = end;
    }
    return all;
}

// Leaves in the mark what the rules and the marks of the parts give. A part that is not found is
// open: then constants name each other in a cycle, and it counts as a value with a type of its own.
void decide(const ShapeRules& rules, std::span<const ExprRef> parts,
            std::span<const std::size_t> groups, const SourceMarks& marks, SourceMark& mark) {
    Combined all = parts.empty() || !groups.empty() ? of_groups(rules.base, parts, groups, marks)
                                                    : combined(parts, marks);
    // A constant that needed the context was typed with a type of its own.
    if (rules.constant_use && all.source == Source::context) {
        all.source = Source::itself;
    }
    set_source(mark, all.source);
    mark.literals = of_literals(all.source) || (all.source == Source::context && all.literals);
    mark.wide = rules.constant_wide.value_or(all.wide) && !rules.negated;
    mark.array = rules.array || (rules.passes_array && all.array);
    mark.wraps = !rules.unwraps && (rules.wraps || all.wraps);
}

// Empties a shape for the next expression, and keeps the storage of its vectors.
void clear(Shape& shape) noexcept {
    static_cast<ShapeRules&>(shape) = {};
    shape.parts.clear();
    shape.groups.clear();
    shape.waits.reset();
    shape.binds.reset();
}

void keep(KeptShapes& kept, const Shape& shape, std::size_t depth) {
    kept.shapes.push_back(KeptShape{.rules = static_cast<const ShapeRules&>(shape),
                                    .depth = depth,
                                    .parts = kept.parts.size(),
                                    .groups = kept.groups.size()});
    kept.parts.insert_range(kept.parts.end(), shape.parts);
    kept.groups.insert_range(kept.groups.end(), shape.groups);
}

// Forgets the shapes that are kept past that number of them.
void forget_shapes(KeptShapes& kept, std::size_t count) {
    if (kept.shapes.size() > count) {
        const KeptShape first = kept.shapes[count];
        kept.shapes.resize(count);
        kept.parts.resize(first.parts);
        kept.groups.resize(first.groups);
    }
}

[[nodiscard]] std::optional<names::SymbolId> resolved_in(const Context& context,
                                                         names::ModuleId module, Span segment) {
    const auto use = names::use_at(context.resolution.get().modules[module.index], segment.begin);
    const auto* found = use ? std::get_if<names::Resolved>(&use->outcome) : nullptr;
    return found != nullptr ? std::optional{found->symbol} : std::nullopt;
}

[[nodiscard]] const names::Symbol* symbol_in(const Context& context, names::ModuleId module,
                                             Span segment) {
    const std::optional<names::SymbolId> id = resolved_in(context, module, segment);
    return id ? &names::symbol(context.resolution, *id) : nullptr;
}

// What the last segment of a path names.
[[nodiscard]] const names::Symbol* named_by(const Context& context, names::ModuleId module,
                                            const PathExpr& path) {
    return symbol_in(context, module, tree(context, module).list(path.path.segments).back());
}

bool given_by_alias(const Context& context, names::ModuleId module, const PathExpr& path) {
    const auto segments = tree(context, module).list(path.path.segments);
    const names::Symbol* before =
        segments.size() > 1 ? symbol_in(context, module, segment_at(segments, segments.size() - 2))
                            : nullptr;
    return before != nullptr && before->kind == SymbolKind::type_alias;
}

// The integer literals of at most this many characters are below 2^63 in every base, so they need
// not be read.
constexpr std::size_t kShortInteger = 16;

// Whether an integer literal needs more than an i64.
[[nodiscard]] bool is_wide(std::string_view literal) {
    if (literal.size() <= kShortInteger) {
        return false;
    }
    const std::optional<ExactInteger> value = ExactInteger::parse(literal);
    return value && !integer_fits(*value, TypeKind::i64);
}

void mark_literal(SourceMark& mark, const Context& context, ExprRef at, const Literal& literal) {
    const Source source = literal_source(literal.kind);
    if (literal.kind == LiteralKind::integer) {
        const SyntaxTree& syntax_tree = tree(context, at.module);
        mark.wide = is_wide(spelling(context, syntax_tree.span(syntax_tree.expr(at.expr).span)));
    }
    mark.literals = of_literals(source);
    set_source(mark, source);
}

// Whether parts can decide the source of an expression of that kind. A path is not asked about:
// what it names says that.
[[nodiscard]] bool has_parts(const ExprData& data) noexcept {
    if (const auto* unary = std::get_if<Unary>(&data)) {
        return unary->op == UnaryOp::negate;
    }
    if (const auto* binary = std::get_if<Binary>(&data)) {
        return is_arithmetic(binary->op);
    }
    return std::holds_alternative<Paren>(data) || std::holds_alternative<Match>(data) ||
           std::holds_alternative<ArrayLiteral>(data) || std::holds_alternative<Index>(data) ||
           std::holds_alternative<Propagate>(data) || std::holds_alternative<CatchExpr>(data) ||
           std::holds_alternative<Call>(data) || std::holds_alternative<StructLiteral>(data);
}

// Whether the shape of an expression of that kind takes lookups of names. Any other is read from
// the node alone, so to keep it, for each level of a deep chain of operators, saves nothing.
[[nodiscard]] bool looks_names_up(const ExprData& data) noexcept {
    return std::holds_alternative<Call>(data) || std::holds_alternative<StructLiteral>(data) ||
           std::holds_alternative<PathExpr>(data) || std::holds_alternative<Propagate>(data) ||
           std::holds_alternative<CatchExpr>(data);
}

}  // namespace

// Most expressions have no parts, and then no shape is made and nothing is put on a stack. A case
// makes types, so it is left to its shape, which is looked at in its turn.
bool Walker::source_found(ExprRef at) {
    SourceMark& mark = sources_[at.module.index][at.expr.index];
    if (mark.found) {
        return true;
    }
    const Context& context = context_;
    const ExprData& data = tree(context, at.module).expr(at.expr).data;
    if (const auto* literal = std::get_if<Literal>(&data)) {
        mark_literal(mark, context, at, *literal);
    } else if (std::holds_alternative<ContextCase>(data)) {
        set_source(mark, Source::context);
    } else if (const auto* path = std::get_if<PathExpr>(&data)) {
        const names::Symbol* named = named_by(context, at.module, *path);
        if (named != nullptr &&
            (named->kind == SymbolKind::enum_case || unannotated_initializer(*named))) {
            return false;
        }
        set_source(mark, Source::itself);
    } else if (has_parts(data)) {
        return false;
    } else {
        set_source(mark, Source::itself);
    }
    return true;
}

void Walker::push_awaited(ExprId wait) {
    sources_[body_.module.index][wait.index].waited = true;
    push(wait);
}

// The caller may put work above this that has to be done first: a literal does with the values of
// its unknown fields. A search can make types, so none is begun here.
void Walker::push_sources(std::span<const ExprId> roots) {
    std::vector<ExprRef> unfound;
    for (const ExprId root : roots) {
        const ExprRef at{.module = body_.module, .expr = root};
        if (!source_found(at)) {
            unfound.push_back(at);
        }
    }
    if (!unfound.empty()) {
        work_.emplace_back(SourcesWork{.stack = std::move(unfound)});
    }
}

// The caller leaves its work where this is true and does nothing before it where it is false, so
// the search is the next to be done and is done at once.
bool Walker::awaits_sources(const Work& work, std::span<const ExprId> roots) {
    std::vector<ExprRef>& stack = search_.stack;
    const std::size_t from = stack.size();
    for (const ExprId root : roots) {
        const ExprRef at{.module = body_.module, .expr = root};
        if (!source_found(at)) {
            stack.push_back(at);
        }
    }
    const std::optional<ExprId> wait = find_sources(stack, from, true);
    if (!wait) {
        return false;
    }
    work_.push_back(work);
    const auto left = std::span{stack}.subspan(from);
    work_.emplace_back(SourcesWork{.stack = {left.begin(), left.end()}});
    stack.resize(from);
    push_awaited(*wait);
    return true;
}

// The stack is kept while what it waits for is typed, so no part is looked at again from the root.
void Walker::step(SourcesWork& work) {
    if (const std::optional<ExprId> wait = find_sources(work.stack, 0, true)) {
        work_.emplace_back(std::move(work));
        push_awaited(*wait);
    }
}

bool Walker::synthesizes(ExprId expr) {
    return source_of(ExprRef{.module = body_.module, .expr = expr}) == Source::itself;
}

std::optional<TypeRef> Walker::untyped_expected(ExprId init) {
    const Source source = source_of(ExprRef{.module = body_.module, .expr = init});
    if (source == Source::integers) {
        return of(TypeKind::untyped_integer);
    }
    if (source == Source::floats) {
        return of(TypeKind::untyped_float);
    }
    return std::nullopt;
}

bool Walker::literals_give(ExprId expr) {
    static_cast<void>(source_of(ExprRef{.module = body_.module, .expr = expr}));
    return sources_[body_.module.index][expr.index].literals;
}

Source Walker::source_of(ExprRef root) {
    // Most expressions are asked for more than once, and then nothing has to be walked.
    if (!source_found(root)) {
        const std::size_t from = search_.stack.size();
        search_.stack.push_back(root);
        // With no wait, nothing is given back.
        static_cast<void>(find_sources(search_.stack, from, false));
    }
    return source_in(sources_[root.module.index][root.expr.index]);
}

// An expression with parts that are not found is looked at twice, and a shape that took lookups is
// kept between the two. What is typed in a wait and what a match binds can change what a call
// names, so no shape outlives them: an expression that is open and has none is shaped again.
std::optional<ExprId> Walker::find_sources(std::vector<ExprRef>& stack, std::size_t from,
                                           bool wait) {
    if (stack.size() == from) {
        return std::nullopt;
    }
    KeptShapes& kept = search_.kept;
    const std::size_t before = kept.shapes.size();
    Shape shape = std::exchange(search_.shape, {});
    std::optional<ExprId> waits;
    while (stack.size() > from) {
        const ExprRef at = stack.back();
        SourceMark& mark = sources_[at.module.index][at.expr.index];
        if (kept.shapes.size() > before && kept.shapes.back().depth == stack.size()) {
            const KeptShape& last = kept.shapes.back();
            decide(last.rules, std::span{kept.parts}.subspan(last.parts),
                   std::span{kept.groups}.subspan(last.groups), sources_, mark);
            forget_shapes(kept, kept.shapes.size() - 1);
            stack.pop_back();
            continue;
        }
        if (source_found(at)) {
            stack.pop_back();
            continue;
        }
        clear(shape);
        shape_of(shape, at);
        if (wait && shape.waits) {
            waits = shape.waits;
            break;
        }
        if (shape.binds && !mark.patterns_bound) {
            bind_patterns(*shape.binds);
            forget_shapes(kept, before);
        }
        const std::size_t depth = stack.size();
        if (!mark.open) {
            mark.open = true;
            std::ranges::copy_if(shape.parts, std::back_inserter(stack), [this](ExprRef part) {
                return !mark_in(sources_, part).open && !source_found(part);
            });
        }
        if (stack.size() == depth) {
            decide(shape, shape.parts, shape.groups, sources_, mark);
            stack.pop_back();
        } else if (looks_names_up(tree(context_, at.module).expr(at.expr).data)) {
            keep(kept, shape, depth);
        }
    }
    forget_shapes(kept, before);
    search_.shape = std::move(shape);
    return waits;
}

// Fills a shape of an earlier expression again, so that its parts are not allocated anew.
void Walker::shape_of(Shape& shape, ExprRef at) {
    const SyntaxTree& syntax_tree = tree(context_, at.module);
    const ExprData& data = syntax_tree.expr(at.expr).data;
    const auto add_part = [&shape, at](ExprId expr) {
        shape.parts.push_back(ExprRef{.module = at.module, .expr = expr});
    };
    if (const auto* paren = std::get_if<Paren>(&data)) {
        add_part(paren->inner);
        shape.passes_array = true;
    } else if (const auto* match = std::get_if<Match>(&data)) {
        match_shape(shape, at, *match);
    } else if (const auto* unary = std::get_if<Unary>(&data)) {
        add_part(unary->operand);  // of a negation, as source_found finds any other
        shape.negated = true;
    } else if (const auto* binary = std::get_if<Binary>(&data)) {
        add_part(binary->lhs);  // of arithmetic, likewise
        add_part(binary->rhs);
    } else if (const auto* array = std::get_if<ArrayLiteral>(&data)) {
        shape.base = Source::context;  // what [] is
        for (const ArrayElement element : syntax_tree.list(array->elements)) {
            add_part(element.value);
        }
        shape.array = !shape.parts.empty();
    } else if (const auto* index = std::get_if<Index>(&data)) {
        add_part(index->base);  // an element of a literal has the source of the literal
    } else if (const auto* propagated = std::get_if<Propagate>(&data)) {
        // The success of a generic call has the source that the call has. Any other result has a
        // type of its own.
        if (calls_function(at.module, propagated->operand)) {
            add_part(propagated->operand);
            shape.unwraps = true;
        }
    } else if (const auto* caught = std::get_if<CatchExpr>(&data)) {
        if (calls_function(at.module, caught->lhs)) {
            add_part(caught->lhs);
            shape.unwraps = true;
        }
    } else if (const auto* call = std::get_if<Call>(&data)) {
        call_shape(shape, at.module, *call);
    } else if (const auto* built = std::get_if<StructLiteral>(&data)) {
        literal_shape(shape, at.module, *built);
    } else if (const auto* path = std::get_if<PathExpr>(&data)) {
        path_shape(shape, at.module, *path);
    }
}

// The arms have one type, so they decide as operands do. The bindings in them have types once the
// scrutinee is typed. One in another module is typed there already.
void Walker::match_shape(Shape& shape, ExprRef at, const Match& match) {
    const Context& context = context_;
    if (at.module == body_.module) {
        if (context.result.modules[at.module.index].expressions[match.scrutinee.index]) {
            shape.binds = at.expr;
        } else if (!sources_[at.module.index][match.scrutinee.index].waited) {
            shape.waits = match.scrutinee;
        }
    }
    // A block gives no type where another arm gives one, and whether it leaves is not known yet.
    const SyntaxTree& syntax_tree = tree(context, at.module);
    const auto is_block = [&syntax_tree](Arm arm) {
        return is_blocks_alone(syntax_tree, arm.body);
    };
    const bool blocks_alone = std::ranges::all_of(syntax_tree.list(match.arms), is_block);
    for (const Arm arm : syntax_tree.list(match.arms)) {
        if (blocks_alone || !is_block(arm)) {
            shape.parts.push_back(ExprRef{.module = at.module, .expr = arm.body});
        }
    }
    shape.passes_array = true;
}

void Walker::call_shape(Shape& shape, names::ModuleId module, const Call& call) {
    const Context& context = context_;
    const SyntaxTree& syntax_tree = tree(context, module);
    ExprId callee = call.callee;
    while (const auto* inner = std::get_if<Paren>(&syntax_tree.expr(callee).data)) {
        callee = inner->inner;
    }
    const ExprData& called = syntax_tree.expr(callee).data;
    const auto* path = std::get_if<PathExpr>(&called);
    const std::optional<names::SymbolId> id =
        path != nullptr ? resolved_in(context, module, syntax_tree.list(path->path.segments).back())
                        : std::nullopt;
    const names::Symbol* named = id ? &names::symbol(context.resolution, *id) : nullptr;
    if (std::holds_alternative<ContextCase>(called)) {
        shape.base = Source::context;
    } else if (named != nullptr && needs_context(*named)) {
        shape.base = given_by_alias(context, module, *path) ? Source::itself : Source::context;
    } else if (named != nullptr && is_some(*named)) {
        // Option.some(x) has the source of x, unless an alias before it gives T.
        const auto arguments = syntax_tree.list(call.args);
        if (!given_by_alias(context, module, *path) && arguments.size() == 1) {
            shape.parts.push_back(ExprRef{.module = module, .expr = arguments.front().value});
            shape.wraps = true;
        }
    } else if (const auto function = id ? id : called_function(module, callee, shape)) {
        // A call of a generic function or method, or of a case of a generic enum.
        const bool owner_fixed = path != nullptr && given_by_alias(context, module, *path);
        if (const auto signature = generic_signatures_.of(*function, owner_fixed)) {
            generic_shape(shape, signature->get(), module, syntax_tree.list(call.args));
        }
    }
}

// A literal of a generic struct is a call of its constructor.
void Walker::literal_shape(Shape& shape, names::ModuleId module, const StructLiteral& literal) {
    const std::optional<names::SymbolId> structure = inferred_struct(module, literal);
    if (!structure) {
        return;
    }
    const FieldInitList fields = tree(context_, module).list(literal.fields);
    const std::vector<std::optional<names::SymbolId>> initialized =
        initialized_fields(*structure, fields);
    std::vector<names::SymbolId> given;
    std::vector<CallArg> values;  // as the arguments of the constructor, none marked
    for (std::size_t at = 0; at < fields.size(); ++at) {
        if (const std::optional<names::SymbolId> field = initialized[at]) {
            given.push_back(*field);
            values.push_back(CallArg{.value = fields[static_cast<std::ptrdiff_t>(at)].value});
        }
    }
    generic_shape(shape, generic_signatures_.constructor(*structure, given).signature, module,
                  values);
}

std::optional<names::SymbolId> Walker::inferred_struct(names::ModuleId module,
                                                       const StructLiteral& literal) {
    const Context& context = context_;
    const std::optional<names::SymbolId> named =
        resolved_in(context, module, tree(context, module).list(literal.path.segments).back());
    if (!named || names::symbol(context.resolution, *named).kind != SymbolKind::struct_type ||
        !generic_signatures_.of_nominal(*named)) {
        return std::nullopt;
    }
    return named;
}

void Walker::path_shape(Shape& shape, names::ModuleId module, const PathExpr& path) {
    const Context& context = context_;
    const std::optional<names::SymbolId> id =
        resolved_in(context, module, tree(context, module).list(path.path.segments).back());
    if (!id) {
        return;
    }
    const names::Symbol& named = names::symbol(context.resolution, *id);
    if (needs_context(named)) {
        shape.base = given_by_alias(context, module, path) ? Source::itself : Source::context;
    } else if (named.kind == SymbolKind::enum_case && named.module) {
        // A case of a generic enum that holds nothing has its type arguments from the context.
        if (!given_by_alias(context, module, path) && generic_signatures_.of(*id)) {
            shape.base = Source::context;
        }
    } else if (const std::optional<ExprRef> init = unannotated_initializer(named)) {
        shape.parts.push_back(*init);
        shape.constant_use = true;
        if (const auto value = evaluator_.value_of(*id)) {
            shape.constant_wide = evaluator_.is_wide(*value);
        }
    }
}

std::optional<names::SymbolId> Walker::method_named(TypeRef receiver, std::string_view name) {
    const Context& context = context_;
    const std::optional<FoundMember> found = member(receiver, name);
    if (!found || !found->method || !found->target.symbol ||
        !context.queries.is_visible(*found->target.symbol, body_.module)) {
        return std::nullopt;
    }
    return found->target.symbol;
}

// A name that the constraints do not give, or give twice over, is reported where it is called.
std::optional<names::SymbolId> Walker::constraint_static(Span parameter, Span name) {
    const std::optional<TypeRef> named = generic_named(parameter);
    if (!named) {
        return std::nullopt;
    }
    const std::optional<FoundMember> found =
        constraint_member(*named, spelling(context_, name), true, std::nullopt);
    return found ? found->target.symbol : std::nullopt;
}

// Only a receiver in the module of the body can be typed here. One in another module is in the
// initializer of a constant, which is typed before any use of it.
std::optional<names::SymbolId> Walker::called_function(names::ModuleId module, ExprId callee,
                                                       Shape& shape) {
    const Context& context = context_;
    const SyntaxTree& syntax_tree = tree(context, module);
    const ExprData& called = syntax_tree.expr(callee).data;
    const auto* path = std::get_if<PathExpr>(&called);
    const auto* access = std::get_if<Member>(&called);
    if (path == nullptr && access == nullptr) {
        return std::nullopt;
    }
    if (access != nullptr) {
        const Span name = syntax_tree.span(access->name);
        if (const std::optional<names::SymbolId> found = resolved_in(context, module, name)) {
            return found;
        }
        const auto& info = context.result.modules[module.index].expressions[access->base.index];
        if (info) {
            return method_named(info->type, spelling(context, name));
        }
        // One that is waited for already is in a cycle of constants, and has no type to give.
        if (module == body_.module && !sources_[module.index][access->base.index].waited) {
            shape.waits = access->base;
        }
        return std::nullopt;
    }
    if (module != body_.module) {
        return std::nullopt;
    }
    const SegmentList segments = syntax_tree.list(path->path.segments);
    const Span name = segments.back();
    // T.f, as begin_path_call finds it.
    if (segments.size() == 2 &&
        deferred_reason(segments.front()) == names::DeferReason::generic_type) {
        return constraint_static(segments.front(), name);
    }
    // A method of a value that a path names: the types of its segments, as value_path finds them.
    const std::optional<ValueHead> head = find_value(segments);
    if (!head) {
        return std::nullopt;
    }
    const names::Symbol& named = names::symbol(context.resolution, head->symbol);
    const bool is_case = named.kind == SymbolKind::enum_case && named.parent;
    std::optional<TypeRef> type = declared_type(context, is_case ? *named.parent : head->symbol);
    if (named.kind == SymbolKind::field && body_.self_type) {
        type = member_type(*body_.self_type, head->symbol);
    }
    if (!type) {
        return std::nullopt;  // a constant of a cycle, or a local
    }
    for (std::size_t at = head->index + 1; at + 1 < segments.size(); ++at) {
        const std::optional<FoundMember> found =
            member(*type, spelling(context, segment_at(segments, at)));
        if (!found) {
            return std::nullopt;
        }
        type = found->type;
    }
    return method_named(*type, spelling(context, name));
}

// The initializer of a module constant or of a const of a block, when it has no annotation.
std::optional<ExprRef> Walker::unannotated_initializer(const names::Symbol& named) const {
    const Context& context = context_;
    if (!named.module) {
        return std::nullopt;
    }
    const names::ModuleId module = *named.module;
    if (const auto* id = std::get_if<DeclId>(&named.site);
        id != nullptr && named.kind == SymbolKind::constant) {
        const auto* constant = std::get_if<ConstDecl>(&tree(context, module).decl(*id).data);
        if (constant != nullptr && !constant->type) {
            return ExprRef{.module = module, .expr = constant->init};
        }
    } else if (const auto* stmt = std::get_if<StmtId>(&named.site);
               stmt != nullptr && named.kind == SymbolKind::local) {
        const auto* constant = std::get_if<ConstStmt>(&tree(context, module).stmt(*stmt).data);
        if (constant != nullptr && !constant->type) {
            return ExprRef{.module = module, .expr = constant->init};
        }
    }
    return std::nullopt;
}

}  // namespace nex::analysis::detail
