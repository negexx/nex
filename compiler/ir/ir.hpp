// The typed Nex IR (slice 9): types, declarations, constants and functions of slots and blocks.
// Drops, checks and moves are explicit instructions. Every ID is a dense index into a list of its
// module or, for slots and blocks, of its function.
#pragma once

#include "support/compact_optional.hpp"
#include "support/source_map.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::ir {

struct TypeId {
    std::uint32_t index{};

    friend auto operator<=>(const TypeId&, const TypeId&) = default;
};

struct StructId {
    std::uint32_t index{};

    friend auto operator<=>(const StructId&, const StructId&) = default;
};

// Option, Result, IoError and AllocError are enums too.
struct EnumId {
    std::uint32_t index{};

    friend auto operator<=>(const EnumId&, const EnumId&) = default;
};

struct ConstantId {
    std::uint32_t index{};

    friend auto operator<=>(const ConstantId&, const ConstantId&) = default;
};

struct GlobalId {
    std::uint32_t index{};

    friend auto operator<=>(const GlobalId&, const GlobalId&) = default;
};

struct FunctionId {
    std::uint32_t index{};

    friend auto operator<=>(const FunctionId&, const FunctionId&) = default;
};

struct SlotId {
    std::uint32_t index{};

    friend auto operator<=>(const SlotId&, const SlotId&) = default;
};

struct BlockId {
    std::uint32_t index{};

    friend auto operator<=>(const BlockId&, const BlockId&) = default;
};

// The case order of an Option, {some(T), none}, and of a Result, {ok(T), err(E)}, where ok has no
// payload for void. The built-ins build and read their results by it.
inline constexpr std::uint32_t kOptionSome = 0;
inline constexpr std::uint32_t kOptionNone = 1;
inline constexpr std::uint32_t kResultOk = 0;
inline constexpr std::uint32_t kResultErr = 1;

// reference: what an edit or read parameter and a `ref` hold. It owns nothing. allocator: the
// provider of the memory of a Vec; a copy of it names the same one, and it owns nothing.
enum class TypeKind : std::uint8_t {
    void_type,
    boolean,
    i8,
    i16,
    i32,
    i64,
    u8,
    u16,
    u32,
    u64,
    isize,
    usize,
    array,
    view,
    view_mut,
    str,
    reference,
    structure,
    enumeration,
    vec,
    string,
    file,
    allocator,
};

[[nodiscard]] constexpr bool is_signed(TypeKind kind) noexcept {
    using enum TypeKind;
    return kind == i8 || kind == i16 || kind == i32 || kind == i64 || kind == isize;
}

[[nodiscard]] constexpr bool is_integer(TypeKind kind) noexcept {
    return kind >= TypeKind::i8 && kind <= TypeKind::usize;
}

// The width of an integer kind; 0 for any other. isize and usize are 64 bits.
[[nodiscard]] constexpr unsigned bit_width(TypeKind kind) noexcept {
    using enum TypeKind;
    switch (kind) {
        case i8:
        case u8:
            return 8;
        case i16:
        case u16:
            return 16;
        case i32:
        case u32:
            return 32;
        case i64:
        case u64:
        case isize:
        case usize:
            return 64;
        default:
            return 0;
    }
}

// Each kind uses the members named for it and leaves the others empty.
struct Type {
    TypeKind kind{};
    TypeId element{};        // array, view, view_mut, reference, vec
    std::uint64_t length{};  // array
    StructId structure{};    // structure
    EnumId enumeration{};    // enumeration

    friend auto operator<=>(const Type&, const Type&) = default;
};

// Equal types have one ID.
// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map allocates when moved
class TypeTable {
public:
    [[nodiscard]] TypeId intern(const Type& type);

    // The type of a kind that needs nothing else, such as a scalar.
    [[nodiscard]] TypeId of(TypeKind kind) { return intern({.kind = kind}); }

    // The reference is good until the next intern.
    [[nodiscard]] const Type& get(TypeId id) const noexcept { return types_[id.index]; }

    [[nodiscard]] std::size_t size() const noexcept { return types_.size(); }

private:
    std::vector<Type> types_;
    std::map<Type, TypeId> ids_;
};

struct Field {
    std::string name;
    TypeId type{};
};

// name is unique in its module, as the IR prints it.
struct Struct {
    std::string name;
    std::vector<Field> fields;
    // Of a struct with a drop block: the function of the block, which takes a reference to the
    // struct and gives nothing. It runs before the fields are cleaned up.
    std::optional<FunctionId> drop = std::nullopt;
};

struct Case {
    std::string name;
    std::vector<TypeId> payloads;
};

struct Enum {
    std::string name;
    std::vector<Case> cases;
};

struct Integer {
    std::uint64_t magnitude{};
    bool negative{};
};

struct ArrayPart {
    ConstantId value{};
    bool spread{};  // the value is an array, whose elements go here
};

struct ArrayConstant {
    std::vector<ArrayPart> parts;
};

// Every field, in declaration order.
struct StructConstant {
    std::vector<ConstantId> fields;
};

struct CaseConstant {
    std::uint32_t case_index{};
    std::vector<ConstantId> payloads;
};

// A part of a constant comes before it in Module::constants, so that parts are shared and a spread
// is never expanded.
struct Constant {
    std::variant<Integer, bool, std::string, ArrayConstant, StructConstant, CaseConstant> value;
};

// Read only: nothing writes to it, moves out of it or gets a ViewMut of it.
struct Global {
    std::string name;
    TypeId type{};
    ConstantId value{};
};

enum class StepKind : std::uint8_t { deref, field, element, payload };

// One step of the way into a place. Each kind uses the members named for it.
struct Step {
    StepKind kind{};
    std::uint32_t index{};     // field: the field; payload: the case
    std::uint32_t position{};  // payload: which payload of the case
    SlotId subscript{};        // element: a usize slot
};

struct Place {
    std::variant<SlotId, GlobalId> root;
    std::vector<Step> steps;
};

struct Const {
    SlotId dst{};
    std::variant<Integer, bool, std::string> value;
};

struct Copy {
    Place dst;
    Place source;
};

// The source is empty afterwards. A move out of a payload empties the whole root.
struct Move {
    Place dst;
    Place source;
};

enum class UnaryOp : std::uint8_t { neg, logical_not };

// neg, on a signed integer, traps overflow by itself where the operand is the minimum of its type.
struct Unary {
    UnaryOp op{};
    SlotId dst{};
    SlotId operand{};
};

enum class BinaryOp : std::uint8_t { add, sub, mul, div, rem };

// On two integers of the type of dst. It traps by itself, with no check instruction before it: add,
// sub and mul trap overflow where the type does not hold the result; div and rem trap zero_divisor
// where rhs is zero; and div traps overflow for a signed minimum by -1, of which rem gives 0.
struct Binary {
    BinaryOp op{};
    SlotId dst{};
    SlotId lhs{};
    SlotId rhs{};
};

enum class CompareOp : std::uint8_t { eq, ne, lt, le, gt, ge };

// The word of an operator, as the printer writes it.
[[nodiscard]] constexpr std::string_view to_string(BinaryOp op) noexcept {
    using enum BinaryOp;
    switch (op) {
        case add:
            return "add";
        case sub:
            return "sub";
        case mul:
            return "mul";
        case div:
            return "div";
        case rem:
            return "rem";
    }
    std::unreachable();
}

[[nodiscard]] constexpr std::string_view to_string(CompareOp op) noexcept {
    using enum CompareOp;
    switch (op) {
        case eq:
            return "eq";
        case ne:
            return "ne";
        case lt:
            return "lt";
        case le:
            return "le";
        case gt:
            return "gt";
        case ge:
            return "ge";
    }
    std::unreachable();
}

struct Compare {
    CompareOp op{};
    SlotId dst{};
    SlotId lhs{};
    SlotId rhs{};
};

// To the type of dst, which holds every value of the source's type, so it never traps.
struct Convert {
    SlotId dst{};
    SlotId operand{};
};

struct Ref {
    SlotId dst{};
    Place source;
};

// A view of a whole array, Vec, String or view.
struct View {
    SlotId dst{};
    Place source;
};

// base is a view or a str, and the bounds are checked before: of a str, also for characters.
struct Subview {
    SlotId dst{};
    SlotId base{};
    SlotId lower{};
    SlotId upper{};
};

struct Len {
    SlotId dst{};
    Place source;
};

// The checks of a subscript, of a range and of an assert are instructions of their own: a step to
// an element and a Subview do not trap, and need the check before them.
//
// Traps index unless index < length.
struct CheckIndex {
    SlotId index{};
    SlotId length{};
};

// Traps range unless lower <= upper <= length.
struct CheckRange {
    SlotId lower{};
    SlotId upper{};
    SlotId length{};
};

enum class TrapKind : std::uint8_t { overflow, zero_divisor, index, range, assertion, no_capacity };

// Traps kind, index or range, unless offset <= length: a bound from the end, before it is
// subtracted.
struct CheckBound {
    TrapKind kind{};
    SlotId offset{};
    SlotId length{};
};

// Traps range where the offset is inside a character of the str: unless it is the length, or the
// byte there is not a UTF-8 continuation byte (10xxxxxx). The check_range before it has found the
// offset not past the length, as this one reads the byte.
struct CheckBoundary {
    SlotId text{};
    SlotId offset{};
};

struct CheckAssert {
    SlotId condition{};
};

struct Operand {
    SlotId value{};
    bool spread{};  // of an array only
};

// Builds a struct, its fields in declaration order; an array; or a case of an enum.
struct Aggregate {
    Place dst;
    std::optional<std::uint32_t> case_index = std::nullopt;  // of an enum
    std::vector<Operand> parts;
};

struct Call {
    std::optional<Place> dst = std::nullopt;  // none for void
    FunctionId callee{};
    std::vector<SlotId> arguments;  // one for each parameter, the receiver first
};

// A receiver is the first argument. vec_* take a reference to the Vec, except vec_new, which makes
// one from its allocator, and file_close takes the File itself. get takes a view, and vec_extend a
// View after the reference. expect_error takes a reference to the Result and one to the expected
// error: it reads both, and takes and cleans up neither. vec_push_reserved traps no_capacity by
// itself; vec_insert traps index past the length, before it allocates, and vec_remove where there
// is no such element. A vec_push or vec_insert that fails cleans up the value that it took.
enum class Builtin : std::uint8_t {
    file_open,
    file_close,
    vec_clear,
    vec_push,
    vec_reserve,
    vec_push_reserved,
    get,
    expect_equal,
    expect_error,
    allocator_heap,
    vec_new,
    vec_allocator,
    vec_clone,
    vec_insert,
    vec_remove,
    vec_extend,
    vec_pop,
};

[[nodiscard]] constexpr std::string_view to_string(Builtin builtin) noexcept {
    using enum Builtin;
    switch (builtin) {
        case file_open:
            return "file_open";
        case file_close:
            return "file_close";
        case vec_clear:
            return "vec_clear";
        case vec_push:
            return "vec_push";
        case vec_reserve:
            return "vec_reserve";
        case vec_push_reserved:
            return "vec_push_reserved";
        case get:
            return "get";
        case expect_equal:
            return "expect_equal";
        case expect_error:
            return "expect_error";
        case allocator_heap:
            return "allocator_heap";
        case vec_new:
            return "vec_new";
        case vec_allocator:
            return "vec_allocator";
        case vec_clone:
            return "vec_clone";
        case vec_insert:
            return "vec_insert";
        case vec_remove:
            return "vec_remove";
        case vec_extend:
            return "vec_extend";
        case vec_pop:
            return "vec_pop";
    }
    std::unreachable();
}

struct CallBuiltin {
    std::optional<Place> dst = std::nullopt;  // none for void
    Builtin builtin{};
    std::vector<SlotId> arguments;
};

// Says which case dst is, after its payloads are built in place.
struct SetCase {
    Place dst;
    std::uint32_t case_index{};
};

struct Drop {
    Place place;
};

// The failure of a test by an error that is passed on, which takes the error value. What it reports
// of the error is found here, before that is cleaned up, but the failure is recorded only when the
// function returns, after its drops; a trap on the way leaves it out.
struct FailTest {
    std::optional<SlotId> error = std::nullopt;  // none for an error of void
};

using InstructionData =
    std::variant<Const, Copy, Move, Unary, Binary, Compare, Convert, Ref, View, Subview, Len,
                 CheckIndex, CheckRange, CheckBound, CheckBoundary, CheckAssert, Aggregate, Call,
                 CallBuiltin, SetCase, Drop, FailTest>;

struct Instruction {
    InstructionData data;
    Span span{};
};

struct Jump {
    BlockId target{};
};

struct Branch {
    SlotId condition{};
    BlockId on_true{};
    BlockId on_false{};
};

struct CaseTest {
    Place place;
    std::uint32_t case_index{};
    BlockId on_match{};
    BlockId on_other{};
};

// The value, if any, is in the function's result slot.
struct Return {};

struct Unreachable {};

// monostate: none yet, which does not verify.
using Terminator = std::variant<std::monostate, Jump, Branch, CaseTest, Return, Unreachable>;

struct Block {
    std::vector<Instruction> instructions;
    Terminator terminator = std::monostate{};
    Span terminator_span{};
};

struct Slot {
    std::string name;  // empty for a temporary
    TypeId type{};
};

struct Function {
    std::string name;  // a test's is its string token, quotes included
    bool test{};
    std::vector<Slot> slots;
    std::vector<SlotId> parameters;
    TypeId result_type{};
    std::optional<SlotId> result = std::nullopt;  // none for void and without a body
    std::vector<Block> blocks;  // the entry is blocks[0]; none for a function without a body
    Span span{};
};

// A function that C calls by the name. What C sees of it is in ir/c_signature.hpp.
struct Export {
    FunctionId function{};
    std::string name;
};

// Structs, enums and functions are in module and then source order, with the built-in enums, such
// as an Option, after those of the package and in the order in which they were found. Constants and
// globals are in the order of their first use.
// NOLINTNEXTLINE(bugprone-exception-escape): it holds a TypeTable, which has a std::map
struct Module {
    TypeTable types;
    std::vector<Struct> structs;
    std::vector<Enum> enums;
    std::vector<Constant> constants;
    std::vector<Global> globals;
    std::vector<Function> functions;
    // The main of a program that is built; none in a library, and in a module made only to be read.
    std::optional<FunctionId> entry = std::nullopt;
    // The exports of a library that is built, in the order of their functions. A module has an
    // entry or exports, never both.
    std::vector<Export> exports;
};

// The types that a value of the type holds by value, each of which is cleaned up with it. A view
// and a reference own nothing, and what a Vec owns is not in the value.
[[nodiscard]] std::vector<TypeId> held_by(const Module& module, const Type& type);

// Whether a value of a type has something to clean up: a Vec, String or File, a struct with a drop
// function, or a type that holds one by field, payload or element. It remembers its answers, so the
// types of the module must not change while it lives.
class CleanupMemo {
public:
    explicit CleanupMemo(const Module& module) : module_{&module} {}

    [[nodiscard]] bool needs(TypeId type);

private:
    const Module* module_;
    std::map<TypeId, bool> answers_;
};

// One question of a CleanupMemo.
[[nodiscard]] bool needs_cleanup(const Module& module, TypeId type);

// The type that a step leads to from a value of the type base, or why it leads nowhere. The types
// of the module must be sound, as verify finds them first.
[[nodiscard]] std::expected<TypeId, std::string>
type_of_step(const Module& module, const Function& function, TypeId base, const Step& step);

// The type of a place of a function, or why it has none. The slots of the function must have types
// of the module.
[[nodiscard]] std::expected<TypeId, std::string>
type_of(const Module& module, const Function& function, const Place& place);

// The text of a module that verifies. It has no spans and no type, struct or enum IDs.
[[nodiscard]] std::string print(const Module& module);

struct Problem {
    CompactOptional<FunctionId> function = std::nullopt;  // none: of the module
    CompactOptional<BlockId> block = std::nullopt;        // none: of the function as a whole
    std::string message;
};

// Every fault of a module, in function and block order. A fault of the types, declarations or
// globals, or else of the slots and signatures of the functions, ends the check there, as nothing
// else can be read without them.
[[nodiscard]] std::vector<Problem> verify(const Module& module);

}  // namespace nex::ir
