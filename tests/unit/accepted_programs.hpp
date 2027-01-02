// The programs that nex check accepts, for the tests that ask something of every one of them: the
// packages of the conformance corpus, read as the driver reads them, and a few written here for
// what the corpus does not reach.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "frontend/parser.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "names/resolve.hpp"
#include "names_fixture.hpp"
#include "nex/package_load.hpp"
#include "parse_fixture.hpp"
#include "repo_root.hpp"
#include "support/diagnostic.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace accepted_programs {

namespace fs = std::filesystem;
using analysis_fixture::Typed;
using names_fixture::Module;

// NOLINTNEXTLINE(bugprone-exception-escape): MSVC's std::map and std::deque allocate when moved
struct Program {
    std::string name;
    Typed typed;
};

[[nodiscard]] inline bool has_error(const std::vector<nex::Diagnostic>& diagnostics) {
    return std::ranges::any_of(diagnostics, [](const nex::Diagnostic& diagnostic) {
        return diagnostic.severity == nex::Severity::error;
    });
}

// The package at the path, read and checked as nex check does, or nothing when a stage reports.
[[nodiscard]] inline std::optional<Typed> accepted(const fs::path& path) {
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
[[nodiscard]] inline const std::deque<Program>& corpus() {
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

// The packages of the pass/ cases of the corpus, each revision of one counted: every one is
// accepted, so the corpus has at least that many.
[[nodiscard]] inline std::size_t pass_packages() {
    std::size_t count = 0;
    for (const fs::directory_entry& entry :
         fs::directory_iterator{nex_test::repo_root() / "tests" / "conformance" / "pass"}) {
        count += fs::is_directory(entry.path() / "rev1") ? 2U : 1U;
    }
    return count;
}

// What the corpus does not reach: the kinds of deferred lookups and the places of expressions.
[[nodiscard]] inline std::vector<std::vector<Module>> written_programs() {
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
              "fn use_all(input: View<u8>, take buffer: Vec<u8>) throws(Error) {\n"
              "    let local = Local { bytes: [..table] }\n"
              "    let pair = Pair { left: u8(1), right: u8(2) }\n"
              "    let n = pair.left\n"
              "    let half = halve(area(make()))?\n"
              "    let other = halve(half) catch |err| { throw err }\n"
              "    let maybe = input.get(0)\n"
              "    let text = \"text\".bytes()\n"
              "    print(sum(text) + local.bytes.len + table.len + usize(other))\n"
              "    _ = buffer.push(n)\n"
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
                  "interface Sized {\n"
                  "    fn size() -> usize\n"
                  "    static fn fresh() -> u8\n"
                  "}\n"
                  "struct Box<T> { item: T, count: usize,\n"
                  "    fn held() -> usize { return count }\n"
                  "}\n"
                  "enum Choice<T> { one(T), none }\n"
                  "struct Point: Show { x: u8, fn show() -> u8 { return self.x } }\n"
                  "impl Sized for Point {\n"
                  "    fn size() -> usize { return 1 }\n"
                  "    static fn fresh() -> u8 { return 0 }\n"
                  "}\n"
                  "struct Cell { item: u8,\n"
                  "    static fn zero() -> u8 { return 0 }\n"
                  "}\n"
                  "impl Show for Cell {\n"
                  "    fn show() -> u8 { return self.item }\n"
                  "}\n"
                  "fn first<T: Show + Sized>(take value: T) -> T {\n"
                  "    let size = value.size()\n"
                  "    _ = value.show()\n"
                  "    let made: u8 = T.fresh()\n"
                  "    print(size + usize(made))\n"
                  "    return value\n"
                  "}\n"
                  "fn lesser<T: Ordered + Copy>(a: T, b: T) -> T {\n"
                  "    if a < b { return a }\n"
                  "    return b\n"
                  "}\n"
                  "fn generics(box: Box<u8>, choice: Choice<u8>) -> u8 {\n"
                  "    let made: Box<u8> = Box { item: 1, count: 1 }\n"
                  "    let held = box.held() + made.count\n"
                  "    let item = box.item\n"
                  "    let shown = Cell { item: box.item }.show()\n"
                  "    let zero = Cell.zero()\n"
                  "    let point = first(Point { x: 1 })\n"
                  "    let picked: Choice<u8> = .one(lesser(u8(1), u8(2)))\n"
                  "    print(point.x + held_of(box))\n"
                  "    return match choice {\n"
                  "        .one(inner) => inner,\n"
                  "        .none => shown + zero + item,\n"
                  "    }\n"
                  "}\n"
                  "fn held_of(box: Box<u8>) -> u8 { return box.item }\n"
                  "interface Fill { fn fill(out: [u8; 2]) -> Option<[u8; (3)]> }\n"
                  "impl Fill for str {\n"
                  "    fn fill(out: [u8; 2]) -> Option<[u8; (3)]> { return .none }\n"
                  "}\n"
                  "@repr(C)\n"
                  "struct Wire<T> { bytes: [u8; 8], held: T,\n"
                  "    fn first() -> u8 { return bytes[0] + self.bytes[1] }\n"
                  "}\n"
                  "fn open<T: Sized>(value: T, list: [T; 2]) -> usize {\n"
                  "    return value.size() + list.len\n"
                  "}\n"}},
        {{.path = "main",
          .text = "enum E { bad }\n"
                  "struct Point { x: u8 }\n"
                  "struct Box<T> { item: T, list: [T; 2] }\n"
                  "struct S<T> { held: T }\n"
                  "interface Make { static fn extra(n: u8) -> u8 }\n"
                  "struct Ones { n: u8 }\n"
                  "impl Make for Ones {\n"
                  "    static fn extra(n: u8) -> u8 { return n }\n"
                  "}\n"
                  "fn g() -> u8 throws(E) { return 0 }\n"
                  "fn id<T>(take value: T) -> T { return value }\n"
                  "interface Wide {\n"
                  "    fn m(n: u8) -> u8\n"
                  "    fn f() -> u8 throws(E)\n"
                  "    static fn new(n: u8) -> u8\n"
                  "}\n"
                  "fn under<T: Wide>(value: T, list: View<T>) -> u8 throws(E) {\n"
                  "    _ = value.m(1)\n"
                  "    _ = T.new(2)\n"
                  "    let sum = value.f() catch |err| { throw .bad }\n"
                  "    _ = value.f()?\n"
                  "    match value.f() {\n"
                  "        .ok(n) => { _ = n + 1 },\n"
                  "        .err(_) => {},\n"
                  "    }\n"
                  "    print(sum)\n"
                  "    return value.m(sum)\n"
                  "}\n"
                  "fn uses(box: Box<u8>) -> u8 throws(E) {\n"
                  "    let made: Box<u8> = Box { item: 1, list: [2, 3] }\n"
                  "    let held: Box<[u8; 0]> = Box { item: [], list: [[], []] }\n"
                  "    let cased = Box { item: .none, list: [.none, Option.some(g()?)] }\n"
                  "    let n = Ones.extra(1)\n"
                  "    let made_by = Ones.extra(Ones.extra(n))\n"
                  "    let h: u8 = id(take box).item\n"
                  "    for i in 0..box.list.len { _ = box.list[i] }\n"
                  "    return box.item + made.item\n"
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
        // The name of a catch inside a use has the failure that the use solves.
        {{.path = "main",
          .text = "struct Box<T> { v: T }\n"
                  "struct Pair<T, S> { t: T, s: S }\n"
                  "enum Two<T> { one(T), none }\n"
                  "fn mk<A, B>(take a: A) -> Pair<A, B> { return mk(take a) }\n"
                  "fn opts<T>(take a: Option<T>, take b: Pair<T, u8>) {}\n"
                  "fn arrs<T>(take a: [T; 1], take b: Pair<T, u8>) {}\n"
                  "fn boxes<T>(take a: Box<T>, take b: Pair<T, u8>) {}\n"
                  "fn rh<U>() -> Result<U, Box<U>> { return rh() }\n"
                  "fn rg<U>() -> Result<Box<U>, Box<U>> { return rg() }\n"
                  "fn rh2<U>() -> Result<U, Two<U>> { return rh2() }\n"
                  "fn f(x: u8) {\n"
                  "    opts(.some(rh() catch |e| e.v), mk(x))\n"
                  "    opts(.some(rg() catch |e| e), mk(Box { v: x }))\n"
                  "    boxes(Box { v: rh() catch |e| e.v }, mk(x))\n"
                  "    arrs([rh() catch |e| e.v], mk(x))\n"
                  "    opts(.some(rh2() catch |e| match (e) { .one(v) => v, .none => x }), mk(x))\n"
                  "    opts(.some(rh() catch |e| { let y = e.v + 1\n        return }), mk(x))\n"
                  "}\n"}},
    };
}

// The written programs, checked: each must be accepted.
[[nodiscard]] inline std::deque<Program> checked_written() {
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

}  // namespace accepted_programs
