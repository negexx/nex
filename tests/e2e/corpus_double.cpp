// A test double for the two tools that run_corpus_case.cmake starts: nex (as nex check --json
// <path>) and nex_syntax_dump (as nex_syntax_dump <file>). The negative controls of the corpus
// runner start the runner with this program in their place, with one thing wrong in what it says,
// and require the runner to fail. It does not read any Nex program: what it says comes from its
// environment, so a control states in its CMake registration what the double reports.
//
// As the checker (the arguments are check, --json and a path), it reports nothing, or, when the
// path ends with the suffix of NEX_DOUBLE_REPORT, one diagnostic:
//   NEX_DOUBLE_REPORT  "<suffix>,<file>,<code>,<line>": the runs whose path ends with <suffix>
//                      (empty: every run) give <code> at <line> of <path>/<file> (empty <file>:
//                      of <path> itself; empty <line>: a null range) and exit 1. Any other run
//                      gives an empty document, exit 0.
// As the dump tool (one argument, a path), it prints a one-line tree header and exits 0.
//
// A mode makes one thing wrong. The checker mode applies to the runs whose path ends with
// NEX_DOUBLE_ONLY (empty: all of them), the dump mode to every file:
//   NEX_DOUBLE_MODE    severity-warning, severity-note, no-diagnostics, extra-diagnostic,
//                      wrong-code, wrong-path, wrong-line, with-range, status-0, status-2,
//                      invalid-json, empty-stdout, empty-object, stderr, nondeterministic.
//   NEX_DOUBLE_DUMP_MODE  empty-stdout, blank, unrelated, status-1, nondeterministic.
//   NEX_DOUBLE_COUNTER a file that counts the runs, which both nondeterministic modes need: what
//                      they print names the run.
// With no mode the double is faithful: it says exactly what a correct tool says.
#include <charconv>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iostream>
#include <memory>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

#ifdef _MSC_VER
// NOLINTNEXTLINE(modernize-deprecated-headers): only the C header is sure to declare _dupenv_s
#include <stdlib.h>
#endif

namespace {

// The value of an environment variable, empty when it is not set. The name is a `const char*`
// because getenv and _dupenv_s need a terminated string, which a string_view does not promise.
[[nodiscard]] std::string environment(const char* name) {
#ifdef _MSC_VER
    // getenv is deprecated under cl, and the warning set makes that an error.
    char* raw = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&raw, &size, name) != 0 || raw == nullptr) {
        return {};
    }
    const std::unique_ptr<char, decltype(&std::free)> owner{raw, &std::free};
    return std::string{raw};
#else
    const char* value = std::getenv(name);
    return value == nullptr ? std::string{} : std::string{value};
#endif
}

// The text between commas, in order.
[[nodiscard]] std::optional<std::string> field(std::string_view text, std::size_t index) {
    std::size_t begin = 0;
    for (std::size_t current = 0;; ++current) {
        const std::size_t end = text.find(',', begin);
        if (current == index) {
            return std::string{
                text.substr(begin, end == std::string_view::npos ? end : end - begin)};
        }
        if (end == std::string_view::npos) {
            return std::nullopt;
        }
        begin = end + 1;
    }
}

[[nodiscard]] std::string json_escaped(std::string_view text) {
    std::string escaped;
    for (const char character : text) {
        if (character == '\\' || character == '"') {
            escaped += '\\';
        }
        escaped += character;
    }
    return escaped;
}

struct Diagnostic {
    std::string code = "NX0301";
    std::string severity = "error";
    std::string message = "the name is not declared";
    std::string path;
    std::optional<std::size_t> line = 1U;  // none for a path alone
};

[[nodiscard]] std::string rendered_range(std::optional<std::size_t> line) {
    if (!line) {
        return "null";
    }
    return std::format(R"({{"start": {{"offset": 0, "line": {}, "column": 1}}, )"
                       R"("end": {{"offset": 1, "line": {}, "column": 2}}}})",
                       *line, *line);
}

[[nodiscard]] std::string render(const Diagnostic& diagnostic) {
    return std::format(
        R"({{"code": "{}", "severity": "{}", "message": "{}", "location": {{"path": "{}", )"
        R"("range": {}}}, "related": [], "help": null}})",
        diagnostic.code, diagnostic.severity, diagnostic.message, json_escaped(diagnostic.path),
        rendered_range(diagnostic.line));
}

[[nodiscard]] std::string document(std::string_view diagnostics) {
    return std::format(R"({{"schema_version": 1, "diagnostics": [{}]}})", diagnostics) + "\n";
}

// The number of this run, counted in the file; each call adds one.
[[nodiscard]] std::size_t next_run(std::string_view counter_file) {
    std::size_t runs = 0;
    {
        std::ifstream input{std::filesystem::path{counter_file}};
        input >> runs;
    }
    ++runs;
    std::ofstream output{std::filesystem::path{counter_file}, std::ios::trunc};
    std::println(output, "{}", runs);
    return runs;
}

// The whole text as a line number.
[[nodiscard]] std::optional<std::size_t> line_number(std::string_view text) {
    std::size_t line = 0;
    const char* const last = std::to_address(text.end());
    const auto [stop, error] = std::from_chars(std::to_address(text.begin()), last, line);
    if (error != std::errc{} || stop != last) {
        return std::nullopt;
    }
    return line;
}

// What a faithful double says of one run: whether it reports, and the diagnostic, whose path is the
// run's when it reports nothing.
struct Verdict {
    Diagnostic diagnostic;
    bool reports{};
};

// The verdict that NEX_DOUBLE_REPORT gives a run on path; nullopt for a line that is no number.
[[nodiscard]] std::optional<Verdict> verdict_of(std::string_view report, std::string_view path) {
    Verdict verdict{.diagnostic = {.path = std::string{path}}, .reports = false};
    if (report.empty() || !path.ends_with(field(report, 0).value_or(std::string{}))) {
        return verdict;
    }
    const std::string file = field(report, 1).value_or(std::string{});
    const std::string written_line = field(report, 3).value_or("1");
    const std::optional<std::size_t> line = line_number(written_line);
    if (!written_line.empty() && !line) {
        return std::nullopt;
    }
    verdict.diagnostic.code = field(report, 2).value_or(std::string{});
    verdict.diagnostic.line = line;
    if (!file.empty()) {
        verdict.diagnostic.path = std::format("{}/{}", path, file);
    }
    verdict.reports = true;
    return verdict;
}

// The diagnostics of the faithful document.
[[nodiscard]] std::string faithful(const Verdict& verdict) {
    return verdict.reports ? render(verdict.diagnostic) : std::string{};
}

// The diagnostics with one thing wrong in them; nullopt for a mode that changes something else.
[[nodiscard]] std::optional<std::string> wrong_diagnostics(std::string_view mode, Verdict verdict) {
    Diagnostic& diagnostic = verdict.diagnostic;
    if (mode == "severity-warning" || mode == "severity-note") {
        diagnostic.severity = mode == "severity-warning" ? "warning" : "note";
        return faithful(verdict);
    }
    if (mode == "no-diagnostics") {
        return std::string{};
    }
    if (mode == "extra-diagnostic") {
        Diagnostic extra = diagnostic;
        extra.message = "an extra diagnostic";
        return verdict.reports ? faithful(verdict) + ", " + render(extra) : render(extra);
    }
    if (mode == "wrong-code") {
        diagnostic.code = verdict.reports ? "NX0302" : "NX0301";
        return render(diagnostic);
    }
    if (mode == "wrong-path") {
        diagnostic.path += "/elsewhere.nex";
        return render(diagnostic);
    }
    if (mode == "wrong-line") {
        diagnostic.line = diagnostic.line.value_or(0U) + 1U;
        return render(diagnostic);
    }
    if (mode == "with-range") {
        diagnostic.line = 1U;
        return render(diagnostic);
    }
    return std::nullopt;
}

// What a run of the checker writes to standard output, and the status it exits with.
struct Answer {
    std::string output;
    int status{};
};

// The answer with one thing wrong outside the diagnostics; nullopt for a mode that is not one of
// these. stderr and nondeterministic have their effect here.
[[nodiscard]] std::optional<Answer> wrong_answer(std::string_view mode, Verdict verdict) {
    const int status = verdict.reports ? 1 : 0;
    if (mode == "status-0" || mode == "status-2") {
        return Answer{.output = document(faithful(verdict)), .status = mode == "status-0" ? 0 : 2};
    }
    if (mode == "invalid-json") {
        return Answer{.output = R"({"schema_version": 1, "diagnostics": [)", .status = status};
    }
    if (mode == "empty-stdout") {
        return Answer{.output = {}, .status = status};
    }
    if (mode == "empty-object") {
        return Answer{.output = "{}\n", .status = status};
    }
    if (mode == "stderr") {
        std::println(std::cerr, "nex: an unexpected message");
        return Answer{.output = document(faithful(verdict)), .status = status};
    }
    if (mode == "nondeterministic") {
        verdict.diagnostic.message =
            std::format("run {}", next_run(environment("NEX_DOUBLE_COUNTER")));
        return Answer{.output = document(faithful(verdict)), .status = status};
    }
    return std::nullopt;
}

// The faithful answer, or the one that the mode makes wrong; nullopt for an unknown mode.
[[nodiscard]] std::optional<Answer> answer_of(std::string_view mode, const Verdict& verdict) {
    const int status = verdict.reports ? 1 : 0;
    if (mode.empty()) {
        return Answer{.output = document(faithful(verdict)), .status = status};
    }
    if (const std::optional<std::string> diagnostics = wrong_diagnostics(mode, verdict)) {
        return Answer{.output = document(*diagnostics), .status = status};
    }
    return wrong_answer(mode, verdict);
}

[[nodiscard]] int run_checker(std::string_view path) {
    const std::string mode = environment("NEX_DOUBLE_MODE");
    const std::string only = environment("NEX_DOUBLE_ONLY");
    const std::optional<Verdict> verdict = verdict_of(environment("NEX_DOUBLE_REPORT"), path);
    if (!verdict) {
        std::println(std::cerr, "corpus_double: the line of NEX_DOUBLE_REPORT is not a number");
        return 64;
    }
    const std::string_view applied = path.ends_with(only) ? std::string_view{mode} : "";
    const std::optional<Answer> answer = answer_of(applied, *verdict);
    if (!answer) {
        std::println(std::cerr, "corpus_double: unknown mode {}", mode);
        return 64;
    }
    std::print("{}", answer->output);
    return answer->status;
}

[[nodiscard]] int run_dump() {
    constexpr std::string_view kTree{
        "tree file=0:1 items=1 decls=1 stmts=0 exprs=0 types=0 patterns=0\n"};
    const std::string mode = environment("NEX_DOUBLE_DUMP_MODE");
    if (mode.empty()) {
        std::print("{}", kTree);
        return 0;
    }
    if (mode == "empty-stdout") {
        return 0;
    }
    if (mode == "blank") {
        std::print("\n\n");
        return 0;
    }
    if (mode == "unrelated") {
        std::print("this is not a tree\n");
        return 0;
    }
    if (mode == "status-1") {
        std::print("{}", kTree);
        return 1;
    }
    if (mode == "nondeterministic") {
        // Still a tree, so only the difference between the two runs gives it away.
        std::print("tree file=0:1 items={} decls=1 stmts=0 exprs=0 types=0 patterns=0\n",
                   next_run(environment("NEX_DOUBLE_COUNTER")));
        return 0;
    }
    std::println(std::cerr, "corpus_double: unknown mode {}", mode);
    return 64;
}

}  // namespace

int main(int argc, char** argv) {
    const std::span<char*> arguments{argv, static_cast<std::size_t>(argc)};
    if (arguments.size() == 4U && std::string_view{arguments[1]} == "check" &&
        std::string_view{arguments[2]} == "--json") {
        return run_checker(arguments[3]);
    }
    if (arguments.size() == 2U) {
        return run_dump();
    }
    std::println(std::cerr, "usage: corpus_double check --json <path> | corpus_double <file>");
    return 64;
}
