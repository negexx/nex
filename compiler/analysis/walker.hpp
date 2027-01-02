// The engine that types the bodies. One stack holds what is left to do: an item is an expression or
// a statement with a step number and, for an expression, the type that is expected of it. A node
// that has children pushes itself at its next step and then the children, so each child has its
// ExprInfo before its parent resumes. Nothing recurses.
//
// walker.cpp has the stack, the bodies and the shared checks, requirements.cpp the constants in
// the order that they need each other, array lengths and comptime assert, sources.cpp synthesizes,
// expressions.cpp the literals and names, operators.cpp the operators and conditions, calls.cpp
// the calls and conversions, generics.cpp the steps of generic calls, aggregates.cpp members, cases
// and struct literals, arrays.cpp array literals, indexes and the forming of views, patterns.cpp
// match and its patterns, results.cpp ?, catch, throw and return, and statements.cpp the other
// statements. Every node kind has an overload of expression() or statement(), so a new kind does
// not compile until it has one. Once a body is typed, handling.cpp checks that its results are
// handled. work.hpp has the items of the stack that stand for a node. The rules that need no walk
// keep their own answers: block_endings.hpp, copy_types.hpp, member_tables.hpp, signatures.hpp and
// bindings.hpp, which binds and substitutes type parameters. inference.hpp has the state of the
// generic calls under way, and requirements.hpp that of the search over what constants need. The
// instance step that follows the bodies is instances.hpp. Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/bindings.hpp"  // IWYU pragma: export
#include "analysis/block_endings.hpp"
#include "analysis/constant_table.hpp"
#include "analysis/constants.hpp"
#include "analysis/context.hpp"
#include "analysis/copy_types.hpp"
#include "analysis/exhaustiveness.hpp"
#include "analysis/flat_map.hpp"
#include "analysis/handling.hpp"
#include "analysis/inference.hpp"  // IWYU pragma: export
#include "analysis/member_tables.hpp"
#include "analysis/needs.hpp"
#include "analysis/requirements.hpp"
#include "analysis/signatures.hpp"  // IWYU pragma: export
#include "analysis/work.hpp"        // IWYU pragma: export
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

// Where the type of an expression can come from (spec, Expected and synthesized types): integer
// literals and untyped constants alone, float ones among them, the context, or the expression
// itself. Of the parts of an operator, the greatest decides.
enum class Source : std::uint8_t { integers, floats, context, itself };

// What is walked, which decides what return, ? and throw can do in it.
enum class BodyKind : std::uint8_t { function, test, constant, field_default };

// The body that the walk is inside.
struct Body {
    names::ModuleId module;
    TypeRef result;                    // what return takes: void in a test and a constant
    std::optional<TypeRef> self_type;  // of the receiver, in a method that has one
    std::optional<TypeRef> thrown = std::nullopt;  // E of throws(E)
    // The error that ? returns with: E of throws(E), or of a Result that is written as the result.
    std::optional<TypeRef> propagated = std::nullopt;
    // Of a function or method: its symbol, whose parameters and receiver say what a return of a
    // part of one needs, and whose type parameters the names in the body stand for.
    std::optional<names::SymbolId> function = std::nullopt;
    // Of a field default or a drop block: the struct, whose type parameters the names in it stand
    // for.
    std::optional<names::SymbolId> owner = std::nullopt;
    BodyKind kind{BodyKind::function};
};

// Finds the sources of expressions before they are asked for. What one cannot be found without is
// typed first: the receiver of a method call that name resolution does not name, which has its
// type from a generic call, or the scrutinee of a match, whose bindings are needed in its arms.
struct SourcesWork {
    std::vector<ExprRef> stack;  // what is left to look at
};

using Work = std::variant<ExprWork, StmtWork, SourcesWork, LengthWork, FillWork>;

// An operator between two operands: a binary expression, or a compound assignment.
struct Operation {
    BinaryOp op{};
    TokenKind token{};  // as it is written, such as += for a compound assignment
    ExprId lhs;
    ExprId rhs;
    Span at;  // of the expression or the statement
};

// What a shape says beside its parts.
struct ShapeRules {
    Source base{Source::itself};  // the source where there are no parts
    bool negated{};               // then a wide part does not make the whole wide
    bool array{};                 // an array literal with elements
    bool passes_array{};          // a match or parentheses: an array where a part is one
    // Of a use of a constant that has a value: whether that has an integer over i64.
    std::optional<bool> constant_wide;
    bool constant_use{};  // the parts are the initializer of a constant that it names
    bool wraps{};         // it puts what its parts give into a type of its own, as Option.some does
    bool unwraps{};       // it takes that out again, as ? and catch do
};

// The parts that decide the source of an expression, and how they do.
struct Shape : ShapeRules {
    std::vector<ExprRef> parts;
    // Of a generic call, the end of each group of parts. A group holds the arguments that fix one
    // type parameter of the result: the source of the whole is that of the weakest group, or base
    // when that is weaker, and of one group that of its strongest part.
    std::vector<std::size_t> groups;
    std::optional<ExprId> waits;  // what must be typed before the parts are known
    std::optional<ExprId> binds;  // a match whose patterns are bound before the parts are
};

// A shape that took lookups, kept while the sources of its parts are found: where its parts and
// groups begin in KeptShapes, whose last ones are those of the last shape.
struct KeptShape {
    ShapeRules rules;
    std::size_t depth{};  // of the stack, with the expression on top
    std::size_t parts{};
    std::size_t groups{};
};

struct KeptShapes {
    std::vector<KeptShape> shapes;  // the innermost last
    std::vector<ExprRef> parts;
    std::vector<std::size_t> groups;  // as in Shape: counted from the first part of the shape
};

// The storage of the searches for sources, which each one leaves as it found it. A search that
// begins inside another adds to it.
struct SourceSearch {
    std::vector<ExprRef> stack;  // what is left to look at
    KeptShapes kept;
    Shape shape;  // of the expression that is looked at, for its vectors
};

// What synthesizes has found of one expression. There is one for each expression of the package,
// so its fields are bit-fields.
struct SourceMark {
    Source source : 2 {};  // once found is set
    bool found : 1 {};
    bool open : 1 {};            // its parts are being found
    bool waited : 1 {};          // a source waited for it: with no type yet, it is being typed
    bool wide : 1 {};            // an integer literal in it is beyond i64: literals that nothing
                                 // types are u64
    bool array : 1 {};           // an array literal with elements, or a match of one
    bool patterns_bound : 1 {};  // of a match
    // Literals give a type here: the source is theirs, or it is the context and literals fix a
    // part that is put together with what needs one.
    bool literals : 1 {};
    // Literals in it are inside a type of their own, such as Option: no scalar is its type, so it
    // can lead, and cannot be asked for the default of a literal.
    bool wraps : 1 {};
};

static_assert(sizeof(SourceMark) <= 2);

// The source that the mark has, or that of a value with a type of its own where it is not found.
[[nodiscard]] constexpr Source source_in(const SourceMark& mark) noexcept {
    return mark.found ? mark.source : Source::itself;
}

constexpr void set_source(SourceMark& mark, Source source) noexcept {
    mark.source = source;
    mark.found = true;
}

// What the values that have to be of one type say of it, where it is not solved or a part of it
// is not.
struct Agreement {
    TypeRef type;  // handed_off where no value has said anything
    // Of the values that are numbers and took the handed-off type: integers or floats.
    std::optional<Source> numbers = std::nullopt;
    // At a view site, the first value that can be viewed and the first that cannot.
    std::optional<TypeRef> viewable = std::nullopt;
    std::optional<TypeRef> unviewable = std::nullopt;
    bool cased{};  // a case written with a dot is among the values
};

// A case that holds one value, `some`, `ok` or `err`, around what it is given.
struct Wrapping {
    TypeKind kind{TypeKind::option};  // or result
    bool failure{};                   // it holds the error of a Result
    ExprId payload;
};

// The variable that an assignment gives a value to, whose type is that of its initializer, and the
// number of indexes between it and the place.
struct AssignedLocal {
    StmtId stmt;
    names::SymbolId symbol;
    std::size_t depth{};
};

// The patterns of a match, as they are typed.
struct PatternTyping {
    std::vector<PatternShape> shapes;
    bool checkable{
        true};  // false after a mistake or a scrutinee with no type: no case is then missing
};

// A pattern that is to be matched against a type, and its shape.
struct PatternItem {
    PatternId pattern;
    TypeRef type;
    std::uint32_t shape{};
};

// The kinds that .case can name a case of, though AllocError and IoError describe none. They are
// what a match takes (R6).
[[nodiscard]] constexpr bool has_cases(TypeKind kind) noexcept {
    using enum TypeKind;
    return kind == enumeration || kind == option || kind == result || kind == alloc_error ||
           kind == io_error;
}

// A case as a pattern writes it, and the types of its values.
struct NamedCase {
    std::string_view name;
    std::span<const TypeRef> payload;
};

// The segment at a position of a path.
[[nodiscard]] inline Span segment_at(const SegmentList& segments, std::size_t index) noexcept {
    return segments[static_cast<std::ptrdiff_t>(index)];
}

// What name resolution says of one name.
struct FoundName {
    std::optional<names::SymbolId> symbol;       // what it resolved to
    std::optional<names::DeferReason> deferred;  // why it was left to the checker
};

// The segment of a path that names a value, with only types and modules before it.
struct ValueHead {
    std::size_t index{};
    names::SymbolId symbol;
};

// The number of arguments that the callee takes.
[[nodiscard]] inline std::size_t arity_of(const Callee& callee) noexcept {
    if (callee.form == CallForm::parameters) {
        return callee.params.size();
    }
    return callee.form == CallForm::expect_equal || callee.form == CallForm::expect_error ? 2 : 1;
}

// A field or an instance method that a type holds. The type of a method is what a call of it gives,
// Result<T, E> for one that throws.
struct FoundMember {
    Target target;
    TypeRef type;
    bool method{};
};

// A case that an expression names, with the type that it makes and the types of its payload.
struct CaseUse {
    names::SymbolId symbol;
    TypeRef type;
    std::span<const TypeRef> payload;
    bool wraps{};  // Option.some with no T to take
    // Of a case of a generic enum with no type arguments to take, which the use infers: type and
    // payload are then as declared.
    std::optional<std::reference_wrapper<const GenericSignature>> generic = std::nullopt;
};

class Walker final : public LengthsAndCopies {
public:
    // Registers itself in the context, which asks it from then on: it must live for as long as the
    // context is used.
    Walker(Context& context, Learned& learned);
    Walker(const Walker&) = delete;
    Walker(Walker&&) = delete;
    Walker& operator=(const Walker&) = delete;
    Walker& operator=(Walker&&) = delete;
    ~Walker() = default;

    // Types the module constants and field defaults, each after what it needs
    // (requirements.cpp).
    void check_constants();
    // Types the functions, methods, comptime asserts and tests of every module.
    void check_bodies();

    // Whether a constant or a length read what was not typed, which was not known to be needed: all
    // is then to be typed again, with what has been learnt.
    [[nodiscard]] bool missed_a_need() const noexcept { return missed_; }

    // The instance step, after check_bodies (instances.hpp).
    void list_instances();

    // Types the lengths of Context::units, each after what it needs (requirements.cpp).
    void resolve_lengths() override;
    // The value of an array length that is not a literal, whose constants are typed and evaluated
    // by now (requirements.cpp). It is typed where no statement has typed it. Where there is no
    // value, the kind of the type of the array: error, or handed_off where the length reads what
    // has no type, which is then handed_off too.
    [[nodiscard]] std::expected<std::uint64_t, TypeKind>
    array_length(names::ModuleId module, ExprId length, Placement placement) override;

    // Whether the type is Copy (is_copy), for what the declarations are checked against.
    [[nodiscard]] bool copyable(TypeRef type) override { return is_copy(type); }

    // The values of the constants, once all are checked.
    [[nodiscard]] ConstantTable constants() const { return evaluator_.table(); }

    // What has evaluated them, and the lengths and conditions.
    [[nodiscard]] const Evaluator& evaluator() const noexcept { return evaluator_; }

private:
    // The bodies (walker.cpp).
    void check_item(names::ModuleId module, DeclId id);
    void check_function(names::ModuleId module, FnId fn);
    void check_drop_block(names::ModuleId module, MemberId member, StmtId block);
    // Sets conditional_ to the type parameters of the function or the struct, and of the struct
    // that declares the function, that count as results.
    void set_conditional(names::SymbolId declared);
    // NX0504 where a path reaches the } of a function body that needs a value.
    void check_closing_brace(StmtId block);
    void check_field_default(names::ModuleId module, MemberId member, ExprId value);
    void check_test(names::ModuleId module, StmtId body);

    // The stack (walker.cpp).
    // Empties Context::written of the expressions and written types that were typed before. Only
    // where no use is under way, as a use holds places in the log of expressions.
    void empty_logs() noexcept;
    void run();
    void step(const ExprWork& work);
    void step(const StmtWork& work);
    void step(SourcesWork& work);
    void step(const LengthWork& work);
    // Puts the node back at its next step. What is pushed after it runs before it, the last first.
    void resume(const ExprWork& work);
    void resume(const StmtWork& work);
    void push(ExprId expr, std::optional<TypeRef> expected = std::nullopt,
              ViewSite site = ViewSite::none, bool returned = false);
    void push(StmtId stmt);

    // The shared checks and lookups (walker.cpp).
    // D1 and D2: reports the code at the span when a value of actual cannot be where expected is
    // asked for. error and handed_off go with every type.
    void require(TypeRef actual, TypeRef expected, Span at, DiagnosticCode code);
    // Where values are joined into one type, takes into joined the lengths that actual knows and
    // joined leaves open, where actual goes with joined, as such or as a view of it. Those
    // that follow are then compared with them, so their order does not matter.
    void join_lengths(TypeRef& joined, TypeRef actual);
    // The agreement of the values that are joined into the type, where it holds handed_off.
    [[nodiscard]] std::optional<Agreement> agreement_of(TypeRef type) const;
    // join_lengths(), and then agree() where there is an agreement and the value goes with joined.
    // spread: the elements of the value are what is joined.
    void join_value(TypeRef& joined, std::optional<Agreement>& agreed, ExprId value, TypeRef actual,
                    bool spread, bool views = false);
    // Where a value that says it is of said is one of those that have to be of one type, which
    // holds handed_off: NX0401 where no type takes it and those before it. views: the values stand
    // where a view may be formed, so those that can be viewed are not compared with one another.
    void agree(Agreement& agreed, ExprId value, TypeRef said, bool views);
    // NX0401, and false, where a case written with a dot and a value of a type that has no cases
    // are among them.
    [[nodiscard]] bool agree_case(Agreement& agreed, ExprId value, TypeRef given);
    // At a view site: NX0401 where the value and one before it differ in whether they can be
    // viewed. Says whether what it is of is still to be compared.
    [[nodiscard]] bool agree_sort(Agreement& agreed, ExprId value, TypeRef given, bool viewable);
    // What the value says of its type: what it was typed as, with what its parts say where that
    // leaves them unsolved. It changes no recorded type.
    [[nodiscard]] TypeRef said_of(ExprId value);
    void record_said(ExprId expr, TypeRef said, TypeRef typed);
    // record_said() for an array literal, whose elements the agreement is of.
    void record_elements_said(ExprId literal, TypeData array, TypeRef typed,
                              const std::optional<Agreement>& agreed);
    [[nodiscard]] std::optional<Wrapping> wrapping(ExprId value);
    [[nodiscard]] TypeRef wrapped(const Wrapping& wrap, TypeRef said);
    [[nodiscard]] bool is_dot_case(ExprId value) const noexcept;
    // Whether a value that literals give a type is one number, and not what holds some.
    [[nodiscard]] bool is_number_form(ExprId value) const;
    // require() at a place that can form a view from the value, which then records it (arrays.cpp).
    void require_at(ExprId value, TypeRef expected, ViewSite site, Span at, DiagnosticCode code);
    // Records the view that is formed from an owner for a place of the expected type; false where
    // none is formed there.
    bool form_view(ExprId value, TypeRef expected, ViewSite site);
    void report(DiagnosticCode code, Span at, std::string message);
    // NX0401 and the like, "expected `A`, found `B`": spelled once for each pair of types.
    void report_mismatch(DiagnosticCode code, Span at, TypeRef expected, TypeRef actual);
    // Whether a value of actual may stand where expected is wanted. Found once for each pair.
    [[nodiscard]] bool goes_with(TypeRef actual, TypeRef expected);
    [[nodiscard]] const SyntaxTree& syntax() const noexcept;  // of the body's module
    [[nodiscard]] ModuleTypes& tables() noexcept;             // of the body's module
    [[nodiscard]] Span span_of(ExprId expr) const noexcept;
    [[nodiscard]] ExprId without_parentheses(ExprId expr) const noexcept;
    [[nodiscard]] TypeRef of(TypeKind kind);
    [[nodiscard]] const TypeData& data_of(TypeRef type) const noexcept;
    [[nodiscard]] TypeTable& type_table() const noexcept;
    [[nodiscard]] TypeKind kind_of(TypeRef type) const noexcept;
    [[nodiscard]] std::string spell(TypeRef type) const;
    [[nodiscard]] TypeRef type_of(ExprId expr);  // error before it is typed
    void set_type(ExprId expr, TypeRef type);
    // Result<success, failure>, or error when either of them is.
    [[nodiscard]] TypeRef result_type(TypeRef success, TypeRef failure);
    // What name resolution says of the name at that span of the body's module. This and each of the
    // three below is one lookup, so what needs two answers looks up once and keeps this.
    [[nodiscard]] FoundName look_up(Span name) const noexcept;
    // The symbol that the name resolved to.
    [[nodiscard]] std::optional<names::SymbolId> resolved(Span name) const noexcept;
    // Why name resolution left the name to the checker; nullopt for one that it resolved.
    [[nodiscard]] std::optional<names::DeferReason> deferred_reason(Span name) const noexcept;
    // Deferred because it names a module, a type or a constraint where a value stands.
    [[nodiscard]] bool names_no_value(Span name) const noexcept;

    // Constants and lengths, in the order that they need each other (requirements.cpp).
    // Notes that no constant and no default is typed yet.
    void await_constants();
    // Adds to missed what the reader read before it was typed, and needs for that.
    void note_missed(NeedNode reader, const std::set<NeedNode>& cycle, Misses& missed);
    // Types and evaluates what the nodes need, and they, where no one has yet.
    void require_needs(std::span<const NeedNode> roots);
    // What the declarations and the typing so far say that the node needs.
    [[nodiscard]] std::vector<NeedArc> arcs_of(NeedNode node);
    // Types the component whose first node is at. False where it missed a need, which is then an
    // arc of the node that read it, and its nodes stay open.
    [[nodiscard]] bool type_component(NeedSearch& search, std::uint32_t at);
    // Types the groups of a component in their order, and then evaluates its constants.
    [[nodiscard]] Misses process_component(std::span<const NeedGroup> groups);
    void evaluate_constants(std::span<const NeedNode> members, const std::set<NeedNode>& cycle,
                            Misses& missed);
    // Says whether the nodes are still to be typed, for the reads that are early.
    void set_pending(std::span<const NeedNode> members, bool pending);
    // Gives the constants of a cycle what their annotations say.
    void declare_broken(std::span<const NeedNode> members, const std::set<NeedNode>& cycle,
                        Misses& missed);
    // Types the node; evaluated says whether a constant is evaluated too.
    void type_node(NeedNode node, bool evaluated);
    // Undoes enough of what typing the nodes wrote that they can be typed again.
    void forget(std::span<const NeedNode> members);
    void check_constant(names::SymbolId constant, bool evaluated);
    // Puts the array lengths of an annotation that are not typed before the work; false where
    // there are none.
    [[nodiscard]] bool awaits_lengths(const StmtWork& work, TypeId written);
    void check_assert(names::ModuleId module, DeclId id, const ComptimeAssert& asserted);
    void verify_assert(ExprId condition, Span at);

    // Where types can come from (sources.cpp).
    // False where the type can only come from the context, or from literals and untyped constants.
    [[nodiscard]] bool synthesizes(ExprId expr);
    // Whether literals give a type in the expression: a binding of one that has no type of its own
    // needs an annotation.
    [[nodiscard]] bool literals_give(ExprId expr);
    [[nodiscard]] Source source_of(ExprRef root);
    // Whether the source is known. That of an expression that no part decides is found here.
    [[nodiscard]] bool source_found(ExprRef at);
    // Looks at what the stack has past that size until every source in it is found. With wait,
    // stops at the first that something must be typed for, and gives that.
    [[nodiscard]] std::optional<ExprId> find_sources(std::vector<ExprRef>& stack, std::size_t from,
                                                     bool wait);
    // Types what a search waits for, before the work that is left of it.
    void push_awaited(ExprId wait);
    // Pushes the work of finding the sources of these, for those that have parts.
    void push_sources(std::span<const ExprId> roots);
    // Finds the sources of these at once. Where something must be typed first, pushes `work`, to be
    // done again, and then what is left of the search.
    [[nodiscard]] bool awaits_sources(const Work& work, std::span<const ExprId> roots);
    // The function or method that a call names, where name resolution does not name that of a path:
    // the method that the type of the receiver has. Sets shape.waits where that type is not known
    // yet.
    [[nodiscard]] std::optional<names::SymbolId> called_function(names::ModuleId module,
                                                                 ExprId callee, Shape& shape);
    [[nodiscard]] std::optional<names::SymbolId> method_named(TypeRef receiver,
                                                              std::string_view name);
    // The static method that the constraints of the type parameter written there give by the name.
    [[nodiscard]] std::optional<names::SymbolId> constraint_static(Span parameter, Span name);
    // Writes the shape of an expression whose source source_found does not find into an empty one.
    void shape_of(Shape& shape, ExprRef at);
    // The shape of a match, of a call and of a path.
    void match_shape(Shape& shape, ExprRef at, const Match& match);
    void call_shape(Shape& shape, names::ModuleId module, const Call& call);
    void path_shape(Shape& shape, names::ModuleId module, const PathExpr& path);
    [[nodiscard]] std::optional<ExprRef> unannotated_initializer(const names::Symbol& named) const;
    // What the initializer of an unannotated constant is asked for: an untyped kind when it is made
    // of literals and untyped constants.
    [[nodiscard]] std::optional<TypeRef> untyped_expected(ExprId init);

    // What the parser skipped is an error.
    void expression(const ExprWork& work, const ErrorExpr& /*skipped*/) {
        set_type(work.expr, of(TypeKind::error));
    }

    static void statement(const StmtWork& /*work*/, const ErrorStmt& /*skipped*/) {}

    // Literals and names (expressions.cpp).
    void expression(const ExprWork& work, const Literal& literal);
    void expression(const ExprWork& work, const Paren& paren);
    void expression(const ExprWork& work, const SelfExpr& self);
    void expression(const ExprWork& work, const PathExpr& path);
    // A path that no value heads: a case, or what is no value. symbol: what its last segment names.
    void type_path(const ExprWork& work, const SegmentList& segments,
                   std::optional<names::SymbolId> symbol);
    // The first segment that names a value, when only types and modules are before it. last: what
    // the last segment was found to be, where the caller has looked it up.
    [[nodiscard]] std::optional<ValueHead>
    find_value(const SegmentList& segments, std::optional<FoundName> last = std::nullopt) const;
    // The position of that segment.
    [[nodiscard]] std::optional<std::size_t> value_head(const SegmentList& segments) const;
    // The type that a use of a constant made of literals takes; wanted is what is asked of it.
    [[nodiscard]] TypeRef typed_constant(names::SymbolId constant, TypeRef type,
                                         std::optional<TypeRef> wanted, Span at);
    // Types a path from the value at head, records its segments and returns the last one. The
    // error is the type of a path that failed.
    [[nodiscard]] std::expected<FoundMember, TypeRef> value_path(ExprId expr,
                                                                 const SegmentList& segments,
                                                                 ValueHead head,
                                                                 std::optional<TypeRef> expected);
    // The record of a path in ModuleTypes::paths, with every segment set to no target and no type,
    // whatever an earlier record says. A path has as many segments at every record.
    [[nodiscard]] std::span<SegmentInfo> fresh_path(ExprId expr, std::size_t segments);
    // What a path that did not resolve gives: NX0301 for a member of a built-in type name that the
    // appendix does not describe (R13).
    [[nodiscard]] TypeRef unresolved_path(const SegmentList& segments);
    // NX0301 for a member that the appendix does not describe, of a built-in type named as it is or
    // through an alias (R13). A built-in type that takes type arguments is no type without them, so
    // none is made: its name stands for it.
    void missing_library_member(names::SymbolId type, Span name);
    // The expected type, where a literal or untyped constant of that class can take it.
    [[nodiscard]] std::optional<TypeRef> taken(std::optional<TypeRef> expected,
                                               bool floating) const noexcept;
    // The type of an integer or float literal, negated or not. NX0403 when it does not fit.
    [[nodiscard]] TypeRef number_type(Span at, ExprId literal, bool negated,
                                      std::optional<TypeRef> expected);
    [[nodiscard]] TypeRef integer_type(Span at, std::string_view text, bool negated,
                                       std::optional<TypeRef> expected);

    // Array literals, indexes and ranges, and the views that are formed (arrays.cpp).
    void expression(const ExprWork& work, const ArrayLiteral& literal);
    // The first step: asks the elements for their types. element: what is expected of them.
    void begin_array(const ExprWork& work, std::span<const ArrayElement> elements,
                     std::optional<TypeRef> element);
    void expression(const ExprWork& work, const Index& index);
    // What the expected type says of the elements of a literal: the element of an array or a view,
    // and what is not known as it is.
    [[nodiscard]] std::optional<TypeRef> expected_element(std::optional<TypeRef> expected) const;
    // Whether the element is a literal whose type says more than its source: a literal of literals.
    [[nodiscard]] bool leads_as_literal(ArrayElement element) const;
    // The element whose type the others take when nothing is expected of them; nullopt where
    // literals and untyped constants alone give it.
    [[nodiscard]] std::optional<ArrayElement> lead_element(std::span<const ArrayElement> elements);
    // The one type of elements that are literals and untyped constants alone (R1).
    [[nodiscard]] TypeRef literal_element(std::span<const ArrayElement> elements);
    void push_elements(std::span<const ArrayElement> elements, TypeRef element);
    // The element that array_of checks the others against; nullopt where an empty literal gives
    // none, which it reports.
    [[nodiscard]] std::optional<TypeRef>
    spread_element(ExprId literal, std::span<const ArrayElement> elements, TypeRef element);
    // The type of a literal whose elements are typed, each checked against the element.
    [[nodiscard]] TypeRef array_of(ExprId literal, std::span<const ArrayElement> elements,
                                   TypeRef element);
    // Whether the type is, or holds, an array of any length, which only an expected type does.
    [[nodiscard]] bool is_open(TypeRef type) const noexcept;
    // [element; _], an array of any length, which is what a spread is asked for.
    [[nodiscard]] TypeRef any_length(TypeRef element);
    // The type of an index or a range, whose base and bounds are typed.
    [[nodiscard]] TypeRef index_type(ExprId expr, const Index& index);
    void check_bounds(TypeRef base, const Index& index);
    // The value of a bound that is constant: an integer literal or a constant name.
    [[nodiscard]] std::optional<std::uint64_t> constant_bound(std::optional<ExprId> bound,
                                                              bool from_end);

    // Whether the type is Copy (copy_types.hpp).
    [[nodiscard]] bool is_copy(TypeRef type) { return copies_.is_copy(type); }

    // get needs a Copy element (NX0401); a type parameter is Copy where it declares it.
    void require_copy_element(TypeRef receiver, ExprId call, std::string_view name);
    // A spread copies the elements of its source, so they are Copy (NX0401).
    void require_copy_spreads(std::span<const ArrayElement> elements, TypeRef element);
    void require_copy_spread(ExprId source, TypeRef element);

    // Operators and what a condition takes (operators.cpp).
    void expression(const ExprWork& work, const Unary& unary);
    void expression(const ExprWork& work, const Binary& binary);
    void logical_operator(const ExprWork& work, const Binary& binary);
    // The type of - over the operand, which is typed.
    [[nodiscard]] TypeRef negated_type(ExprId operand, Span at);
    // What is asked of the one of two operands that is typed first, where both take one type and
    // expected is the type that is asked of them.
    [[nodiscard]] std::optional<TypeRef> shared_expected(ExprId lhs, ExprId rhs,
                                                         std::optional<TypeRef> expected);
    // What literals and untyped constants take together where nothing is expected (R1).
    [[nodiscard]] TypeRef literal_default(Source source, bool wide);
    // Checks the typed operands of an arithmetic operator or a comparison: their one type, or
    // error or handed_off where there is none to check.
    TypeRef check_operands(const Operation& operation);
    // The span of the operator that stands between two operands.
    [[nodiscard]] Span operator_span(ExprId lhs, ExprId rhs, TokenKind token) const;
    void require_condition(ExprId expr);
    // Whether the type is a type parameter that declares Ordered, which gives it the four order
    // comparisons.
    [[nodiscard]] bool orders(TypeRef type);

    // Calls (calls.cpp).
    void expression(const ExprWork& work, const Call& call);
    void begin_call(const ExprWork& work, const Call& call);
    void begin_path_call(const ExprWork& work, const Call& call, const PathExpr& path);
    // A call of a path that begins at a value: a method, or something that is no function.
    void begin_value_path_call(const ExprWork& work, const Call& call, const SegmentList& segments,
                               ValueHead head);
    // After the base of a member callee is typed.
    void begin_member_call(const ExprWork& work, const Call& call, const Member& access);
    void begin_method_call(const ExprWork& work, const Call& call, TypeRef receiver,
                           const FoundMember& method);
    // A static of a built-in type, `owner`, that `before` names.
    void begin_builtin_static_call(const ExprWork& work, const Call& call, names::SymbolId method,
                                   names::SymbolId owner, names::SymbolId before);
    // A method without a receiver, named through its type.
    void begin_static_call(const ExprWork& work, const Call& call, const SegmentList& segments,
                           names::SymbolId method);
    void begin_case_call(const ExprWork& work, const Call& call,
                         const std::expected<CaseUse, TypeRef>& use);
    // expect.equal or expect.error.
    void begin_expect_call(const ExprWork& work, const Call& call, names::SymbolId method);
    void begin_checked_call(const ExprWork& work, const Call& call, const Callee& callee,
                            std::string_view name);
    // Reports each marked argument whose parameter does not have the mode of the word. The modes
    // are those of the parameters, none for a callee that has no parameter with a mode, and the
    // name is that of the callee, empty for a conversion. Only for a call with the right number of
    // arguments.
    void check_markers(const ExprWork& work, const Call& call, std::span<const AccessMode> modes,
                       std::string_view name);
    // Why a word may not stand before the argument at that place.
    [[nodiscard]] std::string marker_refusal(ExprId call, std::size_t at, ArgMarker marker,
                                             std::span<const AccessMode> modes,
                                             std::string_view name);
    // One argument of a `take` parameter, and what is said where it lacks the word.
    void check_take_marker(ExprId call, std::size_t at, CallArg argument);
    [[nodiscard]] std::string missing_take(ExprId call, std::size_t at, ExprId value);
    void report_marker(Span at, std::string message);
    // Of the arguments of `take` parameters: reports a `take` that is missing before a named
    // value that is not Copy, and one before any other value (ADR 0058). Once the arguments are
    // typed, so that their types are known. The modes are as for check_markers.
    void check_take_markers(ExprId call, std::span<const AccessMode> modes,
                            std::span<const CallArg> arguments);
    // Whether the expression names a constant.
    [[nodiscard]] bool is_constant(ExprId expr);
    // Whether the expression is a place: a local, a parameter, `self` or a field of it, then any
    // fields and indexes.
    [[nodiscard]] bool is_named_place(ExprId expr);
    // Whether no word makes a move out of that place legal: an element, a field of a field or of a
    // struct with a drop block, and what is lent or a field of it. Each is refused by MoveRules
    // (NX0210, NX0211), which must hold for whatever this accepts: nothing else is reported.
    [[nodiscard]] bool is_never_movable(ExprId place);
    // Whether the name, or self, that such a place starts at is lent to this body or by a pattern.
    [[nodiscard]] bool is_lent_name(ExprId named);
    // The bindings of the module of this body that a match lends a payload to (ADR 0056). Looked
    // for once, when a marker is missing: a program without that mistake does not pay for it.
    [[nodiscard]] const std::set<names::SymbolId>& lent_bindings();
    [[nodiscard]] bool has_drop_block(TypeRef type);
    // The name of a parameter of the function that the call names, where one is declared.
    [[nodiscard]] std::optional<Span> parameter_name(ExprId call, std::size_t at);
    // A call with nothing to check the arguments against: each is typed with that type, which
    // is error or handed_off and is also the type of the call.
    void skip_call(const ExprWork& work, const Call& call, TypeRef type);
    void finish_call(const ExprWork& work, const Call& call);
    void finish_wraps(const ExprWork& work, const Call& call);
    // Takes into the type of a call that makes an Option or a Result the lengths that its value
    // knows and the type leaves open.
    void join_case_lengths(ExprId call, std::span<const CallArg> arguments);
    // The second argument of expect, once the first is typed.
    void continue_expect(const ExprWork& work, const Call& call, CallForm form);
    void finish_expect(const Call& call, CallForm form);
    // Records what the call and its callee name. The callee has no type.
    void name_callee(const ExprWork& work, const Call& call, const Target& target);
    // Gives the callee and the parentheses round it a type.
    void set_callee_type(ExprId callee, TypeRef type);
    // T(x) for a scalar T.
    void begin_conversion(const ExprWork& work, const Call& call, TypeRef target);
    void finish_conversion(const ExprWork& work, const Call& call, TypeRef target);
    // The scalar type that a call of this type name converts to; nullopt for any other type.
    [[nodiscard]] std::optional<TypeRef> conversion_target(names::SymbolId type);
    void not_a_function(const ExprWork& work, const Call& call);
    // The function or method that the symbol declares; nullopt for one with no signature.
    [[nodiscard]] std::optional<Callee> callee_of(names::SymbolId function);
    [[nodiscard]] bool printable(TypeRef type);

    // Generic calls (generics.cpp).
    // The source of a use of a generic declaration, where the arguments decide it.
    static void generic_shape(Shape& shape, const GenericSignature& signature,
                              names::ModuleId module, std::span<const CallArg> arguments);
    // The declared type of the field, with the type arguments of the receiver.
    [[nodiscard]] TypeRef member_type(TypeRef receiver, names::SymbolId field);
    // The type of the parameter of a call, with what the inference binds.
    [[nodiscard]] TypeRef parameter_type(const Bindings& from, TypeRef parameter);
    [[nodiscard]] ViewSite view_parameter_site(const Callee& callee, std::size_t at) const noexcept;
    // The arguments of a call, the values of a struct literal or the payload of a case.
    void begin_generic_call(const ExprWork& work, std::span<const CallArg> arguments,
                            const Callee& callee, const GenericSignature& signature);
    // The type of an argument, with each part that was unsolved as it was typed taken from what
    // its values say: a value is typed before a parameter of what is called is fixed.
    [[nodiscard]] TypeRef given_by(ExprId argument);
    // After the arguments that are independent of each other, and after each of the others.
    void continue_generic_call(const ExprWork& work, std::span<const CallArg> arguments);
    // Once the sources of the arguments are found: orders the pending ones and types the others.
    void arrange_generic_call(const ExprWork& work, std::span<const CallArg> arguments,
                              Inference& inference, const Callee& callee);
    void solve(const ExprWork& work, std::span<const CallArg> arguments, Inference& inference,
               const Callee& callee);
    // A case of a generic enum that holds nothing, which has nothing to wait for.
    void infer_case(const ExprWork& work, const CaseUse& use);
    // What is asked of an argument that has no type of its own.
    [[nodiscard]] std::optional<TypeRef> asked_of(const Inference& inference, TypeRef parameter,
                                                  ExprId argument);
    void report_argument(const Inference& inference, TypeRef parameter, ExprId argument);
    // agree() for the arguments of parameters of one type.
    void agree_arguments(const Callee& callee, const GenericSignature& signature,
                         std::span<const CallArg> arguments);
    void finish_generic_call(const ExprWork& work, std::span<const CallArg> arguments);
    // Makes each parameter that nothing fixes error, with one NX0405 for the use unless it has a
    // mistake already. What is bound to a type that is deferred elsewhere is left as it is.
    void close_unfixed(const ExprWork& work, std::span<const CallArg> arguments,
                       Inference& inference);
    // The NX0405 of a use for the parameter at the position.
    void report_unfixed(const ExprWork& work, const GenericSignature& signature,
                        std::size_t position);
    // poisoned: an argument or the expected type is error, so what depends on it is.
    [[nodiscard]] TypeRef generic_result(Inference& inference, TypeRef declared, bool poisoned);
    // Whether the expected type has parts that the use around may still solve.
    [[nodiscard]] bool may_be_solved(std::optional<TypeRef> expected) const;
    // Keeps a use whose expected type is not solved until the fill of the use around it.
    void suspend(const ExprWork& work, std::span<const CallArg> arguments, bool poisoned);
    // Checks and records a use whose expected type is final, and adds its arguments to parts.
    void conclude(const ExprWork& use, const Callee& callee, Inference& inference,
                  std::span<const CallArg> arguments, std::vector<Filling>& parts);
    // Adds the arguments of a concluded use that are still to be filled, the last first.
    void add_parts(const Callee& callee, const Inference& inference,
                   std::span<const CallArg> arguments, bool quiet, std::vector<Filling>& parts);
    void resume_use(Suspended& use, const Filling& part, std::vector<Filling>& parts);
    // Takes each solved type to an expression and to what gives it its value: what was typed with
    // a part not solved takes it, a suspended use is concluded and a case that could not be named
    // is typed. It stops at a concluded use, which has filled its own.
    void fill(std::vector<Filling>& parts);
    void fill_node(const Filling& part, std::vector<Filling>& parts);
    // An array literal that a spread left with no type: its parts are filled, and it is then typed
    // from them, so that it never takes a type that an array literal cannot have.
    void fill_untyped_array(const Filling& part, const ArrayLiteral& literal,
                            std::vector<Filling>& parts);
    void rejoin_array(const Filling& part);
    // The parts that give the expression its value, each with the type that it has in that of the
    // expression.
    void fill_parts(const Filling& part, TypeRef type, bool holed, std::vector<Filling>& parts);
    void fill_case(const Filling& part, const Call& node, TypeRef type, bool holed,
                   std::vector<Filling>& parts);
    // Of an array literal, each element of which has the element type.
    void fill_elements(const Filling& part, const ArrayLiteral& literal, TypeRef type, bool holed,
                       std::vector<Filling>& parts);
    // Of an index, a range of it, or the fields of a struct literal.
    void fill_indexed(const Filling& part, const Index& index, TypeRef type, bool holed,
                      std::vector<Filling>& parts);
    void fill_catch(const Filling& part, const CatchExpr& caught, TypeRef type, bool holed,
                    std::vector<Filling>& parts);
    void fill_fields(const Filling& part, const StructLiteral& literal, TypeRef type, bool holed,
                     std::vector<Filling>& parts);
    // The result type of the operand of a `?` or `catch` that gives this success value.
    [[nodiscard]] TypeRef with_success(TypeRef success, ExprId operand);
    // Gives a literal number, negated or not, the type that it takes now; false for another.
    [[nodiscard]] bool fill_number(const Filling& part);
    void fill_operator(const Filling& part, std::vector<Filling>& parts);
    // NX0401 where the expression, which was compared with a type that was not solved, is not of
    // the solved one.
    void check_filled(const Filling& part);
    // What holds elements as holder does, with that element.
    [[nodiscard]] TypeRef of_elements(TypeRef holder, TypeRef element);
    // Records another type for an expression that is typed; a view formed of it stays.
    void retype(ExprId expr, TypeRef type);
    // Types a case again, with the type that says what it names.
    void type_again(const Filling& part);
    void step(const FillWork& work);
    // Makes error what a mistake has left unsolved in the records of the expressions written
    // since that many.
    void close_records(std::size_t since);
    [[nodiscard]] std::optional<ExprId> first_open(std::size_t since);
    // At the end of a use: types again the handler of each catch whose failure the use has solved,
    // before the net, and keeps what was reported of the others. Says whether it pushed any, with
    // the net pushed below them.
    [[nodiscard]] bool retype_catches(const FillWork& net);
    // Keeps what the handlers that were typed again reported first, where they did not report it
    // again.
    void keep_held(const FillWork& net);
    // Forgets what was typed of the expressions after the first and up to the last, which are those
    // of a handler, and what waits in them.
    void take_back(ExprId after, ExprId last);
    // Records the type arguments that the use at the expression has, in ModuleTypes::generic_uses.
    // It answers the use when it is new or differs from the one recorded before for the expression.
    [[nodiscard]] std::optional<GenericUse> record_use(ExprId at, const Inference& inference);
    // Whether the owner's type arguments of a method, case or literal are given: by the receiver,
    // or by an expected type that has them, so that they are checked where that is written.
    [[nodiscard]] bool owner_is_given(const ExprWork& use, const Inference& inference,
                                      const GenericUse& recorded) const;

    // Members, cases and struct literals (aggregates.cpp).
    void expression(const ExprWork& work, const Member& access);
    void expression(const ExprWork& work, const ContextCase& name);
    void expression(const ExprWork& work, const StructLiteral& literal);
    // The field or instance method of that name that a type holds, a built-in one included;
    // nullopt when it holds none. Its type has the type arguments of the receiver in place of the
    // parameters of the struct. Reports nothing.
    [[nodiscard]] std::optional<FoundMember> member(TypeRef receiver, std::string_view name);
    // member(), with what a lookup that fails means: NX0301 or NX0302, or, on a type that a use has
    // not solved, no type yet (unsolved). The error is the type that the expression then has.
    [[nodiscard]] std::expected<FoundMember, TypeRef> value_member(TypeRef receiver, Span name);
    // The interface method of that name, instance or static, that the constraints of the type
    // parameter give (spec, Inside a generic body). Where `at` is given, NX0401 is reported at it
    // where two constraints give different signatures, and NX0301 where none gives the name.
    [[nodiscard]] std::optional<FoundMember>
    constraint_member(TypeRef parameter, std::string_view name, bool is_static,
                      std::optional<Span> at = std::nullopt);
    // The type parameter that a name in the body stands for: one of the function, or of the struct
    // that declares it.
    [[nodiscard]] std::optional<TypeRef> generic_named(Span name);
    // Records the use of an interface method through a constraint (S12): the receiver type is the
    // one type argument, and the method's own arguments are `arguments`.
    void record_constraint_use(ExprId at, names::SymbolId method, TypeRef parameter,
                               ListRef arguments);
    // T.f(...) through the constraints of the type parameter T.
    void begin_constraint_static_call(const ExprWork& work, const Call& call, TypeRef parameter,
                                      Span name);
    // Marks a callee as made on the type parameter, and records its use where it has no generic
    // parameter of its own.
    void mark_constrained(const ExprWork& work, names::SymbolId method, TypeRef parameter,
                          Callee& callee);
    // The symbol whose namespace holds the members of a type.
    [[nodiscard]] std::optional<names::SymbolId> owner_of(TypeRef type) const;
    // A generic struct or enum that is not the one of its own declaration.
    [[nodiscard]] bool substitutes(TypeRef type) const;
    // NX0301, once for each module, type and name, at the first in the source order.
    void missing_member(TypeRef type, Span name);
    // Whether this use of a missing member is the one to report. The caller then reports it at
    // once.
    [[nodiscard]] bool first_missing(TypeKind kind, std::optional<names::SymbolId> symbol,
                                     Span name);
    // In these, given is the number of values that the use gives the case.
    // The case that .name names where expected is asked for.
    [[nodiscard]] std::expected<CaseUse, TypeRef> context_case(std::optional<TypeRef> expected,
                                                               Span name, std::size_t given);
    // The case that a path names.
    [[nodiscard]] std::expected<CaseUse, TypeRef> path_case(std::optional<TypeRef> expected,
                                                            const SegmentList& segments,
                                                            names::SymbolId name,
                                                            std::size_t given);
    [[nodiscard]] CaseUse case_of(TypeRef type, names::SymbolId name, std::size_t given);
    // The payload of a declared case, with the type arguments of the enum in place: made once for
    // each case and type. A use that gives another number of values is a mistake, for which the
    // payload is as declared, so that it costs nothing for the type.
    [[nodiscard]] std::span<const TypeRef> case_payload(TypeRef type, names::SymbolId name,
                                                        std::size_t given);
    // A case that is declared with no payload. some, ok and err are declared with one, so .ok()
    // stays the success of Result<void, E>.
    [[nodiscard]] bool declares_no_payload(names::SymbolId name) const;
    // Records the type arguments of a use whose type is an instance of a generic struct or enum,
    // at the expression that makes it.
    void record_instance(ExprId at, TypeRef type);
    // A case that is not called.
    void case_value(const ExprWork& work, const std::expected<CaseUse, TypeRef>& use);
    // The type of a construct that needs a type which a generic use has not solved: unsolved too
    // inside the use, whose end reports what nothing solves (NX0405), and error with no use around,
    // where what made the type unknown is reported already.
    [[nodiscard]] TypeRef unsolved();
    void note_unnamed(ExprId expr, TypeRef type);
    // Whether the case takes no arguments from the expected type, which is not solved.
    [[nodiscard]] bool awaits_inference(TypeRef expected, names::SymbolId name) const;
    // The case of a generic enum, whose arguments are inferred.
    [[nodiscard]] CaseUse generic_case(names::SymbolId name);
    // The struct of a literal whose type arguments the literal infers: a generic one that no alias
    // names.
    [[nodiscard]] std::optional<names::SymbolId> inferred_struct(names::ModuleId module,
                                                                 const StructLiteral& literal);
    void begin_literal(const ExprWork& work, const StructLiteral& literal);
    // The literal as a call of the constructor, whose arguments are the values of its known fields.
    void infer_literal(const ExprWork& work, names::SymbolId structure, const FieldInitList& fields,
                       std::span<const std::optional<names::SymbolId>> initialized, bool complete);
    // The source of a literal that infers its arguments.
    void literal_shape(Shape& shape, names::ModuleId module, const StructLiteral& literal);
    // A literal whose path names no struct: its values are typed, with no field to ask for.
    void literal_of_no_struct(const ExprWork& work, const StructLiteral& literal);
    void finish_literal(const ExprWork& work, const StructLiteral& literal);
    // The type of a field of a literal of that type.
    [[nodiscard]] TypeRef field_of(TypeRef structure, names::SymbolId field);
    // The struct that the path of a literal names.
    [[nodiscard]] std::optional<names::SymbolId> literal_struct(const StructLiteral& literal) const;
    // The field that each initializer gives a value; nullopt for an unknown or a repeated one.
    [[nodiscard]] std::vector<std::optional<names::SymbolId>>
    initialized_fields(names::SymbolId structure, const FieldInitList& fields) const;
    [[nodiscard]] bool has_default(names::SymbolId field) const;
    // The fields with no default, in source order. Found once for each struct.
    [[nodiscard]] const std::vector<names::SymbolId>& required_fields(names::SymbolId structure);

    // Matches (patterns.cpp).
    void expression(const ExprWork& work, const Match& match);
    [[nodiscard]] bool starts_arms(const ExprWork& work, std::span<const ArrayElement> bodies);
    void join_arms(const ExprWork& work, std::span<const ArrayElement> arms, TypeRef type);
    void expression(const ExprWork& work, const BlockExpr& block);
    // Whether an arm is a block that cannot complete, which adds no type. The block is typed.
    [[nodiscard]] bool leaves(ExprId body);
    // The arms that give the match its type where one of them leaves; empty where all of them give
    // it, which they also do where each one leaves.
    [[nodiscard]] std::vector<ArrayElement> staying_arms(std::span<const ArrayElement> bodies);
    // The arm whose type the others take when nothing is expected; nullopt where literals and
    // untyped constants alone give it.
    [[nodiscard]] std::optional<ExprId> lead_arm(std::span<const ArrayElement> bodies);
    [[nodiscard]] TypeRef arm_type(const ExprWork& work, std::span<const ArrayElement> bodies);
    // The one type of the arms of a returned match where the result takes none of them.
    [[nodiscard]] std::optional<TypeRef> wrong_arm_type(std::span<const ArrayElement> bodies,
                                                        TypeRef expected, ViewSite site);
    void push_arms(std::span<const ArrayElement> bodies, TypeRef type, ViewSite site,
                   bool returned);
    // Whether the arms of a match can form a view that the use around it finds.
    [[nodiscard]] bool may_view_later(TypeRef type, ViewSite site) const noexcept;
    // Types the patterns of a match, whose scrutinee is typed, and checks that they cover it.
    void bind_patterns(ExprId expr);
    // A value of the type that is missing, written as a pattern and cut short where it is long.
    [[nodiscard]] std::string missing_pattern(std::vector<Witness> missing, TypeRef type);
    // The case at a position of a type that has cases.
    [[nodiscard]] NamedCase case_at(TypeRef type, std::uint32_t position);
    [[nodiscard]] TypeRef scrutinee_type(ExprId scrutinee, PatternTyping& typing);
    [[nodiscard]] std::uint32_t type_pattern(PatternId pattern, TypeRef type,
                                             PatternTyping& typing);
    void bind_pattern(PatternId pattern, TypeRef type);
    void case_pattern(const PatternItem& item, const CasePattern& node,
                      std::vector<PatternItem>& stack, PatternTyping& typing);
    [[nodiscard]] std::expected<CaseUse, TypeRef> pattern_case(const CasePattern& node,
                                                               TypeRef type);
    // The number of cases of a declared enum.
    [[nodiscard]] std::uint32_t case_count(names::SymbolId enumeration) const;

    // Results, throw and return (results.cpp).
    void expression(const ExprWork& work, const Propagate& propagate);
    void expression(const ExprWork& work, const CatchExpr& node);
    void statement(const StmtWork& work, const Throw& node);
    void statement(const StmtWork& work, const Return& value);
    // .name, or a path whose last segment names a case, one that its enum does not have included.
    [[nodiscard]] bool writes_case(names::ModuleId module, ExprId named) const;
    // A call, through parentheses, of no case.
    [[nodiscard]] bool calls_function(names::ModuleId module, ExprId expr) const;
    // What is asked of the call before ? or catch, where a success is expected of the whole.
    [[nodiscard]] std::optional<TypeRef>
    asked_of_result(ExprId operand, std::optional<TypeRef> success, TypeRef failure);
    [[nodiscard]] TypeRef propagated_type(ExprId expr, ExprId operand);
    // The `from` case of the error type that takes exactly the failure, or none.
    [[nodiscard]] std::optional<names::SymbolId> from_case(TypeRef error, TypeRef failure);
    void report_failure(Span at, TypeRef error, TypeRef failure);
    [[nodiscard]] std::pair<TypeRef, TypeRef> caught_types(ExprId caught);
    // Records the type of the |name| of a catch.
    void bind_error(ExprId expr, TypeRef type);
    void check_handler_block(ExprId handler, StmtId block, TypeRef success);
    void check_fallback(const ExprWork& work, ExprId fallback);
    // What a thrown value names: the callee of a call, else the value itself.
    [[nodiscard]] ExprId thrown_name(ExprId thrown) const noexcept;
    [[nodiscard]] bool wrong_case(ExprId thrown, TypeRef failure);
    void skip_thrown(ExprId thrown);
    // False where the call is not of a thrown case; else its values are checked for the throw.
    [[nodiscard]] bool check_thrown_case(ExprId call, const Callee& callee,
                                         std::span<const CallArg> arguments);
    // NX0404 where a value of a type parameter that is not Copy is returned from a read or edit
    // parameter, or from a part of one or of self.
    void check_returned(ExprId value);
    // Whether the place is, or is a part of, a parameter that is not taken, or self where the
    // receiver is not taken: for a part of a match or a catch, of any place that it passes on.
    // Iterative.
    [[nodiscard]] bool is_borrowed_place(ExprId place);
    // The same for the name, or self, that a place starts at.
    [[nodiscard]] bool is_borrowed_name(ExprId named);

    // The other statements (statements.cpp).
    void statement(const StmtWork& work, const Binding& binding);
    void statement(const StmtWork& work, const ConstStmt& constant);
    void statement(const StmtWork& work, const Discard& discard);
    void statement(const StmtWork& work, const Assignment& assignment);
    // =, once the place and the value are typed. A variable that was declared without a type has
    // one type, which takes what each value that is assigned to it or to an element of it knows.
    void assign(const Assignment& assignment);
    // +=, -= and the others give a value of the type of the place too.
    void agree_compound(const Assignment& assignment);
    // agree() for a value given to a part of the variable, which holds handed_off. The first one
    // is compared with what the initializer says of that part.
    void agree_assigned(const AssignedLocal& local, TypeRef part, ExprId value);
    [[nodiscard]] std::optional<AssignedLocal> assigned_local(ExprId place) const;
    void statement(const StmtWork& work, const ExprStmt& statement);
    void statement(const StmtWork& work, const BlockStmt& block);
    void statement(const StmtWork& work, const If& branch);
    void statement(const StmtWork& work, const For& loop);
    void statement(const StmtWork& work, const ComptimeAssert& asserted);
    // A let, var or const: the annotation, the initializer and the type of the binding.
    void bind(const StmtWork& work, std::optional<TypeId> written, ExprId init, bool constant);
    // The variable that a let, var, const or for declares.
    [[nodiscard]] std::optional<names::SymbolId> local_of(StmtId stmt) const;
    // Records the type of the binding of one, whose variable is local.
    void set_binding(StmtId stmt, std::optional<names::SymbolId> local, TypeRef type);
    // The type of the counter of a for, whose bounds are typed.
    [[nodiscard]] TypeRef counter_type(const For& loop);

    std::reference_wrapper<Context> context_;
    Body body_{};
    std::vector<Work> work_;                        // what is left, the next one last
    std::vector<Callee> calls_;                     // of the calls under way, the innermost last
    std::vector<std::vector<SourceMark>> sources_;  // by module and ExprId
    SourceSearch search_;
    Evaluator evaluator_;
    HandlingChecker handling_;
    BlockEndings endings_;
    CopyTypes copies_;
    MemberTables members_;
    // Of the function that is checked, for handling_: its take parameters that hold a Result or a
    // conditional value, and the type parameters whose values count as results, sorted.
    std::vector<Owned> owned_;
    std::vector<TypeRef> conditional_;
    Needs needs_;
    FlatMap<3, bool> typed_;  // the nodes that are typed, by need_key
    std::reference_wrapper<Learned> learned_;
    bool missed_{};
    std::map<names::SymbolId, std::vector<names::SymbolId>> required_;  // by struct
    // The report of each missing member, by module, type and name.
    std::map<std::tuple<std::uint32_t, TypeKind, std::optional<names::SymbolId>, std::string_view>,
             std::size_t>
        missing_;
    Signatures generic_signatures_;
    BindingEngine engine_;
    InferenceState inference_;
    // The argument that some, ok or err holds, by the type and whether it is the last one. The
    // payload of a CaseUse views it.
    std::map<std::pair<TypeRef, bool>, TypeRef> case_arguments_;
    // Of case_payload. The payload of a CaseUse views it too.
    std::map<std::pair<names::SymbolId, TypeRef>, std::vector<TypeRef>> case_payloads_;
    std::map<std::pair<TypeRef, TypeRef>, bool> accepted_;  // of goes_with
    // The type parameters that generic_named looks in: those of this function or struct, by name.
    std::optional<names::SymbolId> scope_function_;
    std::map<std::string_view, TypeRef> scope_names_;
    // Of the values assigned to a variable whose type holds handed_off, by the variable and the
    // number of indexes to the place.
    std::map<std::pair<names::SymbolId, std::size_t>, Agreement> assigned_;
    // Of said_of, by module and expression: where it is not the recorded type.
    std::map<std::pair<std::uint32_t, std::uint32_t>, TypeRef> said_;
    // Of lent_bindings, by module. No map before it is asked for, since an empty one allocates.
    std::optional<std::map<names::ModuleId, std::set<names::SymbolId>>> lent_;
    TypedParts typed_parts_;  // of typed_as
    // The span of the throw of each call of a case that is thrown, by module and ExprId.
    std::map<std::pair<std::uint32_t, std::uint32_t>, Span> thrown_calls_;
    TypeRef boolean_;                    // the parameter list of assert
    std::array<TypeRef, 2> replaced_{};  // that of replace, set where it is called
};

}  // namespace nex::analysis::detail
