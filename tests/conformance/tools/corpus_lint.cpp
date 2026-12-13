// corpus_lint checks a Nex conformance corpus: the layout of each case, the
// header of each program, the coverage manifest and the diagnostic-code
// registry. The format is in docs/contracts/conformance-corpus.md. The tool
// does not parse Nex.
//
// Usage: corpus_lint <conformance-dir> <registry>
// Exit 0 when clean; exit 1 for problems, usage errors and unreadable input.

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <ostream>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

// Larger numbers are capped. No real file has that many lines.
constexpr std::uint64_t kMaxNumber = 1'000'000'000'000'000;

// Code -> line of its first registry row.
using Registry = std::map<std::string, std::size_t>;

struct Report {
    std::ostream& out;
    std::size_t count;

    void add(const std::string& path, std::size_t line, std::string_view id, std::string_view message) {
        out << path << ':' << line << ": [" << id << "] " << message << '\n';
        ++count;
    }
};

struct Source {
    std::string name;   // relative to the case directory, '/' separated
    std::string shown;  // relative to the conformance directory
    std::vector<std::string> lines;
};

struct Case {
    bool pass = false;
    bool directory = false;
    std::string shown;            // "pass/name.nex" or "pass/name"
    std::vector<Source> sources;  // sorted by name; sources.front() is the header file
};

struct Entry {
    std::string id;
    std::size_t line = 0;
    std::size_t programs = 0;
};

struct Directive {
    std::string value;
    std::size_t line = 0;
};

struct Header {
    std::vector<Directive> expects;
    std::vector<Directive> covers;
    std::vector<Directive> runs;
};

struct Expect {
    enum class Kind { invalid, ok, at_line, at_path };
    Kind kind = Kind::invalid;
    std::string code;
    std::string path;  // at_path only
    std::uint64_t line = 0;
};

bool is_digit(char c) { return c >= '0' && c <= '9'; }

bool all_digits(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), is_digit);
}

// [a-z][a-z0-9_.-]*
bool is_valid_id(std::string_view id) {
    if (id.empty() || id.front() < 'a' || id.front() > 'z') return false;
    return std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || is_digit(c) || c == '_' || c == '.' || c == '-';
    });
}

// NX followed by exactly four digits.
bool is_code(std::string_view text) {
    return text.size() == 6 && text.starts_with("NX") && all_digits(text.substr(2));
}

// A registry row starts with "| NXnnnn |".
bool is_registry_row(std::string_view line) {
    return line.size() >= 10 && line.starts_with("| NX") && all_digits(line.substr(4, 4)) &&
           line.substr(8, 2) == " |";
}

// A header line starts with "//! ".
bool is_header_line(std::string_view line) { return line.starts_with("//! "); }

// Decimal number, or nullopt when text is empty or has a non-digit.
std::optional<std::uint64_t> parse_number(std::string_view text) {
    if (!all_digits(text)) return std::nullopt;
    std::uint64_t value = 0;
    for (const char c : text) {
        value = std::min(value * 10 + static_cast<std::uint64_t>(c - '0'), kMaxNumber);
    }
    return value;
}

std::string trim(std::string_view text) {
    const std::size_t first = text.find_first_not_of(" \t");
    if (first == std::string_view::npos) return {};
    const std::size_t last = text.find_last_not_of(" \t");
    return std::string(text.substr(first, last - first + 1));
}

// Splits on spaces and tabs.
std::vector<std::string> words(std::string_view text) {
    std::vector<std::string> result;
    std::size_t pos = 0;
    while ((pos = text.find_first_not_of(" \t", pos)) != std::string_view::npos) {
        const std::size_t end = text.find_first_of(" \t", pos);
        result.emplace_back(text.substr(pos, end - pos));
        pos = end;
    }
    return result;
}

// Splits on commas and trims each part. An empty text gives one empty part.
std::vector<std::string> split_commas(std::string_view text) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    std::size_t comma = 0;
    do {
        comma = text.find(',', start);
        parts.push_back(trim(text.substr(start, comma - start)));
        start = comma + 1;
    } while (comma != std::string_view::npos);
    return parts;
}

// Physical lines. A final line without a newline counts; a trailing newline
// adds no line. A CR before the LF is removed.
std::vector<std::string> split_lines(std::string_view text) {
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        lines.emplace_back(line);
        start = end + 1;
    }
    return lines;
}

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path.string());
    std::istreambuf_iterator<char> first(in);
    std::istreambuf_iterator<char> last;
    std::string text(first, last);
    // A UTF-8 byte order mark is not part of the text.
    if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
    return text;
}

// 0 for src/, 1 for rev1/src/, 2 for rev2/src/, -1 otherwise.
int revision_of(std::string_view name) {
    if (name.starts_with("src/")) return 0;
    if (name.starts_with("rev1/src/")) return 1;
    if (name.starts_with("rev2/src/")) return 2;
    return -1;
}

// Loads a directory case. Reports bad-layout for each breach and returns false.
bool load_directory_case(const fs::path& dir, Case& out, Report& report) {
    out.directory = true;
    // Visit entries in byte order of their relative path, so reports are deterministic.
    std::vector<std::pair<std::string, fs::path>> found;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(dir)) {
        found.emplace_back(entry.path().lexically_relative(dir).generic_string(), entry.path());
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

    std::array<std::size_t, 3> counts{};  // src/, rev1/src/, rev2/src/
    bool files_ok = true;
    for (const auto& [name, path] : found) {
        if (fs::is_symlink(path) || (!fs::is_regular_file(path) && !fs::is_directory(path))) {
            report.add(out.shown + "/" + name, 1, "bad-layout",
                       "a case directory holds only regular files and directories");
            files_ok = false;
            continue;
        }
        if (fs::is_directory(path)) continue;
        const int revision = revision_of(name);
        if (revision < 0 || path.extension().generic_string() != ".nex") {
            report.add(out.shown + "/" + name, 1, "bad-layout",
                       "a directory case holds only .nex files under src/, or under rev1/src/ and rev2/src/");
            files_ok = false;
            continue;
        }
        ++counts[static_cast<std::size_t>(revision)];
        out.sources.push_back(Source{name, out.shown + "/" + name, split_lines(read_file(path))});
    }
    const bool one_revision = counts[0] > 0;
    const bool two_revisions = counts[1] > 0 && counts[2] > 0;
    const bool mixed = one_revision && (counts[1] > 0 || counts[2] > 0);
    if (mixed || !(one_revision || two_revisions)) {
        report.add(out.shown, 1, "bad-layout",
                   "a case needs src/ with .nex files, or rev1/src/ and rev2/src/ with .nex files");
        files_ok = false;
    }
    if (!files_ok) return false;
    std::sort(out.sources.begin(), out.sources.end(),
              [](const Source& a, const Source& b) { return a.name < b.name; });
    return true;
}

// Loads the case at entry, a file or directory directly under pass/ or fail/.
// Reports bad-layout and returns false when the layout is wrong.
bool load_case(const fs::path& entry, Case& out, Report& report) {
    if (fs::is_directory(entry)) return load_directory_case(entry, out, report);
    if (fs::is_regular_file(entry) && entry.extension().generic_string() == ".nex") {
        out.sources.push_back(Source{entry.filename().generic_string(), out.shown, split_lines(read_file(entry))});
        return true;
    }
    report.add(out.shown, 1, "bad-layout", "an entry must be a .nex file or a case directory");
    return false;
}

Registry read_registry(const fs::path& path, Report& report) {
    Registry codes;
    const std::string shown = path.generic_string();
    const std::vector<std::string> lines = split_lines(read_file(path));
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (!is_registry_row(lines[i])) continue;
        const std::string code = lines[i].substr(2, 6);
        const auto [first, inserted] = codes.emplace(code, i + 1);
        if (!inserted) {
            report.add(shown, i + 1, "registry",
                       "duplicate row for " + code + ", first at line " + std::to_string(first->second));
        }
    }
    return codes;
}

std::vector<Entry> read_manifest(const fs::path& path, Report& report) {
    std::vector<Entry> manifest;
    if (!fs::is_regular_file(path)) {
        report.add("coverage.txt", 1, "bad-layout", "coverage.txt is missing");
        return manifest;
    }
    const std::vector<std::string> lines = split_lines(read_file(path));
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string text = trim(lines[i]);
        if (text.empty() || text.front() == '#') continue;
        const std::size_t space = text.find_first_of(" \t");
        const std::string id = text.substr(0, space);
        const std::string description =
            space == std::string::npos ? std::string() : trim(std::string_view(text).substr(space));
        if (!is_valid_id(id) || description.empty()) {
            report.add("coverage.txt", i + 1, "bad-layout", "a manifest line is <id> <description>, with a valid id");
            continue;
        }
        if (std::any_of(manifest.begin(), manifest.end(), [&](const Entry& e) { return e.id == id; })) {
            report.add("coverage.txt", i + 1, "duplicate-id", id + " is listed more than once");
            continue;
        }
        manifest.push_back(Entry{id, i + 1, 0});
    }
    return manifest;
}

// Parses one header line into h. Reports bad-header for a line with no colon
// or with an unknown key.
void parse_header_line(const Source& source, std::size_t index, Header& h, Report& report) {
    const std::string_view text = std::string_view(source.lines[index]).substr(4);
    const std::size_t line = index + 1;
    const std::size_t colon = text.find(':');
    if (colon == std::string_view::npos) {
        report.add(source.shown, line, "bad-header", "a header line must be key: value");
        return;
    }
    const std::string_view key = text.substr(0, colon);
    const Directive directive{trim(text.substr(colon + 1)), line};
    if (key == "expect") {
        h.expects.push_back(directive);
    } else if (key == "covers") {
        h.covers.push_back(directive);
    } else if (key == "runs") {
        h.runs.push_back(directive);
    } else {
        report.add(source.shown, line, "bad-header", "unknown key " + std::string(key));
    }
}

Expect parse_expect(std::string_view text) {
    const std::vector<std::string> parts = words(text);
    Expect expect;
    if (parts.size() == 1 && parts[0] == "ok") {
        expect.kind = Expect::Kind::ok;
    } else if (parts.size() == 3 && is_code(parts[0]) && parts[1] == "line") {
        if (const auto line = parse_number(parts[2])) {
            expect.kind = Expect::Kind::at_line;
            expect.code = parts[0];
            expect.line = *line;
        }
    } else if (parts.size() == 2 && is_code(parts[0]) && parts[1].rfind(':') != std::string::npos) {
        const std::size_t colon = parts[1].rfind(':');
        if (const auto line = parse_number(std::string_view(parts[1]).substr(colon + 1))) {
            if (colon > 0) {
                expect.kind = Expect::Kind::at_path;
                expect.code = parts[0];
                expect.path = parts[1].substr(0, colon);
                expect.line = *line;
            }
        }
    }
    return expect;
}

void check_expect(const Case& c, const Directive& d, const Registry& codes, Report& report) {
    const std::string& file = c.sources.front().shown;
    const Expect expect = parse_expect(d.value);
    if (expect.kind == Expect::Kind::invalid) {
        report.add(file, d.line, "bad-expect", "expect must be ok, NXnnnn line N, or NXnnnn <path>:N");
        return;
    }
    if (c.pass) {
        if (expect.kind != Expect::Kind::ok) {
            report.add(file, d.line, "pass-not-ok", "a pass/ program must expect ok");
        }
        return;
    }
    if (expect.kind == Expect::Kind::ok) {
        report.add(file, d.line, "fail-needs-code", "a fail/ program must expect a diagnostic code");
        return;
    }
    if (!codes.contains(expect.code)) {
        report.add(file, d.line, "unregistered-code", expect.code + " is not in the registry");
    }
    const Source* target = nullptr;
    if (c.directory) {
        if (expect.kind != Expect::Kind::at_path) {
            report.add(file, d.line, "bad-expect", "a directory case expects NXnnnn <path>:N");
            return;
        }
        const auto found = std::find_if(c.sources.begin(), c.sources.end(),
                                        [&](const Source& s) { return s.name == expect.path; });
        if (found == c.sources.end()) {
            report.add(file, d.line, "bad-path", expect.path + " is not a .nex file of this case");
            return;
        }
        target = &*found;
    } else {
        if (expect.kind != Expect::Kind::at_line) {
            report.add(file, d.line, "bad-expect", "a single-file case expects NXnnnn line N");
            return;
        }
        target = &c.sources.front();
    }
    if (expect.line == 0 || expect.line > target->lines.size()) {
        report.add(file, d.line, "line-out-of-range",
                   "line " + std::to_string(expect.line) + " is outside 1 to " +
                       std::to_string(target->lines.size()) + " in " + target->shown);
    }
}

void check_covers(const Case& c, const std::vector<Directive>& covers, std::vector<Entry>& manifest,
                  Report& report) {
    const std::string& file = c.sources.front().shown;
    std::set<std::string> counted;
    for (const Directive& d : covers) {
        for (const std::string& id : split_commas(d.value)) {
            if (id.empty()) {
                report.add(file, d.line, "bad-header", "covers has an empty id");
                continue;
            }
            const auto entry = std::find_if(manifest.begin(), manifest.end(),
                                            [&](const Entry& e) { return e.id == id; });
            if (entry == manifest.end()) {
                report.add(file, d.line, "unknown-cover", id + " is not in coverage.txt");
            } else if (counted.insert(id).second) {
                ++entry->programs;
            }
        }
    }
}

void check_runs(const Case& c, const std::vector<Directive>& runs, Report& report) {
    const std::string& file = c.sources.front().shown;
    for (std::size_t i = 1; i < runs.size(); ++i) {
        report.add(file, runs[i].line, "bad-header", "runs: is given more than once");
    }
    if (runs.empty()) return;
    const std::vector<std::string> parts = words(runs.front().value);
    std::optional<std::uint64_t> slice;
    if (parts.size() == 2 && parts[0] == "slice") slice = parse_number(parts[1]);
    if (!c.pass) {
        report.add(file, runs.front().line, "bad-runs", "runs: is allowed only in pass/");
    } else if (!slice || *slice == 0) {
        report.add(file, runs.front().line, "bad-runs", "runs: needs slice N with N a positive integer");
    }
}

// Checks one loaded case. Its covers lines count toward the manifest even when
// other checks fail.
void check_case(const Case& c, const Registry& codes, std::vector<Entry>& manifest, Report& report) {
    const Source& header = c.sources.front();
    std::size_t block_end = 0;
    while (block_end < header.lines.size() && is_header_line(header.lines[block_end])) ++block_end;

    Header h;
    for (std::size_t i = 0; i < block_end; ++i) parse_header_line(header, i, h, report);
    for (std::size_t s = 0; s < c.sources.size(); ++s) {
        const Source& source = c.sources[s];
        for (std::size_t i = (s == 0 ? block_end : 0); i < source.lines.size(); ++i) {
            if (is_header_line(source.lines[i])) {
                report.add(source.shown, i + 1, "late-header", "a //! line outside the header block is not read");
            }
        }
    }

    if (h.expects.empty()) {
        report.add(header.shown, 1, "missing-expect", "the header has no expect: line");
    } else {
        for (std::size_t i = 1; i < h.expects.size(); ++i) {
            report.add(header.shown, h.expects[i].line, "bad-header", "expect: is given more than once");
        }
        check_expect(c, h.expects.front(), codes, report);
    }
    if (h.covers.empty()) {
        report.add(header.shown, 1, "missing-covers", "the header has no covers: line");
    } else {
        check_covers(c, h.covers, manifest, report);
    }
    check_runs(c, h.runs, report);
}

}  // namespace

int corpus_lint_run(const fs::path& conformance, const fs::path& registry_path, std::ostream& out) {
    if (!fs::is_directory(conformance)) {
        throw std::runtime_error("not a directory: " + conformance.string());
    }
    Report report{out, 0};
    const Registry codes = read_registry(registry_path, report);
    std::vector<Entry> manifest = read_manifest(conformance / "coverage.txt", report);
    std::size_t pass_count = 0;
    std::size_t fail_count = 0;

    for (const bool pass : {true, false}) {
        const std::string prefix = pass ? "pass" : "fail";
        const fs::path dir = conformance / prefix;
        if (!fs::is_directory(dir)) {
            report.add(prefix, 1, "bad-layout", "the " + prefix + "/ directory is missing");
            continue;
        }
        std::vector<fs::path> entries;
        for (const fs::directory_entry& entry : fs::directory_iterator(dir)) entries.push_back(entry.path());
        std::sort(entries.begin(), entries.end(), [](const fs::path& a, const fs::path& b) {
            return a.filename().generic_string() < b.filename().generic_string();
        });
        for (const fs::path& entry : entries) {
            Case c;
            c.pass = pass;
            c.shown = prefix + "/" + entry.filename().generic_string();
            if (!load_case(entry, c, report)) continue;
            if (pass) {
                ++pass_count;
            } else {
                ++fail_count;
            }
            check_case(c, codes, manifest, report);
        }
    }

    for (const Entry& entry : manifest) {
        if (entry.programs == 0) {
            report.add("coverage.txt", entry.line, "uncovered-entry", "no program covers " + entry.id);
        }
    }
    if (report.count > 0) {
        out << "corpus_lint: " << report.count << " problem(s)\n";
        return 1;
    }
    for (const Entry& entry : manifest) {
        out << "covered " << entry.id << ": " << entry.programs << " program(s)\n";
    }
    out << "corpus_lint: ok (" << pass_count << " pass, " << fail_count << " fail, " << manifest.size()
        << " manifest entries)\n";
    return 0;
}

#ifndef CORPUS_LINT_NO_MAIN
int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: corpus_lint <conformance-dir> <registry>\n";
        return 1;
    }
    try {
        return corpus_lint_run(argv[1], argv[2], std::cout);
    } catch (const std::exception& error) {
        std::cerr << "corpus_lint: " << error.what() << '\n';
        return 1;
    }
}
#endif
