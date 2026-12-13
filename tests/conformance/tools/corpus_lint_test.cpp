// Tests for corpus_lint. The tool is compiled into this file so the test can
// call corpus_lint_run directly. Run from the repository root; the build
// commands are in tests/conformance/README.md.
#define CORPUS_LINT_NO_MAIN
// NOLINTNEXTLINE(bugprone-suspicious-include): the test compiles the tool into itself.
#include "corpus_lint.cpp"

#include <exception>
#include <filesystem>
#include <format>
#include <iostream>
#include <print>
#include <source_location>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

[[nodiscard]] std::vector<std::string> output_lines(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
    return lines;
}

// Counts failed checks and prints each one to stderr.
class Suite {
public:
    void require(bool condition, std::string_view what) {
        if (!condition) {
            ++failures_;
            std::println(std::cerr, "FAIL: {}", what);
        }
    }

    // Runs the tool on one conformance directory and checks:
    // - the exit code;
    // - the final line: "corpus_lint: ok (...)" for want_code 0, otherwise
    //   "corpus_lint: N problem(s)" with N the number of expected problems;
    // - the "path:line: [id]" part of each problem line, in output order.
    // Returns the full output for further checks.
    std::string check_run(std::string_view name, const fs::path& conformance,
                          const fs::path& registry, int want_code,
                          const std::vector<std::string>& want) {
        std::ostringstream out;
        const int code = corpus_lint_run(conformance, registry, out);
        const std::vector<std::string> lines = output_lines(out.str());
        const std::string last = lines.empty() ? std::string() : lines.back();
        std::vector<std::string> got;
        for (const std::string& line : lines) {
            if (line.starts_with("covered ") || line.starts_with("corpus_lint:")) {
                continue;
            }
            got.push_back(line.substr(0, line.find(']') + 1));
        }
        require(code == want_code, std::format("{}: exit code {}, want {}", name, code, want_code));
        if (want_code == 0) {
            require(last.starts_with("corpus_lint: ok ("),
                    std::format("{}: last line is '{}'", name, last));
        } else {
            require(last == std::format("corpus_lint: {} problem(s)", want.size()),
                    std::format("{}: last line is '{}'", name, last));
        }
        if (got != want) {
            ++failures_;
            std::println(std::cerr, "FAIL: {}: problems differ", name);
            for (const std::string& line : got) {
                std::println(std::cerr, "  got:  {}", line);
            }
            for (const std::string& line : want) {
                std::println(std::cerr, "  want: {}", line);
            }
        }
        return out.str();
    }

    [[nodiscard]] int failures() const noexcept { return failures_; }

private:
    int failures_ = 0;
};

[[nodiscard]] int run_tests() {
    const fs::path fixtures =
        fs::path(std::source_location::current().file_name()).parent_path() / "fixtures";
    if (!fs::is_directory(fixtures)) {
        std::println(std::cerr, "fixtures not found: {} (run from the repository root)",
                     fixtures.string());
        return 1;
    }
    const fs::path registry = fixtures / "registry.md";
    const auto fixture = [&](std::string_view name) { return fixtures / name; };
    Suite suite;

    // Clean corpora, checked line by line. The LF corpus has a multi-file
    // path:line case, a two-revision case and a last line without a newline.
    const std::string clean_out = suite.check_run("clean", fixture("clean"), registry, 0, {});
    suite.require(output_lines(clean_out) ==
                      std::vector<std::string>{
                          "covered pass.basic: 1 program(s)", "covered pass.rev: 2 program(s)",
                          "covered fail.line: 1 program(s)", "covered fail.multi: 1 program(s)",
                          "covered fail.last-line: 1 program(s)",
                          "corpus_lint: ok (2 pass, 3 fail, 5 manifest entries)"},
                  "clean: exact output");
    const std::string crlf_out = suite.check_run("crlf", fixture("crlf"), registry, 0, {});
    suite.require(output_lines(crlf_out) ==
                      std::vector<std::string>{
                          "covered pass.ok: 1 program(s)", "covered fail.multi: 1 program(s)",
                          "corpus_lint: ok (1 pass, 1 fail, 2 manifest entries)"},
                  "crlf: exact output");
    suite.check_run("crlf-range", fixture("crlf-range"), registry, 1,
                    {"fail/last.nex:1: [line-out-of-range]"});

    // Clean corpora that exercise header and manifest rules.
    const std::string order_out =
        suite.check_run("header-order", fixture("header-order"), registry, 0, {});
    suite.require(
        output_lines(order_out) ==
            std::vector<std::string>{"covered a: 4 program(s)",
                                     "corpus_lint: ok (3 pass, 1 fail, 1 manifest entries)"},
        "header-order: exact output");
    const std::string dup_out =
        suite.check_run("covers-dup", fixture("covers-dup"), registry, 0, {});
    suite.require(
        output_lines(dup_out) ==
            std::vector<std::string>{"covered a: 2 program(s)",
                                     "corpus_lint: ok (1 pass, 1 fail, 1 manifest entries)"},
        "covers-dup: exact output");
    const std::string bom_out =
        suite.check_run("bom", fixture("bom"), fixtures / "registry-bom.md", 0, {});
    suite.require(
        output_lines(bom_out) ==
            std::vector<std::string>{"covered a: 2 program(s)",
                                     "corpus_lint: ok (1 pass, 1 fail, 1 manifest entries)"},
        "bom: exact output");

    // Failing corpora, one problem id each (or a few, when the root has several).
    const std::string layout_out =
        suite.check_run("bad-layout", fixture("bad-layout"), registry, 1,
                        {"coverage.txt:2: [bad-layout]", "pass/stray.txt:1: [bad-layout]"});
    suite.require(output_lines(layout_out).back() == "corpus_lint: 2 problem(s)",
                  "bad-layout: ending line");

    // Empty case directories cannot be stored in git, so the test creates one.
    fs::create_directories(fixture("layout-cases") / "pass" / "empty");
    const std::string cases_out =
        suite.check_run("layout-cases", fixture("layout-cases"), registry, 1,
                        {"pass/empty:1: [bad-layout]", "pass/mixed:1: [bad-layout]",
                         "pass/rev1only:1: [bad-layout]", "pass/txt/src/Todo.md:1: [bad-layout]",
                         "pass/txt/src/notes.txt:1: [bad-layout]"});
    suite.require(output_lines(cases_out).back() == "corpus_lint: 5 problem(s)",
                  "layout-cases: ending line");
    suite.check_run("missing-pass", fixture("missing-pass"), registry, 1, {"pass:1: [bad-layout]"});
    suite.check_run("missing-fail", fixture("missing-fail"), registry, 1, {"fail:1: [bad-layout]"});
    suite.check_run("missing-coverage", fixture("missing-coverage"), registry, 1,
                    {"coverage.txt:1: [bad-layout]", "pass/ok.nex:2: [unknown-cover]",
                     "fail/ok.nex:2: [unknown-cover]"});
    suite.check_run("bad-header", fixture("bad-header"), registry, 1,
                    {"pass/bad.nex:3: [bad-header]"});
    suite.check_run("bad-header-forms", fixture("bad-header-forms"), registry, 1,
                    {"pass/colon.nex:3: [bad-header]", "pass/empty-covers.nex:2: [bad-header]",
                     "pass/repeat.nex:2: [bad-header]", "pass/runs2.nex:4: [bad-header]"});
    suite.check_run("late-header", fixture("late-header"), registry, 1,
                    {"pass/late.nex:4: [late-header]"});
    suite.check_run("late-header-cross", fixture("late-header-cross"), registry, 1,
                    {"pass/multi/src/b.nex:1: [late-header]"});
    suite.check_run("missing-expect", fixture("missing-expect"), registry, 1,
                    {"pass/missing.nex:1: [missing-expect]"});
    suite.check_run("missing-covers", fixture("missing-covers"), registry, 1,
                    {"pass/missing.nex:1: [missing-covers]"});
    suite.check_run("bad-expect", fixture("bad-expect"), registry, 1,
                    {"fail/bad.nex:1: [bad-expect]"});
    suite.check_run("bad-expect-forms", fixture("bad-expect-forms"), registry, 1,
                    {"fail/dir/src/a.nex:1: [bad-expect]", "fail/path.nex:1: [bad-expect]"});
    suite.check_run("bad-runs", fixture("bad-runs"), registry, 1, {"pass/runs.nex:3: [bad-runs]"});
    suite.check_run("bad-runs-forms", fixture("bad-runs-forms"), registry, 1,
                    {"pass/nonnum.nex:3: [bad-runs]", "fail/runs.nex:3: [bad-runs]"});
    suite.check_run("pass-not-ok", fixture("pass-not-ok"), registry, 1,
                    {"pass/diag.nex:1: [pass-not-ok]"});
    suite.check_run("fail-needs-code", fixture("fail-needs-code"), registry, 1,
                    {"fail/plain.nex:1: [fail-needs-code]"});
    suite.check_run("unregistered-code", fixture("unregistered-code"), registry, 1,
                    {"fail/code.nex:1: [unregistered-code]"});
    suite.check_run("bad-path", fixture("bad-path"), registry, 1,
                    {"fail/multi/src/a.nex:1: [bad-path]"});
    suite.check_run("line-out-of-range", fixture("line-out-of-range"), registry, 1,
                    {"fail/line.nex:1: [line-out-of-range]"});
    suite.check_run("unknown-cover", fixture("unknown-cover"), registry, 1,
                    {"pass/cover.nex:2: [unknown-cover]"});
    suite.check_run("duplicate-id", fixture("duplicate-id"), registry, 1,
                    {"coverage.txt:2: [duplicate-id]"});
    suite.check_run("uncovered-entry", fixture("uncovered-entry"), registry, 1,
                    {"coverage.txt:2: [uncovered-entry]"});
    // A program with another header problem still counts toward coverage, so
    // "b" and "c" are not reported as uncovered.
    suite.check_run("coverage-despite-header", fixture("coverage-despite-header"), registry, 1,
                    {"pass/bad.nex:3: [bad-header]", "fail/bad.nex:1: [bad-expect]"});

    // Registry with a duplicate row, run against the clean corpus.
    const std::string duplicate = fixture("registry-duplicate.md").generic_string();
    suite.check_run("registry", fixture("clean"), fixture("registry-duplicate.md"), 1,
                    {std::format("{}:7: [registry]", duplicate)});

    if (suite.failures() == 0) {
        std::println("corpus_lint_test: all checks passed");
        return 0;
    }
    std::println(std::cerr, "corpus_lint_test: {} check(s) failed", suite.failures());
    return 1;
}

}  // namespace

int main() {
    try {
        return run_tests();
    } catch (const std::exception& error) {
        std::println(std::cerr, "corpus_lint_test: {}", error.what());
        return 1;
    }
}
