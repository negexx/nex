// The graphs of a package, the frame of a body and the statements. The expressions are in
// lower_values.cpp, what branches (conditions, if, for, match, ? and catch) in lower_control.cpp,
// and indexing, ranges and assignment in lower_index.cpp.
#include "analysis/analysis.hpp"
#include "analysis/flow/builder.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/lowering.hpp"
#include "analysis/flow/modes.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::flow {
namespace detail {
namespace {

[[nodiscard]] constexpr std::optional<AccessMode> self_mode(Receiver receiver) noexcept {
    switch (receiver) {
        case Receiver::none:
            return AccessMode::implicit_read;
        case Receiver::read:
            return AccessMode::read;
        case Receiver::edit:
            return AccessMode::edit;
        case Receiver::take:
            return AccessMode::take;
        case Receiver::static_fn:
            return std::nullopt;
    }
    std::unreachable();
}

// The checker interns bool, usize and handed_off, and the table is const here.
[[nodiscard]] TypeRef interned(const TypeTable& types, TypeKind kind) noexcept {
    std::uint32_t index = 0;
    while (index < types.size() && types.get({.index = index}).kind != kind) {
        ++index;
    }
    return {.index = index};
}

}  // namespace

Lowerer::Lowerer(const SourceMap& map, const names::Package& package,
                 const names::Resolution& resolution, const Analysis& analysis)
    : map_{map}, package_{package}, resolution_{resolution}, analysis_{analysis},
      queries_{map, package, resolution}, modes_{map, package, resolution, analysis},
      boolean_{interned(analysis.types, TypeKind::boolean)},
      handed_off_{interned(analysis.types, TypeKind::handed_off)},
      usize_{interned(analysis.types, TypeKind::usize)} {}

Graph Lowerer::function(names::ModuleId module, FnId fn, std::optional<Receiver> receiver) {
    start(GraphKind::function, module, fn);
    const names::Signature signature = given(queries_.function(module, fn));
    const FnDecl& declared = tree().fn(fn);
    const Span name = tree().span(declared.signature.name);
    graph_.symbol = signature.symbol;
    throws_ = declared.signature.throws.has_value();

    if (receiver && signature.self_value) {
        add_self(signature, *receiver, name);
    }
    add_parameters(signature, fn);
    const TypeTable& types = analysis_.get().types;
    const TypeRef returned = analysis_.get().returned.at(signature.symbol);
    if (types.get(returned).kind != TypeKind::void_type) {
        graph_.result =
            builder_.local({.kind = LocalKind::result, .name = {}, .type = returned, .span = name});
    }
    succeeds_empty_ = throws_ && types.get(returned).kind == TypeKind::result &&
                      types.get(types.argument(returned, 0)).kind == TypeKind::void_type;

    const auto* block = std::get_if<StmtId>(&declared.body);
    const Span body = block != nullptr ? tree().span(tree().stmt(*block).span)
                                       : span_of(std::get<ExprId>(declared.body));
    builder_.switch_to(builder_.new_block(body));
    for (const LocalId parameter : graph_.parameters) {
        if (graph_.locals[parameter.index].mode == AccessMode::take) {
            builder_.begin(parameter, graph_.locals[parameter.index].span);
        }
    }
    if (block != nullptr) {
        body_ = *block;
        work_.emplace_back(StmtFrame{.stmt = *block});
        run();
    } else {
        expression_body(std::get<ExprId>(declared.body));
    }
    return finish();
}

Graph Lowerer::test(names::ModuleId module, DeclId test) {
    start(GraphKind::test, module, test);
    const auto& declared = std::get<TestDecl>(tree().decl(test).data);
    graph_.name = spelled(tree().span(declared.name));
    body_ = declared.body;
    builder_.switch_to(builder_.new_block(tree().span(tree().stmt(declared.body).span)));
    work_.emplace_back(StmtFrame{.stmt = declared.body});
    run();
    return finish();
}

Graph Lowerer::field_default(names::ModuleId module, MemberId field) {
    start(GraphKind::field_default, module, field);
    const auto& declared = std::get<Field>(tree().member(field).data);
    const names::SymbolId symbol =
        given(queries_.declared(module, names::SymbolKind::field, field));
    graph_.symbol = symbol;
    graph_.result = builder_.local({.kind = LocalKind::result,
                                    .name = {},
                                    .type = given(analysis_.get().declared[symbol.index]),
                                    .span = tree().span(declared.name)});
    const ExprId value = given(declared.default_value);
    const Span span = span_of(value);
    builder_.switch_to(builder_.new_block(span));
    // The default is one statement that nothing leaves early, so what it makes ends before the
    // body does.
    builder_.begin_statement();
    work_.emplace_back(ExprFrame{.expr = value, .site = Site::transfer});
    run();
    if (const std::optional<TempId> made = pop_temp()) {
        builder_.emit(Init{.local = *graph_.result, .value = made}, span);
    }
    builder_.end_statement(span);
    builder_.exit(span);
    return finish();
}

void Lowerer::start(GraphKind kind, names::ModuleId module, GraphSite site) {
    module_ = module;
    graph_ = Graph{.kind = kind,
                   .module = module,
                   .site = site,
                   .name = {},
                   .parameters = {},
                   .locals = {},
                   .temps = {},
                   .blocks = {},
                   .dependencies = {}};
    builder_ = GraphBuilder{graph_};
    values_.clear();
    bound_.clear();
    locals_.clear();
    scopes_.clear();
    self_.reset();
    body_.reset();
    throws_ = false;
    succeeds_empty_ = false;
    used_.clear();
    converted_.clear();
}

Graph Lowerer::finish() {
    graph_.work.blocks = static_cast<std::uint32_t>(graph_.blocks.size());
    for (const Block& block : graph_.blocks) {
        graph_.work.instructions += static_cast<std::uint32_t>(block.instructions.size());
    }
    graph_.work.temporaries = static_cast<std::uint32_t>(graph_.temps.size());
    return std::move(graph_);
}

void Lowerer::add_self(const names::Signature& signature, Receiver receiver, Span span) {
    self_ =
        builder_.local({.kind = LocalKind::self,
                        .name = "self",
                        .type = given(analysis_.get().declared[given(signature.self_value).index]),
                        .span = span,
                        .mode = self_mode(receiver)});
    graph_.parameters.push_back(*self_);
}

void Lowerer::add_parameters(const names::Signature& signature, FnId fn) {
    const auto written = tree().list(tree().fn(fn).signature.params);
    for (std::uint32_t index = 0; index < signature.params.size(); ++index) {
        const Param parameter = written[index];
        const LocalId local =
            builder_.local({.kind = LocalKind::parameter,
                            .name = spelled(parameter.name),
                            .type = tables().bindings.at(ParameterSite{.fn = fn, .index = index}),
                            .span = parameter.name,
                            .mode = parameter.mode});
        locals_.emplace(signature.params[index], local);
        graph_.parameters.push_back(local);
    }
}

void Lowerer::expression_body(ExprId value) {
    builder_.begin_statement();
    work_.emplace_back(ExprFrame{.expr = value, .site = Site::transfer});
    run();
    const Span span = span_of(value);
    leave_body(pop_temp(), span);
    builder_.end_statement(span);
}

void Lowerer::leave_body(std::optional<TempId> value, Span span) {
    // A success of void has no value, and is written all the same.
    if (graph_.result && (value || succeeds_empty_)) {
        builder_.emit(
            Init{.local = *graph_.result, .value = value, .wrap = throws_ ? Wrap::ok : Wrap::none},
            span);
    }
    builder_.exit(span);
}

void Lowerer::run() {
    while (!work_.empty()) {
        const Frame frame = std::move(work_.back());
        work_.pop_back();
        std::visit([this](const auto& next) { step(next); }, frame);
    }
}

void Lowerer::step(const BlockFrame& frame) {
    const auto statements =
        tree().list(std::get<BlockStmt>(tree().stmt(frame.block).data).statements);
    if (frame.next == 0) {
        scopes_.emplace_back();
    }
    if (frame.next < statements.size()) {
        // What follows a statement that left cannot run, and is lowered all the same.
        if (!builder_.current()) {
            builder_.switch_to(
                builder_.new_block(tree().span(tree().stmt(statements[frame.next]).span)));
        }
        work_.emplace_back(BlockFrame{.block = frame.block, .next = frame.next + 1});
        work_.emplace_back(StmtFrame{.stmt = statements[frame.next]});
        return;
    }
    const Span closing = end_of(tree().span(tree().stmt(frame.block).span));
    // The end of the body is an exit, taken with its bindings open.
    if (body_ == frame.block && builder_.current()) {
        leave_body(std::nullopt, closing);
    }
    for (const LocalId local : scopes_.back() | std::views::reverse) {
        builder_.end(local, closing);
    }
    scopes_.pop_back();
}

void Lowerer::step(const StmtFrame& frame) {
    if (frame.step == 0) {
        ++graph_.work.nodes;
    }
    std::visit([this, &frame](const auto& node) { this->statement(frame, node); },
               tree().stmt(frame.stmt).data);
}

void Lowerer::statement(const StmtFrame& frame, const Binding& binding) {
    const Span span = tree().span(tree().stmt(frame.stmt).span);
    const names::SymbolId symbol =
        given(queries_.declared(module_, names::SymbolKind::local, frame.stmt));
    if (frame.step == 0) {
        // The binding begins before its initializer, whose temporaries nest inside it.
        builder_.begin_statement();
        const Span name = tree().span(binding.name);
        const LocalId local = builder_.local({.kind = LocalKind::binding,
                                              .name = spelled(name),
                                              .type = tables().bindings.at(frame.stmt),
                                              .span = name,
                                              .reassignable = binding.kind == BindingKind::var});
        builder_.begin(local, name);
        locals_.emplace(symbol, local);
        scopes_.back().push_back(local);
        work_.emplace_back(StmtFrame{.stmt = frame.stmt, .step = 1});
        work_.emplace_back(ExprFrame{.expr = binding.init, .site = Site::transfer});
        return;
    }
    if (const std::optional<TempId> value = pop_temp()) {
        builder_.emit(Init{.local = locals_.at(symbol), .value = value}, span);
    }
    builder_.end_statement(span);
}

// A name for its value: a read of it is the constant. Its initializer and the condition of a
// comptime assert are evaluated when compiled, so nothing is lowered for them.
void Lowerer::statement(const StmtFrame& /*frame*/, const ConstStmt& constant) {
    depend_on_constants(constant.init);
}

void Lowerer::statement(const StmtFrame& /*frame*/, const ComptimeAssert& assertion) {
    depend_on_constants(assertion.condition);
}

// An accepted tree has no error node.
void Lowerer::statement(const StmtFrame& /*frame*/, const ErrorStmt& /*error*/) {
    throw std::logic_error{"a statement that was not parsed is lowered"};
}

void Lowerer::statement(const StmtFrame& frame, const Discard& discard) {
    const bool bare = is_bare_binding(discard.expr);
    if (frame.step == 0) {
        builder_.begin_statement();
        work_.emplace_back(StmtFrame{.stmt = frame.stmt, .step = 1});
        work_.emplace_back(ExprFrame{
            .expr = discard.expr,
            .site = bare ? std::optional{Site::transfer} : std::nullopt,
        });
        return;
    }
    const Value value = pop();
    // A place that is named and not used is still read.
    if (std::holds_alternative<Place>(value)) {
        static_cast<void>(
            take(value, info(discard.expr).type, Site::read, value_span(discard.expr)));
    }
    builder_.end_statement(tree().span(tree().stmt(frame.stmt).span));
}

void Lowerer::statement(const StmtFrame& frame, const ExprStmt& statement) {
    if (frame.step == 0) {
        builder_.begin_statement();
        work_.emplace_back(StmtFrame{.stmt = frame.stmt, .step = 1});
        work_.emplace_back(ExprFrame{.expr = statement.expr, .site = std::nullopt});
        return;
    }
    static_cast<void>(pop());
    builder_.end_statement(tree().span(tree().stmt(frame.stmt).span));
}

void Lowerer::statement(const StmtFrame& frame, const Return& statement) {
    if (frame.step == 0) {
        builder_.begin_statement();
        work_.emplace_back(StmtFrame{.stmt = frame.stmt, .step = 1});
        if (statement.value) {
            work_.emplace_back(ExprFrame{.expr = *statement.value, .site = Site::transfer});
        }
        return;
    }
    const Span span = tree().span(tree().stmt(frame.stmt).span);
    leave_body(statement.value ? pop_temp() : std::nullopt, span);
    builder_.end_statement(span);
}

// throw e writes the failure, where return writes the success.
void Lowerer::statement(const StmtFrame& frame, const Throw& thrown) {
    if (frame.step == 0) {
        builder_.begin_statement();
        work_.emplace_back(StmtFrame{.stmt = frame.stmt, .step = 1});
        work_.emplace_back(ExprFrame{.expr = thrown.value, .site = Site::transfer});
        return;
    }
    const Span span = tree().span(tree().stmt(frame.stmt).span);
    builder_.emit(Init{.local = given(graph_.result), .value = pop_temp(), .wrap = Wrap::err},
                  span);
    builder_.exit(span);
    builder_.end_statement(span);
}

void Lowerer::statement(const StmtFrame& frame, const BlockStmt& /*block*/) {
    work_.emplace_back(BlockFrame{.block = frame.stmt});
}

}  // namespace detail

namespace {

// The methods of a struct, an enum or an impl, and the fields of a struct.
void each_member(const SyntaxTree& tree, const DeclNode& node, const auto& visit) {
    if (const auto* structure = std::get_if<StructId>(&node.data)) {
        std::ranges::for_each(tree.list(tree.struct_decl(*structure).members), visit);
    } else if (const auto* enumeration = std::get_if<EnumId>(&node.data)) {
        std::ranges::for_each(tree.list(tree.enum_decl(*enumeration).methods), visit);
    } else if (const auto* implementation = std::get_if<ImplId>(&node.data)) {
        std::ranges::for_each(tree.list(tree.impl_decl(*implementation).methods), visit);
    }
}

}  // namespace

void visit_graphs(const SourceMap& map, const names::Package& package,
                  const names::Resolution& resolution, const Analysis& analysis,
                  const std::function<void(Graph)>& visit) {
    detail::Lowerer lowerer{map, package, resolution, analysis};
    for (std::uint32_t index = 0; index < package.modules.size(); ++index) {
        const names::ModuleId module{.index = index};
        const SyntaxTree& tree = package.modules[index].tree;
        const auto add = [&visit, &tree](Graph graph, LocalSpan declaration) {
            graph.span = tree.span(declaration);
            visit(std::move(graph));
        };
        const auto add_method = [&lowerer, &tree, &add, module](MemberId id) {
            const MemberNode& member = tree.member(id);
            if (const auto* method = std::get_if<MethodDecl>(&member.data)) {
                add(lowerer.function(module, method->fn, method->receiver), member.span);
            } else if (std::get<Field>(member.data).default_value) {
                add(lowerer.field_default(module, id), member.span);
            }
        };
        for (const DeclId item : tree.items()) {
            const DeclId id = tree.declaration_of(item);
            const DeclNode& node = tree.decl(id);
            each_member(tree, node, add_method);
            if (const auto* fn = std::get_if<FnId>(&node.data)) {
                add(lowerer.function(module, *fn, std::nullopt), node.span);
            } else if (std::holds_alternative<TestDecl>(node.data)) {
                add(lowerer.test(module, id), node.span);
            }
        }
    }
}

GraphSet build_graphs(const SourceMap& map, const names::Package& package,
                      const names::Resolution& resolution, const Analysis& analysis) {
    GraphSet set;
    visit_graphs(map, package, resolution, analysis,
                 [&set](Graph graph) { set.graphs.push_back(std::move(graph)); });
    return set;
}

}  // namespace nex::analysis::flow
