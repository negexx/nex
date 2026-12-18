// The engine that types the bodies. One stack holds what is left to do: an item is an expression or
// a statement with a step number and, for an expression, the type that is expected of it. A node
// that has children pushes itself at its next step and then the children, so each child has its
// ExprInfo before its parent resumes. Nothing recurses.
//
// walker.cpp has the stack, the bodies and the shared checks, sources.cpp synthesizes,
// expressions.cpp the literals and names, operators.cpp the operators and conditions, calls.cpp
// the calls and conversions and statements.cpp the statements. A node kind with no function of
// its own gets the error type, or does nothing as a statement, and its parts are not walked.
// Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

struct Context;

// Where the type of an expression can come from (spec, Expected and synthesized types): integer
// literals and untyped constants alone, float ones among them, the context, or the expression
// itself. Of the parts of an operator, the greatest decides.
enum class Source : std::uint8_t { integers, floats, context, itself };

[[nodiscard]] constexpr bool is_arithmetic(BinaryOp op) noexcept {
    using enum BinaryOp;
    return op == multiply || op == divide || op == remainder || op == add || op == subtract;
}

// The body that the walk is inside.
struct Body {
    names::ModuleId module;
    TypeRef result;                    // what return takes: void in a test and a constant
    std::optional<TypeRef> self_type;  // of the receiver, in a method that has one
};

struct ExprWork {
    ExprId expr;
    std::uint32_t step{};
    std::optional<TypeRef> expected;  // nullopt: it is synthesized
};

struct StmtWork {
    StmtId stmt;
    std::uint32_t step{};
};

// After the initializer of a constant that is typed on demand: it takes that type, and the walk
// goes back to the body that it was in.
struct ConstantWork {
    names::SymbolId constant;
    ExprId init;
    Body resume;
};

using Work = std::variant<ExprWork, StmtWork, ConstantWork>;

// An expression of any module.
struct ExprRef {
    names::ModuleId module;
    ExprId expr;
};

// An operator between two operands: a binary expression, or a compound assignment.
struct Operation {
    BinaryOp op{};
    TokenKind token{};  // as it is written, such as += for a compound assignment
    ExprId lhs;
    ExprId rhs;
    Span at;  // of the expression or the statement, for a handoff
};

// The source of an expression that has no parts, and the parts that decide it otherwise.
struct Shape {
    Source base{Source::itself};
    std::vector<ExprRef> parts;
    bool wide{};     // a literal that is an integer beyond i64
    bool negated{};  // then a wide part does not make the whole wide
};

// What synthesizes has found of one expression.
struct SourceMark {
    std::optional<Source> source;
    bool open{};  // its parts are being found
    bool wide{};  // an integer literal in it is beyond i64: literals that nothing types are u64
};

// A function that a call names.
struct Callee {
    names::SymbolId symbol;
    TargetKind kind{};
    // A view of DeclaredTypes, which does not change during the walk, so that a call costs no more
    // for a long list. nullopt: print, whose one argument is synthesized.
    std::optional<std::span<const TypeRef>> params;
    TypeRef result;  // Result<T, E> for a function that throws

    [[nodiscard]] std::size_t arity() const noexcept { return params ? params->size() : 1; }
};

class Walker {
public:
    explicit Walker(Context& context);

    // Types the module constants, functions, methods and tests of every module.
    void check_package();

private:
    // The bodies (walker.cpp).
    void check_item(names::ModuleId module, DeclId id);
    void check_constant(names::ModuleId module, DeclId id);
    void check_function(names::ModuleId module, FnId fn);
    void check_test(names::ModuleId module, StmtId body);

    // The stack (walker.cpp).
    void run();
    void step(const ExprWork& work);
    void step(const StmtWork& work);
    void step(const ConstantWork& work);
    // Puts the node back at its next step. What is pushed after it runs before it, the last first.
    void resume(const ExprWork& work);
    void resume(const StmtWork& work);
    void push(ExprId expr, std::optional<TypeRef> expected = std::nullopt);
    void push(StmtId stmt);

    // The shared checks and lookups (walker.cpp).
    // D1 and D2: reports the code at the span when a value of actual cannot be where expected is
    // asked for. error and handed_off go with every type.
    void require(TypeRef actual, TypeRef expected, Span at, DiagnosticCode code);
    void report(DiagnosticCode code, Span at, std::string message);
    void hand_off(Span at, HandoffReason reason);
    [[nodiscard]] const SyntaxTree& syntax() const noexcept;  // of the body's module
    [[nodiscard]] ModuleTypes& tables() noexcept;             // of the body's module
    [[nodiscard]] Span span_of(ExprId expr) const noexcept;
    [[nodiscard]] ExprId without_parentheses(ExprId expr) const noexcept;
    [[nodiscard]] TypeRef of(TypeKind kind);
    [[nodiscard]] TypeKind kind_of(TypeRef type) const noexcept;
    [[nodiscard]] std::string spell(TypeRef type) const;
    [[nodiscard]] TypeRef type_of(ExprId expr);  // error before it is typed
    void set_type(ExprId expr, TypeRef type);
    // What name resolution found for the name at that span of the body's module.
    [[nodiscard]] std::optional<names::SymbolId> resolved(Span name) const noexcept;
    // Deferred because it names a module, a type or a constraint where a value stands.
    [[nodiscard]] bool names_no_value(Span name) const noexcept;
    // Whether every segment before the last is a module.
    [[nodiscard]] bool through_modules(const SegmentList& segments) const noexcept;

    // Where types can come from (sources.cpp).
    // False where the type can only come from the context, or from literals and untyped constants.
    [[nodiscard]] bool synthesizes(ExprId expr);
    [[nodiscard]] Source source_of(ExprRef root);
    [[nodiscard]] Shape shape_of(ExprRef at) const;
    [[nodiscard]] std::optional<ExprRef> unannotated_initializer(const names::Symbol& named) const;
    // What the initializer of an unannotated constant is asked for: an untyped kind when it is made
    // of literals and untyped constants.
    [[nodiscard]] std::optional<TypeRef> untyped_expected(ExprId init);

    // Literals and names (expressions.cpp).
    void expression(const ExprWork& work, const auto& /*not typed yet*/) {
        set_type(work.expr, of(TypeKind::error));
    }

    void expression(const ExprWork& work, const Literal& literal);
    void expression(const ExprWork& work, const Paren& paren);
    void expression(const ExprWork& work, const SelfExpr& self);
    void expression(const ExprWork& work, const PathExpr& path);
    void value_path(const ExprWork& work, const SegmentList& segments, names::SymbolId value);
    void enter_constant(names::SymbolId constant);
    // The expected type, where a literal or untyped constant of that class can take it.
    [[nodiscard]] std::optional<TypeRef> taken(std::optional<TypeRef> expected,
                                               bool floating) const noexcept;
    // The type of an integer or float literal, negated or not. NX0403 when it does not fit.
    [[nodiscard]] TypeRef number_type(Span at, ExprId literal, bool negated,
                                      std::optional<TypeRef> expected);
    [[nodiscard]] TypeRef integer_type(Span at, std::string_view text, bool negated,
                                       std::optional<TypeRef> expected);

    // Operators and what a condition takes (operators.cpp).
    void expression(const ExprWork& work, const Unary& unary);
    void expression(const ExprWork& work, const Binary& binary);
    void logical_operator(const ExprWork& work, const Binary& binary);
    // The type of - over the operand, which is typed.
    [[nodiscard]] TypeRef negated_type(ExprId operand, Span at);
    // What is asked of the operand of a comparison or an arithmetic operator that is typed first.
    [[nodiscard]] std::optional<TypeRef> first_expected(const ExprWork& work, const Binary& binary);
    // Checks the typed operands of an arithmetic operator or a comparison: their one type, or
    // error or handed_off where there is none to check.
    TypeRef check_operands(const Operation& operation);
    // The span of the operator that stands between two operands.
    [[nodiscard]] Span operator_span(ExprId lhs, ExprId rhs, TokenKind token) const;
    void require_condition(ExprId expr);

    // Calls (calls.cpp).
    void expression(const ExprWork& work, const Call& call);
    void begin_call(const ExprWork& work, const Call& call);
    void begin_function_call(const ExprWork& work, const Call& call, const Callee& callee);
    void finish_call(const ExprWork& work, const Call& call);
    // Records what the call and its callee name. The callee has no type.
    void name_callee(const ExprWork& work, const Call& call, const Target& target);
    // T(x) for a scalar T.
    void begin_conversion(const ExprWork& work, const Call& call, TypeRef target);
    void finish_conversion(const ExprWork& work, const Call& call, TypeRef target);
    // The scalar type that a call of this type name converts to; nullopt for any other type.
    [[nodiscard]] std::optional<TypeRef> conversion_target(names::SymbolId type);
    void not_a_function(const ExprWork& work, const Call& call);
    // The function that a path call names; nullopt for what is not typed yet.
    [[nodiscard]] std::optional<Callee> callee_of(names::SymbolId function);
    [[nodiscard]] bool printable(TypeRef type);
    // Whether no case of the enum has a payload. Found once for each enum.
    [[nodiscard]] bool payload_free(names::SymbolId enumeration);

    // Statements (statements.cpp).
    void statement(const StmtWork& /*work*/, const auto& /*not typed yet*/) {}

    void statement(const StmtWork& work, const Binding& binding);
    void statement(const StmtWork& work, const ConstStmt& constant);
    void statement(const StmtWork& work, const Discard& discard);
    void statement(const StmtWork& work, const Assignment& assignment);
    void statement(const StmtWork& work, const Return& value);
    void statement(const StmtWork& work, const ExprStmt& statement);
    void statement(const StmtWork& work, const BlockStmt& block);
    void statement(const StmtWork& work, const If& branch);
    void statement(const StmtWork& work, const For& loop);
    // A let, var or const: the annotation, the initializer and the type of the binding.
    void bind(const StmtWork& work, std::optional<TypeId> written, ExprId init, bool constant);
    // Records the type of the binding of a let, var, const or for.
    void set_binding(StmtId stmt, TypeRef type);
    // The type of the counter of a for, whose bounds are typed.
    [[nodiscard]] TypeRef counter_type(const For& loop);

    std::reference_wrapper<Context> context_;
    Body body_{};
    std::vector<Work> work_;                         // what is left, the next one last
    std::vector<std::vector<SourceMark>> sources_;   // by module and ExprId
    std::vector<bool> open_constants_;               // by SymbolId: being typed on demand
    std::vector<std::optional<bool>> payload_free_;  // by SymbolId, of an enum that is printed
    TypeRef boolean_;                                // the parameter list of assert
};

}  // namespace nex::analysis::detail
