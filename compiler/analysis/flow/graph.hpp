// The control-flow graph of one body (slice 7 spec, The graph): locals, temporaries and blocks of
// instructions. It fixes the order of evaluation once, so that later analyses read it and do not
// walk the syntax tree for an order. Every ID is a dense index into the lists of its graph.
#pragma once

#include "analysis/analysis.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "support/compact_optional.hpp"
#include "support/source_map.hpp"

#include <compare>
#include <cstdint>
#include <optional>
#include <string_view>
#include <variant>
#include <vector>

namespace nex::analysis::flow {

struct BlockId {
    std::uint32_t index{};

    friend auto operator<=>(const BlockId&, const BlockId&) = default;
};

// Printed as %n, which is TempId{n - 1}.
struct TempId {
    std::uint32_t index{};

    friend auto operator<=>(const TempId&, const TempId&) = default;
};

struct LocalId {
    std::uint32_t index{};

    friend auto operator<=>(const LocalId&, const LocalId&) = default;
};

// scrutinee: holds what a match moved out of a temporary, for its arms.
// lent: a pattern binding whose slot is a reference to a payload of what is matched, and not the
// payload itself (ADR 0056, row 24). Its one Init gives it the loan, and a store to it writes
// through the reference.
enum class LocalKind : std::uint8_t {
    parameter,
    self,
    binding,
    lent,
    join,
    counter,
    scrutinee,
    result,
};

struct Local {
    LocalKind kind{};
    std::string_view name;  // views the source map; empty for join, counter, scrutinee and result
    TypeRef type{};
    Span span{};
    // Of a parameter or self, and of a lent binding, where it is read or edit. implicit_read prints
    // nothing, read prints "read".
    std::optional<AccessMode> mode = std::nullopt;
    bool marked{};        // it has begin and end-scope markers
    bool reassignable{};  // a var binding
};

enum class TempKind : std::uint8_t { value, loan, static_view };

struct Temp {
    TypeRef type{};
    Span span{};
    TempKind kind{};
    bool owned{};  // a value whose type is not known to be Copy; never a loan or a static view
};

// A storage location: a root and the way into it.
using Root = std::variant<LocalId, TempId>;
enum class ProjectionKind : std::uint8_t { field, open_field, element, payload };

struct Projection {
    ProjectionKind kind{};
    CompactOptional<names::SymbolId> symbol = std::nullopt;  // field; payload: the case
    std::string_view name;                                   // field, open field and payload names
    CompactOptional<TempId> index = std::nullopt;            // element
    std::uint32_t position{};                                // payload of a user case

    friend bool operator==(const Projection&, const Projection&) = default;
};

struct Place {
    Root root;
    std::vector<Projection> projections;

    friend bool operator==(const Place&, const Place&) = default;
};

// How an instruction reads a place (spec, Values).
enum class Access : std::uint8_t {
    copy,
    move,
    transfer_open,
    borrow_read,
    borrow_edit,
    view_read,
    view_edit,
    access_open,
};

struct Read {
    TempId result{};
    Access access{};
    bool pattern{};  // a match pattern made it
    bool matched{};  // it lends a `match edit` what it matches, which must be a mutable place
    Place place{};
};

// A literal by its source span, a named constant, or a synthesized bool or integer.
struct Const {
    TempId result{};
    std::variant<Span, names::SymbolId, bool, std::uint64_t> value;
};

// A view of an array literal of literals, which has no owner.
struct Static {
    TempId result{};
    std::uint32_t elements{};
    ExprId literal{};  // the array literal, in the module of the graph
};

struct UnaryInstr {
    TempId result{};
    UnaryOp op{};
    TempId operand{};
};

struct BinaryInstr {
    TempId result{};
    BinaryOp op{};  // never && or ||
    TempId lhs{};
    TempId rhs{};
};

// To the type of result.
struct Convert {
    TempId result{};
    TempId operand{};
};

struct Len {
    TempId result{};
    TempId base{};
};

struct CheckIndex {
    TempId index{};
    TempId length{};
};

struct CheckRange {
    TempId lower{};
    TempId upper{};
    TempId length{};
};

struct Subview {
    TempId result{};
    TempId base{};
    TempId lower{};
    TempId upper{};
};

enum class CalleeKind : std::uint8_t { function, method, builtin_function, builtin_member, open };

struct Callee {
    CalleeKind kind{};
    CompactOptional<names::SymbolId> symbol = std::nullopt;  // function and method
    std::string_view owner;  // built-in member: its type's name, as the table has it
    std::string_view name;   // built-ins and open callees
};

// A place in Graph::callees. A callee is beside its instruction, not in it, so that not every
// instruction takes the room of one.
struct CalleeId {
    std::uint32_t index{};
};

enum class ArgumentMode : std::uint8_t { take, read, edit, open };

struct Argument {
    TempId value{};
    ArgumentMode mode{};
};

struct CallInstr {
    CompactOptional<TempId> result = std::nullopt;  // none for void
    CalleeId callee{};
    std::vector<Argument> arguments;  // the receiver first; a void argument has no operand
    bool receiver{};                  // whether the first argument is one
    // The one of the arguments that the views in the result are borrowed from. None where the
    // result holds no view, or static data only.
    CompactOptional<std::uint32_t> origin = std::nullopt;
};

enum class AggregateKind : std::uint8_t { structure, array, enum_case, open_case };

// One operand of an aggregate.
struct Part {
    TempId value{};
    bool spread{};
    CompactOptional<names::SymbolId> field = std::nullopt;
    std::string_view name;  // a field's name
};

struct Aggregate {
    TempId result{};
    AggregateKind kind{};
    CompactOptional<names::SymbolId> symbol = std::nullopt;  // the struct or the case
    std::uint32_t open_name{};  // open_case: the place of its name in Graph::open_names
    std::vector<Part> parts;
};

// The default of a struct field, which has a graph of its own.
struct DefaultValue {
    TempId result{};
    names::SymbolId field{};
};

// A value that is known once the types are, and that the graph has no instruction for: a member of
// a type parameter, as T.zero, or an operand of no value beside an open one, which the checker has
// yet to reject.
struct OpenValue {
    TempId result{};
    std::string_view name;  // the expression as the source writes it
};

enum class Wrap : std::uint8_t { none, ok, err };

struct Init {
    LocalId local{};
    CompactOptional<TempId> value = std::nullopt;  // none for .ok of void
    Wrap wrap{};
};

// A write that may replace a value.
struct Store {
    Place place{};
    TempId value{};
};

// One part of the value that an Unpack takes apart.
struct Unpacked {
    // Payload steps from the source to the part; none for the whole value, as under `_ =>`.
    std::vector<Projection> path;
    CompactOptional<LocalId> binding = std::nullopt;  // none: the part is cleaned

    friend bool operator==(const Unpacked&, const Unpacked&) = default;
};

// An arm that takes payloads (ADR 0056, row 25). It consumes the source, a scrutinee or join local,
// once: it initializes each binding and lists the parts that it cleans, both in the order of the
// pattern. No two parts overlap.
struct Unpack {
    LocalId source{};
    std::vector<Unpacked> parts;
};

// The failure of a test, which takes the error value.
struct FailTest {
    TempId error{};
};

// What has scope markers.
using Item = std::variant<LocalId, TempId>;

struct Begin {
    Item item;
};

// The end of storage. It does not say that a value is dropped.
struct EndScope {
    Item item;
};

using InstructionData =
    std::variant<Read, Const, Static, UnaryInstr, BinaryInstr, Convert, Len, CheckIndex, CheckRange,
                 Subview, CallInstr, Aggregate, DefaultValue, OpenValue, Init, Store, Unpack,
                 FailTest, Begin, EndScope>;

struct Instruction {
    InstructionData data;
    Span span{};
};

struct Jump {
    BlockId target{};
};

struct Branch {
    TempId condition{};
    BlockId on_true{};
    BlockId on_false{};
};

// What a CaseTest asks: whether the place is that case.
struct CaseSubject {
    Place place{};
    // A user case; none for a built-in case. The test is by name, so it is never open.
    CompactOptional<names::SymbolId> symbol = std::nullopt;
    std::string_view name;
};

// Its subject is in Graph::case_subjects, beside the blocks, so that not every block takes the
// room of one.
struct CaseTest {
    std::uint32_t subject{};
    BlockId on_match{};
    BlockId on_other{};
};

struct ReturnTerminator {};

struct Unreachable {};

// monostate: none yet.
using Terminator =
    std::variant<std::monostate, Jump, Branch, CaseTest, ReturnTerminator, Unreachable>;

struct Block {
    std::vector<Instruction> instructions;
    Terminator terminator = std::monostate{};
    Span span{};  // of the construct that made the block
    Span terminator_span{};
    bool chain{};  // an exit-chain block, printed c<k>
};

// drop_block: that of a struct, whose one parameter is an edit self (ADR 0057). What may not be
// done with that self as a whole is asked of the kind.
enum class GraphKind : std::uint8_t { function, test, field_default, drop_block };
// function or method; test; field or drop block
using GraphSite = std::variant<FnId, DeclId, MemberId>;
enum class DependencyKind : std::uint8_t { function, field_default, constant };

struct Dependency {
    DependencyKind kind{};
    names::SymbolId symbol{};

    friend bool operator==(const Dependency&, const Dependency&) = default;
};

struct WorkCounts {
    std::uint64_t nodes{};  // expression, statement and pattern nodes lowered, each once
    std::uint32_t blocks{};
    std::uint32_t instructions{};  // terminators not counted
    std::uint32_t temporaries{};

    friend bool operator==(const WorkCounts&, const WorkCounts&) = default;
};

struct Graph {
    GraphKind kind{};
    names::ModuleId module{};
    GraphSite site;
    // The function, method or field, or the struct of a drop block.
    std::optional<names::SymbolId> symbol = std::nullopt;
    std::string_view name;                         // a test's string token, quotes included
    Span span{};                                   // the declaration's
    std::vector<LocalId> parameters;               // self first
    std::optional<LocalId> result = std::nullopt;  // $ret
    std::vector<Local> locals;
    std::vector<Temp> temps;
    std::vector<Block> blocks;  // the entry is blocks[0]
    WorkCounts work{};
    std::vector<Dependency> dependencies;  // first reference order, no repeats
    // NOLINTNEXTLINE(readability-redundant-member-init): designated initializers leave it out
    std::vector<Callee> callees{};  // by CalleeId
    // NOLINTNEXTLINE(readability-redundant-member-init): designated initializers leave it out
    std::vector<CaseSubject> case_subjects{};  // by CaseTest::subject
    // NOLINTNEXTLINE(readability-redundant-member-init): designated initializers leave it out
    std::vector<std::string_view> open_names{};  // by Aggregate::open_name
};

// Whether the root is the self of a drop block, and not a loan of it.
[[nodiscard]] inline bool is_dropped_self(const Graph& graph, const Root& root) noexcept {
    const auto* local = std::get_if<LocalId>(&root);
    return graph.kind == GraphKind::drop_block && local != nullptr &&
           graph.locals[local->index].kind == LocalKind::self;
}

// Module path order, then source order.
struct GraphSet {
    std::vector<Graph> graphs;
};

// A large function is mostly these.
static_assert(sizeof(void*) != 8 || sizeof(Instruction) <= 64);
static_assert(sizeof(void*) != 8 || sizeof(Block) <= 80);

}  // namespace nex::analysis::flow
