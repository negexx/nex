// The closure of the checker's tables (slice 5, task 13): every deferred lookup of an accepted
// program has a target or a handoff of its own, every value expression has a type, one that is left
// to slice 6 with a handoff that it comes from, and the tables do not depend on the order in which
// the modules were given. Accepted programs are those of the conformance corpus that nex check
// accepts, read as the driver reads them, and a few written here for what the corpus does not
// reach.
#include "analysis/analysis.hpp"
#include "analysis_dump.hpp"
#include "analysis_fixture.hpp"
#include "frontend/parser.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "names/resolve.hpp"
#include "names_fixture.hpp"
#include "nex/package_load.hpp"
#include "parse_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

namespace fs = std::filesystem;
using analysis_fixture::Typed;
using names_fixture::Module;
using nex::ExprId;
using nex::PatternId;
using nex::Span;
using nex::SyntaxTree;
using nex::analysis::ModuleTypes;
using nex::analysis::TargetKind;
using nex::analysis::TypeKind;

// ----- The accepted programs -----

// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::deque allocate when moved
struct Program {
    std::string name;
    Typed typed;
};

[[nodiscard]] bool has_error(const std::vector<nex::Diagnostic>& diagnostics) {
    return std::ranges::any_of(diagnostics, [](const nex::Diagnostic& diagnostic) {
        return diagnostic.severity == nex::Severity::error;
    });
}

// The package at the path, read and checked as nex check does, or nothing when a stage reports.
[[nodiscard]] std::optional<Typed> accepted(const fs::path& path) {
    constexpr std::uintmax_t kLimit = std::numeric_limits<std::uint32_t>::max();
    const std::string argument = path.string();
    nex::LoadedPackage loaded = fs::is_directory(path) ? nex::load_directory(argument, path, kLimit)
                                                       : nex::load_file(argument, kLimit);
    if (!loaded.diagnostics.empty()) {
        return std::nullopt;
    }
    std::vector<nex::names::ParsedModule> modules;
    for (const nex::LoadedModule& module : loaded.modules) {
        auto parsed = nex::parse(loaded.map, module.file);
        if (!parsed || !parsed->diagnostics.empty()) {
            return std::nullopt;
        }
        modules.push_back(
            nex::names::ParsedModule{.path = module.path, .tree = std::move(parsed->tree)});
    }
    nex::names::Package package = nex::names::make_package(std::move(modules), loaded.standalone);
    nex::names::Resolution resolution = nex::names::resolve(loaded.map, package);
    if (has_error(resolution.diagnostics)) {
        return std::nullopt;
    }
    nex::analysis::Analysis analysis = nex::analysis::analyze(loaded.map, package, resolution);
    if (has_error(analysis.diagnostics)) {
        return std::nullopt;
    }
    return Typed{.checked = names_fixture::Checked{.map = std::move(loaded.map),
                                                   .package = std::move(package),
                                                   .resolution = std::move(resolution)},
                 .analysis = std::move(analysis)};
}

// Every package of the corpus that is accepted: a case, or each revision of one. What a pass/ case
// holds must be accepted.
[[nodiscard]] const std::deque<Program>& corpus() {
    static const std::deque<Program> programs = [] {
        std::deque<Program> found;
        const fs::path root = nex_test::repo_root() / "tests" / "conformance";
        for (const std::string_view part : {"pass", "fail"}) {
            std::vector<fs::path> entries;
            for (const fs::directory_entry& entry : fs::directory_iterator{root / part}) {
                entries.push_back(entry.path());
            }
            std::ranges::sort(entries);
            for (const fs::path& entry : entries) {
                const std::string name = std::format("{}/{}", part, entry.filename().string());
                std::vector<fs::path> packages{entry};
                if (fs::is_directory(entry / "rev1")) {
                    packages = {entry / "rev1", entry / "rev2"};
                }
                for (const fs::path& package : packages) {
                    if (std::optional<Typed> typed = accepted(package)) {
                        found.push_back(Program{.name = name, .typed = std::move(*typed)});
                    } else if (part == "pass") {
                        ADD_FAILURE() << name << " is not accepted";
                    }
                }
            }
        }
        return found;
    }();
    return programs;
}

// What the corpus does not reach: the kinds of deferred lookups and the places of expressions.
[[nodiscard]] std::vector<std::vector<Module>> written_programs() {
    return {
        {{.path = "main",
          .text =
              "import std.fs.{File, IoError}\n"
              "import lib.{Pair, Shape, Error}\n"
              "const size: usize = 4\n"
              "const table: [u8; size] = [1, 2, 3, 4]\n"
              "const last: u8 = table[size - 1]\n"
              "comptime assert(table.len == 4)\n"
              "struct Local { bytes: [u8; size], seen: u8 = last + 1 }\n"
              "fn sum(input: View<u8>) -> usize {\n"
              "    var total: usize = 0\n"
              "    for index in 0..input.len {\n"
              "        comptime assert(size > 0)\n"
              "        total += usize(input[index])\n"
              "    }\n"
              "    return total + input[..^1].len\n"
              "}\n"
              "fn area(shape: Shape) -> u32 {\n"
              "    return match shape {\n"
              "        .square(side) => side * side,\n"
              "        Shape.empty => 0,\n"
              "    }\n"
              "}\n"
              "fn make() -> Shape { return .square((2)) }\n"
              "fn halve(n: u32) -> u32 throws(Error) {\n"
              "    if n == 1 { throw .odd }\n"
              "    return n / 2\n"
              "}\n"
              "fn open_all() -> Result<void, IoError> {\n"
              "    let file = File.open(\"a\")?\n"
              "    file.close()?\n"
              "    return .ok()\n"
              "}\n"
              "fn use_all(input: View<u8>, take buffer: Buffer<u8>) throws(Error) {\n"
              "    let local = Local { bytes: [..table] }\n"
              "    let pair = Pair { left: u8(1), right: u8(2) }\n"
              "    let n = pair.left\n"
              "    let half = halve(area(make()))?\n"
              "    let other = halve(half) catch |err| { throw err }\n"
              "    let maybe = input.get(0)\n"
              "    let text = \"text\".bytes()\n"
              "    print(sum(text) + local.bytes.len + table.len + usize(other))\n"
              "    _ = buffer.try_push(n)\n"
              "    buffer.clear()\n"
              "    match maybe { .some(byte) => print(byte), .none => {} }\n"
              "    match halve(n2()) { .ok(value) => print(value), .err(_) => {} }\n"
              "}\n"
              "fn n2() -> u32 { return 2 }\n"
              "fn double(x: u32) -> u32 => x * 2\n"
              "fn tail(input: View<u8>) -> u8 {\n"
              "    const step: usize = size - 3\n"
              "    var buffer: [u8; size + 1] = [0, 0, 0, 0, 0]\n"
              "    var at: usize = 0\n"
              "    for turn in 0..3 {\n"
              "        if !(at >= buffer.len || turn > 1) { print(turn) } else if turn == 2 { print(at) }\n"
              "    }\n"
              "    if at < buffer.len {\n"
              "        buffer[at] = input[^step]\n"
              "        at += step\n"
              "    }\n"
              "    let part = buffer[1..^(step + 1)]\n"
              "    let signed: i32 = -(3 + 4) * 2\n"
              "    print(signed)\n"
              "    return part[0]\n"
              "}\n"
              "test \"halves\" {\n"
              "    let four = halve(8)?\n"
              "    expect.equal(four, 4)\n"
              "    expect.error(halve(1), Error.odd)\n"
              "    assert(four == 4)\n"
              "}\n"},
         {.path = "lib",
          .text = "pub enum Error { odd }\n"
                  "pub enum Shape { square(u32), empty }\n"
                  "pub struct Pair { pub left: u8, pub right: u8 }\n"}},
        {{.path = "main",
          .text = "interface Show { fn show() -> u8 }\n"
                  "struct Box<T> { item: T, count: usize,\n"
                  "    fn held() -> usize { return count }\n"
                  "}\n"
                  "enum Choice<T> { one(T), none }\n"
                  "struct Point: Show { x: u8, fn show() -> u8 { return self.x } }\n"
                  "impl Show for Box<u8> {\n"
                  "    fn show() -> u8 { return self.item }\n"
                  "    static fn zero() -> u8 { return 0 }\n"
                  "}\n"
                  "type Bytes = Box<u8>\n"
                  "fn first<T>(value: T) -> T {\n"
                  "    let copy = value\n"
                  "    let size = copy.len\n"
                  "    _ = copy.show()\n"
                  "    let made: T = T.new()\n"
                  "    if copy < value { return copy }\n"
                  "    return made\n"
                  "}\n"
                  "fn generics(box: Box<u8>, choice: Choice<u8>) -> u8 {\n"
                  "    let made: Box<u8> = Box { item: 1, count: 1 }\n"
                  "    let held = box.held() + made.count\n"
                  "    let item = box.item\n"
                  "    let shown = box.show()\n"
                  "    let zero = Bytes.zero()\n"
                  "    let point = first(Point { x: 1 })\n"
                  "    let picked: Choice<u8> = .one(first(u8(1)))\n"
                  "    print(point.x + held_of(box))\n"
                  "    return match choice {\n"
                  "        .one(inner) => inner,\n"
                  "        .none => shown + zero + item,\n"
                  "    }\n"
                  "}\n"
                  "fn held_of(box: Box<u8>) -> u8 { return box.item }\n"
                  "interface Fill { fn fill(out: [u8; 2]) -> Option<[u8; (3)]> }\n"
                  "impl Fill for [u8; 4] {\n"
                  "    fn fill(out: [u8; 2]) -> Option<[u8; (3)]> { return .none }\n"
                  "}\n"
                  "@repr(C)\n"
                  "struct Wire<T> { bytes: [u8; 8], held: T,\n"
                  "    fn first() -> u8 { return bytes[0] + self.bytes[1] }\n"
                  "}\n"
                  "fn open<T>(value: T, list: [T; 2]) -> usize {\n"
                  "    let lit = T { x: 1, y: value }\n"
                  "    let deep = value.a.b.c\n"
                  "    let made = T.new(deep).field\n"
                  "    match value { T.a => {}, T.b(n) => { _ = n }, .c => {}, _ => {} }\n"
                  "    match list[0] { .some(inner) => { _ = inner.more }, _ => {} }\n"
                  "    return value.len + list.len\n"
                  "}\n"}},
        {{.path = "main",
          .text =
              "enum E { bad }\n"
              "struct Point { x: u8 }\n"
              "struct Box<T> { item: T, list: [T; 2] }\n"
              "struct S<T> { held: T }\n"
              "interface Make { static fn extra(n: u8) -> u8 }\n"
              "impl Make for S<u8> {\n"
              "    static fn extra(n: u8) -> u8 { return n }\n"
              "}\n"
              "type Ones = S<u8>\n"
              "fn g() -> u8 throws(E) { return 0 }\n"
              "fn id<T>(value: T) -> T { return value }\n"
              "fn under<T>(value: T, list: View<T>) -> u8 throws(E) {\n"
              "    _ = value.m(1, [2, 3], [], .none, Point { x: 1 }, g()?, \"s\", 1.5, -1, true)\n"
              "    _ = T.new([1, 2], .some(1), (3), 4 + 5, !false, g() catch 0)\n"
              "    var total: u8 = value.count + 1\n"
              "    total += value.step\n"
              "    value.count = 2\n"
              "    value.items[0] = [value.one, 2]\n"
              "    let joined: [u8; 4] = [..value.head, ..value.tail]\n"
              "    for i in 0..value.len { _ = value[i] + list.len }\n"
              "    if value.flag && -value.x > 0 { print(value.x) }\n"
              "    if value.a == value.b || 1 < value.c { assert(value.d) }\n"
              "    let part = value[1..value.len]\n"
              "    let sum = value.f() catch |err| { throw .bad }\n"
              "    _ = value.f()?\n"
              "    match value.f() {\n"
              "        .ok(n) => { _ = n.more },\n"
              "        .err(_) => {},\n"
              "    }\n"
              "    print(value.e)\n"
              "    let some = Option.some(value.x)\n"
              "    let casted = u8(value.wide)\n"
              "    let v: View<u8> = value.bytes\n"
              "    let elements = list[0].inner.more(value.y)\n"
              "    let ref = id(value).field + id(Point { x: 1 }).x\n"
              "    _ = id(value.z).other(.thing, [[1], [2]])\n"
              "    return value.result\n"
              "}\n"
              "fn uses(box: Box<u8>) -> u8 throws(E) {\n"
              "    let made: Box<u8> = Box { item: 1, list: [2, 3] }\n"
              "    let held: Box<[u8; 0]> = Box { item: [], list: [[], []] }\n"
              "    let cased = Box { item: .none, list: [.none, Option.some(g()?)] }\n"
              "    let n = Ones.extra(1)\n"
              "    let made_by = Make.extra(Make.extra(n))\n"
              "    _ = Make.extra([1, 2], .some(1), .none, \"s\").more.deeper\n"
              "    match Make.extra(made_by) { .ok(value) => { _ = value.len }, _ => {} }\n"
              "    for i in 0..Make.extra(1).len { _ = Make.extra(1)[i] + made_by }\n"
              "    let h: u8 = id(box).item\n"
              "    for i in 0..box.list.len { _ = box.list[i] }\n"
              "    return box.item + made.item\n"
              "}\n"
              "test \"handed off\" {\n"
              "    let held = Make.extra(1)\n"
              "    expect.equal(held.held, 1)\n"
              "    expect.equal(1, held.held)\n"
              "    expect.error(held.held, .bad)\n"
              "}\n"}},
        {{.path = "main",
          .text = "enum Gap<T> { g, held(T) }\n"
                  "const b = Gap.g.value\n"
                  "const open: [u8; b.value] = [1, 2]\n"
                  "const length: usize = open.len\n"
                  "comptime assert(b.value == 4)\n"
                  "struct S { list: [u8; b.value + 1] }\n"
                  "fn f(a: [u8; length], s: S) {\n"
                  "    let local: [[u8; b.value]; 2] = [[1], [..a]]\n"
                  "    print(local.len + s.list.len + usize(open[0]))\n"
                  "    comptime assert(open.len == 2)\n"
                  "}\n"}},
        {{.path = "main",
          .text = "struct Open<T> { n: T }\n"
                  "const b: Open<usize> = Open { n: 2 }\n"
                  "const open: [u8; b.n] = [1, 2]\n"
                  "const length: usize = open.len\n"
                  "comptime assert(b.n == 2)\n"
                  "struct S { list: [u8; b.n + 1] }\n"
                  "fn f(a: [u8; length], s: S) {\n"
                  "    let local: [[u8; b.n]; 2] = [[1, 2], [..a]]\n"
                  "    print(local.len + s.list.len + usize(open[0]))\n"
                  "    comptime assert(open.len == 2)\n"
                  "}\n"}},
    };
}

// The written programs, checked: each must be accepted.
[[nodiscard]] std::deque<Program> checked_written() {
    std::deque<Program> programs;
    for (std::vector<Module>& modules : written_programs()) {
        Typed typed = analysis_fixture::type_check(std::move(modules));
        const std::string name = std::format("written {}", programs.size());
        EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
                  std::vector<names_fixture::Reported>{})
            << name;
        // A program with a name error has no tables, and its report is above.
        if (typed.checked.resolution.diagnostics.empty()) {
            programs.push_back(Program{.name = name, .typed = std::move(typed)});
        }
    }
    return programs;
}

// ----- What is closed -----

[[nodiscard]] constexpr bool covers(Span at, Span name) noexcept {
    return at.begin <= name.begin && name.end <= at.end;
}

[[nodiscard]] std::string_view source_of(const Typed& typed, Span at) {
    return typed.checked.map.text(at.file)
        .value_or(std::string_view{})
        .substr(at.begin, at.end - at.begin);
}

// Whether the text is a path, such as that from a type parameter to a name.
[[nodiscard]] bool is_path(std::string_view text) {
    return std::ranges::all_of(text, [](char c) {
        const auto byte = static_cast<unsigned char>(c);
        return std::isalnum(byte) != 0 || std::isspace(byte) != 0 || c == '_' || c == '.';
    });
}

// Whether a handoff is that of the name, and not merely around it: of the name alone, of the path
// that begins or ends with it, or of the literal of a type parameter that has it.
[[nodiscard]] bool handed_off(const Typed& typed, nex::names::ModuleId module, Span name,
                              std::optional<Span> literal) {
    return std::ranges::any_of(typed.analysis.handoffs, [&](const nex::analysis::Handoff& handoff) {
        const Span at = handoff.at;
        if (handoff.module != module || !covers(at, name)) {
            return false;
        }
        if (at.begin == name.begin && at.end == name.end) {
            return true;
        }
        if (handoff.reason == nex::analysis::HandoffReason::generic_operation && literal &&
            at.begin == literal->begin && at.end == literal->end) {
            return true;
        }
        return (at.begin == name.begin || at.end == name.end) && is_path(source_of(typed, at));
    });
}

// Whether what was deferred has a target: that of its segment, of its expression or of its
// pattern. A handoff of a segment of a path covers the segments after it.
[[nodiscard]] bool closed(const Typed& typed, const nex::names::DeferredLookup& lookup) {
    const SyntaxTree& tree = typed.checked.package.modules[lookup.module.index].tree;
    const ModuleTypes& tables = typed.analysis.modules[lookup.module.index];
    std::optional<Span> literal;
    if (const auto* node = std::get_if<ExprId>(&lookup.node);
        node != nullptr && std::holds_alternative<nex::StructLiteral>(tree.expr(*node).data)) {
        literal = tree.span(tree.expr(*node).span);
    }
    if (handed_off(typed, lookup.module, lookup.name, literal)) {
        return true;
    }
    if (const auto* pattern = std::get_if<PatternId>(&lookup.node)) {
        return tables.patterns[pattern->index].has_value();
    }
    const auto* expr = std::get_if<ExprId>(&lookup.node);
    if (expr == nullptr) {
        return false;  // a constraint path, which only a handoff closes
    }
    const auto* path = std::get_if<nex::PathExpr>(&tree.expr(*expr).data);
    if (path == nullptr) {
        return tables.targets[expr->index].has_value();
    }
    const auto found = tables.paths.find(expr->index);
    std::size_t at = 0;
    for (const Span segment : tree.list(path->path.segments)) {
        if (handed_off(typed, lookup.module, segment, std::nullopt)) {
            return true;
        }
        if (segment.begin == lookup.name.begin) {
            return found != tables.paths.end() && found->second[at].target.has_value();
        }
        ++at;
    }
    return false;
}

[[nodiscard]] std::vector<std::string> open_lookups(const Program& program) {
    std::vector<std::string> open;
    for (const nex::names::DeferredLookup& lookup : program.typed.checked.resolution.deferred) {
        if (!closed(program.typed, lookup)) {
            open.push_back(
                std::format("{}: {} {} (`{}`, reason {})", program.name,
                            program.typed.checked.package.modules[lookup.module.index].path,
                            program.typed.checked.map.locate(lookup.name.file, lookup.name.begin)
                                .value_or(nex::LineColumn{})
                                .line,
                            lookup.member, std::to_underlying(lookup.reason)));
        }
    }
    return open;
}

// Which expressions are the callee of a call of a function, a method or a conversion, through
// parentheses: they have a named target and no type.
[[nodiscard]] std::vector<bool> named_callees(const SyntaxTree& tree, const ModuleTypes& tables) {
    std::vector<bool> callees(tree.expr_count());
    for (std::uint32_t id = 0; id < tree.expr_count(); ++id) {
        const auto* call = std::get_if<nex::Call>(&tree.expr(ExprId{.index = id}).data);
        const auto& target = tables.targets[id];
        if (call == nullptr || !target || target->kind == TargetKind::enum_case) {
            continue;
        }
        ExprId callee = call->callee;
        while (const auto* paren = std::get_if<nex::Paren>(&tree.expr(callee).data)) {
            callees[callee.index] = true;
            callee = paren->inner;
        }
        callees[callee.index] = true;
    }
    return callees;
}

// Whether the type, or one that it is built of, is of the kind.
[[nodiscard]] bool holds(const nex::analysis::TypeTable& types, nex::analysis::TypeRef type,
                         TypeKind kind) {
    std::vector<nex::analysis::TypeRef> left{type};
    while (!left.empty()) {
        const nex::analysis::TypeRef at = left.back();
        left.pop_back();
        if (types.get(at).kind == kind) {
            return true;
        }
        const std::vector<nex::analysis::TypeRef> arguments = types.arguments(at);
        left.insert(left.end(), arguments.begin(), arguments.end());
    }
    return false;
}

[[nodiscard]] std::vector<std::string> untyped_expressions(const Program& program) {
    std::vector<std::string> untyped;
    for (std::size_t module = 0; module < program.typed.analysis.modules.size(); ++module) {
        const SyntaxTree& tree = program.typed.checked.package.modules[module].tree;
        const ModuleTypes& tables = program.typed.analysis.modules[module];
        const std::vector<bool> callees = named_callees(tree, tables);
        for (std::uint32_t id = 0; id < tree.expr_count(); ++id) {
            const auto& info = tables.expressions[id];
            const bool typed =
                info && !holds(program.typed.analysis.types, info->type, TypeKind::error);
            if (typed || (callees[id] && !info)) {
                continue;
            }
            const Span at = tree.span(tree.expr(ExprId{.index = id}).span);
            untyped.push_back(std::format("{}: {} line {} `{}` {}", program.name,
                                          program.typed.checked.package.modules[module].path,
                                          program.typed.checked.map.locate(at.file, at.begin)
                                              .value_or(nex::LineColumn{})
                                              .line,
                                          program.typed.checked.map.text(at.file)
                                              .value_or(std::string_view{})
                                              .substr(at.begin, at.end - at.begin),
                                          info ? "is error" : "has no type"));
        }
    }
    return untyped;
}

// The smallest statement around the span, or else the declaration, by its place in the module.
[[nodiscard]] std::pair<std::uint32_t, std::uint32_t> site_of(const SyntaxTree& tree, Span at) {
    std::optional<Span> site;
    const auto consider = [&](Span around) {
        if (covers(around, at) && (!site || around.end - around.begin < site->end - site->begin)) {
            site = around;
        }
    };
    for (std::uint32_t id = 0; id < tree.stmt_count(); ++id) {
        consider(tree.span(tree.stmt(nex::StmtId{.index = id}).span));
    }
    for (std::uint32_t id = 0; id < tree.decl_count(); ++id) {
        consider(tree.span(tree.decl(nex::DeclId{.index = id}).span));
    }
    const Span found = site.value_or(at);
    return {found.begin, found.end};
}

// A site of a module: the module, and the begin and end of the statement or declaration.
using Site = std::pair<std::size_t, std::pair<std::uint32_t, std::uint32_t>>;

// The sites that a handoff reaches: those that hold one, and those that name what is declared in
// one that is reached.
[[nodiscard]] std::set<Site> reached_sites(const Typed& typed) {
    const nex::names::Resolution& resolution = typed.checked.resolution;
    std::set<Site> reached;
    for (const nex::analysis::Handoff& handoff : typed.analysis.handoffs) {
        const SyntaxTree& tree = typed.checked.package.modules[handoff.module.index].tree;
        reached.emplace(handoff.module.index, site_of(tree, handoff.at));
    }
    std::vector<std::pair<Site, Site>> names;  // the site that names, and the site of what it names
    for (std::size_t module = 0; module < typed.analysis.modules.size(); ++module) {
        const SyntaxTree& tree = typed.checked.package.modules[module].tree;
        for (std::uint32_t id = 0; id < tree.expr_count(); ++id) {
            const auto* path = std::get_if<nex::PathExpr>(&tree.expr(ExprId{.index = id}).data);
            if (path == nullptr) {
                continue;
            }
            const Span head = tree.list(path->path.segments).front();
            const auto use = nex::names::use_at(resolution.modules[module], head.begin);
            const auto* found = use ? std::get_if<nex::names::Resolved>(&use->outcome) : nullptr;
            if (found == nullptr) {
                continue;
            }
            const nex::names::Symbol& named = nex::names::symbol(resolution, found->symbol);
            if (named.module && named.name_span) {
                const SyntaxTree& other = typed.checked.package.modules[named.module->index].tree;
                names.emplace_back(Site{module, site_of(tree, head)},
                                   Site{named.module->index, site_of(other, *named.name_span)});
            }
        }
    }
    for (bool grew = true; grew;) {
        grew = false;
        for (const auto& [from, declared] : names) {
            grew = (reached.contains(declared) && reached.insert(from).second) || grew;
        }
    }
    return reached;
}

// The expressions whose type is left to slice 6 with no handoff that it can come from.
[[nodiscard]] std::vector<std::string> unaccounted_types(const Program& program) {
    const Typed& typed = program.typed;
    const std::set<Site> reached = reached_sites(typed);
    std::vector<std::string> unaccounted;
    for (std::size_t module = 0; module < typed.analysis.modules.size(); ++module) {
        const SyntaxTree& tree = typed.checked.package.modules[module].tree;
        const ModuleTypes& tables = typed.analysis.modules[module];
        for (std::uint32_t id = 0; id < tree.expr_count(); ++id) {
            const auto& info = tables.expressions[id];
            if (!info || !(holds(typed.analysis.types, info->type, TypeKind::handed_off) ||
                           (info->converted &&
                            holds(typed.analysis.types, *info->converted, TypeKind::handed_off)))) {
                continue;
            }
            const Span at = tree.span(tree.expr(ExprId{.index = id}).span);
            if (!reached.contains(Site{module, site_of(tree, at)})) {
                unaccounted.push_back(std::format(
                    "{}: {} line {} `{}`", program.name, typed.checked.package.modules[module].path,
                    typed.checked.map.locate(at.file, at.begin).value_or(nex::LineColumn{}).line,
                    source_of(typed, at)));
            }
        }
    }
    return unaccounted;
}

[[nodiscard]] std::string joined(const std::vector<std::string>& lines) {
    std::string text;
    for (const std::string& line : lines) {
        text += line + "\n";
    }
    return text;
}

TEST(AnalysisClosure, NoDeferredLookupIsLeftOpen) {
    std::size_t lookups = 0;
    for (const Program& program : corpus()) {
        lookups += program.typed.checked.resolution.deferred.size();
        EXPECT_EQ(joined(open_lookups(program)), "") << program.name;
    }
    EXPECT_GE(corpus().size(), 38U);
    EXPECT_GT(lookups, 0U);
    for (const Program& program : checked_written()) {
        EXPECT_EQ(joined(open_lookups(program)), "") << program.name;
    }
}

void expect_typed(const Program& program) {
    EXPECT_EQ(joined(untyped_expressions(program)), "") << program.name;
    EXPECT_EQ(joined(unaccounted_types(program)), "") << program.name;
}

TEST(AnalysisClosure, EveryValueExpressionHasATypeOrAHandoff) {
    std::ranges::for_each(corpus(), expect_typed);
    std::ranges::for_each(checked_written(), expect_typed);
}

// What the two tests above ask for is not met without the handoffs that are needed, nor by one that
// is merely around a lookup.
TEST(AnalysisClosure, AProgramThatLacksAHandoffIsNotClosed) {
    Program program{.name = "control",
                    .typed = analysis_fixture::type_check({{.path = "main",
                                                            .text = "fn f<T>(value: T) {\n"
                                                                    "    let made = value.make()\n"
                                                                    "    _ = made\n"
                                                                    "}\n"}})};
    std::vector<nex::analysis::Handoff>& handoffs = program.typed.analysis.handoffs;
    ASSERT_EQ(handoffs.size(), 1U);
    EXPECT_EQ(joined(open_lookups(program)), "");
    EXPECT_EQ(joined(unaccounted_types(program)), "");

    handoffs.front().at.begin -= std::uint32_t{6};  // value.
    handoffs.front().at.end += std::uint32_t{2};    // ()
    EXPECT_NE(joined(open_lookups(program)), "");

    handoffs.clear();
    EXPECT_NE(joined(open_lookups(program)), "");
    EXPECT_NE(joined(unaccounted_types(program)), "");
}

// ----- Determinism -----

// The dump of the modules, given to the resolver in that order: the files are numbered by it.
[[nodiscard]] std::string dump_of(const std::vector<Module>& modules) {
    const Typed typed = analysis_fixture::type_check(modules);
    return analysis_fixture::dump(typed.checked.package, typed.checked.resolution, typed.analysis);
}

// The same text for the modules as written, reversed and turned by one.
void expect_one_dump(const std::vector<Module>& modules, std::string_view name) {
    const std::string first = dump_of(modules);
    EXPECT_EQ(dump_of(modules), first) << name << ", twice";
    std::vector<Module> other = modules;
    std::ranges::reverse(other);
    EXPECT_EQ(dump_of(other), first) << name << ", reversed";
    std::ranges::rotate(other, other.begin() + 1);
    EXPECT_EQ(dump_of(other), first) << name << ", turned";
}

// Three modules with every table, mistakes in each of them, and constants that need each other
// across them, so that an order of typing or of interning that followed the files would show.
[[nodiscard]] std::vector<Module> mistaken_modules() {
    return {
        {.path = "a",
         .text = "import b.{Shape, depth}\n"
                 "import c.{Error, check}\n"
                 "pub const size: usize = depth + 1\n"
                 "pub struct Grid { pub cells: [u8; size] }\n"
                 "fn f(shape: Shape) -> u8 throws(Error) {\n"
                 "    let n = check(shape)?\n"
                 "    let wrong: u8 = n\n"
                 "    return match shape { .square(side) => side }\n"
                 "}\n"
                 "fn g(grid: Grid) -> u8 {\n"
                 "    let x: u16 = grid.cells[9]\n"
                 "    return grid.cells[0] + 1\n"
                 "}\n"},
        {.path = "b",
         .text = "pub const depth: usize = 3\n"
                 "pub enum Shape { square(u8), empty }\n"},
        {.path = "c",
         .text = "import b.{Shape}\n"
                 "pub enum Error { bad }\n"
                 "const x: u8 = y\n"
                 "const y: u8 = x\n"
                 "pub struct Node<T> { next: T }\n"
                 "pub fn check(shape: Shape) -> u32 throws(Error) {\n"
                 "    let r = check(shape)\n"
                 "    let node = Node { next: shape }\n"
                 "    return pick(1, 2) + missing(node.next)\n"
                 "}\n"
                 "fn pick<T>(a: T, b: T) -> T { return a }\n"
                 "fn missing<T>(a: T) -> u32 { return a.field }\n"},
    };
}

// The dump tells two numberings of the same types apart.
TEST(AnalysisClosure, TheDumpShowsTheNumberOfEachType) {
    const auto types_of = [](std::string_view text) {
        const std::string dumped = dump_of({{.path = "main", .text = std::string{text}}});
        std::vector<std::string> lines;
        for (const auto part : std::views::split(dumped, '\n')) {
            if (const std::string_view line{part}; line.starts_with("type ")) {
                lines.emplace_back(line);
            }
        }
        return lines;
    };
    const std::vector<std::string> first = types_of("fn f(a: [u8; 3], b: [u8; 5]) {}\n");
    const std::vector<std::string> second = types_of("fn f(a: [u8; 5], b: [u8; 3]) {}\n");
    ASSERT_FALSE(first.empty());
    EXPECT_EQ(first.size(), second.size());
    EXPECT_NE(first, second);
}

TEST(AnalysisClosure, TheDumpDoesNotDependOnModuleOrder) {
    const std::vector<Module> modules = mistaken_modules();
    const std::string text = dump_of(modules);
    for (const std::string_view line : {"type ", "expr ", "target ", "pattern ", "segment ",
                                        "binding ", "handoff ", "diagnostic "}) {
        EXPECT_TRUE(text.contains(std::format("\n{}", line))) << line << "\n" << text;
    }
    expect_one_dump(modules, "mistaken");
    for (const std::vector<Module>& written : written_programs()) {
        expect_one_dump(written, "written");
    }
    std::size_t packages = 0;
    for (const Program& program : corpus()) {
        std::vector<Module> parts;
        parts.reserve(program.typed.checked.package.modules.size());
        for (const nex::names::ParsedModule& parsed : program.typed.checked.package.modules) {
            parts.push_back(
                Module{.path = parsed.path,
                       .text = std::string{program.typed.checked.map.text(parsed.tree.file())
                                               .value_or(std::string_view{})}});
        }
        if (parts.size() > 1) {
            expect_one_dump(parts, program.name);
            ++packages;
        }
    }
    EXPECT_GT(packages, 0U);
}

}  // namespace
