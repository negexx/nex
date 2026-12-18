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
    const auto mark_of = [this](ExprRef at) -> SourceMark& {
        return sources_[at.module.index][at.expr.index];
    };
    std::vector<ExprRef> stack{root};
    while (!stack.empty()) {
        const ExprRef at = stack.back();
        SourceMark& mark = mark_of(at);
        if (mark.source) {
            stack.pop_back();
            continue;
        }
        const Shape shape = shape_of(at);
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
        for (const ExprRef part : shape.parts) {
            source = std::max(source, mark_of(part).source.value_or(Source::itself));
            wide = wide || mark_of(part).wide;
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
        stack.pop_back();
    }
    return mark_of(root).source.value_or(Source::itself);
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
    } else if (std::holds_alternative<ContextCase>(data)) {
        shape.base = Source::context;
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
            // A call of a generic function or method, when name resolution knows which.
            std::optional<names::SymbolId> function;
            if (path != nullptr) {
                function = id_at(syntax_tree.list(path->path.segments).back());
            } else if (const auto* access = std::get_if<Member>(&called)) {
                function = id_at(syntax_tree.span(access->name));
            }
            if (function) {
                generic_shape(shape, *function, at.module, syntax_tree.list(call->args));
            }
        }
    } else if (const auto* path = std::get_if<PathExpr>(&data)) {
        if (const names::Symbol* named = named_by(*path)) {
            if (needs_context(*named)) {
                shape.base = Source::context;
            } else if (const std::optional<ExprRef> init = unannotated_initializer(*named)) {
                shape.parts = {*init};
            }
        }
    }
    return shape;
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
