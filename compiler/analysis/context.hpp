// The working state of one analysis, which the stages share: the tables being built, the
// diagnostics before they are ordered, and what the declarations say. Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/conformance.hpp"
#include "analysis/constraints.hpp"
#include "analysis/declarations.hpp"
#include "analysis/needs.hpp"
#include "frontend/syntax.hpp"
#include "frontend/token.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <array>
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

// Where a diagnostic sits: at a signature place, whose failure stops the bodies (plan decision
// D6), or anywhere else.
enum class Placement : std::uint8_t { other, signature };

// What the declarations and the rules without a walk ask of the walker: only it can type and
// evaluate a length, and it keeps which types are Copy. Whoever implements it registers itself in
// Context::walker.
class LengthsAndCopies {
public:
    LengthsAndCopies(const LengthsAndCopies&) = delete;
    LengthsAndCopies(LengthsAndCopies&&) = delete;
    LengthsAndCopies& operator=(const LengthsAndCopies&) = delete;
    LengthsAndCopies& operator=(LengthsAndCopies&&) = delete;

    // The value of an array length that is not a literal. Where there is none, the kind of the type
    // that the array then is: error or handed_off.
    [[nodiscard]] virtual std::expected<std::uint64_t, TypeKind>
    array_length(names::ModuleId module, ExprId length, Placement placement) = 0;
    // Types the lengths of Context::units, in the order of what they need.
    virtual void resolve_lengths() = 0;
    // Whether the type is Copy (reference, Copy types).
    [[nodiscard]] virtual bool copyable(TypeRef type) = 0;

protected:
    LengthsAndCopies() = default;
    ~LengthsAndCopies() = default;
};

// A built-in type that a type position may name, and the number of type arguments it takes.
struct BuiltinShape {
    TypeKind kind{};
    std::string_view name;
    std::size_t arguments{};
};

inline constexpr std::array<BuiltinShape, 25> kBuiltinShapes{{
    {.kind = TypeKind::boolean, .name = "bool", .arguments = 0},
    {.kind = TypeKind::i8, .name = "i8", .arguments = 0},
    {.kind = TypeKind::i16, .name = "i16", .arguments = 0},
    {.kind = TypeKind::i32, .name = "i32", .arguments = 0},
    {.kind = TypeKind::i64, .name = "i64", .arguments = 0},
    {.kind = TypeKind::u8, .name = "u8", .arguments = 0},
    {.kind = TypeKind::u16, .name = "u16", .arguments = 0},
    {.kind = TypeKind::u32, .name = "u32", .arguments = 0},
    {.kind = TypeKind::u64, .name = "u64", .arguments = 0},
    {.kind = TypeKind::isize, .name = "isize", .arguments = 0},
    {.kind = TypeKind::usize, .name = "usize", .arguments = 0},
    {.kind = TypeKind::f32, .name = "f32", .arguments = 0},
    {.kind = TypeKind::f64, .name = "f64", .arguments = 0},
    {.kind = TypeKind::void_type, .name = "void", .arguments = 0},
    {.kind = TypeKind::str, .name = "str", .arguments = 0},
    {.kind = TypeKind::string, .name = "String", .arguments = 0},
    {.kind = TypeKind::view, .name = "View", .arguments = 1},
    {.kind = TypeKind::view_mut, .name = "ViewMut", .arguments = 1},
    {.kind = TypeKind::vec, .name = "Vec", .arguments = 1},
    {.kind = TypeKind::option, .name = "Option", .arguments = 1},
    {.kind = TypeKind::result, .name = "Result", .arguments = 2},
    {.kind = TypeKind::alloc_error, .name = "AllocError", .arguments = 0},
    {.kind = TypeKind::file, .name = "File", .arguments = 0},
    {.kind = TypeKind::io_error, .name = "IoError", .arguments = 0},
    {.kind = TypeKind::allocator, .name = "Allocator", .arguments = 0},
}};

// What a Diagnostic is made of if it is kept: a diagnostic of the checker is an error with one
// span, and a program can have one for each of its uses.
struct Report {
    names::ModuleId module;
    DiagnosticCode code;
    Span at;
    // Its own, or one that other reports have too, which the diagnostic copies if it is kept.
    std::variant<std::string, std::reference_wrapper<const std::string>> message;
    std::vector<RelatedLocation> related;
};

// What is read before it is typed, where needs.hpp did not say that it is needed. A read is noted,
// and the constants and lengths are typed again with that need known (requirements.cpp).
struct EarlyReads {
    std::vector<std::uint32_t> pending;  // by SymbolId: its lengths, or the constant, not typed yet
    std::vector<bool> unchecked;         // by SymbolId: a field default that is not typed yet
    std::vector<names::SymbolId> types;  // read while pending
    std::vector<names::SymbolId> defaults;  // read while unchecked
    // With such a read in an evaluation: a constant or a default, and what its value then read.
    std::vector<std::pair<names::SymbolId, names::SymbolId>> values;
};

// What the typing of a component of the needs writes, so that it can be typed again where it read
// what was not typed yet (requirements.cpp).
struct Written {
    std::vector<std::pair<names::ModuleId, ExprId>> expressions;  // that have a type
    std::vector<std::pair<names::ModuleId, TypeId>> types;        // written types that have one
    std::vector<names::SymbolId> defaults;                        // fields that are evaluated
};

// A written type that is to be typed: the first time with its parts still to do, and the second
// time with them done (type_of_written).
struct TypeStep {
    TypeId type;
    bool parts_done{};
};

// Where a body drops a value of a bare type parameter, as it would a Result that went unhandled
// (slice 6, plan decision S9): a condition on the parameter, which is not reported there.
struct Drop {
    TypeRef parameter;
    names::ModuleId module;
    Span at;
};

// It refers to the map, the package and the resolution, which must outlive it.
// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::deque allocate when moved
struct Context {
    std::reference_wrapper<const SourceMap> map;
    std::reference_wrapper<const names::Package> package;
    std::reference_wrapper<const names::Resolution> resolution;
    names::Queries queries;
    Options options;
    Analysis result;
    DeclaredTypes declared;
    std::vector<Report> reports;  // in the order found
    // While muted is not zero what is reported is held, and not kept in reports: a handler is typed
    // once with a failure that the use around it has not solved, and again when it has
    // (Walker::retype_catches), which finds the held reports of what is typed again again, and
    // keeps the rest.
    std::size_t muted{};
    std::vector<Report> held;
    // The take markers that are missing or wrong, which join reports when the run ends.
    std::vector<Report> markers;
    // Each "expected `A`, found `B`" by the two types: many reports say the same one.
    std::map<std::pair<TypeRef, TypeRef>, std::string> mismatches;
    std::map<TypeRef, std::string> unfixed;   // "nothing fixes `T`" by the parameter, likewise
    std::map<TypeRef, std::string> uncopied;  // "a spread needs `Copy` elements", likewise
    // The walker of this analysis, once it is made. Without one, as in a unit test, a length that
    // is not a literal is an error, and no type is Copy.
    std::optional<std::reference_wrapper<LengthsAndCopies>> walker;
    // The written types of the declarations that need such lengths, and those of them that are not
    // typed yet, by module and TypeId.
    std::vector<LengthUnit> units;
    std::set<std::pair<std::uint32_t, std::uint32_t>> pending;
    // The arms of a match that no value reaches, by module and the ExprId of their body: they are
    // on no path (block_endings.cpp, handling.cpp). An arm of a match that is not judged is none of
    // them. finish moves them to Analysis.
    std::set<std::pair<std::uint32_t, std::uint32_t>> unreached_arms;
    // The lengths that a body typed with a mistake, by module and ExprId: they are not evaluated.
    std::set<std::pair<std::uint32_t, std::uint32_t>> mistyped_lengths;
    // The first length that has no value and is not left open: reported where nothing else is.
    std::optional<std::pair<names::ModuleId, Span>> failed_length;
    mutable EarlyReads early{};  // a read of a const Context notes itself
    Written written{};
    // The constants that a report of a cycle of needs has named, by SymbolId: each is said once.
    std::set<std::uint32_t> said_cycles;
    // The constraints of the generic parameters asked about (constraints.hpp).
    ConstraintMemo constraints;
    // The conformances that the declarations make (conformance.hpp).
    Conformances conformances;
    // What the checks of the uses of generic declarations keep (constraints.hpp).
    UseChecks uses;
    // What the bodies of generic declarations drop, in the order found (conditions.hpp).
    std::vector<Drop> drops;
    // The generic parameters whose argument must not be a Result, as the conditions found them.
    std::vector<names::SymbolId> conditioned;
    // Of type_of_written, kept so that a type does not allocate its own: the steps that are left,
    // those of a call inside another one last, and the type arguments of the type being typed.
    std::vector<TypeStep> type_steps;
    std::vector<TypeRef> type_arguments;
};

// Notes a read of the type of the symbol. A constant that is being typed and has a type already, as
// its annotation gives it, has nothing more to type for that.
inline void note_read(const Context& context, names::SymbolId symbol) {
    if (context.early.pending[symbol.index] != 0 &&
        (!context.declared.symbols[symbol.index] ||
         names::symbol(context.resolution, symbol).kind != names::SymbolKind::constant)) {
        context.early.types.push_back(symbol);
    }
}

// The note that says how many errors were not reported, and where the first of them is.
[[nodiscard]] Diagnostic not_reported_note(std::size_t left_out, const Location& first_left_out);

// A context whose result has an empty table for each module.
[[nodiscard]] Context make_context(const SourceMap& map, const names::Package& package,
                                   const names::Resolution& resolution, const Options& options);

[[nodiscard]] const SyntaxTree& tree(const Context& context, names::ModuleId module) noexcept;
// The text of a span. It views the source map, so it stays valid for as long as the map.
[[nodiscard]] std::string_view spelling(const Context& context, Span span) noexcept;
// The uses of names in a range of the module, in order.
[[nodiscard]] std::span<const names::NameUse> uses_within(const Context& context,
                                                          names::ModuleId module, Span range);
// The span of the first token of that kind in a gap between two nodes, else the gap.
[[nodiscard]] Span token_in(const Context& context, Span gap, TokenKind token);

[[nodiscard]] constexpr bool is_arithmetic(BinaryOp op) noexcept {
    using enum BinaryOp;
    return op == multiply || op == divide || op == remainder || op == add || op == subtract;
}

// Whether the kind stands for a type that is not known here.
[[nodiscard]] constexpr bool is_unknown(TypeKind kind) noexcept {
    return kind == TypeKind::error || kind == TypeKind::handed_off;
}

// What typed_as has found, by a part of the type of a constant, what is asked of that part and
// whether the constant is wide: these decide what the part becomes.
using TypedParts = std::map<std::tuple<TypeRef, std::optional<TypeRef>, bool>, TypeRef>;

// The type that a use of a constant made of literals has, where expected is asked of it: its
// arrays and options over the types that are expected in their places, and else over i64, u64 for
// a wide constant, or f64 (R1 and R2). The constant itself where expected is untyped too. A part
// that is in found costs nothing more.
[[nodiscard]] TypeRef typed_as(TypeTable& types, TypedParts& found, TypeRef constant,
                               std::optional<TypeRef> expected, bool wide);

// The elements of the value and of the view, where the view may be formed from the value: a view of
// an array or a Vec, and a ViewMut of a view or a str. Whether the place is a site of a view is
// the caller's question (Walker::form_view).
[[nodiscard]] std::optional<std::pair<TypeRef, TypeRef>> view_elements(TypeTable& types,
                                                                       TypeRef value, TypeRef view);

// An error at a span of a module. One at a signature place rejects the signatures.
void report(Context& context, names::ModuleId module, DiagnosticCode code, Span at,
            std::string message, Placement placement = Placement::other);

// The same for a message that other reports have too, which is copied only into those that are
// kept.
void report_shared(Context& context, names::ModuleId module, DiagnosticCode code, Span at,
                   const std::string& message);

// An error with other places that explain it, such as where a parameter is dropped.
void report_related(Context& context, names::ModuleId module, DiagnosticCode code, Span at,
                    std::string message, std::vector<RelatedLocation> related);

// Moves the reports into the result, ordered by module and begin offset (then the order found) and
// limited as Options says, with one NX0105 note at the first one left out.
[[nodiscard]] Analysis finish(Context context);

}  // namespace nex::analysis::detail
