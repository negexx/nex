// Where the type of an expression can come from: one post-order pass over its parts, and over the
// initializers of the unannotated constants that it names, memoized for the whole package.
#include "analysis/analysis.hpp"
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

// What parts that are put together give: the source of the strongest, and whether literals give a
// type in one of them.
struct Combined {
    Source source{Source::integers};
    bool literals{};
};

[[nodiscard]] Combined combined(std::span<const ExprRef> parts, const SourceMarks& marks) {
    Combined all;
    for (const ExprRef part : parts) {
        const SourceMark& mark = mark_in(marks, part);
        all.source = std::max(all.source, mark.source.value_or(Source::itself));
        all.literals = all.literals || mark.literals;
    }
    return all;
}

// The source of the weakest group, or the base when that is weaker. A group that literals alone fix
// makes the whole one that literals give a type, whatever the other groups need.
[[nodiscard]] Combined of_groups(const Shape& shape, const SourceMarks& marks) {
    Combined all{.source = shape.base, .literals = false};
    std::size_t begin = 0;
    for (const std::size_t end : shape.groups) {
        const Combined group = combined(std::span{shape.parts}.subspan(begin, end - begin), marks);
        all.source = std::min(all.source, group.source);
        all.literals = all.literals || (group.source != Source::itself && group.literals);
        begin = end;
    }
    return all;
}

// Leaves in the mark what the shape and the marks of its parts give. A part that is not found is
// open: then constants name each other in a cycle, and it counts as a value with a type of its own.
void decide(const Shape& shape, const SourceMarks& marks, SourceMark& mark) {
    Combined all = shape.parts.empty() ? Combined{.source = shape.base, .literals = false}
                                       : combined(shape.parts, marks);
    bool wide = shape.wide;
    bool array = shape.array;
    for (const ExprRef part : shape.parts) {
        wide = wide || mark_in(marks, part).wide;
        array = array || (shape.passes_array && mark_in(marks, part).array);
    }
    if (!shape.groups.empty()) {
        all = of_groups(shape, marks);
    }
    // A constant that needed the context was typed with a type of its own.
    if (shape.constant_use && all.source == Source::context) {
        all.source = Source::itself;
    }
    mark.source = all.source;
    mark.literals = of_literals(all.source) || (all.source == Source::context && all.literals);
    mark.wide = shape.constant_wide.value_or(wide) && !shape.negated;
    mark.array = array;
    mark.wraps =
        !shape.unwraps && (shape.wraps || std::ranges::any_of(shape.parts, [&marks](ExprRef part) {
                               return mark_in(marks, part).wraps;
                           }));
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

// The source of a literal, and whether an integer one needs more than an i64.
void literal_of(Shape& shape, const Context& context, ExprRef at, const Literal& literal) {
    shape.base = literal_source(literal.kind);
    if (literal.kind == LiteralKind::integer) {
        const SyntaxTree& syntax_tree = tree(context, at.module);
        const Span at_literal = syntax_tree.span(syntax_tree.expr(at.expr).span);
        const std::optional<ExactInteger> value =
            ExactInteger::parse(spelling(context, at_literal));
        shape.wide = value && !integer_fits(*value, TypeKind::i64);
    }
}

}  // namespace

bool Walker::push_sources(std::span<const ExprId> roots) {
    std::vector<ExprRef> unfound;
    for (const ExprId root : roots) {
        if (!sources_[body_.module.index][root.index].source) {
            unfound.push_back(ExprRef{.module = body_.module, .expr = root});
        }
    }
    if (unfound.empty()) {
        return false;
    }
    work_.emplace_back(SourcesWork{.stack = std::move(unfound)});
    return true;
}

bool Walker::awaits_sources(const Work& work, std::span<const ExprId> roots) {
    const std::vector<SourceMark>& marks = sources_[body_.module.index];
    if (std::ranges::all_of(
            roots, [&marks](ExprId root) { return marks[root.index].source.has_value(); })) {
        return false;
    }
    work_.push_back(work);
    return push_sources(roots);
}

// The stack is kept while what it waits for is typed, so no part is looked at again from the root.
void Walker::step(SourcesWork& work) {
    const std::optional<ExprId> wait = find_sources(work.stack, true);
    if (!wait) {
        return;
    }
    work_.emplace_back(std::move(work));
    sources_[body_.module.index][wait->index].waited = true;
    push(*wait);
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
    if (const std::optional<Source> known = sources_[root.module.index][root.expr.index].source) {
        return *known;
    }
    std::vector<ExprRef> stack{root};
    static_cast<void>(find_sources(stack, false));  // with no wait, nothing is given back
    return sources_[root.module.index][root.expr.index].source.value_or(Source::itself);
}

std::optional<ExprId> Walker::find_sources(std::vector<ExprRef>& stack, bool wait) {
    const auto mark_of = [this](ExprRef at) -> SourceMark& {
        return sources_[at.module.index][at.expr.index];
    };
    while (!stack.empty()) {
        const ExprRef at = stack.back();
        SourceMark& mark = mark_of(at);
        if (mark.source) {
            stack.pop_back();
            continue;
        }
        const Shape shape = shape_of(at);
        if (wait && shape.waits) {
            return shape.waits;
        }
        if (shape.binds) {
            bind_patterns(*shape.binds);
        }
        if (!mark.open) {
            mark.open = true;
            bool waits = false;
            for (const ExprRef part : shape.parts) {
                if (!mark_of(part).source && !mark_of(part).open) {
                    stack.push_back(part);
                    waits = true;
                }
            }
            if (waits) {
                continue;
            }
        }
        decide(shape, sources_, mark);
        stack.pop_back();
    }
    return std::nullopt;
}

Shape Walker::shape_of(ExprRef at) {
    const Context& context = context_;
    const SyntaxTree& syntax_tree = tree(context, at.module);
    const ExprData& data = syntax_tree.expr(at.expr).data;
    const auto part = [at](ExprId expr) { return ExprRef{.module = at.module, .expr = expr}; };
    Shape shape;
    if (const auto* literal = std::get_if<Literal>(&data)) {
        literal_of(shape, context, at, *literal);
    } else if (const auto* paren = std::get_if<Paren>(&data)) {
        shape.parts = {part(paren->inner)};
        shape.passes_array = true;
    } else if (const auto* match = std::get_if<Match>(&data)) {
        match_shape(shape, at, *match);
    } else if (const auto* unary = std::get_if<Unary>(&data)) {
        if (unary->op == UnaryOp::negate) {
            shape.parts = {part(unary->operand)};
            shape.negated = true;
        }
    } else if (const auto* binary = std::get_if<Binary>(&data)) {
        if (is_arithmetic(binary->op)) {
            shape.parts = {part(binary->lhs), part(binary->rhs)};
        }
    } else if (const auto* array = std::get_if<ArrayLiteral>(&data)) {
        shape.base = Source::context;  // what [] is
        for (const ArrayElement element : syntax_tree.list(array->elements)) {
            shape.parts.push_back(part(element.value));
        }
        shape.array = !shape.parts.empty();
    } else if (const auto* index = std::get_if<Index>(&data)) {
        shape.parts = {part(index->base)};  // an element of a literal has the source of the literal
    } else if (std::holds_alternative<ContextCase>(data)) {
        shape.base = Source::context;
    } else if (const auto* propagated = std::get_if<Propagate>(&data)) {
        // The success of a generic call has the source that the call has. Any other result has a
        // type of its own.
        if (calls_function(at.module, propagated->operand)) {
            shape.parts = {part(propagated->operand)};
            shape.unwraps = true;
        }
    } else if (const auto* caught = std::get_if<CatchExpr>(&data)) {
        if (calls_function(at.module, caught->lhs)) {
            shape.parts = {part(caught->lhs)};
            shape.unwraps = true;
        }
    } else if (const auto* call = std::get_if<Call>(&data)) {
        call_shape(shape, at.module, *call);
    } else if (const auto* built = std::get_if<StructLiteral>(&data)) {
        literal_shape(shape, at.module, *built);
    } else if (const auto* path = std::get_if<PathExpr>(&data)) {
        path_shape(shape, at.module, *path);
    }
    return shape;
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
    for (const Arm arm : tree(context, at.module).list(match.arms)) {
        shape.parts.push_back(ExprRef{.module = at.module, .expr = arm.body});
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
    const names::Symbol* named = path != nullptr ? named_by(context, module, *path) : nullptr;
    if (std::holds_alternative<ContextCase>(called)) {
        shape.base = Source::context;
    } else if (named != nullptr && needs_context(*named)) {
        shape.base = given_by_alias(context, module, *path) ? Source::itself : Source::context;
    } else if (named != nullptr && is_some(*named)) {
        // Option.some(x) has the source of x, unless an alias before it gives T.
        const auto arguments = syntax_tree.list(call.args);
        if (!given_by_alias(context, module, *path) && arguments.size() == 1) {
            shape.parts = {ExprRef{.module = module, .expr = arguments.front()}};
            shape.wraps = true;
        }
    } else if (const auto function = called_function(module, callee, shape)) {
        // A call of a generic function or method, or of a case of a generic enum.
        const bool owner_fixed = path != nullptr && given_by_alias(context, module, *path);
        if (const auto signature = generic_signature(*function, owner_fixed)) {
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
    std::vector<ExprId> values;
    for (std::size_t at = 0; at < fields.size(); ++at) {
        if (const std::optional<names::SymbolId> field = initialized[at]) {
            given.push_back(*field);
            values.push_back(fields[static_cast<std::ptrdiff_t>(at)].value);
        }
    }
    generic_shape(shape, constructor(*structure, given).signature, module, values);
}

std::optional<names::SymbolId> Walker::inferred_struct(names::ModuleId module,
                                                       const StructLiteral& literal) {
    const Context& context = context_;
    const std::optional<names::SymbolId> named =
        resolved_in(context, module, tree(context, module).list(literal.path.segments).back());
    if (!named || names::symbol(context.resolution, *named).kind != SymbolKind::struct_type ||
        !nominal_signature(*named)) {
        return std::nullopt;
    }
    return named;
}

void Walker::path_shape(Shape& shape, names::ModuleId module, const PathExpr& path) {
    const Context& context = context_;
    const names::Symbol* named = named_by(context, module, path);
    if (named == nullptr) {
        return;
    }
    if (needs_context(*named)) {
        shape.base = given_by_alias(context, module, path) ? Source::itself : Source::context;
    } else if (named->kind == SymbolKind::enum_case && named->module) {
        // A case of a generic enum that holds nothing has its type arguments from the context.
        const auto id =
            resolved_in(context, module, tree(context, module).list(path.path.segments).back());
        if (!given_by_alias(context, module, path) && id && generic_signature(*id)) {
            shape.base = Source::context;
        }
    } else if (const std::optional<ExprRef> init = unannotated_initializer(*named)) {
        shape.parts = {*init};
        shape.constant_use = true;
        const auto constant =
            resolved_in(context, module, tree(context, module).list(path.path.segments).back());
        if (const auto value =
                constant.and_then([this](names::SymbolId id) { return evaluator_.value_of(id); })) {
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
    const Span name = path != nullptr ? syntax_tree.list(path->path.segments).back()
                                      : syntax_tree.span(access->name);
    const auto use = names::use_at(context.resolution.get().modules[module.index], name.begin);
    if (const auto* found = use ? std::get_if<names::Resolved>(&use->outcome) : nullptr) {
        return found->symbol;
    }
    if (access != nullptr) {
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
    // T.f, as begin_path_call finds it.
    if (segments.size() == 2 &&
        deferred_reason(segments.front()) == names::DeferReason::generic_type) {
        return constraint_static(segments.front(), name);
    }
    // A method of a value that a path names: the types of its segments, as value_path finds them.
    const std::optional<std::size_t> head = value_head(segments);
    const std::optional<names::SymbolId> value =
        head ? resolved(segment_at(segments, *head)) : std::nullopt;
    if (!value) {
        return std::nullopt;
    }
    const names::Symbol& named = names::symbol(context.resolution, *value);
    const bool is_case = named.kind == SymbolKind::enum_case && named.parent;
    std::optional<TypeRef> type = declared_type(context, is_case ? *named.parent : *value);
    if (named.kind == SymbolKind::field && body_.self_type) {
        type = member_type(*body_.self_type, *value);
    }
    if (!type) {
        return std::nullopt;  // a constant of a cycle, or a local
    }
    for (std::size_t at = *head + 1; at + 1 < segments.size(); ++at) {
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
