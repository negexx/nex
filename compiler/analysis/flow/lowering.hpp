// The lowering of checked syntax into graphs (slice 7 spec, Lowering rules). One stack of frames
// walks a body, so no depth of the source becomes depth of the call stack. A frame that has
// children pushes itself at its next step and then its children, the last child first.
//
// Each frame of an expression leaves exactly one Value when it finishes, and its parent takes them
// in the order of the children. Frames of statements, blocks and patterns leave none.
//
// An instruction takes an operand through needed(), which gives an open value for one that had
// none.
//
// An expression leaves a current block. Where no path goes on from it, as after a match whose arms
// all leave, that block has no incoming edge, and what follows is lowered into it. The exception is
// a block, which may leave none: it stands only as the body of an arm or the handler of a catch.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flat_map.hpp"
#include "analysis/flow/builder.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/modes.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::flow::detail {

// What an expression leaves for its parent: nothing (void, or a name that is no value), a temporary
// or a place that is not read yet.
using Value = std::variant<std::monostate, TempId, Place>;

// What an accepted package always gives. It throws as value() does where it is not there, in a
// form in which the check is seen.
template <class Optional> [[nodiscard]] constexpr decltype(auto) given(Optional&& value) {
    if (!value.has_value()) {
        throw std::bad_optional_access{};
    }
    return *std::forward<Optional>(value);
}

// The temporary of what a child left; none for no value.
[[nodiscard]] inline std::optional<TempId> temp_of(const Value& value) noexcept {
    const auto* temp = std::get_if<TempId>(&value);
    return temp != nullptr ? std::optional{*temp} : std::nullopt;
}

// How many of the values are temporaries: what a list of operands is reserved for.
[[nodiscard]] inline std::size_t count_temps(std::span<const Value> values) noexcept {
    return static_cast<std::size_t>(std::ranges::count_if(
        values, [](const Value& value) { return std::holds_alternative<TempId>(value); }));
}

struct ExprFrame {
    ExprId expr;
    std::optional<Site> site;  // nullopt: a place
    std::uint32_t step{};
    // Of a place: how it is used, which is how an index in it takes its base. read, edit or open.
    Site use{Site::read};
};

// An expression that is branched on: &&, || and ! only choose the targets.
struct CondFrame {
    ExprId expr;
    BlockId on_true;
    BlockId on_false;
    std::uint32_t step{};
    BlockId rest{};  // where the right operand of && and || is lowered
};

struct StmtFrame {
    StmtId stmt;
    std::uint32_t step{};
};

struct BlockFrame {
    StmtId block;
    std::uint32_t next{};    // the statement to lower next
    std::size_t bindings{};  // where its own start in state_.bindings
};

// A pattern and the place that it matches.
struct PatternFrame {
    PatternId pattern;
    Place place;
    std::optional<BlockId> on_other =
        std::nullopt;  // where a failed test goes; none in an arm with no test
};

// A && or || whose value is used, once its condition is lowered: the two ways write the join local.
struct JoinFrame {
    ExprId expr;
    std::optional<Site> site;
    LocalId join;
    BlockId on_true;
    BlockId on_false;
    BlockId joined;
};

struct IfFrame {
    StmtId stmt;
    BlockId then_block;
    std::optional<BlockId> else_block;
    BlockId join;
    std::uint32_t step{};
};

struct ForFrame {
    StmtId stmt;
    std::uint32_t step{};
    LocalId counter{};
    std::optional<LocalId> binding = std::nullopt;
    BlockId head{};
    BlockId exit{};
};

// A match whose scrutinee is lowered, arm by arm: step 0 tests an arm, step 1 begins what it binds
// and lowers its body, and step 2 ends it.
struct MatchFrame {
    ExprId expr;
    std::optional<Site> site;
    Place scrutinee;
    BlockId fork;  // where the first arm is tested
    BlockId join;
    std::optional<LocalId> result = std::nullopt;  // the join local of a match that has a value
    std::optional<BlockId> tests =
        std::nullopt;  // where the next arm is tested; none after one that takes all
    std::uint32_t arm{};
    std::uint32_t step{};
    std::vector<LocalId> bindings;  // of the arm in hand
    bool unpacks{};                 // each arm takes the scrutinee apart (ADR 0056, row 25)
};

// A catch whose handler is lowered, which then joins the way on which there was no error.
struct CatchFrame {
    ExprId expr;
    std::optional<Site> site;
    BlockId join{};
    std::optional<LocalId> result = std::nullopt;  // the join local of a catch that has a value
    std::optional<LocalId> capture = std::nullopt;
};

using Frame = std::variant<ExprFrame, CondFrame, StmtFrame, BlockFrame, PatternFrame, JoinFrame,
                           IfFrame, ForFrame, MatchFrame, CatchFrame>;

// What belongs to the graph in hand. One serves every body of a package, and keeps its storage from
// one to the next; clear (lower.cpp) starts it on the next. The builder refers to the graph beside
// it, so a copy or a move of this would leave a builder on the old graph.
struct BodyState {
    names::ModuleId module{};
    Graph graph{};
    GraphBuilder builder{graph};
    std::vector<Frame> work;  // run leaves it empty, so clear passes it by
    std::vector<Value> values;
    std::vector<PatternFrame> bound;  // the binding patterns of the arm in hand
    // Whether the arm in hand takes its scrutinee apart, and so its wildcards are in bound too.
    bool unpacking{};
    FlatMap<1, LocalId> locals;  // by symbol, each declared once
    // Of the blocks that are open, in the order they began. Only the innermost block takes one, so
    // those of each lie together.
    std::vector<LocalId> bindings;
    std::optional<LocalId> self;
    std::optional<StmtId> body;  // the block whose end is the end of the body
    bool throws{};
    bool succeeds_empty{};            // it throws, and its success is void
    FlatMap<1, std::monostate> used;  // the symbols of graph.dependencies
    // The view type of each expression that has parentheses around it: the checker records the
    // conversion on the outermost, and the parentheses lower as what they hold, each once.
    FlatMap<1, TypeRef> converted;
};

[[nodiscard]] constexpr bool is_short_circuit(BinaryOp op) noexcept {
    return op == BinaryOp::logical_and || op == BinaryOp::logical_or;
}

// The expression that the parentheses around it hold.
[[nodiscard]] inline ExprId without_parentheses(const SyntaxTree& tree, ExprId expr) noexcept {
    while (const auto* paren = std::get_if<Paren>(&tree.expr(expr).data)) {
        expr = paren->inner;
    }
    return expr;
}

// The nodes below a negation of a number, through parentheses; none for any other operand. A
// negated number is one literal.
[[nodiscard]] inline std::optional<std::uint64_t> negated_number(const SyntaxTree& tree,
                                                                 const Unary& unary) noexcept {
    if (unary.op != UnaryOp::negate) {
        return std::nullopt;
    }
    ExprId at = unary.operand;
    std::uint64_t nodes = 1;
    while (const auto* paren = std::get_if<Paren>(&tree.expr(at).data)) {
        at = paren->inner;
        ++nodes;
    }
    const auto* literal = std::get_if<Literal>(&tree.expr(at).data);
    const bool number = literal != nullptr && (literal->kind == LiteralKind::integer ||
                                               literal->kind == LiteralKind::floating);
    return number ? std::optional{nodes} : std::nullopt;
}

// The closing brace of a block.
[[nodiscard]] constexpr Span end_of(Span block) noexcept {
    return {.file = block.file, .begin = block.end - 1, .end = block.end};
}

// Builds the graphs of one package, one body at a time. The arguments must outlive it and the
// graphs, which view the source map and the resolution. The analysis is one of the package with no
// error diagnostic.
class Lowerer {
public:
    Lowerer(const SourceMap& map, const names::Package& package,
            const names::Resolution& resolution, const Analysis& analysis);
    // The builder of state_ refers to its graph.
    Lowerer(const Lowerer&) = delete;
    Lowerer& operator=(const Lowerer&) = delete;
    Lowerer(Lowerer&&) = delete;
    Lowerer& operator=(Lowerer&&) = delete;
    ~Lowerer() = default;

    // None of the four sets the span of the graph: the declaration has it.
    [[nodiscard]] Graph function(names::ModuleId module, FnId fn, std::optional<Receiver> receiver);
    [[nodiscard]] Graph test(names::ModuleId module, DeclId test);
    [[nodiscard]] Graph field_default(names::ModuleId module, MemberId field);
    [[nodiscard]] Graph drop_block(names::ModuleId module, MemberId member);

private:
    // ----- The graph in hand (lower.cpp) -----
    void start(GraphKind kind, names::ModuleId module, GraphSite site);
    [[nodiscard]] Graph finish();
    void add_self(names::SymbolId self, Receiver receiver, Span span);
    void add_parameters(const names::Signature& signature, FnId fn);
    // Lowers a body that is one expression, as one statement that returns it.
    void expression_body(ExprId value);
    // Leaves the body: what it returns is written to $ret first.
    void leave_body(std::optional<TempId> value, Span span);
    // Pops frames until the stack is empty; a frame re-pushes itself at its next step.
    void run();

    // ----- Statements (lower.cpp) -----
    void step(const BlockFrame& frame);
    void step(const StmtFrame& frame);
    void statement(const StmtFrame& frame, const Binding& binding);
    void statement(const StmtFrame& frame, const ConstStmt& constant);
    void statement(const StmtFrame& frame, const Discard& discard);
    void statement(const StmtFrame& frame, const ExprStmt& statement);
    void statement(const StmtFrame& frame, const Return& statement);
    void statement(const StmtFrame& frame, const Throw& thrown);
    void statement(const StmtFrame& frame, const BlockStmt& block);
    void statement(const StmtFrame& frame, const ComptimeAssert& assertion);
    static void statement(const StmtFrame& frame, const ErrorStmt& error);

    // ----- Control flow (lower_control.cpp) -----
    void step(const CondFrame& frame);
    void step(const JoinFrame& frame);
    void step(const IfFrame& frame);
    void step(const ForFrame& frame);
    void statement(const StmtFrame& frame, const If& branch);
    void statement(const StmtFrame& frame, const For& loop);
    // Opens the region of a && or || and lowers its operands into the targets of the frame.
    void fork(const CondFrame& frame, const Binary& binary);
    // The same where the value is used.
    void fork_value(const ExprFrame& frame, const Binary& binary);
    // Ends the current block on the condition.
    void branch_on(TempId condition, BlockId on_true, BlockId on_false, Span span);
    void start_loop(const ForFrame& frame);
    void finish_loop(const ForFrame& frame);

    // ----- match, ? and catch (lower_control.cpp) -----
    void step(const PatternFrame& frame);
    // Each step of a match but the last, close_match, moves its frame to the next and leaves it
    // empty.
    void step(MatchFrame& frame);
    void step(const CatchFrame& frame);
    void expression(const ExprFrame& frame, const Match& match);
    void expression(const ExprFrame& frame, const Propagate& propagate);
    void expression(const ExprFrame& frame, const CatchExpr& node);
    void expression(const ExprFrame& frame, const BlockExpr& block);
    void start_arm(MatchFrame& frame, const Arm& arm);
    void lower_arm(MatchFrame& frame, const Arm& arm);
    void unpack_arm(MatchFrame& frame, const Arm& arm);
    void finish_arm(MatchFrame& frame, const Arm& arm);
    void close_match(const MatchFrame& frame);
    void finish_propagate(const ExprFrame& frame, ExprId operand);
    void start_handler(const ExprFrame& frame, const CatchExpr& node);
    // The frame of the operand of ? or catch: a bare binding is transferred first.
    [[nodiscard]] ExprFrame handled(ExprId operand) const;
    // The place that case tests read, for the value of an operand that was lowered unread: a
    // temporary and the local of a match or a catch as they are, any other place by a read of it.
    [[nodiscard]] Place tested(const Value& value, ExprId operand);
    // The same for a `match edit`, which borrows the place to edit, whatever is bound (ADR 0056,
    // row 5).
    [[nodiscard]] Place matched_to_edit(const Value& value, ExprId operand);
    // The local of a binding of a pattern or of a catch, begun and known by its symbol. With a mode
    // it is lent in that.
    [[nodiscard]] LocalId begin_binding(names::SymbolSite site, TypeRef type, Span name,
                                        std::optional<AccessMode> lent = std::nullopt);
    // Begins a binding of a pattern that is lent the payload in that mode. Nothing stands between
    // its begin, its loan and its init, so that the bindings of one pattern do not conflict.
    [[nodiscard]] LocalId lend(names::SymbolSite site, TypeRef type, Span name,
                               const Place& payload, AccessMode mode);
    // Begins a binding of a pattern or of a catch, and transfers the place into it. A match pattern
    // passes true, so that its read is marked.
    [[nodiscard]] LocalId bind(names::SymbolSite site, TypeRef type, Span name, const Place& place,
                               bool pattern);
    // The success, at 0, or the error, at 1, of a Result; not given where the type is not one.
    [[nodiscard]] TypeRef result_part(TypeRef type, std::size_t at) const;

    // ----- Indexing, ranges and assignment (lower_index.cpp) -----
    void statement(const StmtFrame& frame, const Assignment& assignment);
    void expression(const ExprFrame& frame, const Index& index);
    // How the place of the frame is used: by its site, by the view that is formed of it, or as its
    // parent uses it.
    [[nodiscard]] Site use_of(const ExprFrame& frame) const;
    // The ViewMut that the expression of the frame, or the parentheses around it, are converted to.
    [[nodiscard]] std::optional<TypeRef> view_mut_of(const ExprFrame& frame) const;
    // The view type that the checker converted the expression to, or the parentheses around it.
    [[nodiscard]] std::optional<TypeRef> converted_of(ExprId expr) const;
    // Whether an element is on the way to the place.
    [[nodiscard]] bool is_indexed(ExprId place) const;

    // ----- Expressions (lower_values.cpp) -----
    void step(const ExprFrame& frame);
    void expression(const ExprFrame& frame, const Literal& literal);
    void expression(const ExprFrame& frame, const PathExpr& path);
    void expression(const ExprFrame& frame, const SelfExpr& self);
    void expression(const ExprFrame& frame, const Paren& paren);
    void expression(const ExprFrame& frame, const Unary& unary);
    void expression(const ExprFrame& frame, const Binary& binary);
    void expression(const ExprFrame& frame, const Member& member);
    void expression(const ExprFrame& frame, const Call& call);
    static void expression(const ExprFrame& frame, const ErrorExpr& error);

    // ----- Aggregates (lower_aggregates.cpp) -----
    void expression(const ExprFrame& frame, const StructLiteral& literal);
    void expression(const ExprFrame& frame, const ArrayLiteral& literal);
    void expression(const ExprFrame& frame, const ContextCase& name);
    // The symbol that the name token there resolved to.
    [[nodiscard]] std::optional<names::SymbolId> resolved_at(Span name) const;
    // The struct that the literal names; none where its path names no struct.
    [[nodiscard]] std::optional<names::SymbolId> literal_struct(const StructLiteral& literal) const;
    // The fields of a struct that have a default, in declaration order.
    [[nodiscard]] const std::vector<names::SymbolId>& defaulted_fields(names::SymbolId structure);
    // How many defaults a literal omits that writes those fields, which are sorted.
    [[nodiscard]] std::size_t count_omitted(names::SymbolId structure,
                                            std::span<const names::SymbolId> written);
    // Adds a part for each of them.
    void omitted_defaults(const ExprFrame& frame, names::SymbolId structure,
                          std::span<const names::SymbolId> written, std::vector<Part>& parts);
    // Whether the site of the frame views static data there, which is then lowered.
    [[nodiscard]] bool static_view(const ExprFrame& frame);
    // Whether the path names a case.
    [[nodiscard]] bool names_case(ExprId path) const;
    // Whether the call makes a case: by its target, and where the tables give none, by what the
    // callee is written as.
    [[nodiscard]] bool builds_case(ExprId call, ExprId callee) const;
    // The aggregate of a case: of the target, or by the name where the tables give none.
    [[nodiscard]] TempId emit_case(const std::optional<Target>& target, Span name,
                                   std::vector<Part> parts, TypeRef type, Span span);
    void finish_case(const ExprFrame& frame, const Call& call);

    // Leaves the value for the parent, as the site of the frame takes it, or as the view that the
    // checker says is formed there.
    void leave(const ExprFrame& frame, Value value);
    [[nodiscard]] Value pop();
    // The temporary of a child that was lowered at a site; none for no value.
    [[nodiscard]] std::optional<TempId> pop_temp();
    // What the last that many children left, in their order: the top of state_.values, which it
    // views. It ends where state_.values changes.
    [[nodiscard]] std::span<const Value> operands(std::size_t count) const noexcept;
    // Takes that many values off the stack.
    void drop(std::size_t count);
    // A temporary for a value that the graph cannot give yet: see OpenValue.
    [[nodiscard]] TempId open_value(ExprId expr, TypeRef type);
    // The temporary of an operand that an instruction cannot do without. Where the operand gave no
    // value, as a call of void that stands beside an open operand, it is an open value.
    [[nodiscard]] TempId needed(std::optional<TempId> value, ExprId operand);

    // ----- Calls (lower_values.cpp) -----
    // What a call is made on: the base of a member, or the segments of a path before the name.
    // Neither for a function, a static method and a case.
    struct Receiving {
        std::optional<ExprId> base = std::nullopt;
        std::size_t segments{};
    };

    [[nodiscard]] Receiving receiving(ExprId callee) const;
    void start_call(const ExprFrame& frame, const Call& call);
    void finish_conversion(const ExprFrame& frame, ExprId argument);
    void finish_call(const ExprFrame& frame, const Call& call);
    [[nodiscard]] Callee callee_of(const std::optional<Target>& target, ExprId callee,
                                   const Receiving& from) const;

    // ----- Places and temporaries (lower_values.cpp) -----
    // The value that the segments before end name, not read yet: a place, or the temporary of a
    // constant or of a case. None where no segment before end names a value.
    [[nodiscard]] Value path_value(ExprId path, std::size_t end);
    [[nodiscard]] Value head_value(const Target& target, TypeRef type, Span name, Span at);
    void project(Value& value, const std::optional<Target>& target, TypeRef type, Span name) const;
    // The length of the value, which is read for it.
    [[nodiscard]] Value length(const Value& base, TypeRef base_type, TypeRef type, Span span);
    // The temporary that holds the value as the site takes it, by an instruction of its own where a
    // place is read or a temporary is borrowed. The type is that of a place. None for no value. A
    // pattern makes the reads it takes, which are marked so.
    [[nodiscard]] std::optional<TempId> take(const Value& value, TypeRef type, Site site, Span span,
                                             bool pattern = false);
    [[nodiscard]] TempId read(Access access, Place place, TypeRef type, Span span,
                              bool pattern = false);
    // A new temporary, begun here where it is owned.
    [[nodiscard]] TempId temporary(TypeRef type, Span span, TempKind kind = TempKind::value);
    [[nodiscard]] TempId constant(decltype(Const::value) value, TypeRef type, Span span);
    // The local of a parameter or of a binding.
    void keep_local(names::SymbolId symbol, LocalId local);
    [[nodiscard]] LocalId local_of(names::SymbolId symbol) const;
    void depend(DependencyKind kind, names::SymbolId symbol);
    // Records each module constant that the expression names, which is not lowered.
    void depend_on_constants(ExprId expr);

    // ----- What the tables and the tree say -----
    [[nodiscard]] const SyntaxTree& tree() const noexcept;
    [[nodiscard]] const ModuleTypes& tables() const noexcept;
    [[nodiscard]] const ExprInfo& info(ExprId expr) const;
    [[nodiscard]] Span span_of(ExprId expr) const noexcept;
    // The span of what the expression holds when it has parentheses around it: they make no
    // instruction, so a read, a view or a value that they hold starts at the inner expression.
    [[nodiscard]] Span value_span(ExprId expr) const noexcept;
    [[nodiscard]] std::string_view spelled(Span span) const;
    // Whether the expression is a name of a binding or self alone, in parentheses or not.
    [[nodiscard]] bool is_bare_binding(ExprId expr) const;
    // Whether a binding symbol is a const statement, which has no storage.
    [[nodiscard]] bool is_local_const(names::SymbolId symbol) const;

    std::reference_wrapper<const SourceMap> map_;
    std::reference_wrapper<const names::Package> package_;
    std::reference_wrapper<const names::Resolution> resolution_;
    std::reference_wrapper<const Analysis> analysis_;
    names::Queries queries_;
    Modes modes_;
    TypeRef boolean_{};     // of what a loop compares
    TypeRef handed_off_{};  // of a type that the tables do not give
    TypeRef usize_{};       // of a length and of a bound
    // By struct, found as literals need them.
    std::map<names::SymbolId, std::vector<names::SymbolId>> defaulted_;

    BodyState state_;
};

}  // namespace nex::analysis::flow::detail
