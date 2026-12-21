// The closure of the checker's tables: every deferred lookup of an accepted program has a target,
// every value expression has a type and no recorded type holds handed_off (the placeholder of
// inference, which no accepted program keeps), and the tables do not depend on the order in which
// the modules were given. The accepted programs are those of accepted_programs.hpp.
#include "accepted_programs.hpp"
#include "analysis/analysis.hpp"
#include "analysis_dump.hpp"
#include "analysis_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using accepted_programs::checked_written;
using accepted_programs::corpus;
using accepted_programs::Program;
using accepted_programs::written_programs;
using analysis_fixture::Typed;
using names_fixture::Module;
using nex::ExprId;
using nex::PatternId;
using nex::Span;
using nex::SyntaxTree;
using nex::analysis::ModuleTypes;
using nex::analysis::TargetKind;
using nex::analysis::TypeKind;

// ----- What is closed -----

// Whether what was deferred has a target: that of its segment, of its expression or of its
// pattern.
[[nodiscard]] bool closed(const Typed& typed, const nex::names::DeferredLookup& lookup) {
    const SyntaxTree& tree = typed.checked.package.modules[lookup.module.index].tree;
    const ModuleTypes& tables = typed.analysis.modules[lookup.module.index];
    if (const auto* pattern = std::get_if<PatternId>(&lookup.node)) {
        return tables.patterns[pattern->index].has_value();
    }
    const auto* expr = std::get_if<ExprId>(&lookup.node);
    if (expr == nullptr) {
        return false;  // a constraint path, which has no target to be found
    }
    const auto* path = std::get_if<nex::PathExpr>(&tree.expr(*expr).data);
    if (path == nullptr) {
        return tables.targets[expr->index].has_value();
    }
    const auto found = tables.paths.find(expr->index);
    std::size_t at = 0;
    for (const Span segment : tree.list(path->path.segments)) {
        if (segment.begin == lookup.name.begin) {
            // A type parameter names no declaration: its segment has the type, which is it.
            const bool parameter =
                lookup.reason == nex::names::DeferReason::generic_type &&
                found != tables.paths.end() &&
                typed.analysis.types.get(found->second[at].type).kind == TypeKind::generic_param;
            return parameter ||
                   (found != tables.paths.end() && found->second[at].target.has_value());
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
    EXPECT_GE(corpus().size(), accepted_programs::pass_packages());
    EXPECT_GT(lookups, 0U);
    for (const Program& program : checked_written()) {
        EXPECT_EQ(joined(open_lookups(program)), "") << program.name;
    }
}

void expect_typed(const Program& program) {
    EXPECT_EQ(joined(untyped_expressions(program)), "") << program.name;
    SCOPED_TRACE(program.name);
    analysis_fixture::expect_closed(program.typed);
}

TEST(AnalysisClosure, EveryValueExpressionHasATypeAndNoRecordedTypeHoldsHandedOff) {
    std::ranges::for_each(corpus(), expect_typed);
    std::ranges::for_each(checked_written(), expect_typed);
}

// What the two tests above ask for is not met without the targets and types that are recorded:
// a program that is closed has neither a lookup nor an expression left open, and one whose tables
// are taken away has both.
TEST(AnalysisClosure, AProgramWithoutItsTablesIsNotClosed) {
    Program program{.name = "control",
                    .typed =
                        analysis_fixture::type_check({{.path = "main",
                                                       .text = "interface M { fn make() -> u8 }\n"
                                                               "fn f<T: M>(value: T) {\n"
                                                               "    let made = value.make()\n"
                                                               "    _ = made\n"
                                                               "}\n"}})};
    EXPECT_EQ(joined(open_lookups(program)), "");
    EXPECT_EQ(joined(untyped_expressions(program)), "");
    EXPECT_EQ(analysis_fixture::open_records(program.typed), std::vector<std::string>{});

    ModuleTypes& tables = program.typed.analysis.modules.front();
    tables.paths.clear();
    EXPECT_NE(joined(open_lookups(program)), "");

    // A recorded type that holds the placeholder of inference is found, in a table of each kind.
    const auto open_after = [](const auto& corrupt) {
        Typed typed = analysis_fixture::type_check({{.path = "main",
                                                     .text = "fn id<T>(take x: T) -> T {\n"
                                                             "    return x\n"
                                                             "}\n"
                                                             "fn f() -> u8 { return id(1) }\n"}});
        EXPECT_EQ(analysis_fixture::open_records(typed), std::vector<std::string>{});
        corrupt(typed.analysis);
        return analysis_fixture::open_records(typed);
    };
    const auto holed = [](nex::analysis::Analysis& analysis) {
        return analysis.types.of(TypeKind::handed_off);
    };
    EXPECT_NE(open_after([&](nex::analysis::Analysis& analysis) {
                  for (auto& info : analysis.modules.front().expressions) {
                      if (info) {
                          info->type = holed(analysis);
                          break;
                      }
                  }
              }),
              std::vector<std::string>{});
    EXPECT_NE(open_after([&](nex::analysis::Analysis& analysis) {
                  const nex::analysis::TypeRef open = holed(analysis);
                  analysis.modules.front().generic_uses.begin()->second.type_arguments =
                      analysis.types.list(std::array{open});
              }),
              std::vector<std::string>{});
    EXPECT_NE(open_after([&](nex::analysis::Analysis& analysis) {
                  const nex::analysis::TypeRef open = holed(analysis);
                  analysis.instances.front().type_arguments = analysis.types.list(std::array{open});
              }),
              std::vector<std::string>{});
    EXPECT_NE(open_after([&](nex::analysis::Analysis& analysis) {
                  analysis.declared.front().emplace(holed(analysis));
              }),
              std::vector<std::string>{});
    EXPECT_NE(open_after([&](nex::analysis::Analysis& analysis) {
                  analysis.returned.begin()->second = holed(analysis);
              }),
              std::vector<std::string>{});

    std::ranges::for_each(tables.expressions, [](auto& info) { info.reset(); });
    EXPECT_NE(joined(untyped_expressions(program)), "");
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
                 "fn pick<T>(take a: T, b: T) -> T { return a }\n"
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
    for (const std::string_view line :
         {"type ", "expr ", "target ", "pattern ", "segment ", "binding ", "diagnostic "}) {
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
