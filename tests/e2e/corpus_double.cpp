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
//                      of <path> itself) and exit 1. Any other run gives an empty document, exit 0.
// As the dump tool (one argument, a path), it prints a one-line tree header and exits 0.
//
// A mode makes one thing wrong. The checker mode applies to the runs whose path ends with
// NEX_DOUBLE_ONLY (empty: all of them), the dump mode to every file:
//   NEX_DOUBLE_MODE    severity-warning, severity-note, no-diagnostics, extra-diagnostic,
//                      wrong-code, wrong-path, wrong-line, status-0, status-2, invalid-json,
//                      empty-stdout, empty-object, stderr, nondeterministic.
//   NEX_DOUBLE_DUMP_MODE  empty-stdout, blank, unrelated, status-1, nondeterministic.
//   NEX_DOUBLE_COUNTER a file that counts the runs, which both nondeterministic modes need: what
//                      they print names the run.
// With no mode the double is faithful: it says exactly what a correct tool says.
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
#include <utility>

namespace {

// The value of an environment variable, empty when it is not set. The name is a `const char*`
// because getenv and _dupenv_s need a terminated string, which a string_view does not promise.
[[nodiscard]] std::string environment(const char* name) {
#ifdef _MSC_VER
    // getenv is deprecated under cl, and the warning set makes that an error.
    char* raw = nullptr;
    std::size_t size = 0;
    // NOLINTNEXTLINE(misc-include-cleaner): its only header, <stdlib.h>, is rejected as deprecated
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
    std::size_t line = 1;
};

[[nodiscard]] std::string render(const Diagnostic& diagnostic) {
    return std::format(
        R"({{"code": "{}", "severity": "{}", "message": "{}", "location": {{"path": "{}", )"
        R"("range": {{"start": {{"offset": 0, "line": {}, "column": 1}}, )"
        R"("end": {{"offset": 1, "line": {}, "column": 2}}}}}}, "related": [], "help": null}})",
        diagnostic.code, diagnostic.severity, diagnostic.message, json_escaped(diagnostic.path),
        diagnostic.line, diagnostic.line);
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

// What one run of the checker says: its stdout and its exit status.
struct Answer {
    std::string output;
    int status = 0;
};

// The answer with one thing wrong, as the mode says, or nullopt for a mode that does not exist. A
// status of 1 says that `diagnostics` is `diagnostic`, rendered; it is empty otherwise.
[[nodiscard]] std::optional<Answer> mutated(std::string_view mode, Diagnostic diagnostic,
                                            std::string_view diagnostics, int status) {
    const bool reports = status == 1;
    std::string output;
    if (mode == "severity-warning" || mode == "severity-note") {
        diagnostic.severity = mode == "severity-warning" ? "warning" : "note";
        output = document(reports ? render(diagnostic) : std::string{diagnostics});
    } else if (mode == "no-diagnostics") {
        output = document("");
    } else if (mode == "extra-diagnostic") {
        Diagnostic extra = diagnostic;
        extra.message = "an extra diagnostic";
        output =
            document(reports ? std::format("{}, {}", diagnostics, render(extra)) : render(extra));
    } else if (mode == "wrong-code") {
        diagnostic.code = reports ? "NX0302" : "NX0301";
        output = document(render(diagnostic));
    } else if (mode == "wrong-path") {
        diagnostic.path += "/elsewhere.nex";
        output = document(render(diagnostic));
    } else if (mode == "wrong-line") {
        diagnostic.line += 1;
        output = document(render(diagnostic));
    } else if (mode == "status-0") {
        status = 0;
        output = document(diagnostics);
    } else if (mode == "status-2") {
        status = 2;
        output = document(diagnostics);
    } else if (mode == "invalid-json") {
        output = R"({"schema_version": 1, "diagnostics": [)";
    } else if (mode == "empty-stdout") {
        output.clear();
    } else if (mode == "empty-object") {
        output = "{}\n";
    } else if (mode == "stderr") {
        output = document(diagnostics);
        std::println(std::cerr, "nex: an unexpected message");
    } else if (mode == "nondeterministic") {
        diagnostic.message = std::format("run {}", next_run(environment("NEX_DOUBLE_COUNTER")));
        output = document(reports ? render(diagnostic) : std::string{diagnostics});
    } else {
        return std::nullopt;
    }
    return Answer{.output = std::move(output), .status = status};
}

[[nodiscard]] int run_checker(std::string_view path) {
    const std::string report = environment("NEX_DOUBLE_REPORT");
    const std::string mode = environment("NEX_DOUBLE_MODE");
    const std::string only = environment("NEX_DOUBLE_ONLY");
    const auto ends_with = [&](std::string_view suffix) { return path.ends_with(suffix); };
    const bool mutate = !mode.empty() && ends_with(only);

    std::string diagnostics;
    int status = 0;
    Diagnostic diagnostic;
    if (!report.empty() && ends_with(field(report, 0).value_or(std::string{}))) {
        const std::string file = field(report, 1).value_or(std::string{});
        diagnostic.code = field(report, 2).value_or(std::string{});
        diagnostic.line = std::stoul(field(report, 3).value_or("1"));
        diagnostic.path = file.empty() ? std::string{path} : std::format("{}/{}", path, file);
        status = 1;
    } else {
        diagnostic.path = std::string{path};
    }
    if (status == 1) {
        diagnostics = render(diagnostic);
    }

    const std::optional<Answer> answer =
        mutate ? mutated(mode, diagnostic, diagnostics, status)
               : Answer{.output = document(diagnostics), .status = status};
    if (!answer) {
        std::println(std::cerr, "corpus_double: unknown mode {}", mode);
        return 64;
    }
    std::cout << answer->output;
    return answer->status;
}

[[nodiscard]] int run_dump() {
    const std::string mode = environment("NEX_DOUBLE_DUMP_MODE");
    if (mode.empty()) {
        std::cout << "tree file=0:1 items=1 decls=1 stmts=0 exprs=0 types=0 patterns=0\n";
        return 0;
    }
    if (mode == "empty-stdout") {
        return 0;
    }
    if (mode == "blank") {
        std::cout << "\n\n";
        return 0;
    }
    if (mode == "unrelated") {
        std::cout << "this is not a tree\n";
        return 0;
    }
    if (mode == "status-1") {
        std::cout << "tree file=0:1 items=1 decls=1 stmts=0 exprs=0 types=0 patterns=0\n";
        return 1;
    }
    if (mode == "nondeterministic") {
        // Still a tree, so only the difference between the two runs gives it away.
        std::cout << std::format(
            "tree file=0:1 items={} decls=1 stmts=0 exprs=0 types=0 patterns=0\n",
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
