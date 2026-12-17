// The walk of one body (slice 4 spec, Declarations and scopes, Name lookup, Dot lookup): the
// blocks and their locals, and every name of the expressions, patterns and annotations. It keeps
// its own stack of what is left to do, so no input makes it recurse. body_walker.cpp walks and
// body_names.cpp looks the names up. Internal to nex_names.
#pragma once

#include "frontend/syntax.hpp"
#include "names/context.hpp"
#include "names/declared_types.hpp"
#include "names/local_scopes.hpp"
#include "names/missing_name.hpp"
#include "names/resolution.hpp"
#include "names/types.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <functional>
#include <initializer_list>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace nex::names::detail {

// What a walk is inside: a function, a method, a test or a place of module scope.
struct BodyContext {
    ModuleId module;
    std::reference_wrapper<const TypeScope> types;  // the generic parameters in scope
    std::optional<SymbolId> self_type;              // of a method, when it is known
    std::optional<SymbolId> self_value;             // set in a method with a receiver
    bool in_test{};
    Placement placement{};  // of every diagnostic of the walk
};

class BodyWalker {
public:
    BodyWalker(Context& context, BodyContext body, BodyFacts& facts);

    // Binds the parameters in the outermost block. A repeated one is left out: stage 5 reported it.
    void bind_parameters(std::span<const SymbolId> params);
    void walk_expression(ExprId root);
    // The statements of a function or test body, which share the outermost block.
    void walk_body(StmtId block);

private:
    // Where an expression stands.
    struct Role {
        bool callee{};  // of a call
        bool thrown{};  // the operand of a throw, or the callee of it
    };

    struct EnterExpr {
        ExprId expr;
        Role role;
    };

    // After the children of an expression.
    struct LeaveExpr {
        ExprId expr;
    };

    struct EnterStmt {
        StmtId stmt;
    };

    struct EnterPattern {
        PatternId pattern;
    };

    struct OpenScope {};

    struct CloseScope {};

    // A let, var or const, after its initializer.
    struct BindStmt {
        StmtId stmt;
    };

    // A for variable or a catch capture.
    struct BindName {
        Span name;
        SymbolSite site;
    };

    using Frame = std::variant<EnterExpr, LeaveExpr, EnterStmt, EnterPattern, OpenScope, CloseScope,
                               BindStmt, BindName>;

    void run();
    // Puts the frames on the stack so that they are taken in the order given.
    void then(std::initializer_list<Frame> frames);
    void schedule_statements(const BlockStmt& block);

    void step(const EnterExpr& frame);
    void step(const LeaveExpr& frame);
    void step(const EnterStmt& frame);
    void step(const EnterPattern& frame);
    void step(const OpenScope& frame);
    void step(const CloseScope& frame);
    void step(const BindStmt& frame);
    void step(const BindName& frame);

    // The children of an expression, and what can be looked up before them.
    void enter(const EnterExpr& frame, const Literal& node);
    void enter(const EnterExpr& frame, const PathExpr& node);
    void enter(const EnterExpr& frame, const ErrorExpr& node);
    void enter(const EnterExpr& frame, const SelfExpr& node);
    void enter(const EnterExpr& frame, const ContextCase& node);
    void enter(const EnterExpr& frame, const Paren& node);
    void enter(const EnterExpr& frame, const Unary& node);
    void enter(const EnterExpr& frame, const Binary& node);
    void enter(const EnterExpr& frame, const Call& node);
    void enter(const EnterExpr& frame, const Index& node);
    void enter(const EnterExpr& frame, const Member& node);
    void enter(const EnterExpr& frame, const Propagate& node);
    void enter(const EnterExpr& frame, const ArrayLiteral& node);
    void enter(const EnterExpr& frame, const StructLiteral& node);
    void enter(const EnterExpr& frame, const CatchExpr& node);
    void enter(const EnterExpr& frame, const Match& node);
    void enter(const EnterExpr& frame, const BlockExpr& node);

    void enter(StmtId id, const ErrorStmt& node);
    void enter(StmtId id, const Binding& node);
    void enter(StmtId id, const ConstStmt& node);
    void enter(StmtId id, const Discard& node);
    void enter(StmtId id, const Assignment& node);
    void enter(StmtId id, const Return& node);
    void enter(StmtId id, const Throw& node);
    void enter(StmtId id, const ExprStmt& node);
    void enter(StmtId id, const BlockStmt& node);
    void enter(StmtId id, const ComptimeAssert& node);
    void enter(StmtId id, const If& node);
    void enter(StmtId id, const For& node);

    // An annotation: its named types now, its array lengths in the current scope, then the
    // initializer and the binding.
    void enter_binding(StmtId id, std::optional<TypeId> type, ExprId init);
    // Makes a local and binds it: NX0303 when the innermost block has the name.
    void bind_local(Span name, SymbolSite site, std::optional<KnownType> type);

    // Name lookup (body_names.cpp).
    void path_expression(ExprId id, const PathExpr& node, Role role);
    void member_expression(ExprId id, const Member& node);
    void self_expression(ExprId id);
    void struct_literal(ExprId id, const StructLiteral& node);
    void case_pattern(PatternId id, const CasePattern& node);
    // The first segment of an expression path.
    [[nodiscard]] Outcome first_name(Span name);
    // A further segment, after what `before` names; nullopt after a deferred one.
    [[nodiscard]] Outcome next_name(std::optional<SymbolId> before, Span name, Role role);
    [[nodiscard]] Outcome type_member(SymbolId type, Span name, Role role);
    // A member that the lookup found: NX0302 when this module may not see it.
    [[nodiscard]] Outcome visible_member(SymbolId member, Span name);
    [[nodiscard]] bool is_generic(std::string_view name);
    // What a type written here has in scope beside types.
    [[nodiscard]] ValueScope value_scope() const;
    // Records the use, or the deferral with node.
    void record(UseKind kind, DeferredNode node, Span name, Outcome outcome);
    void report_here(Diagnostic diagnostic, std::optional<Missing> missing = std::nullopt);

    std::reference_wrapper<Context> context_;
    BodyContext body_;
    std::reference_wrapper<BodyFacts> facts_;
    LocalScopes scopes_;
    std::vector<Frame> work_;  // what is left, the next one last
    // The names of the generic parameters, made when first asked for. They are copies: a view of
    // the name of a symbol would dangle when the symbols grow.
    std::optional<std::set<std::string, std::less<>>> generics_;
};

}  // namespace nex::names::detail
