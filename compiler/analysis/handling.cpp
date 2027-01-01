// Result handling (slice 5 spec, Results, throw and return; R10 and R11). A body is read once, into
// the operations on the bindings that hold a Result, in the order they run. From those a graph of
// what may still be unhandled is built, and the drops that a new result reaches are reported.
//
// A node of the graph is what a binding holds at one point: nothing, a new result, or the meeting
// of what other nodes hold. A move hands the node on. Where paths part and meet again, only the
// bindings that one of them changed get a new node. A loop needs no second round: what its end
// holds is one more edge into what its entry holds. So the work is linear in the operations, times
// the nesting that the parser allows and the logarithm of the bindings. Nothing recurses.
//
// The storage of both is kept from one body to the next: reading a body starts by emptying it.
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
#include <memory>
#include <optional>
#include <ranges>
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
class LoopVariables {
public:
    void clear() noexcept {
        runs_.clear();
        variables_.clear();
        open_.clear();
        gained_.clear();
    }

    // Opens a loop, and gives its number.
    [[nodiscard]] std::uint32_t enter() {
        open_.push_back(
            Open{.loop = static_cast<std::uint32_t>(runs_.size()), .first = gained_.size()});
        runs_.emplace_back();
        return open_.back().loop;
    }

    // Adds a binding to the loop that is open, if one is.
    void add(std::uint32_t var) {
        if (!open_.empty()) {
            gained_.push_back(var);
        }
    }

    // Ends the innermost loop. What it gives a result to, the loop around it does too.
    void leave() {
        const Open ended = open_.back();
        open_.pop_back();
        const auto first = gained_.begin() + static_cast<std::ptrdiff_t>(ended.first);
        std::ranges::sort(first, gained_.end());
        const auto repeated = std::ranges::unique(first, gained_.end());
        gained_.erase(repeated.begin(), repeated.end());
        runs_[ended.loop] = Run{.first = variables_.size(), .size = gained_.size() - ended.first};
        variables_.append_range(std::span{gained_}.subspan(ended.first));
        if (open_.empty()) {
            gained_.clear();
        }
    }

    // Those of a loop that has ended, sorted.
    [[nodiscard]] std::span<const std::uint32_t> of(std::uint32_t loop) const {
        const Run run = runs_[loop];
        return std::span{variables_}.subspan(run.first, run.size);
    }

private:
    struct Run {
        std::size_t first{};  // of variables_
        std::size_t size{};
    };

    struct Open {
        std::uint32_t loop{};
        std::size_t first{};  // of gained_: what follows is of the loop
    };

    std::vector<Run> runs_;  // by the number of the loop
    std::vector<std::uint32_t> variables_;
    std::vector<Open> open_;             // the innermost last
    std::vector<std::uint32_t> gained_;  // of the open loops
};

enum class FindingKind : std::uint8_t { member, assigned_over, dropped };

struct Finding {
    std::uint32_t var{};
    Span at;
    FindingKind kind{};
};

// ----- What may be unhandled -----

class Unhandled {
public:
    // Empties it for the operations of a body on the variables, which have to outlive them, as the
    // loops do.
    void start(std::span<const Variable> variables, const LoopVariables& loops);
    void apply(const FlowOp& op);
    // Once every operation is applied: one for each result that may be dropped unhandled, and one
    // for each member access that is the first of a result, or, where the variable holds none that
    // is unhandled, the first since it was last given one.
    // They are kept until the next start.
    [[nodiscard]] std::span<const Finding> findings();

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
        std::size_t seen{};   // of changes_: what follows is of the loop
        std::size_t first{};  // of entries_: what follows is of the loop
        bool reachable{};
    };

    // What a variable holds where a loop begins.
    struct Entry {
        std::uint32_t var;
        std::uint32_t node;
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

    // Fills holding_.
    void find_holding();
    // Whether a result that no search has been through reaches the node.
    [[nodiscard]] bool unreported(std::uint32_t from);
    void enter_dead(std::uint32_t floor);
    void end_dead();
    void enter_loop(std::uint32_t loop);
    void end_loop();
    void leave_all(Span at);

    std::span<const Variable> variables_;
    const LoopVariables* loops_{};       // set by start(), before any other call
    std::vector<std::uint32_t> held_;    // the node of each variable
    std::vector<std::uint32_t> latest_;  // of each variable: the number of what it was last given
    std::vector<std::uint32_t> slot_;    // of each variable: its last entry in joined_
    std::vector<bool> unchecked_;        // whether it is in noted_
    std::vector<std::uint32_t> noted_;
    std::vector<Node> nodes_;
    std::vector<Edge> edges_;
    std::vector<Change> changes_;
    std::vector<Fork> forks_;
    std::vector<Joined> joined_;  // of the open forks, those of the innermost last
    std::vector<Loop> open_loops_;
    std::vector<Entry> entries_;  // of the open loops
    std::vector<Dead> dead_;      // the open arms that no value reaches
    std::vector<Access> accessed_;
    std::vector<Drop> overwritten_;
    std::vector<Drop> dropped_;
    std::uint32_t count_{};  // of the numbers that are given out
    bool reachable_{true};
    // Of findings().
    std::vector<Finding> found_;
    std::vector<bool> searched_;        // by node: whether a search has been through it
    std::vector<bool> holding_;         // by node: whether a result reaches it, reported or not
    std::vector<bool> reported_;        // by what was given: whether an access of it is
    std::vector<std::uint32_t> stack_;  // of the nodes that a search has still to look at
    std::vector<std::uint32_t> last_;   // by node: the last of the list of who takes from it
    std::vector<Edge> takers_;
};

void Unhandled::start(std::span<const Variable> variables, const LoopVariables& loops) {
    variables_ = variables;
    loops_ = &loops;
    held_.assign(variables.size(), kNothing);
    latest_.assign_range(
        std::views::iota(std::uint32_t{0}, static_cast<std::uint32_t>(variables.size())));
    slot_.assign(variables.size(), kNone);
    unchecked_.assign(variables.size(), false);
    noted_.clear();
    nodes_.assign(1, Node{});
    edges_.clear();
    changes_.clear();
    forks_.clear();
    joined_.clear();
    open_loops_.clear();
    entries_.clear();
    dead_.clear();
    accessed_.clear();
    overwritten_.clear();
    dropped_.clear();
    count_ = static_cast<std::uint32_t>(variables.size());
    reachable_ = true;
}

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
    const Loop entered{.seen = changes_.size(), .first = entries_.size(), .reachable = reachable_};
    for (const std::uint32_t var : loops_->of(loop)) {
        const std::uint32_t entry = new_node(false);
        add_edge(entry, held_[var]);
        set(var, entry);
        entries_.push_back(Entry{.var = var, .node = entry});
    }
    open_loops_.push_back(entered);
}

// The body may run no times, so what follows the loop holds what its entry holds: what was there
// before it, and for what the body may give a result to, what an iteration leaves. A variable that
// the body only takes from adds nothing to its entry, so it has no node of its own.
void Unhandled::end_loop() {
    const Loop ended = open_loops_.back();
    open_loops_.pop_back();
    const std::span<const Entry> entries = std::span{entries_}.subspan(ended.first);
    if (reachable_) {
        for (const auto& [var, node] : entries) {
            add_edge(node, held_[var]);
        }
    }
    undo(ended.seen);
    for (const auto& [var, node] : entries) {
        set(var, node);
    }
    entries_.resize(ended.first);
    reachable_ = ended.reachable;
}

// The nodes are followed from each result to those that take what it holds, each once.
void Unhandled::find_holding() {
    last_.assign(nodes_.size(), kNone);
    takers_.clear();
    for (std::uint32_t node = 0; node < nodes_.size(); ++node) {
        if (nodes_[node].result) {
            stack_.push_back(node);
        }
        for (std::uint32_t edge = nodes_[node].edges; edge != kNone; edge = edges_[edge].next) {
            const std::uint32_t from = edges_[edge].from;
            takers_.push_back(Edge{.from = node, .next = last_[from]});
            last_[from] = static_cast<std::uint32_t>(takers_.size() - 1);
        }
    }
    holding_.assign(nodes_.size(), false);
    while (!stack_.empty()) {
        const std::uint32_t node = stack_.back();
        stack_.pop_back();
        if (holding_[node]) {
            continue;
        }
        holding_[node] = true;
        for (std::uint32_t edge = last_[node]; edge != kNone; edge = takers_[edge].next) {
            stack_.push_back(takers_[edge].from);
        }
    }
}

bool Unhandled::unreported(std::uint32_t from) {
    bool found = false;
    stack_.push_back(from);
    while (!stack_.empty()) {
        const std::uint32_t node = stack_.back();
        stack_.pop_back();
        if (node == kNothing || searched_[node]) {
            continue;
        }
        searched_[node] = true;
        found = found || nodes_[node].result;
        for (std::uint32_t edge = nodes_[node].edges; edge != kNone; edge = edges_[edge].next) {
            stack_.push_back(edges_[edge].from);
        }
    }
    return found;
}

// A result is reported once: at a member, else where it is assigned over, else where it is first
// dropped. A node that one search has been through leads to no result that is not reported. An
// access of a variable that holds no result, such as one that was handled, is reported where no
// access was before of what the variable was last given.
std::span<const Finding> Unhandled::findings() {
    found_.clear();
    searched_.assign(nodes_.size(), false);
    if (!accessed_.empty()) {
        find_holding();
        reported_.assign(count_, false);
    }
    for (const Access& access : accessed_) {
        if (holding_[access.node] ? unreported(access.node) : !reported_[access.given]) {
            reported_[access.given] = true;
            found_.push_back(
                Finding{.var = access.var, .at = access.at, .kind = FindingKind::member});
        }
    }
    for (const Drop& drop : overwritten_) {
        if (unreported(drop.node)) {
            found_.push_back(
                Finding{.var = drop.var, .at = drop.at, .kind = FindingKind::assigned_over});
        }
    }
    for (const Drop& drop : dropped_) {
        if (unreported(drop.node)) {
            found_.push_back(Finding{.var = drop.var, .at = drop.at, .kind = FindingKind::dropped});
        }
    }
    return found_;
}

// ----- Reading a body -----

// An expression, and the temporary that takes what its value holds, where it is bound.
struct Value {
    ExprId expr;
    std::optional<std::uint32_t> into;
};

// A let or var that holds a result, whose name stands for the variable from here on.
struct Declared {
    ExprId init;
    names::SymbolId symbol;
    std::uint32_t var{};
};

// What is left to read, and the operations that stand between.
using Step = std::variant<StmtId, Value, Declared, FlowOp>;

// A variable by the binding that it is.
struct Named {
    names::SymbolId symbol;
    std::uint32_t var{};
};

}  // namespace

// Reads one body after another. What it says of a body does not depend on those before it.
class ResultReader {
public:
    explicit ResultReader(Context& context) : context_{context} {}

    void check(names::ModuleId module, const FnBody& body, std::span<const Owned> owned,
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
        const std::optional<TypeRef> found =
            context.result.modules[module_.index].bindings.find(stmt);
        return found && (kind_of(*found) == TypeKind::result || condition_of(*found))
                   ? found
                   : std::nullopt;
    }

    // The local or parameter that the name at this span is.
    [[nodiscard]] std::optional<names::SymbolId> binding_named(Span name) const;
    [[nodiscard]] std::optional<std::uint32_t>
    variable(std::optional<names::SymbolId> symbol) const;
    // The variable that an expression is, when it is the name of one alone.
    [[nodiscard]] std::optional<std::uint32_t> named_variable(ExprId expr) const;
    // Whether reading the expression gives nothing: a literal, a case, self, and the name of
    // anything alone while no binding that holds a result is known by its name. It is asked when
    // the statement of the expression is read, so the bindings that the name can be are read.
    [[nodiscard]] bool gives_nothing(ExprId expr) const;
    // Empties what is kept of the body before.
    void start(names::ModuleId module, std::span<const TypeRef> conditional);
    [[nodiscard]] std::uint32_t declare(const Variable& added);
    [[nodiscard]] std::uint32_t declare_binding(names::SymbolId symbol,
                                                std::optional<Span> declared,
                                                std::optional<TypeRef> condition);
    // Makes the binding known by its name.
    void name(names::SymbolId symbol, std::uint32_t var);

    // Adds to what the step that is read gives, in the order that it runs (run_steps).
    void then(FlowKind kind, std::uint32_t var = 0, std::uint32_t from = 0, Span at = {}) {
        steps_.emplace_back(FlowOp{.kind = kind, .var = var, .from = from, .at = at});
    }

    void then(StmtId stmt) { steps_.emplace_back(stmt); }

    void then(ExprId expr) {
        if (!gives_nothing(expr)) {
            steps_.emplace_back(Value{.expr = expr, .into = std::nullopt});
        }
    }

    void then(ExprId expr, std::optional<std::uint32_t> into) {
        if (into) {
            steps_.emplace_back(Value{.expr = expr, .into = into});
        } else {
            then(expr);
        }
    }

    void run_steps();
    void emit(FlowOp op);

    void read(StmtId stmt);
    void read_block(const BlockStmt& block);
    void read(const Declared& binding);

    void read(const FlowOp& op) { emit(op); }

    void read_assignment(Span at, const Assignment& assignment);
    void read_if(const If& branch);
    void read(const Value& value);
    void read_expression(ExprId expr);
    void read_path(ExprId expr, const PathExpr& path);
    void read_member(const Member& access);
    void read_match(const Match& match, std::optional<std::uint32_t> into);
    // Whether the scrutinee is no place, so that the arms own what they take of it (ADR 0056).
    [[nodiscard]] bool is_temporary(ExprId expr) const;
    // Declares each binding of the pattern of an arm that owns what it takes, where its value is
    // to be handled.
    [[nodiscard]] std::vector<std::uint32_t> declare_bound(PatternId pattern);
    void read_call(ExprId expr, const Call& call);
    // The local that is the place of a call of the prelude's replace, when it holds a result.
    [[nodiscard]] std::optional<std::uint32_t> replaced(ExprId expr, const Call& call) const;
    void read_catch(ExprId expr, const CatchExpr& node, std::optional<std::uint32_t> into);
    void report(Span at, std::string message);
    void report_member(Span at);
    // A member of a result that a local or parameter holds, reported once for each result.
    void report_binding_member(names::SymbolId symbol, Span at);
    // The local or parameter that the path of a value starts at.
    [[nodiscard]] std::optional<names::SymbolId> head_of(std::span<const SegmentInfo> found,
                                                         Span name) const;
    [[nodiscard]] std::optional<names::SymbolId> binding(names::SymbolId symbol) const;

    std::reference_wrapper<Context> context_;
    // Of the body that is read; start sets or empties them all.
    names::ModuleId module_;
    const SyntaxTree* syntax_{};            // of the body being checked, null before the first
    std::span<const TypeRef> conditional_;  // sorted
    std::vector<Step> steps_;               // the next one last
    std::vector<FlowOp> ops_;
    std::vector<Variable> variables_;
    std::vector<Named> named_;               // sorted by symbol
    std::vector<names::SymbolId> accessed_;  // sorted
    LoopVariables loops_;
    Unhandled unhandled_;
};

std::optional<names::SymbolId> ResultReader::binding_named(Span name) const {
    const Context& context = context_;
    const auto use = names::use_at(context.resolution.get().modules[module_.index], name.begin);
    if (!use) {
        return std::nullopt;
    }
    const auto* found = std::get_if<names::Resolved>(&use->outcome);
    if (found == nullptr) {
        return std::nullopt;
    }
    return binding(found->symbol);
}

std::optional<names::SymbolId> ResultReader::binding(names::SymbolId symbol) const {
    const Context& context = context_;
    const SymbolKind kind = names::symbol(context.resolution, symbol).kind;
    return kind == SymbolKind::local || kind == SymbolKind::param ? std::optional{symbol}
                                                                  : std::nullopt;
}

std::optional<names::SymbolId> ResultReader::head_of(std::span<const SegmentInfo> found,
                                                     Span name) const {
    // The names need no search where the path is recorded with what it starts at.
    if (!found.empty() && found.front().target) {
        const auto& symbol = found.front().target->symbol;
        return symbol ? binding(*symbol) : std::nullopt;
    }
    return binding_named(name);
}

std::optional<std::uint32_t> ResultReader::variable(std::optional<names::SymbolId> symbol) const {
    if (!symbol) {
        return std::nullopt;
    }
    const auto found = std::ranges::lower_bound(named_, *symbol, {}, &Named::symbol);
    return found == named_.end() || found->symbol != *symbol ? std::nullopt
                                                             : std::optional{found->var};
}

bool ResultReader::gives_nothing(ExprId expr) const {
    const SyntaxTree& syntax = *syntax_;
    const ExprData& data = syntax.expr(expr).data;
    if (const auto* path = std::get_if<PathExpr>(&data)) {
        return named_.empty() && syntax.list(path->path.segments).size() == 1;
    }
    return std::holds_alternative<Literal>(data) || std::holds_alternative<ContextCase>(data) ||
           std::holds_alternative<SelfExpr>(data) || std::holds_alternative<ErrorExpr>(data);
}

std::optional<std::uint32_t> ResultReader::named_variable(ExprId expr) const {
    if (named_.empty()) {
        return std::nullopt;
    }
    const SyntaxTree& syntax = *syntax_;
    const auto* path = std::get_if<PathExpr>(&syntax.expr(expr).data);
    if (path == nullptr || syntax.list(path->path.segments).size() != 1) {
        return std::nullopt;
    }
    return variable(binding_named(syntax.list(path->path.segments).front()));
}

std::uint32_t ResultReader::declare(const Variable& added) {
    variables_.push_back(added);
    return static_cast<std::uint32_t>(variables_.size() - 1);
}

std::uint32_t ResultReader::declare_binding(names::SymbolId symbol, std::optional<Span> declared,
                                            std::optional<TypeRef> condition) {
    const Context& context = context_;
    return declare(Variable{.name = names::symbol(context.resolution, symbol).name,
                            .declared = declared,
                            .temporary = false,
                            .condition = condition});
}

// Symbols are numbered in the order that a body declares them, which is the one that it is read in,
// so a new one goes to the end.
void ResultReader::name(names::SymbolId symbol, std::uint32_t var) {
    named_.insert(std::ranges::upper_bound(named_, symbol, {}, &Named::symbol),
                  Named{.symbol = symbol, .var = var});
}

// Collects, on the way, the bindings that may hold more after each loop than before it.
void ResultReader::emit(FlowOp op) {
    using enum FlowKind;
    switch (op.kind) {
        case gen:
        case move:
            if (!variables_[op.var].temporary) {
                loops_.add(op.var);
            }
            break;
        case loop:
            op.var = loops_.enter();
            break;
        case loop_end:
            loops_.leave();
            break;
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

void ResultReader::start(names::ModuleId module, std::span<const TypeRef> conditional) {
    const Context& context = context_;
    module_ = module;
    syntax_ = &tree(context, module);
    conditional_ = conditional;
    steps_.clear();
    ops_.clear();
    variables_.clear();
    named_.clear();
    accessed_.clear();
    loops_.clear();
}

// A step puts what it gives after those that are left, and that is then turned round, so that the
// first of it is the next.
void ResultReader::run_steps() {
    while (!steps_.empty()) {
        const Step step = steps_.back();
        steps_.pop_back();
        const std::size_t left = steps_.size();
        std::visit([this](const auto& next) { read(next); }, step);
        std::ranges::reverse(std::span{steps_}.subspan(left));
    }
}

void ResultReader::check(names::ModuleId module, const FnBody& body, std::span<const Owned> owned,
                         std::span<const TypeRef> conditional) {
    start(module, conditional);
    const SyntaxTree& syntax = *syntax_;
    const auto* block = std::get_if<StmtId>(&body);
    const auto* value = std::get_if<ExprId>(&body);
    // A constant is most often a literal.
    if (owned.empty() && block == nullptr && (value == nullptr || gives_nothing(*value))) {
        return;
    }
    // Room for a small body, so that these do not grow one element at a time.
    steps_.reserve(32);
    ops_.reserve(64);
    for (const Owned& parameter : owned) {
        const std::uint32_t var =
            declare_binding(parameter.symbol, std::nullopt, parameter.condition);
        name(parameter.symbol, var);
        emit(FlowOp{.kind = FlowKind::gen, .var = var});
    }
    // The end of the body drops what is left, at its `}` or at the expression after =>.
    Span end{};
    if (block != nullptr) {
        const Span braces = syntax.span(syntax.stmt(*block).span);
        end = Span{.file = braces.file, .begin = braces.end - 1, .end = braces.end};
        then(*block);
    } else if (value != nullptr) {
        end = syntax.span(syntax.expr(*value).span);
        then(*value);
    }
    run_steps();

    // Every finding is of a variable, so without one there is nothing to follow.
    if (variables_.empty()) {
        return;
    }
    emit(FlowOp{.kind = FlowKind::leave, .at = end});

    unhandled_.start(variables_, loops_);
    for (const FlowOp& op : ops_) {
        unhandled_.apply(op);
    }
    for (const Finding& finding : unhandled_.findings()) {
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

void ResultReader::report(Span at, std::string message) {
    detail::report(context_, module_, kUnhandledResult, at, std::move(message));
}

void ResultReader::report_member(Span at) {
    report(at, "a `Result` has no members: handle it with `?`, `match` or `catch`");
}

// What a variable holds is known on its paths, so its accesses are reported with them: once for
// each result. A binding that is none, such as a read parameter, holds one result throughout.
void ResultReader::report_binding_member(names::SymbolId symbol, Span at) {
    if (const auto var = variable(symbol)) {
        then(FlowKind::accessed, *var, 0, at);
    } else if (const auto found = std::ranges::lower_bound(accessed_, symbol);
               found == accessed_.end() || *found != symbol) {
        accessed_.insert(found, symbol);
        report_member(at);
    }
}

// ----- Statements -----

void ResultReader::read(StmtId stmt) {
    const SyntaxTree& syntax = *syntax_;
    const StmtData& data = syntax.stmt(stmt).data;
    const Span at = syntax.span(syntax.stmt(stmt).span);
    if (const auto* block = std::get_if<BlockStmt>(&data)) {
        read_block(*block);
    } else if (const auto* binding = std::get_if<Binding>(&data)) {
        then(binding->init);  // one that holds a result is a Declared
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

// The bindings that the block declares end with it. Their variables have the numbers from first on.
void ResultReader::read_block(const BlockStmt& block) {
    const Context& context = context_;
    const SyntaxTree& syntax = *syntax_;
    const auto first = static_cast<std::uint32_t>(variables_.size());
    for (const StmtId stmt : syntax.list(block.statements)) {
        const auto* binding = std::get_if<Binding>(&syntax.stmt(stmt).data);
        const std::optional<TypeRef> bound = binding != nullptr ? bound_type(stmt) : std::nullopt;
        const std::optional<names::SymbolId> local =
            bound ? context.queries.declared(module_, SymbolKind::local, stmt) : std::nullopt;
        if (!local) {
            then(stmt);
            continue;
        }
        const std::uint32_t var =
            declare_binding(*local, syntax.span(syntax.stmt(stmt).span), condition_of(*bound));
        steps_.emplace_back(Declared{.init = binding->init, .symbol = *local, .var = var});
    }
    for (const std::uint32_t var :
         std::views::iota(first, static_cast<std::uint32_t>(variables_.size()))) {
        then(FlowKind::scope_end, var);
    }
}

void ResultReader::read(const Declared& binding) {
    name(binding.symbol, binding.var);
    const std::uint32_t value =
        declare(Variable{.name = {}, .declared = {}, .temporary = true, .condition = std::nullopt});
    then(binding.init, value);
    then(FlowKind::move, binding.var, value);
}

// The value is evaluated first, and then what the place holds is dropped.
void ResultReader::read_assignment(Span at, const Assignment& assignment) {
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
void ResultReader::read_if(const If& branch) {
    const SyntaxTree& syntax = *syntax_;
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
void ResultReader::read(const Value& value) {
    const SyntaxTree& syntax = *syntax_;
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
void ResultReader::read_expression(ExprId expr) {
    const SyntaxTree& syntax = *syntax_;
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
        read_call(expr, *call);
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

std::optional<std::uint32_t> ResultReader::replaced(ExprId expr, const Call& call) const {
    const Context& context = context_;
    const auto& target = context.result.modules[module_.index].targets[expr.index];
    if (!target || target->kind != TargetKind::builtin_function || !target->symbol ||
        names::symbol(context.resolution, *target->symbol).name != "replace") {
        return std::nullopt;
    }
    // No parentheses to look through: "edit (" is a call of a function named edit.
    const auto arguments = syntax_->list(call.args);
    return arguments.size() == 2 ? named_variable(arguments.front().value()) : std::nullopt;
}

// replace hands what its place holds to its result and leaves a new value there, after the second
// argument: an early exit in that one leaves the place as it was (ADR 0055, question 4).
void ResultReader::read_call(ExprId expr, const Call& call) {
    const SyntaxTree& syntax = *syntax_;
    const auto place = replaced(expr, call);
    then(call.callee);
    const auto arguments = syntax.list(call.args);
    if (!place) {
        for (const CallArg argument : arguments) {
            then(argument.value());
        }
        return;
    }
    then(arguments.back().value());
    then(FlowKind::use, *place);
    then(FlowKind::gen, *place);
}

// The segments of a path that follow a value are its members. The first one of a result is the
// mistake, and ends what the path is looked at for.
void ResultReader::read_path(ExprId expr, const PathExpr& path) {
    const Context& context = context_;
    const SyntaxTree& syntax = *syntax_;
    const SegmentList segments = syntax.list(path.path.segments);
    if (segments.size() == 1) {
        if (const auto var = named_variable(expr)) {
            then(FlowKind::use, *var);
        }
        return;
    }
    const auto& paths = context.result.modules[module_.index].paths;
    const std::span<const SegmentInfo> found = paths.find(expr.index);
    const auto head = head_of(found, segments.front());
    if (const auto type = head ? declared_type(context, *head) : std::nullopt;
        type && kind_of(*type) == TypeKind::result) {
        report_binding_member(*head, segments[1]);
        return;
    }
    // A field that holds a result, by the types of the segments.
    for (std::size_t at = 1; at < found.size(); ++at) {
        const SegmentInfo& before = found[at - 1];
        if (before.target && kind_of(before.type) == TypeKind::result) {
            report_member(segments[static_cast<std::ptrdiff_t>(at)]);
            return;
        }
    }
}

void ResultReader::read_member(const Member& access) {
    const SyntaxTree& syntax = *syntax_;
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

bool ResultReader::is_temporary(ExprId expr) const {
    const Context& context = context_;
    const SyntaxTree& syntax = *syntax_;
    while (const auto* paren = std::get_if<Paren>(&syntax.expr(expr).data)) {
        expr = paren->inner;
    }
    const ExprData& data = syntax.expr(expr).data;
    if (std::holds_alternative<SelfExpr>(data) || std::holds_alternative<Member>(data) ||
        std::holds_alternative<Index>(data)) {
        return false;
    }
    if (!std::holds_alternative<PathExpr>(data)) {
        return true;
    }
    const std::span<const SegmentInfo> found =
        context.result.modules[module_.index].paths.find(expr.index);
    if (found.empty() || !found.front().target) {
        return true;
    }
    const Target& head = *found.front().target;
    if (head.kind == TargetKind::field) {
        return false;
    }
    if (head.kind != TargetKind::binding || !head.symbol) {
        return true;
    }
    const auto* stmt = std::get_if<StmtId>(&names::symbol(context.resolution, *head.symbol).site);
    return stmt != nullptr && std::holds_alternative<ConstStmt>(syntax.stmt(*stmt).data);
}

std::vector<std::uint32_t> ResultReader::declare_bound(PatternId pattern) {
    const Context& context = context_;
    const SyntaxTree& syntax = *syntax_;
    std::vector<std::uint32_t> declared;
    std::vector<PatternId> left{pattern};
    while (!left.empty()) {
        const PatternId next = left.back();
        left.pop_back();
        const PatternNode& node = syntax.pattern(next);
        if (const auto* named = std::get_if<CasePattern>(&node.data)) {
            left.append_range(syntax.list(named->payload) | std::views::reverse);
            continue;
        }
        const auto* binding = std::get_if<BindingPattern>(&node.data);
        if (binding == nullptr) {
            continue;
        }
        const std::optional<TypeRef> found =
            context.result.modules[module_.index].bindings.find(next);
        if (!found || (kind_of(*found) != TypeKind::result && !condition_of(*found))) {
            continue;
        }
        if (const auto local = context.queries.declared(module_, SymbolKind::local, next)) {
            const std::uint32_t var =
                declare_binding(*local, syntax.span(binding->name), condition_of(*found));
            name(*local, var);
            declared.push_back(var);
        }
    }
    return declared;
}

// Each arm that a value reaches is a path, and a match with none ends the path. One that none
// reaches is read apart from the paths. The variables that it declares are those from here on.
void ResultReader::read_match(const Match& match, std::optional<std::uint32_t> into) {
    const Context& context = context_;
    const SyntaxTree& syntax = *syntax_;
    const auto before = static_cast<std::uint32_t>(variables_.size());
    const bool owns = match.mode == AccessMode::take || is_temporary(match.scrutinee);
    then(match.scrutinee);
    then(FlowKind::fork);
    for (const Arm arm : syntax.list(match.arms)) {
        const bool unreached = context.unreached_arms.contains({module_.index, arm.body.index});
        then(unreached ? FlowKind::dead : FlowKind::arm, unreached ? before : 0);
        // Known by name before the body is read, which asks what its names are.
        const std::vector<std::uint32_t> bound =
            owns ? declare_bound(arm.pattern) : std::vector<std::uint32_t>{};
        for (const std::uint32_t var : bound) {
            then(FlowKind::gen, var);
        }
        then(arm.body, unreached ? std::nullopt : into);
        for (const std::uint32_t var : bound | std::views::reverse) {
            then(FlowKind::scope_end, var);
        }
        then(unreached ? FlowKind::dead_end : FlowKind::arm_end);
    }
    then(FlowKind::join);
}

// Two paths: the success of what is caught, which is a new result where it is one, and the handler.
void ResultReader::read_catch(ExprId expr, const CatchExpr& node,
                              std::optional<std::uint32_t> into) {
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

HandlingChecker::HandlingChecker(Context& context)
    : reader_{std::make_unique<ResultReader>(context)} {}

HandlingChecker::~HandlingChecker() = default;

void HandlingChecker::check(names::ModuleId module, const FnBody& body,
                            std::span<const Owned> owned, std::span<const TypeRef> conditional) {
    reader_->check(module, body, owned, conditional);
}

void check_handling(Context& context, names::ModuleId module, const FnBody& body,
                    std::span<const Owned> owned, std::span<const TypeRef> conditional) {
    ResultReader{context}.check(module, body, owned, conditional);
}

}  // namespace nex::analysis::detail
