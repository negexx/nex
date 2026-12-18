// Where the type of an expression can come from: one post-order pass over its parts, and over the
// initializers of the unannotated constants that it names, memoized for the whole package.
#include "analysis/analysis.hpp"
#include "analysis/context.hpp"
#include "analysis/integer.hpp"
#include "analysis/literals.hpp"
#include "analysis/walker.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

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

// Option.some, whose T is the type of its argument when nothing else gives one.
[[nodiscard]] bool is_some(const names::Symbol& named) noexcept {
    return named.kind == SymbolKind::enum_case && !named.module && named.name == "some";
}

[[nodiscard]] constexpr Source literal_source(LiteralKind kind) noexcept {
    if (kind == LiteralKind::integer) {
        return Source::integers;
    }
    return kind == LiteralKind::floating ? Source::floats : Source::itself;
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
    const std::optional<SourceWait> wait = find_sources(work.stack, true);
    if (!wait) {
        return;
    }
    work_.emplace_back(std::move(work));
    if (const auto* receiver = std::get_if<ExprId>(&*wait)) {
        sources_[body_.module.index][receiver->index].waited = true;
        push(*receiver);
    } else {
        enter_constant(std::get<names::SymbolId>(*wait));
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

Source Walker::source_of(ExprRef root) {
    std::vector<ExprRef> stack{root};
    static_cast<void>(find_sources(stack, false));  // with no wait, nothing is given back
    return sources_[root.module.index][root.expr.index].source.value_or(Source::itself);
}

std::optional<SourceWait> Walker::find_sources(std::vector<ExprRef>& stack, bool wait) {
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
        // Every part is found, or is open: then constants name each other in a cycle, and such a
        // part counts as a value with a type of its own.
        Source source = shape.parts.empty() ? shape.base : Source::integers;
        bool wide = shape.wide;
        bool array = shape.array;
        for (const ExprRef part : shape.parts) {
            source = std::max(source, mark_of(part).source.value_or(Source::itself));
            wide = wide || mark_of(part).wide;
            array = array || (shape.passes_array && mark_of(part).array);
        }
        if (!shape.groups.empty()) {
            source = shape.base;
            std::size_t begin = 0;
            for (const std::size_t end : shape.groups) {
                Source group = Source::integers;
                for (const ExprRef part : std::span{shape.parts}.subspan(begin, end - begin)) {
                    group = std::max(group, mark_of(part).source.value_or(Source::itself));
                }
                source = std::min(source, group);
                begin = end;
            }
        }
        mark.source = source;
        mark.wide = wide && !shape.negated;
        mark.array = array;
        stack.pop_back();
    }
    return std::nullopt;
}

Shape Walker::shape_of(ExprRef at) {
    const Context& context = context_;
    const SyntaxTree& syntax_tree = tree(context, at.module);
    const ExprData& data = syntax_tree.expr(at.expr).data;
    const auto part = [at](ExprId expr) { return ExprRef{.module = at.module, .expr = expr}; };
    const auto id_at = [&](Span segment) -> std::optional<names::SymbolId> {
        const auto use =
            names::use_at(context.resolution.get().modules[at.module.index], segment.begin);
        const auto* found = use ? std::get_if<names::Resolved>(&use->outcome) : nullptr;
        return found != nullptr ? std::optional{found->symbol} : std::nullopt;
    };
    const auto symbol_at = [&](Span segment) -> const names::Symbol* {
        const std::optional<names::SymbolId> id = id_at(segment);
        return id ? &names::symbol(context.resolution, *id) : nullptr;
    };
    // What the last segment of a path names.
    const auto named_by = [&](const PathExpr& path) -> const names::Symbol* {
        return symbol_at(syntax_tree.list(path.path.segments).back());
    };

    Shape shape;
    if (const auto* literal = std::get_if<Literal>(&data)) {
        shape.base = literal_source(literal->kind);
        if (literal->kind == LiteralKind::integer) {
            const Span at_literal = syntax_tree.span(syntax_tree.expr(at.expr).span);
            const std::optional<ExactInteger> value =
                ExactInteger::parse(spelling(context, at_literal));
            shape.wide = value && !integer_fits(*value, TypeKind::i64);
        }
    } else if (const auto* paren = std::get_if<Paren>(&data)) {
        shape.parts = {part(paren->inner)};
        shape.passes_array = true;
    } else if (const auto* match = std::get_if<Match>(&data)) {
        // The arms have one type, so they decide as operands do. The bindings in them have types
        // once the scrutinee is typed. One in another module is typed there already.
        if (at.module == body_.module) {
            if (context.result.modules[at.module.index].expressions[match->scrutinee.index]) {
                shape.binds = at.expr;
            } else if (!sources_[at.module.index][match->scrutinee.index].waited) {
                shape.waits = match->scrutinee;
            }
        }
        for (const Arm arm : syntax_tree.list(match->arms)) {
            shape.parts.push_back(part(arm.body));
        }
        shape.passes_array = true;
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
        }
    } else if (const auto* caught = std::get_if<CatchExpr>(&data)) {
        if (calls_function(at.module, caught->lhs)) {
            shape.parts = {part(caught->lhs)};
        }
    } else if (const auto* call = std::get_if<Call>(&data)) {
        ExprId callee = call->callee;
        while (const auto* inner = std::get_if<Paren>(&syntax_tree.expr(callee).data)) {
            callee = inner->inner;
        }
        const ExprData& called = syntax_tree.expr(callee).data;
        const auto* path = std::get_if<PathExpr>(&called);
        const names::Symbol* named = path != nullptr ? named_by(*path) : nullptr;
        if (std::holds_alternative<ContextCase>(called) ||
            (named != nullptr && needs_context(*named))) {
            shape.base = Source::context;
        } else if (named != nullptr && is_some(*named)) {
            // Option.some(x) has the source of x, unless an alias before it gives T.
            const auto segments = syntax_tree.list(path->path.segments);
            const names::Symbol* before = segments.size() > 1
                                              ? symbol_at(segment_at(segments, segments.size() - 2))
                                              : nullptr;
            const auto arguments = syntax_tree.list(call->args);
            if ((before == nullptr || before->kind != SymbolKind::type_alias) &&
                arguments.size() == 1) {
                shape.parts = {part(arguments.front())};
            }
        } else {
            // A call of a generic function or method.
            if (const auto function = called_function(at.module, callee, shape)) {
                generic_shape(shape, *function, at.module, syntax_tree.list(call->args));
            }
        }
    } else if (const auto* path = std::get_if<PathExpr>(&data)) {
        if (const names::Symbol* named = named_by(*path)) {
            if (needs_context(*named)) {
                shape.base = Source::context;
            } else if (const std::optional<ExprRef> init = unannotated_initializer(*named)) {
                shape.parts = {*init};
                // A constant of another module is typed there first, where the receivers in its
                // initializer can be, whatever the order of the modules.
                const auto constant = id_at(syntax_tree.list(path->path.segments).back());
                if (constant && init->module != body_.module &&
                    !declared_type(context, *constant) && !open_constants_[constant->index]) {
                    shape.waits = *constant;
                }
            }
        }
    }
    return shape;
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

// Only a receiver in the module of the body can be typed here. One in another module is in the
// initializer of a constant, which is typed there before its sources are asked for.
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
    // A method of a value that a path names: the types of its segments, as value_path finds them.
    const SegmentList segments = syntax_tree.list(path->path.segments);
    const std::optional<std::size_t> head = value_head(segments);
    const std::optional<names::SymbolId> value =
        head ? resolved(segment_at(segments, *head)) : std::nullopt;
    if (!value) {
        return std::nullopt;
    }
    const names::Symbol& named = names::symbol(context.resolution, *value);
    const bool is_case = named.kind == SymbolKind::enum_case && named.parent;
    std::optional<TypeRef> type = declared_type(context, is_case ? *named.parent : *value);
    // A bare field of an instantiated impl is handed off, and so is what follows it.
    if (named.kind == SymbolKind::field && named.parent &&
        declared_type(context, *named.parent) != body_.self_type) {
        return std::nullopt;
    }
    if (!type) {
        if (named.kind == SymbolKind::constant && !open_constants_[value->index]) {
            shape.waits = *value;
        }
        return std::nullopt;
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
