// Tests for corpus_lint. The tool is compiled into this file so the test can
// call corpus_lint_run directly. Run from the repository root; the build
// commands are in tests/conformance/README.md.
#define CORPUS_LINT_NO_MAIN
#include "corpus_lint.cpp"

#include <algorithm>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

int failures = 0;

void require(bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << what << '\n';
    }
}

// Runs the tool on one conformance directory. Checks the exit code, and the
// "path:line: [id]" part of every problem line against want (order ignored).
// Returns the full output for further checks.
std::string check_run(const std::string& name, const fs::path& conformance, const fs::path& registry,
                      int want_code, std::vector<std::string> want) {
    std::ostringstream out;
    const int code = corpus_lint_run(conformance, registry, out);
    std::vector<std::string> got;
    std::istringstream lines(out.str());
    for (std::string line; std::getline(lines, line);) {
        if (line.starts_with("covered ") || line.starts_with("corpus_lint:")) continue;
        got.push_back(line.substr(0, line.find(']') + 1));
    }
    std::sort(got.begin(), got.end());
    std::sort(want.begin(), want.end());
    require(code == want_code, name + ": exit code " + std::to_string(code) + ", want " + std::to_string(want_code));
    if (got != want) {
        ++failures;
        std::cerr << "FAIL: " << name << ": problems differ\n";
        for (const std::string& line : got) std::cerr << "  got:  " << line << '\n';
        for (const std::string& line : want) std::cerr << "  want: " << line << '\n';
    }
    return out.str();
}

}  // namespace

int main() {
    const fs::path fixtures = fs::path(__FILE__).parent_path() / "fixtures";
    if (!fs::is_directory(fixtures)) {
        std::cerr << "fixtures not found: " << fixtures.string() << " (run from the repository root)\n";
        return 1;
    }
    const fs::path registry = fixtures / "registry.md";
    const auto fixture = [&](const char* name) { return fixtures / name; };

    // Clean corpora: LF with a directory case using path:line, a two-revision
    // case, a last line without a newline, and a CRLF variant.
    std::string out = check_run("clean", fixture("clean"), registry, 0, {});
    require(out.find("covered pass.rev: 2 program(s)\n") != std::string::npos, "clean: pass.rev has two programs");
    require(out.find("corpus_lint: ok (2 pass, 3 fail, 5 manifest entries)\n") != std::string::npos,
            "clean: summary line");
    out = check_run("crlf", fixture("crlf"), registry, 0, {});
    require(out.find("corpus_lint: ok (1 pass, 1 fail, 2 manifest entries)\n") != std::string::npos,
            "crlf: summary line");

    // One fixture per problem id. Each has a valid base, so it reports only its own problem.
    check_run("bad-layout", fixture("bad-layout"), registry, 1,
              {"coverage.txt:2: [bad-layout]", "pass/stray.txt:1: [bad-layout]"});
    check_run("bad-header", fixture("bad-header"), registry, 1, {"pass/bad.nex:3: [bad-header]"});
    check_run("late-header", fixture("late-header"), registry, 1, {"pass/late.nex:4: [late-header]"});
    check_run("missing-expect", fixture("missing-expect"), registry, 1, {"pass/missing.nex:1: [missing-expect]"});
    check_run("missing-covers", fixture("missing-covers"), registry, 1, {"pass/missing.nex:1: [missing-covers]"});
    check_run("bad-expect", fixture("bad-expect"), registry, 1, {"fail/bad.nex:1: [bad-expect]"});
    check_run("bad-runs", fixture("bad-runs"), registry, 1, {"pass/runs.nex:3: [bad-runs]"});
    check_run("pass-not-ok", fixture("pass-not-ok"), registry, 1, {"pass/diag.nex:1: [pass-not-ok]"});
    check_run("fail-needs-code", fixture("fail-needs-code"), registry, 1, {"fail/plain.nex:1: [fail-needs-code]"});
    check_run("unregistered-code", fixture("unregistered-code"), registry, 1, {"fail/code.nex:1: [unregistered-code]"});
    check_run("bad-path", fixture("bad-path"), registry, 1, {"fail/multi/src/a.nex:1: [bad-path]"});
    check_run("line-out-of-range", fixture("line-out-of-range"), registry, 1,
              {"fail/line.nex:1: [line-out-of-range]"});
    check_run("unknown-cover", fixture("unknown-cover"), registry, 1, {"pass/cover.nex:2: [unknown-cover]"});
    check_run("duplicate-id", fixture("duplicate-id"), registry, 1, {"coverage.txt:2: [duplicate-id]"});
    check_run("uncovered-entry", fixture("uncovered-entry"), registry, 1, {"coverage.txt:2: [uncovered-entry]"});

    // Registry with a duplicate row, run against the clean corpus.
    const std::string duplicate = (fixture("registry-duplicate.md")).generic_string();
    check_run("registry", fixture("clean"), fixture("registry-duplicate.md"), 1, {duplicate + ":7: [registry]"});

    if (failures == 0) {
        std::cout << "corpus_lint_test: all checks passed\n";
        return 0;
    }
    std::cerr << "corpus_lint_test: " << failures << " check(s) failed\n";
    return 1;
}
