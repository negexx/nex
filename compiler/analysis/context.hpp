// The working state of one analysis, which the stages share: the tables being built, the
// diagnostics before they are ordered, and what the declarations say. Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/declarations.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

// Where a diagnostic sits: at a signature place, whose failure stops the bodies (plan decision
// D6), or anywhere else.
enum class Placement : std::uint8_t { other, signature };

// A built-in type that a type position may name, and the number of type arguments it takes.
struct BuiltinShape {
    TypeKind kind{};
    std::string_view name;
    std::size_t arguments{};
};

inline constexpr std::array<BuiltinShape, 24> kBuiltinShapes{{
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
    {.kind = TypeKind::buffer, .name = "Buffer", .arguments = 1},
    {.kind = TypeKind::option, .name = "Option", .arguments = 1},
    {.kind = TypeKind::result, .name = "Result", .arguments = 2},
    {.kind = TypeKind::alloc_error, .name = "AllocError", .arguments = 0},
    {.kind = TypeKind::file, .name = "File", .arguments = 0},
    {.kind = TypeKind::io_error, .name = "IoError", .arguments = 0},
}};

struct Report {
    names::ModuleId module;
    Diagnostic diagnostic;
    // A message of Context::mismatches, which the diagnostic takes if it is kept.
    std::optional<std::reference_wrapper<const std::string>> shared{};
};

// It refers to the map, the package and the resolution, which must outlive it.
struct Context {
    std::reference_wrapper<const SourceMap> map;
    std::reference_wrapper<const names::Package> package;
    std::reference_wrapper<const names::Resolution> resolution;
    names::Queries queries;
    Options options;
    Analysis result;
    DeclaredTypes declared;
    std::vector<Report> reports;  // in the order found
    // Each "expected `A`, found `B`" by the two types: many reports say the same one.
    std::map<std::pair<TypeRef, TypeRef>, std::string> mismatches{};
};

// A context whose result has an empty table for each module.
[[nodiscard]] Context make_context(const SourceMap& map, const names::Package& package,
                                   const names::Resolution& resolution, const Options& options);

[[nodiscard]] const SyntaxTree& tree(const Context& context, names::ModuleId module) noexcept;
// The text of a span. It views the source map, so it stays valid for as long as the map.
[[nodiscard]] std::string_view spelling(const Context& context, Span span) noexcept;

// Whether the kind stands for a type that is not known here.
[[nodiscard]] constexpr bool is_unknown(TypeKind kind) noexcept {
    return kind == TypeKind::error || kind == TypeKind::handed_off;
}

// Whether the two are one type, where error and handed_off stand for any type at every depth (D2).
// Iterative, and each pair of parts is compared once.
[[nodiscard]] bool compatible(const TypeTable& types, TypeRef left, TypeRef right);

// The elements of the value and of the view, where the view may be formed from the value: a view of
// an array or a Buffer, and a ViewMut of a view or a str. Until the sites of a view are typed
// (spec, Views, arrays and indexing), it is let through at every place.
[[nodiscard]] std::optional<std::pair<TypeRef, TypeRef>> view_elements(TypeTable& types,
                                                                       TypeRef value, TypeRef view);

// An error at a span of a module. One at a signature place rejects the signatures.
void report(Context& context, names::ModuleId module, DiagnosticCode code, Span at,
            std::string message, Placement placement = Placement::other);

// The same for a message that other reports have too, which is copied only into those that are
// kept.
void report_shared(Context& context, names::ModuleId module, DiagnosticCode code, Span at,
                   const std::string& message);

// Moves the reports into the result, ordered by module and begin offset (then the order found) and
// limited as Options says, with one NX0105 note at the first one left out. Orders the handoffs.
[[nodiscard]] Analysis finish(Context context);

}  // namespace nex::analysis::detail
