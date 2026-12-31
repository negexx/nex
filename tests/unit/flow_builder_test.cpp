// The access modes and the graph builder (slice 7 spec, Values, Scopes and exits; reference,
// implicit transfer sites). The expected graphs are written by hand, and each graph that is built
// is verified.
#include "analysis/analysis.hpp"
#include "analysis/flow/builder.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/modes.hpp"
#include "analysis_fixture.hpp"
#include "flow_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::Typed;
using flow_fixture::kSpan;
using nex::analysis::Target;
using nex::analysis::TargetKind;
using nex::analysis::TypeKind;
using nex::analysis::TypeRef;
using nex::analysis::TypeTable;
using nex::analysis::flow::Access;
using nex::analysis::flow::BlockId;
using nex::analysis::flow::Branch;
using nex::analysis::flow::Const;
using nex::analysis::flow::EndScope;
using nex::analysis::flow::Graph;
using nex::analysis::flow::Jump;
using nex::analysis::flow::LocalId;
using nex::analysis::flow::LocalKind;
using nex::analysis::flow::Problem;
using nex::analysis::flow::ReturnTerminator;
using nex::analysis::flow::TempId;
using nex::analysis::flow::TempKind;
using nex::analysis::flow::VerifyMode;
using nex::analysis::flow::detail::access_at;
using nex::analysis::flow::detail::CallModes;
using nex::analysis::flow::detail::Copyness;
using nex::analysis::flow::detail::GraphBuilder;
using nex::analysis::flow::detail::Modes;
using nex::analysis::flow::detail::ParamMode;
using nex::analysis::flow::detail::Site;
using nex::names::SymbolId;
using nex::names::SymbolKind;

static_assert(access_at(Site::read, Copyness::yes, false) == Access::copy);

TEST(FlowBuilder, AccessAtEverySite) {
    // In the order yes, yes with a view, no, no with a view, open, open with a view.
    struct Row {
        Site site{};
        std::array<Access, 6> expected{};
    };
    using enum Access;
    constexpr std::array kRows{
        Row{.site = Site::transfer,
            .expected = {copy, copy, move, move, transfer_open, transfer_open}},
        Row{.site = Site::read,
            .expected = {copy, borrow_read, borrow_read, borrow_read, borrow_read, borrow_read}},
        Row{.site = Site::edit,
            .expected = {borrow_edit, borrow_edit, borrow_edit, borrow_edit, borrow_edit,
                         borrow_edit}},
        Row{.site = Site::view_read,
            .expected = {view_read, view_read, view_read, view_read, view_read, view_read}},
        Row{.site = Site::view_edit,
            .expected = {view_edit, view_edit, view_edit, view_edit, view_edit, view_edit}},
        Row{.site = Site::open,
            .expected = {access_open, access_open, access_open, access_open, access_open,
                         access_open}},
    };
    for (const Row& row : kRows) {
        std::size_t at = 0;
        for (const Copyness copyness : {Copyness::yes, Copyness::no, Copyness::open}) {
            for (const bool view : {false, true}) {
                EXPECT_EQ(access_at(row.site, copyness, view), row.expected.at(at))
                    << "site " << static_cast<int>(row.site) << ", column " << at;
                ++at;
            }
        }
    }
}

// The bindings whose types the tests of copyness and views ask about.
constexpr std::string_view kTypes{
    "import std.fs.{File, IoError}\n"
    "struct P { a: u8 }\n"
    "enum Flat { a, b }\n"
    "enum Full { a, b(u8) }\n"
    "interface Shape { fn area() -> u8 }\n"
    "struct Box<T: Copy> {\n"
    "    n: u8\n"
    "    fn put(boxed: T) {}\n"
    "}\n"
    "struct Crate<T> {\n"
    "    n: u8\n"
    "    fn keep(crated: T) {}\n"
    "}\n"
    "fn scalars(a: u8, ok: bool, wide: f64, s: str, io: IoError, alloc: AllocError) {}\n"
    "fn owners(v: View<u8>, edit m: ViewMut<u8>, arr: [u8; 2], buf: Buffer<u8>,\n"
    "          text: String, file: File, p: P, flat: Flat, full: Full) {}\n"
    "fn wrapped(o: Option<u8>, ob: Option<Buffer<u8>>, ov: Option<View<u8>>,\n"
    "           rf: Result<File, IoError>, ru: Result<u8, IoError>,\n"
    "           rv: Result<View<u8>, IoError>) {}\n"
    "fn copied<T: Copy>(c: T, oc: Option<T>) {}\n"
    "fn both<T: Ordered + Copy>(c: T) {}\n"
    "fn generic<T: Ordered, U, S: Shape>(o: T, u: U, ou: Option<U>, s: S,\n"
    "                                    mixed: Result<U, Buffer<u8>>) {}\n"};

// Types that hold a view where none may be: the field of Holder, the payload of Carried, `words`
// and `bv` are NX0208, and the types of all the parameters are found all the same.
constexpr std::string_view kHolding{"struct Crate<T> { n: u8 }\n"
                                    "struct Holder { head: View<u8> }\n"
                                    "struct Nested { inner: Option<Holder> }\n"
                                    "enum Carried { none, some(View<u8>) }\n"
                                    "fn holders(h: Holder, n: Nested, oh: Option<Holder>) {}\n"
                                    "fn elements(words: [str; 2], many: [Holder; 2],\n"
                                    "            bv: Buffer<View<u8>>) {}\n"
                                    "fn others(e: Carried, boxed: Crate<u8>) {}\n"};

[[nodiscard]] TypeRef parameter_type(const Typed& typed, std::string_view function,
                                     std::string_view name) {
    const std::vector<nex::names::Symbol>& symbols = typed.checked.resolution.symbols;
    for (std::size_t at = 0; at < symbols.size(); ++at) {
        const nex::names::Symbol& symbol = symbols[at];
        if (symbol.kind == SymbolKind::param && symbol.name == name && symbol.parent &&
            symbols[symbol.parent->index].name == function) {
            if (const std::optional<TypeRef> type = typed.analysis.declared.at(at)) {
                return *type;
            }
        }
    }
    ADD_FAILURE() << "no type of " << function << "." << name;
    return {};
}

[[nodiscard]] Typed typed_bindings() {
    Typed typed = type_check({{.path = "main", .text = std::string{kTypes}}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              std::vector<names_fixture::Reported>{});
    return typed;
}

[[nodiscard]] Typed holding_bindings() {
    Typed typed = type_check({{.path = "main", .text = std::string{kHolding}}});
    std::vector<std::uint64_t> lines;
    for (const auto& reported :
         names_fixture::reported_of(typed.checked, typed.analysis.diagnostics)) {
        EXPECT_EQ(reported.code, "NX0208");
        lines.push_back(reported.line);
    }
    EXPECT_EQ(lines, (std::vector<std::uint64_t>{2, 4, 6, 7}));
    return typed;
}

// The kinds that no parameter can have.
void expect_copyness_of_unwritten_kinds(TypeTable& types, Modes& modes) {
    EXPECT_EQ(modes.copyness(types.of(TypeKind::void_type)), Copyness::yes);
    EXPECT_EQ(modes.copyness(types.of(TypeKind::untyped_integer)), Copyness::yes);
    EXPECT_EQ(modes.copyness(types.of(TypeKind::untyped_float)), Copyness::yes);
    EXPECT_EQ(modes.copyness(types.of(TypeKind::handed_off)), Copyness::open);
    EXPECT_EQ(modes.copyness(types.of(TypeKind::error)), Copyness::open);
}

TEST(FlowBuilder, Copyness) {
    Typed typed = typed_bindings();
    TypeTable& types = typed.analysis.types;
    Modes modes{typed.checked.map, typed.checked.package, typed.checked.resolution, typed.analysis};

    struct Row {
        std::string_view function;
        std::string_view name;
        Copyness expected{};
    };
    using enum Copyness;
    constexpr std::array kRows{
        Row{.function = "scalars", .name = "a", .expected = yes},
        Row{.function = "scalars", .name = "ok", .expected = yes},
        Row{.function = "scalars", .name = "wide", .expected = yes},
        Row{.function = "scalars", .name = "s", .expected = yes},
        Row{.function = "scalars", .name = "io", .expected = yes},
        Row{.function = "scalars", .name = "alloc", .expected = yes},
        Row{.function = "owners", .name = "v", .expected = yes},
        Row{.function = "owners", .name = "m", .expected = no},
        Row{.function = "owners", .name = "arr", .expected = no},
        Row{.function = "owners", .name = "buf", .expected = no},
        Row{.function = "owners", .name = "text", .expected = no},
        Row{.function = "owners", .name = "file", .expected = no},
        Row{.function = "owners", .name = "p", .expected = no},
        Row{.function = "owners", .name = "flat", .expected = yes},
        Row{.function = "owners", .name = "full", .expected = no},
        Row{.function = "wrapped", .name = "o", .expected = yes},
        Row{.function = "wrapped", .name = "ob", .expected = no},
        Row{.function = "wrapped", .name = "rf", .expected = no},
        Row{.function = "wrapped", .name = "ru", .expected = yes},
        Row{.function = "copied", .name = "c", .expected = yes},
        Row{.function = "copied", .name = "oc", .expected = yes},
        Row{.function = "both", .name = "c", .expected = yes},
        Row{.function = "put", .name = "boxed", .expected = yes},
        Row{.function = "keep", .name = "crated", .expected = no},
        Row{.function = "generic", .name = "o", .expected = no},
        Row{.function = "generic", .name = "u", .expected = no},
        Row{.function = "generic", .name = "ou", .expected = no},
        Row{.function = "generic", .name = "s", .expected = no},
        Row{.function = "generic", .name = "mixed", .expected = no},
    };
    for (const Row& row : kRows) {
        EXPECT_EQ(modes.copyness(parameter_type(typed, row.function, row.name)), row.expected)
            << row.function << "." << row.name;
    }
    expect_copyness_of_unwritten_kinds(types, modes);
}

struct ViewRow {
    std::string_view function;
    std::string_view name;
    bool expected{};
};

void expect_holds_view(const Typed& typed, std::span<const ViewRow> rows) {
    Modes modes{typed.checked.map, typed.checked.package, typed.checked.resolution, typed.analysis};
    for (const ViewRow& row : rows) {
        EXPECT_EQ(modes.holds_view(parameter_type(typed, row.function, row.name)), row.expected)
            << row.function << "." << row.name;
    }
}

TEST(FlowBuilder, HoldsView) {
    using Row = ViewRow;
    constexpr std::array kRows{
        Row{.function = "owners", .name = "v", .expected = true},
        Row{.function = "scalars", .name = "s", .expected = true},
        Row{.function = "wrapped", .name = "ov", .expected = true},
        Row{.function = "owners", .name = "m", .expected = true},
        Row{.function = "wrapped", .name = "rv", .expected = true},
        Row{.function = "scalars", .name = "a", .expected = false},
        Row{.function = "owners", .name = "buf", .expected = false},
        Row{.function = "wrapped", .name = "o", .expected = false},
        Row{.function = "owners", .name = "p", .expected = false},
        Row{.function = "copied", .name = "c", .expected = false},
        Row{.function = "owners", .name = "full", .expected = false},
    };
    expect_holds_view(typed_bindings(), kRows);
    // A view in an array or a type argument.
    constexpr std::array kHoldingRows{
        Row{.function = "elements", .name = "words", .expected = true},
        Row{.function = "elements", .name = "bv", .expected = true},
        Row{.function = "others", .name = "boxed", .expected = false},
    };
    expect_holds_view(holding_bindings(), kHoldingRows);
}

constexpr std::string_view kCallees{"import util.{far}\n"
                                    "struct C {\n"
                                    "    n: u8\n"
                                    "    fn plain(a: u8) {}\n"
                                    "    read fn look() {}\n"
                                    "    edit fn bump() {}\n"
                                    "    take fn finish(take b: Buffer<u8>) {}\n"
                                    "    static fn make() -> u8 { return 0 }\n"
                                    "}\n"
                                    "interface Shape { fn area() -> u8 }\n"
                                    "fn f(a: u8, read b: u8, edit c: u8, take d: u8) {}\n"};

[[nodiscard]] Target target_of(const Typed& typed, TargetKind kind, SymbolKind symbol_kind,
                               std::string_view name) {
    const std::vector<nex::names::Symbol>& symbols = typed.checked.resolution.symbols;
    for (std::uint32_t at = 0; at < symbols.size(); ++at) {
        if (symbols[at].kind == symbol_kind && symbols[at].name == name) {
            return Target{
                .kind = kind, .symbol = SymbolId{.index = at}, .builtin_member = {}, .type = {}};
        }
    }
    ADD_FAILURE() << "no symbol " << name;
    return Target{.kind = kind, .symbol = std::nullopt, .builtin_member = {}, .type = {}};
}

TEST(FlowBuilder, CallModesOfFunctionsAndMethods) {
    const Typed typed = type_check({{.path = "main", .text = std::string{kCallees}},
                                    {.path = "util", .text = "pub fn far(edit x: u8) {}\n"}});
    const Modes modes{typed.checked.map, typed.checked.package, typed.checked.resolution,
                      typed.analysis};
    const auto expect_modes = [&](TargetKind kind, SymbolKind symbol_kind, std::string_view name,
                                  std::optional<ParamMode> receiver,
                                  const std::vector<ParamMode>& params) {
        const std::optional<CallModes> found =
            modes.call_modes(target_of(typed, kind, symbol_kind, name), {});
        if (!found) {
            ADD_FAILURE() << "no modes of " << name;
            return;
        }
        EXPECT_EQ(found->receiver, receiver) << name;
        EXPECT_EQ(found->params, params) << name;
    };
    using enum ParamMode;
    expect_modes(TargetKind::function, SymbolKind::function, "f", std::nullopt,
                 {read, read, edit, take});
    expect_modes(TargetKind::function, SymbolKind::function, "far", std::nullopt, {edit});
    expect_modes(TargetKind::method, SymbolKind::method, "plain", read, {read});
    expect_modes(TargetKind::method, SymbolKind::method, "look", read, {});
    expect_modes(TargetKind::method, SymbolKind::method, "bump", edit, {});
    expect_modes(TargetKind::method, SymbolKind::method, "finish", take, {take});
    expect_modes(TargetKind::method, SymbolKind::method, "make", std::nullopt, {});
    expect_modes(TargetKind::builtin_function, SymbolKind::function, "print", std::nullopt, {read});
    expect_modes(TargetKind::builtin_function, SymbolKind::function, "assert", std::nullopt,
                 {read});
    // A signature of an interface has the modes that it declares.
    expect_modes(TargetKind::method, SymbolKind::method, "area", read, {});
    // A field of a built-in type is no call.
    EXPECT_FALSE(modes.call_modes(Target{.kind = TargetKind::builtin_member,
                                         .symbol = std::nullopt,
                                         .builtin_member = "len",
                                         .type = {}},
                                  "Buffer"));
}

[[nodiscard]] std::optional<CallModes> built_in_modes(const Modes& modes, std::string_view owner,
                                                      std::string_view name) {
    return modes.call_modes(Target{.kind = TargetKind::builtin_member,
                                   .symbol = std::nullopt,
                                   .builtin_member = name,
                                   .type = {}},
                            owner);
}

void expect_built_in_modes(const Modes& modes, std::string_view owner, std::string_view name,
                           std::optional<ParamMode> receiver,
                           const std::vector<ParamMode>& params) {
    const std::optional<CallModes> found = built_in_modes(modes, owner, name);
    if (!found) {
        ADD_FAILURE() << "no modes of " << owner << "." << name;
        return;
    }
    EXPECT_EQ(found->receiver, receiver) << owner << "." << name;
    EXPECT_EQ(found->params, params) << owner << "." << name;
}

// Of a built-in method, from the built-in table, by the name of its type and of the member. The
// table lists no parameter of expect.equal, which reads both arguments.
TEST(FlowBuilder, BuiltInMethodModes) {
    const Typed typed = typed_bindings();
    const Modes modes{typed.checked.map, typed.checked.package, typed.checked.resolution,
                      typed.analysis};
    const auto modes_of = [&modes](std::string_view owner, std::string_view name) {
        return built_in_modes(modes, owner, name);
    };
    const auto expect_modes = [&modes](std::string_view owner, std::string_view name,
                                       std::optional<ParamMode> receiver,
                                       const std::vector<ParamMode>& params) {
        expect_built_in_modes(modes, owner, name, receiver, params);
    };
    using enum ParamMode;
    expect_modes("Buffer", "clear", edit, {});
    expect_modes("Buffer", "try_reserve", edit, {read});
    expect_modes("Buffer", "push_reserved", edit, {take});
    expect_modes("Buffer", "try_push", edit, {take});
    expect_modes("Buffer", "get", read, {read});
    expect_modes("View", "get", read, {read});
    expect_modes("[T; n]", "get", read, {read});
    expect_modes("str", "bytes", read, {});
    expect_modes("File", "open", std::nullopt, {read});
    expect_modes("File", "close", take, {});
    expect_modes("expect", "error", read, {read, read});
    expect_modes("expect", "equal", read, {read, read});
    // A field, and what the table does not name.
    EXPECT_FALSE(modes_of("Buffer", "len"));
    EXPECT_FALSE(modes_of("Buffer", "frob"));
    EXPECT_FALSE(modes_of("", "clear"));
}

// The reading of both arguments of expect.equal stands in for what the table does not list: a row
// that lists them decides.
TEST(FlowBuilder, ListedParametersOfExpectEqualDecide) {
    using nex::AccessMode;
    using nex::analysis::flow::detail::builtin_params;
    using enum ParamMode;
    EXPECT_EQ(builtin_params("expect", "equal", {}), (std::vector{read, read}));
    constexpr std::array kListed{AccessMode::edit, AccessMode::take};
    EXPECT_EQ(builtin_params("expect", "equal", kListed), (std::vector{edit, take}));
}

// A builder over an empty graph. Every value is a bool, so that only the builder is in question.
class Scaffold {
public:
    [[nodiscard]] Graph& graph() noexcept { return graph_; }

    [[nodiscard]] GraphBuilder& builder() noexcept { return builder_; }

    // Another empty graph for the same builder, as the lowering does for each body.
    void restart() {
        graph_ = empty();
        builder_.reset(graph_);
    }

    [[nodiscard]] BlockId block() { return builder_.new_block(kSpan); }

    [[nodiscard]] TempId temp(bool owned) {
        return builder_.temp(boolean_, kSpan, TempKind::value, owned);
    }

    void define(TempId temp) { builder_.emit(Const{.result = temp, .value = true}, kSpan); }

    // A Copy temporary, which has no markers.
    [[nodiscard]] TempId copy() {
        const TempId made = temp(false);
        define(made);
        return made;
    }

    // An owned temporary of the current statement, begun and then defined.
    TempId owned() {
        const TempId made = temp(true);
        builder_.begin_owned(made, kSpan);
        define(made);
        return made;
    }

    [[nodiscard]] LocalId local(LocalKind kind, std::string_view name) {
        return builder_.local({.kind = kind, .name = name, .type = boolean_, .span = kSpan});
    }

    void branch(TempId condition, BlockId on_true, BlockId on_false) {
        builder_.terminate(Branch{.condition = condition, .on_true = on_true, .on_false = on_false},
                           kSpan);
    }

    void jump(BlockId target) { builder_.terminate(Jump{.target = target}, kSpan); }

    [[nodiscard]] std::string text() const {
        return nex::analysis::flow::print(graph_, nex::SourceMap{}, nex::names::Resolution{},
                                          types_, {.spans = false, .work = false});
    }

    [[nodiscard]] std::vector<std::string> problems() const {
        std::vector<std::string> found;
        for (const Problem& problem :
             nex::analysis::flow::verify(graph_, types_, VerifyMode::built)) {
            found.push_back(std::format("rule {} in block {}: {}", std::to_underlying(problem.rule),
                                        problem.block.value_or(BlockId{}).index, problem.message));
        }
        return found;
    }

private:
    [[nodiscard]] static Graph empty() {
        return {.site = {},
                .name = {},
                .span = kSpan,
                .parameters = {},
                .locals = {},
                .temps = {},
                .blocks = {},
                .dependencies = {}};
    }

    TypeTable types_;
    TypeRef boolean_{types_.of(TypeKind::boolean)};
    Graph graph_{empty()};
    GraphBuilder builder_{graph_};
};

TEST(FlowBuilder, ChainsAreSharedAndMadeOnce) {
    Scaffold made;
    GraphBuilder& builder = made.builder();
    builder.switch_to(made.block());
    const LocalId x = made.local(LocalKind::binding, "x");
    builder.begin(x, kSpan);
    const TempId condition = made.copy();
    const BlockId shorter = made.block();
    const BlockId rest = made.block();
    made.branch(condition, shorter, rest);
    builder.switch_to(shorter);
    builder.exit(kSpan);
    EXPECT_FALSE(builder.current());
    builder.switch_to(rest);
    const LocalId y = made.local(LocalKind::binding, "y");
    builder.begin(y, kSpan);
    const TempId second = made.copy();
    const BlockId left = made.block();
    const BlockId right = made.block();
    made.branch(second, left, right);
    builder.switch_to(left);
    builder.exit(kSpan);
    builder.switch_to(right);
    builder.exit(kSpan);
    builder.end(y, kSpan);
    builder.end(x, kSpan);

    EXPECT_EQ(made.text(), "fn ?\n"
                           "  local x: bool\n"
                           "  local y: bool\n"
                           "b0:\n"
                           "  begin x\n"
                           "  %1: bool = const true\n"
                           "  branch %1 -> b1, b2\n"
                           "b1:\n"
                           "  jump c2\n"
                           "b2:\n"
                           "  begin y\n"
                           "  %2: bool = const true\n"
                           "  branch %2 -> b3, b4\n"
                           "b3:\n"
                           "  jump c3\n"
                           "b4:\n"
                           "  jump c3\n"
                           "c1:\n"
                           "  return\n"
                           "c2:\n"
                           "  end-scope x\n"
                           "  jump c1\n"
                           "c3:\n"
                           "  end-scope y\n"
                           "  jump c2\n");
    EXPECT_EQ(made.problems(), std::vector<std::string>{});
}

TEST(FlowBuilder, StatementItemsEndInReverseOrder) {
    Scaffold made;
    GraphBuilder& builder = made.builder();
    builder.switch_to(made.block());
    builder.begin_statement();
    // A binding does not have the statement's lifetime: what the statement makes nests inside it.
    const LocalId x = made.local(LocalKind::binding, "x");
    builder.begin(x, kSpan);
    made.owned();
    const LocalId joined = made.local(LocalKind::join, "");
    builder.begin_join(joined, kSpan);
    made.owned();
    builder.end_statement(kSpan);
    builder.exit(kSpan);
    builder.end(x, kSpan);

    EXPECT_EQ(made.text(), "fn ?\n"
                           "  local x: bool\n"
                           "  local $1: bool\n"
                           "b0:\n"
                           "  begin x\n"
                           "  begin %1\n"
                           "  %1: bool = const true\n"
                           "  begin $1\n"
                           "  begin %2\n"
                           "  %2: bool = const true\n"
                           "  end-scope %2\n"
                           "  end-scope $1\n"
                           "  end-scope %1\n"
                           "  jump c2\n"
                           "c1:\n"
                           "  return\n"
                           "c2:\n"
                           "  end-scope x\n"
                           "  jump c1\n");
    EXPECT_EQ(made.problems(), std::vector<std::string>{});
    EXPECT_TRUE(made.graph().locals.at(x.index).marked);
    EXPECT_TRUE(made.graph().locals.at(joined.index).marked);
}

TEST(FlowBuilder, AnExitInARegionIsPatchedWithLaterHoistedItems) {
    Scaffold made;
    GraphBuilder& builder = made.builder();
    builder.switch_to(made.block());
    builder.begin_statement();
    const TempId condition = made.copy();
    builder.open_region();
    const BlockId leaves = made.block();
    const BlockId stays = made.block();
    made.branch(condition, leaves, stays);
    builder.switch_to(leaves);
    builder.exit(kSpan);
    builder.switch_to(stays);
    made.owned();
    builder.begin_join(made.local(LocalKind::join, ""), kSpan);
    const BlockId join = made.block();
    made.jump(join);
    builder.switch_to(join);
    builder.close_region();
    // Begun after the region, with what it hoisted below it.
    made.owned();
    const BlockId left = made.block();
    const BlockId right = made.block();
    made.branch(condition, left, right);
    builder.switch_to(left);
    builder.exit(kSpan);
    builder.switch_to(right);
    builder.end_statement(kSpan);
    builder.exit(kSpan);

    EXPECT_EQ(made.text(), "fn ?\n"
                           "  local $1: bool\n"
                           "b0:\n"
                           "  %1: bool = const true\n"
                           "  begin %2\n"
                           "  begin $1\n"
                           "  branch %1 -> b1, b2\n"
                           "b1:\n"
                           "  jump c3\n"
                           "b2:\n"
                           "  %2: bool = const true\n"
                           "  jump b3\n"
                           "b3:\n"
                           "  begin %3\n"
                           "  %3: bool = const true\n"
                           "  branch %1 -> b4, b5\n"
                           "b4:\n"
                           "  jump c4\n"
                           "b5:\n"
                           "  end-scope %3\n"
                           "  end-scope $1\n"
                           "  end-scope %2\n"
                           "  jump c1\n"
                           "c1:\n"
                           "  return\n"
                           "c2:\n"
                           "  end-scope %2\n"
                           "  jump c1\n"
                           "c3:\n"
                           "  end-scope $1\n"
                           "  jump c2\n"
                           "c4:\n"
                           "  end-scope %3\n"
                           "  jump c3\n");
    EXPECT_EQ(made.problems(), std::vector<std::string>{});
}

TEST(FlowBuilder, AnItemAfterARegionIsBegunWhereItIsDefined) {
    Scaffold made;
    GraphBuilder& builder = made.builder();
    builder.switch_to(made.block());
    builder.begin_statement();
    const TempId condition = made.copy();
    builder.open_region();
    const BlockId leaves = made.block();
    const BlockId stays = made.block();
    made.branch(condition, leaves, stays);
    builder.switch_to(leaves);
    builder.exit(kSpan);
    builder.switch_to(stays);
    const BlockId join = made.block();
    made.jump(join);
    builder.switch_to(join);
    builder.close_region();
    made.owned();
    builder.end_statement(kSpan);
    builder.exit(kSpan);

    // The exit in b1 was patched when the region closed, so it cannot end %2.
    EXPECT_EQ(made.text(), "fn ?\n"
                           "b0:\n"
                           "  %1: bool = const true\n"
                           "  branch %1 -> b1, b2\n"
                           "b1:\n"
                           "  jump c1\n"
                           "b2:\n"
                           "  jump b3\n"
                           "b3:\n"
                           "  begin %2\n"
                           "  %2: bool = const true\n"
                           "  end-scope %2\n"
                           "  jump c1\n"
                           "c1:\n"
                           "  return\n");
    EXPECT_EQ(made.problems(), std::vector<std::string>{});
}

TEST(FlowBuilder, ANestedRegionHoistsIntoTheOutermostFork) {
    Scaffold made;
    GraphBuilder& builder = made.builder();
    builder.switch_to(made.block());
    builder.begin_statement();
    const TempId condition = made.copy();
    builder.open_region();
    const BlockId inner = made.block();
    const BlockId join = made.block();
    made.branch(condition, inner, join);
    builder.switch_to(inner);
    builder.open_region();
    const BlockId deep = made.block();
    const BlockId inner_join = made.block();
    made.branch(condition, deep, inner_join);
    builder.switch_to(deep);
    made.owned();
    made.jump(inner_join);
    builder.switch_to(inner_join);
    builder.close_region();
    made.jump(join);
    builder.switch_to(join);
    builder.close_region();
    builder.end_statement(kSpan);
    builder.exit(kSpan);

    EXPECT_EQ(made.text(), "fn ?\n"
                           "b0:\n"
                           "  %1: bool = const true\n"
                           "  begin %2\n"
                           "  branch %1 -> b1, b2\n"
                           "b1:\n"
                           "  branch %1 -> b3, b4\n"
                           "b2:\n"
                           "  end-scope %2\n"
                           "  jump c1\n"
                           "b3:\n"
                           "  %2: bool = const true\n"
                           "  jump b4\n"
                           "b4:\n"
                           "  jump b2\n"
                           "c1:\n"
                           "  return\n");
    EXPECT_EQ(made.problems(), std::vector<std::string>{});
}

// As (x && y) && make(): the first operand forks, so no block is left where the outer fork alone
// branches, and its region opens before that operand.
TEST(FlowBuilder, ARegionMayOpenBeforeTheBranchOfItsFirstOperand) {
    Scaffold made;
    GraphBuilder& builder = made.builder();
    builder.switch_to(made.block());
    builder.begin_statement();
    builder.open_region();
    const TempId x = made.copy();
    builder.open_region();
    const BlockId test_y = made.block();
    const BlockId on_false = made.block();
    made.branch(x, test_y, on_false);
    builder.switch_to(test_y);
    const TempId y = made.copy();
    const BlockId test_made = made.block();
    made.branch(y, test_made, on_false);
    builder.close_region();
    builder.switch_to(test_made);
    made.owned();
    made.jump(on_false);
    builder.switch_to(on_false);
    builder.close_region();
    builder.end_statement(kSpan);
    builder.exit(kSpan);

    EXPECT_EQ(made.text(), "fn ?\n"
                           "b0:\n"
                           "  %1: bool = const true\n"
                           "  begin %3\n"
                           "  branch %1 -> b1, b2\n"
                           "b1:\n"
                           "  %2: bool = const true\n"
                           "  branch %2 -> b3, b2\n"
                           "b2:\n"
                           "  end-scope %3\n"
                           "  jump c1\n"
                           "b3:\n"
                           "  %3: bool = const true\n"
                           "  jump b2\n"
                           "c1:\n"
                           "  return\n");
    EXPECT_EQ(made.problems(), std::vector<std::string>{});
}

TEST(FlowBuilder, ASecondRegionOfAStatementHoistsIntoItsOwnFork) {
    Scaffold made;
    GraphBuilder& builder = made.builder();
    builder.switch_to(made.block());
    builder.begin_statement();
    const TempId condition = made.copy();
    builder.open_region();
    const BlockId first = made.block();
    const BlockId join = made.block();
    made.branch(condition, first, join);
    builder.switch_to(first);
    made.owned();
    made.jump(join);
    builder.switch_to(join);
    builder.close_region();
    builder.open_region();
    const BlockId leaves = made.block();
    const BlockId second = made.block();
    made.branch(condition, leaves, second);
    builder.switch_to(leaves);
    builder.exit(kSpan);
    builder.switch_to(second);
    made.owned();
    const BlockId after = made.block();
    made.jump(after);
    builder.switch_to(after);
    builder.close_region();
    builder.end_statement(kSpan);
    builder.exit(kSpan);

    EXPECT_EQ(made.text(), "fn ?\n"
                           "b0:\n"
                           "  %1: bool = const true\n"
                           "  begin %2\n"
                           "  branch %1 -> b1, b2\n"
                           "b1:\n"
                           "  %2: bool = const true\n"
                           "  jump b2\n"
                           "b2:\n"
                           "  begin %3\n"
                           "  branch %1 -> b3, b4\n"
                           "b3:\n"
                           "  jump c3\n"
                           "b4:\n"
                           "  %3: bool = const true\n"
                           "  jump b5\n"
                           "b5:\n"
                           "  end-scope %3\n"
                           "  end-scope %2\n"
                           "  jump c1\n"
                           "c1:\n"
                           "  return\n"
                           "c2:\n"
                           "  end-scope %2\n"
                           "  jump c1\n"
                           "c3:\n"
                           "  end-scope %3\n"
                           "  jump c2\n");
    EXPECT_EQ(made.problems(), std::vector<std::string>{});
}

TEST(FlowBuilder, AStatementInAnArmBeginsItsItemsWhereTheyAreDefined) {
    Scaffold made;
    GraphBuilder& builder = made.builder();
    builder.switch_to(made.block());
    builder.begin_statement();
    const TempId condition = made.copy();
    builder.open_region();
    const BlockId arm = made.block();
    const BlockId other = made.block();
    const BlockId join = made.block();
    made.branch(condition, arm, other);
    builder.switch_to(arm);
    // A statement of a handler's block, inside the region of the outer statement.
    builder.begin_statement();
    made.owned();
    const BlockId leaves = made.block();
    const BlockId stays = made.block();
    made.branch(condition, leaves, stays);
    builder.switch_to(leaves);
    builder.exit(kSpan);
    builder.switch_to(stays);
    builder.end_statement(kSpan);
    made.jump(join);
    builder.switch_to(other);
    made.owned();
    made.jump(join);
    builder.switch_to(join);
    builder.close_region();
    builder.end_statement(kSpan);
    builder.exit(kSpan);

    // %2 is begun in its arm, and the exit there still ends %3, which the outer statement hoisted
    // later.
    EXPECT_EQ(made.text(), "fn ?\n"
                           "b0:\n"
                           "  %1: bool = const true\n"
                           "  begin %3\n"
                           "  branch %1 -> b1, b2\n"
                           "b1:\n"
                           "  begin %2\n"
                           "  %2: bool = const true\n"
                           "  branch %1 -> b4, b5\n"
                           "b2:\n"
                           "  %3: bool = const true\n"
                           "  jump b3\n"
                           "b3:\n"
                           "  end-scope %3\n"
                           "  jump c1\n"
                           "b4:\n"
                           "  jump c3\n"
                           "b5:\n"
                           "  end-scope %2\n"
                           "  jump b3\n"
                           "c1:\n"
                           "  return\n"
                           "c2:\n"
                           "  end-scope %3\n"
                           "  jump c1\n"
                           "c3:\n"
                           "  end-scope %2\n"
                           "  jump c2\n");
    EXPECT_EQ(made.problems(), std::vector<std::string>{});
}

TEST(FlowBuilder, AStatementInAnArmHoistsIntoItsOwnFork) {
    Scaffold made;
    GraphBuilder& builder = made.builder();
    builder.switch_to(made.block());
    builder.begin_statement();
    const TempId condition = made.copy();
    builder.open_region();
    const BlockId arm = made.block();
    const BlockId other = made.block();
    const BlockId join = made.block();
    made.branch(condition, arm, other);
    builder.switch_to(arm);
    builder.begin_statement();
    builder.open_region();
    const BlockId leaves = made.block();
    const BlockId stays = made.block();
    const BlockId inner_join = made.block();
    made.branch(condition, leaves, stays);
    builder.switch_to(leaves);
    builder.exit(kSpan);
    builder.switch_to(stays);
    made.owned();
    made.jump(inner_join);
    builder.switch_to(inner_join);
    builder.close_region();
    // The inner region is closed and the outer one is open.
    const BlockId late = made.block();
    const BlockId done = made.block();
    made.branch(condition, late, done);
    builder.switch_to(late);
    builder.exit(kSpan);
    builder.switch_to(done);
    builder.end_statement(kSpan);
    made.jump(join);
    builder.switch_to(other);
    made.owned();
    made.jump(join);
    builder.switch_to(join);
    builder.close_region();
    builder.end_statement(kSpan);
    builder.exit(kSpan);

    // %2 is hoisted into the fork of its own statement, b1, and not into b0. Both exits have %2
    // and %3 open, so they share their chain.
    EXPECT_EQ(made.text(), "fn ?\n"
                           "b0:\n"
                           "  %1: bool = const true\n"
                           "  begin %3\n"
                           "  branch %1 -> b1, b2\n"
                           "b1:\n"
                           "  begin %2\n"
                           "  branch %1 -> b4, b5\n"
                           "b2:\n"
                           "  %3: bool = const true\n"
                           "  jump b3\n"
                           "b3:\n"
                           "  end-scope %3\n"
                           "  jump c1\n"
                           "b4:\n"
                           "  jump c3\n"
                           "b5:\n"
                           "  %2: bool = const true\n"
                           "  jump b6\n"
                           "b6:\n"
                           "  branch %1 -> b7, b8\n"
                           "b7:\n"
                           "  jump c3\n"
                           "b8:\n"
                           "  end-scope %2\n"
                           "  jump b3\n"
                           "c1:\n"
                           "  return\n"
                           "c2:\n"
                           "  end-scope %3\n"
                           "  jump c1\n"
                           "c3:\n"
                           "  end-scope %2\n"
                           "  jump c2\n");
    EXPECT_EQ(made.problems(), std::vector<std::string>{});
}

TEST(FlowBuilder, EndsAfterAnExitPopAndEmitNothing) {
    Scaffold made;
    GraphBuilder& builder = made.builder();
    builder.switch_to(made.block());
    const LocalId x = made.local(LocalKind::binding, "x");
    builder.begin(x, kSpan);
    builder.begin_statement();
    made.owned();
    builder.exit(kSpan);
    builder.end_statement(kSpan);
    builder.end(x, kSpan);
    // Unreached code, with nothing open.
    builder.switch_to(made.block());
    builder.exit(kSpan);

    EXPECT_EQ(made.text(), "fn ?\n"
                           "  local x: bool\n"
                           "b0:\n"
                           "  begin x\n"
                           "  begin %1\n"
                           "  %1: bool = const true\n"
                           "  jump c3\n"
                           "b1: (unreached)\n"
                           "  jump c1\n"
                           "c1:\n"
                           "  return\n"
                           "c2:\n"
                           "  end-scope x\n"
                           "  jump c1\n"
                           "c3:\n"
                           "  end-scope %1\n"
                           "  jump c2\n");
    EXPECT_EQ(made.problems(), std::vector<std::string>{});
}

// The number of items that are ended from that block to the return.
[[nodiscard]] std::size_t ends_from(const Graph& graph, BlockId from) {
    std::size_t ends = 0;
    BlockId at = from;
    while (!std::holds_alternative<ReturnTerminator>(graph.blocks.at(at.index).terminator)) {
        const nex::analysis::flow::Block& block = graph.blocks.at(at.index);
        ends += static_cast<std::size_t>(std::ranges::count_if(
            block.instructions, [](const nex::analysis::flow::Instruction& instruction) {
                return std::holds_alternative<EndScope>(instruction.data);
            }));
        const auto* jump = std::get_if<Jump>(&block.terminator);
        if (jump == nullptr) {
            ADD_FAILURE() << "block " << at.index << " is in no chain";
            break;
        }
        at = jump->target;
    }
    return ends;
}

// Each arm leaves with an item of its own above all that the statement hoists. Pushing every
// hoisted item again for every exit would take 400,000,000 steps and run past the timeout.
TEST(FlowBuilder, ManyHoistedItemsAndExitsStayLinear) {
    constexpr std::size_t kCount = 20'000;
    Scaffold made;
    GraphBuilder& builder = made.builder();
    builder.switch_to(made.block());
    builder.begin_statement();
    const TempId condition = made.copy();
    builder.open_region();
    std::vector<BlockId> arms;
    for (std::size_t at = 0; at < kCount; ++at) {
        const BlockId arm = made.block();
        const BlockId next = made.block();
        made.branch(condition, arm, next);
        builder.switch_to(arm);
        builder.begin_statement();
        made.owned();
        builder.exit(kSpan);
        builder.end_statement(kSpan);
        arms.push_back(arm);
        builder.switch_to(next);
        made.owned();
    }
    builder.close_region();
    builder.end_statement(kSpan);
    builder.exit(kSpan);

    // The return, a block for each hoisted item and one for the item of each arm.
    EXPECT_EQ(static_cast<std::size_t>(std::ranges::count(made.graph().blocks, true,
                                                          &nex::analysis::flow::Block::chain)),
              1 + (2 * kCount));
    const auto* first = std::get_if<Jump>(&made.graph().blocks.at(arms.front().index).terminator);
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(ends_from(made.graph(), first->target), kCount + 1);
    EXPECT_EQ(made.problems(), std::vector<std::string>{});
}

// The first graph is dropped with a chain made, a binding begun, a region open and an exit in it to
// be filled in. The second has the same items on the same root, and must share none of that.
TEST(FlowBuilder, AResetBuilderKeepsNothingOfTheLastGraph) {
    Scaffold made;
    GraphBuilder& builder = made.builder();
    builder.switch_to(made.block());
    builder.begin_statement();
    const TempId dropped = made.copy();
    made.owned();
    const BlockId leaves = made.block();
    const BlockId stays = made.block();
    made.branch(dropped, leaves, stays);
    builder.switch_to(leaves);
    builder.exit(kSpan);
    builder.switch_to(stays);
    builder.begin(made.local(LocalKind::binding, "x"), kSpan);
    builder.open_region();
    made.owned();
    builder.exit(kSpan);
    builder.switch_to(made.block());

    made.restart();
    EXPECT_FALSE(builder.current());
    builder.switch_to(made.block());
    builder.begin_statement();
    const TempId condition = made.copy();
    builder.open_region();
    const BlockId left = made.block();
    const BlockId right = made.block();
    made.branch(condition, left, right);
    builder.switch_to(left);
    builder.exit(kSpan);
    builder.switch_to(right);
    made.owned();
    const BlockId join = made.block();
    made.jump(join);
    builder.switch_to(join);
    builder.close_region();
    builder.end_statement(kSpan);
    builder.exit(kSpan);

    EXPECT_EQ(made.text(), "fn ?\n"
                           "b0:\n"
                           "  %1: bool = const true\n"
                           "  begin %2\n"
                           "  branch %1 -> b1, b2\n"
                           "b1:\n"
                           "  jump c2\n"
                           "b2:\n"
                           "  %2: bool = const true\n"
                           "  jump b3\n"
                           "b3:\n"
                           "  end-scope %2\n"
                           "  jump c1\n"
                           "c1:\n"
                           "  return\n"
                           "c2:\n"
                           "  end-scope %2\n"
                           "  jump c1\n");
    EXPECT_EQ(made.problems(), std::vector<std::string>{});
}

}  // namespace
