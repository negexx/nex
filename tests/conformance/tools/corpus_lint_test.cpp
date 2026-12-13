// Tests for corpus_lint. The tool is compiled into this file so the test can
// call corpus_lint_run directly. Run from the repository root; the build
// commands are in tests/conformance/README.md.
#define CORPUS_LINT_NO_MAIN
// NOLINTNEXTLINE(bugprone-suspicious-include): the test compiles the tool into itself.
#include "corpus_lint.cpp"

#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <print>
#include <random>
#include <source_location>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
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

// A new directory under the system temporary directory, removed with its contents when the
// object goes away. Tests build their scratch corpora here, so the fixtures stay read-only.
class TempDir {
public:
    TempDir() : path_(fs::temp_directory_path() / unique_name()) {
        if (!fs::create_directory(path_)) {
            throw std::runtime_error(std::format("cannot create {}", path_.string()));
        }
    }

    TempDir(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir& operator=(TempDir&&) = delete;

    ~TempDir() {
        try {
            fs::remove_all(path_);
        } catch (const std::exception&) {
            // A destructor must not throw, and a directory left in the temporary directory is
            // harmless, so the failure is only reported, in a way that cannot throw.
            std::fputs("corpus_lint_test: could not remove a temporary directory\n", stderr);
        }
    }

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    [[nodiscard]] static std::string unique_name() {
        std::random_device random;
        const unsigned high = random();
        const unsigned low = random();
        return std::format("corpus_lint_test_{:08x}{:08x}", high, low);
    }

    fs::path path_;
};

constexpr std::string_view kOkProgram = "//! expect: ok\n//! covers: a\nfn ok() {}\n";

// Writes text to path, creating the directories above it.
void write_file(const fs::path& path, std::string_view text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text;
    if (!out) {
        throw std::runtime_error(std::format("cannot write {}", path.string()));
    }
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

    // Checks that corpus_lint_run throws std::runtime_error with exactly this message and has
    // printed nothing by then.
    void check_throws(std::string_view name, const fs::path& conformance, const fs::path& registry,
                      std::string_view want_message) {
        std::ostringstream out;
        try {
            const int code = corpus_lint_run(conformance, registry, out);
            require(false, std::format("{}: returned {}, want an exception", name, code));
        } catch (const std::runtime_error& error) {
            require(error.what() == want_message,
                    std::format("{}: message '{}', want '{}'", name, error.what(), want_message));
            require(out.str().empty(), std::format("{}: output before the exception", name));
        }
    }

    // Runs the command line with these arguments (the program name left out) and checks the exit
    // code and the exact text on both output streams.
    void check_cli(std::string_view name, const std::vector<std::string_view>& arguments,
                   int want_code, std::string_view want_out, std::string_view want_err) {
        std::ostringstream out;
        std::ostringstream err;
        const int code = run_cli(arguments, out, err);
        require(code == want_code, std::format("{}: exit code {}, want {}", name, code, want_code));
        require(out.str() == want_out, std::format("{}: stdout '{}'", name, out.str()));
        require(err.str() == want_err, std::format("{}: stderr '{}'", name, err.str()));
    }

    // Checks that read_exact throws std::runtime_error "cannot read <path>" for this stream.
    void check_read_fails(std::string_view name, std::istream& in, std::size_t size,
                          const fs::path& path) {
        try {
            const std::string text = read_exact(in, size, path);
            require(false, std::format("{}: returned '{}', want an exception", name, text));
        } catch (const std::runtime_error& error) {
            const std::string want = std::format("cannot read {}", path.string());
            require(error.what() == want,
                    std::format("{}: message '{}', want '{}'", name, error.what(), want));
        }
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

    // Empty case directories cannot be stored in git, so the test adds one to a copy of the
    // fixture in a temporary directory.
    const TempDir scratch;
    const fs::path layout_cases = scratch.path() / "layout-cases";
    fs::copy(fixture("layout-cases"), layout_cases, fs::copy_options::recursive);
    fs::create_directories(layout_cases / "pass" / "empty");
    const std::string cases_out =
        suite.check_run("layout-cases", layout_cases, registry, 1,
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
    // A problem in the header file comes before the late headers of the files after it.
    suite.check_run("order-cross-file", fixture("order-cross-file"), registry, 1,
                    {"fail/dir/src/a.nex:1: [bad-expect]", "fail/dir/src/b.nex:1: [late-header]",
                     "fail/dir/src/c.nex:2: [late-header]"});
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

    // File and directory names use ASCII letters, digits, '_', '.' and '-'. The fixture holds
    // every allowed character. The test builds the others in a temporary directory, because a
    // checkout may not hold them. Each bad name is one problem, with the name in the message.
    const std::string names_out =
        suite.check_run("name-chars", fixture("name-chars"), registry, 0, {});
    suite.require(
        output_lines(names_out) ==
            std::vector<std::string>{"covered a: 3 program(s)",
                                     "corpus_lint: ok (2 pass, 1 fail, 1 manifest entries)"},
        "name-chars: exact output");
    const fs::path bad_names = scratch.path() / "bad-names";
    write_file(bad_names / "coverage.txt", "a Base\n");
    fs::create_directories(bad_names / "fail");
    for (const fs::path& name : {fs::path("ok.nex"), fs::path("a+b.nex"), fs::path("my file.nex"),
                                 fs::path(u8"café.nex"), fs::path(u8"日本語.nex")}) {
        write_file(bad_names / "pass" / name, kOkProgram);
    }
    write_file(bad_names / "pass" / "case" / "src" / "ok.nex", kOkProgram);
    write_file(bad_names / "pass" / "case" / "src" / "my file.nex", kOkProgram);
    write_file(bad_names / "pass" / "case" / "src" / "sub dir" / "a.nex", kOkProgram);
    write_file(bad_names / "pass" / "spaced dir" / "src" / "a.nex", kOkProgram);
    const std::string names_problems = suite.check_run(
        "bad-names", bad_names, registry, 1,
        {"pass/a+b.nex:1: [bad-layout]", "pass/café.nex:1: [bad-layout]",
         "pass/case/src/my file.nex:1: [bad-layout]", "pass/case/src/sub dir:1: [bad-layout]",
         "pass/my file.nex:1: [bad-layout]", "pass/spaced dir:1: [bad-layout]",
         "pass/日本語.nex:1: [bad-layout]"});
    for (const std::string_view name :
         {"a+b.nex", "café.nex", "my file.nex", "sub dir", "日本語.nex"}) {
        suite.require(names_problems.contains(std::format("the name '{}' may use only", name)),
                      std::format("bad-names: the message names '{}'", name));
    }

    // A symbolic link directly in pass/ or fail/ is bad-layout, as one inside a case directory
    // is. Making a link can need a privilege (Windows) or be unimplemented (MinGW), so the test
    // says when it skips this check.
    const fs::path linked = scratch.path() / "linked";
    fs::copy(fixture("clean"), linked, fs::copy_options::recursive);
    std::error_code link_error;
    fs::create_symlink("basic.nex", linked / "pass" / "link.nex", link_error);
    if (!link_error) {
        fs::create_directory_symlink("multi", linked / "fail" / "multi-link", link_error);
    }
    if (link_error) {
        std::println("corpus_lint_test: skipped the symbolic link check: {}", link_error.message());
    } else {
        suite.check_run("symlinks", linked, registry, 1,
                        {"pass/link.nex:1: [bad-layout]", "fail/multi-link:1: [bad-layout]"});
    }

    // Registry with a duplicate row, run against the clean corpus.
    const std::string duplicate = fixture("registry-duplicate.md").generic_string();
    suite.check_run("registry", fixture("clean"), fixture("registry-duplicate.md"), 1,
                    {std::format("{}:7: [registry]", duplicate)});

    // Unreadable input throws, and the command line turns that into exit 1.
    const fs::path missing = scratch.path() / "no-such-entry";
    suite.check_throws("missing conformance directory", missing, registry,
                       std::format("not a directory: {}", missing.string()));
    suite.check_throws("missing registry", fixture("clean"), missing,
                       std::format("cannot read {}", missing.string()));

    suite.check_throws("directory as registry", fixture("clean"), fixture("clean"),
                       std::format("cannot read {}", fixture("clean").string()));

    // A read that fails can look like the end of the file (the MSVC library returns nothing,
    // with no error flag), so an input shorter than its size is unreadable.
    const fs::path input = "input.nex";
    std::istringstream whole("abc");
    suite.require(read_exact(whole, 3, input) == "abc", "read_exact: all bytes");
    std::istringstream nothing;
    suite.require(read_exact(nothing, 0, input).empty(), "read_exact: empty input");
    std::istringstream truncated("ab");
    suite.check_read_fails("read_exact truncated", truncated, 3, input);
    std::istringstream silent;
    suite.check_read_fails("read_exact nothing read", silent, 245, input);
    std::istringstream broken("abc");
    broken.setstate(std::ios::badbit);
    suite.check_read_fails("read_exact bad stream", broken, 3, input);

    const std::string usage = "usage: corpus_lint <conformance-dir> <registry>\n";
    const std::string clean_path = fixture("clean").string();
    const std::string registry_path = registry.string();
    const std::string missing_path = missing.string();
    suite.check_cli("cli no arguments", {}, 1, "", usage);
    suite.check_cli("cli one argument", {clean_path}, 1, "", usage);
    suite.check_cli("cli three arguments", {clean_path, registry_path, registry_path}, 1, "",
                    usage);
    suite.check_cli("cli missing conformance directory", {missing_path, registry_path}, 1, "",
                    std::format("corpus_lint: not a directory: {}\n", missing_path));
    suite.check_cli("cli missing registry", {clean_path, missing_path}, 1, "",
                    std::format("corpus_lint: cannot read {}\n", missing_path));
    suite.check_cli("cli clean corpus", {clean_path, registry_path}, 0, clean_out, "");
    suite.check_cli("cli problems", {fixture("uncovered-entry").string(), registry_path}, 1,
                    "coverage.txt:2: [uncovered-entry] no program covers b\n"
                    "corpus_lint: 1 problem(s)\n",
                    "");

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
