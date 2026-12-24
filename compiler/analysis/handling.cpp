// Result handling (slice 5 spec, Results, throw and return; R10 and R11). A body is read once, into
// the operations on the bindings that hold a Result, in the order they run. From those a graph of
// what may still be unhandled is built, and the drops that a new result reaches are reported.
//
// A node of the graph is what a binding holds at one point: nothing, a new result, or the meeting
// of what other nodes hold. A move hands the node on. Where paths part and meet again, only the
// bindings that one of them changed get a new node. A loop needs no second round: what its end
// holds is one more edge into what its entry holds. So the work is linear in the operations, times
// the nesting that the parser allows and the logarithm of the bindings. Nothing recurses.
#include "analysis/handling.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "frontend/syntax.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

using names::SymbolKind;

// ----- The operations of a body -----

enum class FlowKind : std::uint8_t {
    gen,        // var holds a new result
    move,       // var takes what from holds, and from holds nothing
    use,        // what var holds is handled
    overwrite,  // var is assigned over, at `at`
    scope_end,  // the scope of var ends
    accessed,   // a member of var is accessed, at `at`, which is the report of what it holds
    leave,      // return or the end of the body: every scope ends, at `at`
    stop,       // throw: the path ends, and nothing is checked
    fork,       // the paths part
    arm,        // one of them begins
    arm_end,
    join,  // and those that continue meet
    loop,  // var is the number of the loop
    loop_end,
    dead,  // an arm that no value reaches begins: the variables before var are not of its paths
    dead_end,
};

struct FlowOp {
    FlowKind kind{};
    std::uint32_t var{};
    std::uint32_t from{};
    Span at{};
};

// A binding that holds a Result, or a temporary that takes a value on its way to one.
struct Variable {
    std::string_view name;
    std::optional<Span> declared;  // the let or var; a parameter is reported where it is dropped
    bool temporary{};
    // The bare type parameter whose value it holds: its drops are conditions, not reports.
    std::optional<TypeRef> condition;
};

// The bindings that each loop may give a result to, its inner loops included.
using LoopVariables = std::vector<std::vector<std::uint32_t>>;

enum class FindingKind : std::uint8_t { member, assigned_over, dropped };

struct Finding {
    std::uint32_t var{};
    Span at;
    FindingKind kind{};
};

// ----- What may be unhandled -----

class Unhandled {
public:
    Unhandled(std::span<const Variable> variables, const LoopVariables& loops)
        : variables_{variables}, loops_{loops}, held_(variables.size(), kNothing),
          latest_(variables.size()), slot_(variables.size(), kNone),
          unchecked_(variables.size(), false),
          count_{static_cast<std::uint32_t>(variables.size())} {
        std::ranges::iota(latest_, std::uint32_t{0});
    }

    void apply(const FlowOp& op);
    // Once every operation is applied: one for each result that may be dropped unhandled, and one
    // for each member access that is the first of a result, or, where the variable holds none that
    // is unhandled, the first since it was last given one.
    [[nodiscard]] std::vector<Finding> findings() const;

private:
    static constexpr std::uint32_t kNothing = 0;  // the node
    static constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

    struct Node {
        std::uint32_t edges{kNone};  // the last of its list
        bool result{};               // a new result
    };

    struct Edge {
        std::uint32_t from;
        std::uint32_t next;
    };

    struct Change {
        std::uint32_t var;
        std::uint32_t old;
    };

    // What a variable holds where the paths of a fork meet. base is what it holds on the paths that
    // do not change it, from the arm `since` of those that continue; `modified` of those do.
    struct Joined {
        std::uint32_t var{};
        std::uint32_t outer{};  // the entry of the variable for an enclosing fork
        std::uint32_t fork{};   // the number of forks open when it was made
        std::uint32_t node{};   // what the paths so far give
        bool own{};             // node is made for this meeting
        std::uint32_t base{};
        std::uint32_t since{};
        std::uint32_t modified{};
        std::uint32_t arm{};  // the last that changed it, counted from 1
    };

    struct Fork {
        std::size_t seen{};   // of changes_: what follows is of the arm, or between two arms
        std::size_t first{};  // of joined_: what follows is of this fork
        bool reachable{};
        std::uint32_t arms{};  // those that continue
        std::uint32_t started{};
    };

    // An arm that no value reaches.
    struct Dead {
        std::size_t seen{};     // of changes_
        std::size_t noted{};    // of noted_: what follows was noted in the arm
        std::uint32_t floor{};  // the variables from here on are the arm's own
        bool reachable{};
    };

    struct Loop {
        std::size_t seen{};  // of changes_: what follows is of the loop
        bool reachable{};
        std::vector<std::pair<std::uint32_t, std::uint32_t>> entries;  // variable and node
    };

    struct Drop {
        std::uint32_t node;
        std::uint32_t var;
        Span at;
    };

    // given numbers what the variable was last given where it is accessed: what it held at first,
    // and then each new one.
    struct Access {
        std::uint32_t node;
        std::uint32_t var;
        std::uint32_t given;
        Span at;
    };

    [[nodiscard]] std::uint32_t new_node(bool result) {
        nodes_.push_back(Node{.edges = kNone, .result = result});
        return static_cast<std::uint32_t>(nodes_.size() - 1);
    }

    void add_edge(std::uint32_t into, std::uint32_t from) {
        if (from == kNothing) {
            return;
        }
        edges_.push_back(Edge{.from = from, .next = nodes_[into].edges});
        nodes_[into].edges = static_cast<std::uint32_t>(edges_.size() - 1);
    }

    // Puts the variable among those that a leave has to look at.
    void note(std::uint32_t var) {
        if (held_[var] != kNothing && !variables_[var].temporary && !unchecked_[var]) {
            unchecked_[var] = true;
            noted_.push_back(var);
        }
    }

    void set(std::uint32_t var, std::uint32_t node) {
        if (held_[var] == node) {
            return;
        }
        changes_.push_back(Change{.var = var, .old = held_[var]});
        held_[var] = node;
        note(var);
    }

    // Takes back the changes after the first `seen`.
    void undo(std::size_t seen) {
        while (changes_.size() > seen) {
            const Change change = changes_.back();
            changes_.pop_back();
            held_[change.var] = change.old;
            note(change.var);
        }
    }

    // The entry of the innermost fork for the variable that changed. The reference holds until the
    // next call.
    [[nodiscard]] Joined& joined(const Change& change) {
        const auto open = static_cast<std::uint32_t>(forks_.size());
        std::uint32_t& slot = slot_[change.var];
        if (slot == kNone || joined_[slot].fork != open) {
            joined_.push_back(
                Joined{.var = change.var, .outer = slot, .fork = open, .base = change.old});
            slot = static_cast<std::uint32_t>(joined_.size() - 1);
        }
        return joined_[slot];
    }

    // Adds what a path holds to where the paths meet. While they all hold one node, that is the one
    // that they give, so a variable that they leave as it was is not changed.
    void add(Joined& at, std::uint32_t from) {
        if (from == kNothing || from == at.node) {
            return;
        }
        if (at.node == kNothing) {
            at.node = from;
            return;
        }
        if (!at.own) {
            const std::uint32_t meeting = new_node(false);
            add_edge(meeting, at.node);
            at.node = meeting;
            at.own = true;
        }
        add_edge(at.node, from);
    }

    // Adds what base holds, when a path that continues has it unchanged.
    void close(const Fork& fork, Joined& at) {
        if (fork.arms - at.since > at.modified) {
            add(at, at.base);
        }
    }

    // What changed between two arms, in a condition, holds for the arms that follow.
    void rebase() {
        const Fork& fork = forks_.back();
        for (std::size_t index = fork.seen; index < changes_.size(); ++index) {
            const Change change = changes_[index];
            Joined& at = joined(change);
            close(fork, at);
            at.since = fork.arms;
            at.modified = 0;
            at.base = held_[change.var];
        }
    }

    void end_arm();
    void meet();

    // Whether the variable is of a path that is taken: any, outside an arm that no value reaches.
    [[nodiscard]] bool counts(std::uint32_t var) const noexcept {
        return dead_.empty() || var >= dead_.back().floor;
    }

    // By node: whether a result reaches it, reported or not.
    [[nodiscard]] std::vector<bool> holding() const;
    void enter_dead(std::uint32_t floor);
    void end_dead();
    void enter_loop(std::uint32_t loop);
    void end_loop();
    void leave_all(Span at);

    std::span<const Variable> variables_;
    std::reference_wrapper<const LoopVariables> loops_;
    std::vector<std::uint32_t> held_;    // the node of each variable
    std::vector<std::uint32_t> latest_;  // of each variable: the number of what it was last given
    std::vector<std::uint32_t> slot_;    // of each variable: its last entry in joined_
    std::vector<bool> unchecked_;        // whether it is in noted_
    std::vector<std::uint32_t> noted_;
    std::vector<Node> nodes_{Node{}};
    std::vector<Edge> edges_;
    std::vector<Change> changes_;
    std::vector<Fork> forks_;
    std::vector<Joined> joined_;  // of the open forks, those of the innermost last
    std::vector<Loop> open_loops_;
    std::vector<Dead> dead_;  // the open arms that no value reaches
    std::vector<Access> accessed_;
    std::vector<Drop> overwritten_;
    std::vector<Drop> dropped_;
    std::uint32_t count_;  // of the numbers that are given out
    bool reachable_{true};
};

void Unhandled::apply(const FlowOp& op) {
    using enum FlowKind;
    switch (op.kind) {
        case gen:
            latest_[op.var] = count_++;
            set(op.var, new_node(true));
            break;
        case move: {
            const std::uint32_t moved = held_[op.from];
            latest_[op.var] = count_++;
            set(op.from, kNothing);
            set(op.var, moved);
            break;
        }
        case use:
            set(op.var, kNothing);
            break;
        case overwrite:
            if (reachable_ && counts(op.var) && held_[op.var] != kNothing) {
                overwritten_.push_back(Drop{.node = held_[op.var], .var = op.var, .at = op.at});
            }
            break;
        case scope_end:
            if (const auto& declared = variables_[op.var].declared;
                declared && reachable_ && held_[op.var] != kNothing) {
                dropped_.push_back(Drop{.node = held_[op.var], .var = op.var, .at = *declared});
            }
            set(op.var, kNothing);
            break;
        case accessed:
            accessed_.push_back(Access{
                .node = held_[op.var], .var = op.var, .given = latest_[op.var], .at = op.at});
            break;
        case leave:
            leave_all(op.at);
            break;
        case stop:
            reachable_ = false;
            break;
        case fork:
            forks_.push_back(
                Fork{.seen = changes_.size(), .first = joined_.size(), .reachable = reachable_});
            break;
        case arm:
            rebase();
            forks_.back().seen = changes_.size();
            forks_.back().reachable = reachable_;
            ++forks_.back().started;
            break;
        case arm_end:
            end_arm();
            break;
        case join:
            meet();
            break;
        case loop:
            enter_loop(op.var);
            break;
        case loop_end:
            end_loop();
            break;
        case dead:
            enter_dead(op.var);
            break;
        case dead_end:
            end_dead();
            break;
    }
}

// What the arm declares is checked as anywhere else. What was held before it is neither dropped nor
// assigned over in it, and nothing that it does is seen after it.
void Unhandled::enter_dead(std::uint32_t floor) {
    dead_.push_back(Dead{.seen = changes_.size(),
                         .noted = noted_.size(),
                         .floor = dead_.empty() ? floor : std::max(floor, dead_.back().floor),
                         .reachable = reachable_});
}

void Unhandled::end_dead() {
    const Dead ended = dead_.back();
    dead_.pop_back();
    while (noted_.size() > ended.noted) {
        unchecked_[noted_.back()] = false;
        noted_.pop_back();
    }
    undo(ended.seen);
    reachable_ = ended.reachable;
}

// Every binding that may hold a result is in scope. One that a leave has seen is not looked at
// again until it holds something else: the first drop of a result is the one reported.
void Unhandled::leave_all(Span at) {
    if (!reachable_) {
        return;
    }
    // In an arm that no value reaches, only what was noted in it is looked at.
    const std::size_t first = dead_.empty() ? 0 : dead_.back().noted;
    for (std::size_t index = first; index < noted_.size(); ++index) {
        const std::uint32_t var = noted_[index];
        unchecked_[var] = false;
        if (counts(var) && held_[var] != kNothing) {
            dropped_.push_back(
                Drop{.node = held_[var], .var = var, .at = variables_[var].declared.value_or(at)});
        }
    }
    noted_.resize(first);
    reachable_ = false;
}

// What the arm changed is added where the paths meet, and undone.
void Unhandled::end_arm() {
    Fork& fork = forks_.back();
    if (reachable_) {
        for (std::size_t index = fork.seen; index < changes_.size(); ++index) {
            const Change change = changes_[index];
            Joined& at = joined(change);
            if (at.arm != fork.started) {
                at.arm = fork.started;
                add(at, held_[change.var]);
                ++at.modified;
            }
        }
        ++fork.arms;
    }
    undo(fork.seen);
    reachable_ = fork.reachable;
}

void Unhandled::meet() {
    rebase();
    const Fork met = forks_.back();
    for (std::size_t index = met.first; index < joined_.size(); ++index) {
        close(met, joined_[index]);
    }
    forks_.pop_back();
    reachable_ = met.arms > 0;
    for (std::size_t index = met.first; index < joined_.size(); ++index) {
        const Joined& at = joined_[index];
        slot_[at.var] = at.outer;
        set(at.var, at.node);
    }
    joined_.erase(joined_.begin() + static_cast<std::ptrdiff_t>(met.first), joined_.end());
}

// The entry holds what was there before the loop, and what each iteration leaves.
void Unhandled::enter_loop(std::uint32_t loop) {
    Loop entered{.seen = changes_.size(), .reachable = reachable_, .entries = {}};
    for (const std::uint32_t var : loops_.get()[loop]) {
        const std::uint32_t entry = new_node(false);
        add_edge(entry, held_[var]);
        set(var, entry);
        entered.entries.emplace_back(var, entry);
    }
    open_loops_.push_back(std::move(entered));
}

// The body may run no times, so what follows the loop holds what its entry holds: what was there
// before it, and for what the body may give a result to, what an iteration leaves. A variable that
// the body only takes from adds nothing to its entry, so it has no node of its own.
void Unhandled::end_loop() {
    const Loop ended = std::move(open_loops_.back());
    open_loops_.pop_back();
    if (reachable_) {
        for (const auto& [var, entry] : ended.entries) {
            add_edge(entry, held_[var]);
        }
    }
    undo(ended.seen);
    for (const auto& [var, entry] : ended.entries) {
        set(var, entry);
    }
    reachable_ = ended.reachable;
}

// The nodes are followed from each result to those that take what it holds, each once.
std::vector<bool> Unhandled::holding() const {
    std::vector<std::uint32_t> last(nodes_.size(), kNone);  // of the list of who takes from each
    std::vector<Edge> takers;
    takers.reserve(edges_.size());
    std::vector<std::uint32_t> stack;
    for (std::uint32_t node = 0; node < nodes_.size(); ++node) {
        if (nodes_[node].result) {
            stack.push_back(node);
        }
        for (std::uint32_t edge = nodes_[node].edges; edge != kNone; edge = edges_[edge].next) {
            takers.push_back(Edge{.from = node, .next = last[edges_[edge].from]});
            last[edges_[edge].from] = static_cast<std::uint32_t>(takers.size() - 1);
        }
    }
    std::vector<bool> held(nodes_.size(), false);
    while (!stack.empty()) {
        const std::uint32_t node = stack.back();
        stack.pop_back();
        if (held[node]) {
            continue;
        }
        held[node] = true;
        for (std::uint32_t edge = last[node]; edge != kNone; edge = takers[edge].next) {
            stack.push_back(takers[edge].from);
        }
    }
    return held;
}

// A result is reported once: at a member, else where it is assigned over, else where it is first
// dropped. A node that one search has been through leads to no result that is not reported. An
// access of a variable that holds no result, such as one that was handled, is reported where no
// access was before of what the variable was last given.
std::vector<Finding> Unhandled::findings() const {
    std::vector<bool> searched(nodes_.size(), false);
    std::vector<std::uint32_t> stack;
    const auto unreported = [this, &searched, &stack](std::uint32_t from) {
        bool found = false;
        stack.push_back(from);
        while (!stack.empty()) {
            const std::uint32_t node = stack.back();
            stack.pop_back();
            if (node == kNothing || searched[node]) {
                continue;
            }
            searched[node] = true;
            found = found || nodes_[node].result;
            for (std::uint32_t edge = nodes_[node].edges; edge != kNone; edge = edges_[edge].next) {
                stack.push_back(edges_[edge].from);
            }
        }
        return found;
    };

    std::vector<Finding> found;
    const std::vector<bool> held = accessed_.empty() ? std::vector<bool>{} : holding();
    std::vector<bool> reported(count_, false);  // an access of what was given is
    for (const Access& access : accessed_) {
        if (held[access.node] ? unreported(access.node) : !reported[access.given]) {
            reported[access.given] = true;
            found.push_back(
                Finding{.var = access.var, .at = access.at, .kind = FindingKind::member});
        }
    }
    for (const Drop& drop : overwritten_) {
        if (unreported(drop.node)) {
            found.push_back(
                Finding{.var = drop.var, .at = drop.at, .kind = FindingKind::assigned_over});
        }
    }
    for (const Drop& drop : dropped_) {
        if (unreported(drop.node)) {
            found.push_back(Finding{.var = drop.var, .at = drop.at, .kind = FindingKind::dropped});
        }
    }
    return found;
}

// ----- Reading a body -----

// An expression, and the temporary that takes what its value holds, where it is bound.
struct Value {
    ExprId expr;
    std::optional<std::uint32_t> into;
};

// What is left to read, and the operations that stand between.
using Step = std::variant<StmtId, Value, FlowOp>;

class Collector {
public:
    Collector(Context& context, names::ModuleId module)
        : context_{context}, module_{module}, syntax_{tree(context, module)} {}

    void check(const FnBody& body, std::span<const Owned> owned,
               std::span<const TypeRef> conditional);

private:
    [[nodiscard]] TypeKind kind_of(TypeRef type) const noexcept {
        return context_.get().result.types.get(type).kind;
    }

    [[nodiscard]] TypeKind kind_of(ExprId expr) const noexcept {
        const Context& context = context_;
        const auto& info = context.result.modules[module_.index].expressions[expr.index];
        return info ? kind_of(info->type) : TypeKind::error;
    }

    // The type, where it is a parameter whose values count as results here.
    [[nodiscard]] std::optional<TypeRef> condition_of(TypeRef type) const noexcept {
        return !conditional_.empty() && kind_of(type) == TypeKind::generic_param &&
                       std::ranges::binary_search(conditional_, type)
                   ? std::optional{type}
                   : std::nullopt;
    }

    [[nodiscard]] std::optional<TypeRef> condition_of(ExprId expr) const noexcept {
        const Context& context = context_;
        const auto& info = context.result.modules[module_.index].expressions[expr.index];
        return info ? condition_of(info->type) : std::nullopt;
    }

    // Whether the value of the expression is a result, one of a type that is left open included,
    // or a value of a conditional parameter.
    [[nodiscard]] bool gives_result(ExprId expr) const noexcept {
        return kind_of(expr) == TypeKind::result || kind_of(expr) == TypeKind::handed_off ||
               condition_of(expr);
    }

    // The type that a binding holds where its value is to be handled: a Result, or a conditional
    // parameter.
    [[nodiscard]] std::optional<TypeRef> bound_type(StmtId stmt) const {
        const Context& context = context_;
        const auto& bindings = context.result.modules[module_.index].bindings;
        const auto found = bindings.find(stmt);
        return found != bindings.end() &&
                       (kind_of(found->second) == TypeKind::result || condition_of(found->second))
                   ? std::optional{found->second}
                   : std::nullopt;
    }

    // The local or parameter that the name at this span is.
    [[nodiscard]] std::optional<names::SymbolId> binding_named(Span name) const;
    [[nodiscard]] std::optional<std::uint32_t>
    variable(std::optional<names::SymbolId> symbol) const;
    // The variable that an expression is, when it is the name of one alone.
    [[nodiscard]] std::optional<std::uint32_t> named_variable(ExprId expr) const;
    std::uint32_t declare(Variable added);
    void declare_binding(names::SymbolId symbol, std::optional<Span> declared,
                         std::optional<TypeRef> condition);

    void then(FlowKind kind, std::uint32_t var = 0, std::uint32_t from = 0, Span at = {}) {
        next_.emplace_back(FlowOp{.kind = kind, .var = var, .from = from, .at = at});
    }

    void then(StmtId stmt) { next_.emplace_back(stmt); }

    void then(ExprId expr, std::optional<std::uint32_t> into = std::nullopt) {
        next_.emplace_back(Value{.expr = expr, .into = into});
    }

    // Puts what a step gave on the stack, to run next and in order.
    void schedule() {
        steps_.insert(steps_.end(), next_.rbegin(), next_.rend());
        next_.clear();
    }

    void emit(FlowOp op);
    void gains(std::uint32_t var);

    void read(StmtId stmt);
    void read_block(const BlockStmt& block);
    void read_binding(StmtId stmt, const Binding& binding);
    void read_assignment(Span at, const Assignment& assignment);
    void read_if(const If& branch);
    void read(const Value& value);
    void read_expression(ExprId expr);
    void read_path(ExprId expr, const PathExpr& path);
    void read_member(const Member& access);
    void read_match(const Match& match, std::optional<std::uint32_t> into);
    void read_catch(ExprId expr, const CatchExpr& node, std::optional<std::uint32_t> into);
    void report(Span at, std::string message);
    void report_member(Span at);
    // A member of a result that a local or parameter holds, reported once for each result.
    void report_binding_member(names::SymbolId symbol, Span at);

    std::reference_wrapper<Context> context_;
    names::ModuleId module_;
    std::reference_wrapper<const SyntaxTree> syntax_;
    std::span<const TypeRef> conditional_;  // sorted
    std::vector<Step> steps_;               // the next one last
    std::vector<Step> next_;                // of the step that is read, in the order they run
    std::vector<FlowOp> ops_;
    std::vector<Variable> variables_;
    std::map<names::SymbolId, std::uint32_t> named_;  // the variable of each binding
    std::set<names::SymbolId> accessed_;
    LoopVariables loops_;
    std::vector<std::uint32_t> open_loops_;
};

std::optional<names::SymbolId> Collector::binding_named(Span name) const {
    const Context& context = context_;
    const auto use = names::use_at(context.resolution.get().modules[module_.index], name.begin);
    if (!use) {
        return std::nullopt;
    }
    const auto* found = std::get_if<names::Resolved>(&use->outcome);
    if (found == nullptr) {
        return std::nullopt;
    }
    const SymbolKind kind = names::symbol(context.resolution, found->symbol).kind;
    return kind == SymbolKind::local || kind == SymbolKind::param ? std::optional{found->symbol}
                                                                  : std::nullopt;
}

std::optional<std::uint32_t> Collector::variable(std::optional<names::SymbolId> symbol) const {
    if (!symbol) {
        return std::nullopt;
    }
    const auto found = named_.find(*symbol);
    return found == named_.end() ? std::nullopt : std::optional{found->second};
}

std::optional<std::uint32_t> Collector::named_variable(ExprId expr) const {
    const SyntaxTree& syntax = syntax_;
    const auto* path = std::get_if<PathExpr>(&syntax.expr(expr).data);
    if (path == nullptr || syntax.list(path->path.segments).size() != 1) {
        return std::nullopt;
    }
    return variable(binding_named(syntax.list(path->path.segments).front()));
}

std::uint32_t Collector::declare(Variable added) {
    variables_.push_back(added);
    return static_cast<std::uint32_t>(variables_.size() - 1);
}

void Collector::declare_binding(names::SymbolId symbol, std::optional<Span> declared,
                                std::optional<TypeRef> condition) {
    const Context& context = context_;
    named_.insert_or_assign(symbol,
                            declare(Variable{.name = names::symbol(context.resolution, symbol).name,
                                             .declared = declared,
                                             .temporary = false,
                                             .condition = condition}));
}

void Collector::gains(std::uint32_t var) {
    if (!open_loops_.empty() && !variables_[var].temporary) {
        loops_[open_loops_.back()].push_back(var);
    }
}

// Collects, on the way, the bindings that may hold more after each loop than before it.
void Collector::emit(FlowOp op) {
    using enum FlowKind;
    switch (op.kind) {
        case gen:
        case move:
            gains(op.var);
            break;
        case loop:
            op.var = static_cast<std::uint32_t>(loops_.size());
            loops_.emplace_back();
            open_loops_.push_back(op.var);
            break;
        case loop_end: {
            std::vector<std::uint32_t>& ended = loops_[open_loops_.back()];
            open_loops_.pop_back();
            std::ranges::sort(ended);
            const auto repeated = std::ranges::unique(ended);
            ended.erase(repeated.begin(), repeated.end());
            if (!open_loops_.empty()) {
                std::vector<std::uint32_t>& outer = loops_[open_loops_.back()];
                outer.insert(outer.end(), ended.begin(), ended.end());
            }
            break;
        }
        case use:
        case overwrite:
        case scope_end:
        case accessed:
        case leave:
        case stop:
        case fork:
        case arm:
        case arm_end:
        case join:
        case dead:
        case dead_end:
            break;
    }
    ops_.push_back(op);
}

void Collector::check(const FnBody& body, std::span<const Owned> owned,
                      std::span<const TypeRef> conditional) {
    const SyntaxTree& syntax = syntax_;
    conditional_ = conditional;
    for (const Owned& parameter : owned) {
        declare_binding(parameter.symbol, std::nullopt, parameter.condition);
        emit(FlowOp{.kind = FlowKind::gen, .var = named_.at(parameter.symbol)});
    }
    // The end of the body drops what is left, at its `}` or at the expression after =>.
    Span end{};
    if (const auto* block = std::get_if<StmtId>(&body)) {
        const Span braces = syntax.span(syntax.stmt(*block).span);
        end = Span{.file = braces.file, .begin = braces.end - 1, .end = braces.end};
        then(*block);
    } else if (const auto* value = std::get_if<ExprId>(&body)) {
        end = syntax.span(syntax.expr(*value).span);
        then(*value);
    }
    then(FlowKind::leave, 0, 0, end);
    // Room for a small body, so that these do not grow one element at a time.
    steps_.reserve(32);
    next_.reserve(16);
    ops_.reserve(64);
    schedule();
    while (!steps_.empty()) {
        const Step step = steps_.back();
        steps_.pop_back();
        if (const auto* stmt = std::get_if<StmtId>(&step)) {
            read(*stmt);
        } else if (const auto* value = std::get_if<Value>(&step)) {
            read(*value);
        } else if (const auto* op = std::get_if<FlowOp>(&step)) {
            emit(*op);
        }
        schedule();
    }

    // Every finding is of a variable, so without one there is nothing to follow.
    if (variables_.empty()) {
        return;
    }

    Unhandled unhandled{variables_, loops_};
    for (const FlowOp& op : ops_) {
        unhandled.apply(op);
    }
    for (const Finding& finding : unhandled.findings()) {
        const std::string_view name = variables_[finding.var].name;
        if (finding.kind == FindingKind::member) {
            report_member(finding.at);
            continue;
        }
        if (const auto& condition = variables_[finding.var].condition) {
            context_.get().drops.push_back(
                Drop{.parameter = *condition, .module = module_, .at = finding.at});
            continue;
        }
        report(finding.at,
               finding.kind == FindingKind::assigned_over
                   ? std::format("`{}` is assigned over, and its `Result` is not handled", name)
                   : std::format("the `Result` in `{}` is never handled", name));
    }
}

void Collector::report(Span at, std::string message) {
    detail::report(context_, module_, kUnhandledResult, at, std::move(message));
}

void Collector::report_member(Span at) {
    report(at, "a `Result` has no members: handle it with `?`, `match` or `catch`");
}

// What a variable holds is known on its paths, so its accesses are reported with them: once for
// each result. A binding that is none, such as a read parameter, holds one result throughout.
void Collector::report_binding_member(names::SymbolId symbol, Span at) {
    if (const auto var = variable(symbol)) {
        then(FlowKind::accessed, *var, 0, at);
    } else if (accessed_.insert(symbol).second) {
        report_member(at);
    }
}

// ----- Statements -----

void Collector::read(StmtId stmt) {
    const SyntaxTree& syntax = syntax_;
    const StmtData& data = syntax.stmt(stmt).data;
    const Span at = syntax.span(syntax.stmt(stmt).span);
    if (const auto* block = std::get_if<BlockStmt>(&data)) {
        read_block(*block);
    } else if (const auto* binding = std::get_if<Binding>(&data)) {
        read_binding(stmt, *binding);
    } else if (const auto* constant = std::get_if<ConstStmt>(&data)) {
        then(constant->init);
    } else if (const auto* discard = std::get_if<Discard>(&data)) {
        then(discard->expr);
    } else if (const auto* assignment = std::get_if<Assignment>(&data)) {
        read_assignment(at, *assignment);
    } else if (const auto* returned = std::get_if<Return>(&data)) {
        if (returned->value) {
            then(*returned->value);
        }
        then(FlowKind::leave, 0, 0, at);
    } else if (const auto* thrown = std::get_if<Throw>(&data)) {
        then(thrown->value);
        then(FlowKind::stop);
    } else if (const auto* expression = std::get_if<ExprStmt>(&data)) {
        if (kind_of(expression->expr) == TypeKind::result) {
            report(at, "this `Result` is not handled: write `_ =` to discard it");
        } else if (const auto condition = condition_of(expression->expr)) {
            context_.get().drops.push_back(
                Drop{.parameter = *condition, .module = module_, .at = at});
        }
        then(expression->expr);
    } else if (const auto* asserted = std::get_if<ComptimeAssert>(&data)) {
        then(asserted->condition);
    } else if (const auto* branch = std::get_if<If>(&data)) {
        read_if(*branch);
    } else if (const auto* loop = std::get_if<For>(&data)) {
        then(loop->from);
        then(loop->to);
        then(FlowKind::loop);
        then(loop->body);
        then(FlowKind::loop_end);
    }
}

// The bindings that the block declares end with it.
void Collector::read_block(const BlockStmt& block) {
    const Context& context = context_;
    const SyntaxTree& syntax = syntax_;
    std::vector<std::uint32_t> declared;
    for (const StmtId stmt : syntax.list(block.statements)) {
        then(stmt);
        const std::optional<TypeRef> bound = std::holds_alternative<Binding>(syntax.stmt(stmt).data)
                                                 ? bound_type(stmt)
                                                 : std::nullopt;
        if (!bound) {
            continue;
        }
        if (const auto local = context.queries.declared(module_, SymbolKind::local, stmt)) {
            declare_binding(*local, syntax.span(syntax.stmt(stmt).span), condition_of(*bound));
            declared.push_back(named_.at(*local));
        }
    }
    for (const std::uint32_t var : declared) {
        then(FlowKind::scope_end, var);
    }
}

void Collector::read_binding(StmtId stmt, const Binding& binding) {
    const Context& context = context_;
    const auto var = variable(context.queries.declared(module_, SymbolKind::local, stmt));
    if (!var) {
        then(binding.init);
        return;
    }
    const std::uint32_t value =
        declare(Variable{.name = {}, .declared = {}, .temporary = true, .condition = std::nullopt});
    then(binding.init, value);
    then(FlowKind::move, *var, value);
}

// The value is evaluated first, and then what the place holds is dropped.
void Collector::read_assignment(Span at, const Assignment& assignment) {
    const auto var =
        assignment.op == AssignOp::assign ? named_variable(assignment.place) : std::nullopt;
    if (!var) {
        then(assignment.place);
        then(assignment.value);
        return;
    }
    const std::uint32_t value =
        declare(Variable{.name = {}, .declared = {}, .temporary = true, .condition = std::nullopt});
    then(assignment.value, value);
    then(FlowKind::overwrite, *var, 0, at);
    then(FlowKind::move, *var, value);
}

// A chain of else if is one fork: each condition runs on the path that reaches it, and each block
// is an arm.
void Collector::read_if(const If& branch) {
    const SyntaxTree& syntax = syntax_;
    const If* at = &branch;
    then(at->condition);
    then(FlowKind::fork);
    while (at != nullptr) {
        then(FlowKind::arm);
        then(at->then_block);
        then(FlowKind::arm_end);
        const If* chained =
            at->else_branch ? std::get_if<If>(&syntax.stmt(*at->else_branch).data) : nullptr;
        if (chained != nullptr) {
            then(chained->condition);
        } else {
            then(FlowKind::arm);
            if (at->else_branch) {
                then(*at->else_branch);
            }
            then(FlowKind::arm_end);
        }
        at = chained;
    }
    then(FlowKind::join);
}

// ----- Expressions -----

// Where a value is bound, parentheses, match arms and catch fallbacks hand on what they give. The
// name of a binding moves what it holds, and any other result is a new one.
void Collector::read(const Value& value) {
    const SyntaxTree& syntax = syntax_;
    const ExprData& data = syntax.expr(value.expr).data;
    if (const auto* paren = std::get_if<Paren>(&data)) {
        then(paren->inner, value.into);
    } else if (const auto* match = std::get_if<Match>(&data)) {
        read_match(*match, value.into);
    } else if (const auto* caught = std::get_if<CatchExpr>(&data)) {
        read_catch(value.expr, *caught, value.into);
    } else if (const auto* block = std::get_if<BlockExpr>(&data)) {
        then(block->block);
    } else if (!value.into) {
        read_expression(value.expr);
    } else if (const auto var = named_variable(value.expr)) {
        then(FlowKind::move, *value.into, *var);
    } else {
        then(value.expr);
        if (gives_result(value.expr)) {
            then(FlowKind::gen, *value.into);
        }
    }
}

// Anywhere else, what a binding holds is handled where the binding is named.
void Collector::read_expression(ExprId expr) {
    const SyntaxTree& syntax = syntax_;
    const ExprData& data = syntax.expr(expr).data;
    if (const auto* path = std::get_if<PathExpr>(&data)) {
        read_path(expr, *path);
    } else if (const auto* unary = std::get_if<Unary>(&data)) {
        then(unary->operand);
    } else if (const auto* binary = std::get_if<Binary>(&data)) {
        then(binary->lhs);
        // The right operand of && and || runs on one path of two.
        if (binary->op == BinaryOp::logical_and || binary->op == BinaryOp::logical_or) {
            then(FlowKind::fork);
            then(FlowKind::arm);
            then(binary->rhs);
            then(FlowKind::arm_end);
            then(FlowKind::arm);
            then(FlowKind::arm_end);
            then(FlowKind::join);
        } else {
            then(binary->rhs);
        }
    } else if (const auto* call = std::get_if<Call>(&data)) {
        then(call->callee);
        for (const ExprId argument : syntax.list(call->args)) {
            then(argument);
        }
    } else if (const auto* index = std::get_if<Index>(&data)) {
        then(index->base);
        for (const std::optional<ExprId> bound : {index->subscript.lower, index->subscript.upper}) {
            if (bound) {
                then(*bound);
            }
        }
    } else if (const auto* access = std::get_if<Member>(&data)) {
        read_member(*access);
    } else if (const auto* propagate = std::get_if<Propagate>(&data)) {
        then(propagate->operand);
    } else if (const auto* array = std::get_if<ArrayLiteral>(&data)) {
        for (const ArrayElement element : syntax.list(array->elements)) {
            then(element.value);
        }
    } else if (const auto* literal = std::get_if<StructLiteral>(&data)) {
        for (const FieldInit field : syntax.list(literal->fields)) {
            then(field.value);
        }
    }
}

// The segments of a path that follow a value are its members. The first one of a result is the
// mistake, and ends what the path is looked at for.
void Collector::read_path(ExprId expr, const PathExpr& path) {
    const Context& context = context_;
    const SyntaxTree& syntax = syntax_;
    const SegmentList segments = syntax.list(path.path.segments);
    const auto head = binding_named(segments.front());
    if (segments.size() == 1) {
        if (const auto var = variable(head)) {
            then(FlowKind::use, *var);
        }
        return;
    }
    if (const auto type = head ? declared_type(context, *head) : std::nullopt;
        type && kind_of(*type) == TypeKind::result) {
        report_binding_member(*head, segments[1]);
        return;
    }
    // A field that holds a result, by the types of the segments.
    const auto& paths = context.result.modules[module_.index].paths;
    const std::span<const SegmentInfo> found = paths.find(expr.index);
    for (std::size_t at = 1; at < found.size(); ++at) {
        const SegmentInfo& before = found[at - 1];
        if (before.target && kind_of(before.type) == TypeKind::result) {
            report_member(segments[static_cast<std::ptrdiff_t>(at)]);
            return;
        }
    }
}

void Collector::read_member(const Member& access) {
    const SyntaxTree& syntax = syntax_;
    if (kind_of(access.base) != TypeKind::result) {
        then(access.base);
        return;
    }
    ExprId base = access.base;
    while (const auto* paren = std::get_if<Paren>(&syntax.expr(base).data)) {
        base = paren->inner;
    }
    const Span name = syntax.span(access.name);
    if (const auto* path = std::get_if<PathExpr>(&syntax.expr(base).data);
        path != nullptr && syntax.list(path->path.segments).size() == 1) {
        if (const auto symbol = binding_named(syntax.list(path->path.segments).front())) {
            report_binding_member(*symbol, name);
            return;
        }
    }
    report_member(name);
    then(access.base);
}

// Each arm that a value reaches is a path, and a match with none ends the path. One that none
// reaches is read apart from the paths. The variables that it declares are those from here on.
void Collector::read_match(const Match& match, std::optional<std::uint32_t> into) {
    const Context& context = context_;
    const SyntaxTree& syntax = syntax_;
    const auto before = static_cast<std::uint32_t>(variables_.size());
    then(match.scrutinee);
    then(FlowKind::fork);
    for (const Arm arm : syntax.list(match.arms)) {
        const bool unreached = context.unreached_arms.contains({module_.index, arm.body.index});
        then(unreached ? FlowKind::dead : FlowKind::arm, unreached ? before : 0);
        then(arm.body, unreached ? std::nullopt : into);
        then(unreached ? FlowKind::dead_end : FlowKind::arm_end);
    }
    then(FlowKind::join);
}

// Two paths: the success of what is caught, which is a new result where it is one, and the handler.
void Collector::read_catch(ExprId expr, const CatchExpr& node, std::optional<std::uint32_t> into) {
    then(node.lhs);
    then(FlowKind::fork);
    then(FlowKind::arm);
    if (into && gives_result(expr)) {
        then(FlowKind::gen, *into);
    }
    then(FlowKind::arm_end);
    then(FlowKind::arm);
    then(node.handler, into);
    then(FlowKind::arm_end);
    then(FlowKind::join);
}

}  // namespace

void check_handling(Context& context, names::ModuleId module, const FnBody& body,
                    std::span<const Owned> owned, std::span<const TypeRef> conditional) {
    Collector{context, module}.check(body, owned, conditional);
}

}  // namespace nex::analysis::detail
