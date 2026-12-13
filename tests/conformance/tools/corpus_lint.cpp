// corpus_lint checks a Nex conformance corpus: the layout of each case, the
// header of each program, the coverage manifest and the diagnostic-code
// registry. The format is in docs/contracts/conformance-corpus.md. The tool
// does not parse Nex.
//
// Usage: corpus_lint <conformance-dir> <registry>
// Exit 0 when clean; exit 1 for problems, usage errors and unreadable input.
//
// Style: docs/contracts/cpp-style.md. Unreadable input throws std::runtime_error,
// which run_cli reports and turns into exit 1; no other code throws on purpose.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <ostream>
#include <print>
#include <ranges>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

// Larger numbers are capped. No real file has that many lines.
constexpr std::uint64_t kMaxNumber = 1'000'000'000'000'000;

constexpr std::string_view kBlanks = " \t";
constexpr std::string_view kNamePunctuation = "_.-";
constexpr std::string_view kHeaderPrefix = "//! ";
constexpr std::string_view kUtf8Bom = "\xEF\xBB\xBF";

// Code -> line of its first registry row.
using Registry = std::map<std::string, std::size_t>;

// Prints each problem as it is found and counts them.
class Report {
public:
    explicit Report(std::ostream& out) : out_(out) {}

    void add(std::string_view path, std::size_t line, std::string_view id,
             std::string_view message) {
        std::println(out_.get(), "{}:{}: [{}] {}", path, line, id, message);
        ++count_;
    }

    [[nodiscard]] std::size_t count() const noexcept { return count_; }

private:
    std::reference_wrapper<std::ostream> out_;
    std::size_t count_ = 0;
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
    enum class Kind { ok, at_line, at_path };
    Kind kind = Kind::ok;
    std::string code;
    std::string path;  // at_path only
    std::uint64_t line = 0;
};

// The position of a revision directory in a case.
enum class Revision { src, rev1, rev2 };

enum class EntryKind { file, directory, other };

constexpr bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

constexpr bool is_lowercase(char c) noexcept { return c >= 'a' && c <= 'z'; }

constexpr bool is_uppercase(char c) noexcept { return c >= 'A' && c <= 'Z'; }

constexpr bool all_digits(std::string_view text) noexcept {
    return !text.empty() && std::ranges::all_of(text, is_digit);
}

// [a-z][a-z0-9_.-]*
constexpr bool is_valid_id(std::string_view id) noexcept {
    return !id.empty() && is_lowercase(id.front()) && std::ranges::all_of(id.substr(1), [](char c) {
        return is_lowercase(c) || is_digit(c) || kNamePunctuation.contains(c);
    });
}

// [A-Za-z0-9_.-]+, the characters a file or directory name of the corpus may use.
constexpr bool is_valid_name(std::string_view name) noexcept {
    return !name.empty() && std::ranges::all_of(name, [](char c) {
        return is_lowercase(c) || is_uppercase(c) || is_digit(c) || kNamePunctuation.contains(c);
    });
}

// NX followed by exactly four digits.
constexpr bool is_code(std::string_view text) noexcept {
    return text.size() == 6 && text.starts_with("NX") && all_digits(text.substr(2));
}

// A registry row starts with "| NXnnnn |".
constexpr bool is_registry_row(std::string_view line) noexcept {
    return line.size() >= 10 && line.starts_with("| ") && is_code(line.substr(2, 6)) &&
           line.substr(8).starts_with(" |");
}

// A header line starts with "//! ".
constexpr bool is_header_line(std::string_view line) noexcept {
    return line.starts_with(kHeaderPrefix);
}

// Decimal number, or nullopt when text is empty or has a non-digit.
[[nodiscard]] constexpr std::optional<std::uint64_t> parse_number(std::string_view text) noexcept {
    if (!all_digits(text)) {
        return std::nullopt;
    }
    return std::ranges::fold_left(text, std::uint64_t{0}, [](std::uint64_t value, char c) {
        return std::min((value * 10) + static_cast<std::uint64_t>(c - '0'), kMaxNumber);
    });
}

[[nodiscard]] constexpr std::string_view trim(std::string_view text) noexcept {
    const std::size_t first = text.find_first_not_of(kBlanks);
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(kBlanks) - first + 1);
}

// Splits on spaces and tabs.
[[nodiscard]] std::vector<std::string_view> words(std::string_view text) {
    std::vector<std::string_view> result;
    std::size_t start = text.find_first_not_of(kBlanks);
    while (start != std::string_view::npos) {
        const std::size_t end = text.find_first_of(kBlanks, start);
        result.push_back(text.substr(start, end - start));
        start = text.find_first_not_of(kBlanks, end);
    }
    return result;
}

// Splits on commas and trims each part. An empty text gives one empty part.
[[nodiscard]] std::vector<std::string_view> split_commas(std::string_view text) {
    if (text.empty()) {
        return {std::string_view()};  // views::split yields no part for an empty text
    }
    return text | std::views::split(',') |
           std::views::transform([](auto part) { return trim(std::string_view(part)); }) |
           std::ranges::to<std::vector>();
}

// Physical lines. A final line without a newline counts; a trailing newline
// adds no line. A CR before the LF is removed.
[[nodiscard]] std::vector<std::string> split_lines(std::string_view text) {
    std::vector<std::string> lines;
    while (!text.empty()) {
        const std::size_t end = std::min(text.find('\n'), text.size());
        std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        lines.emplace_back(line);
    }
    return lines;
}

// The lines of a file with their 1-based line numbers.
[[nodiscard]] auto numbered(const std::vector<std::string>& lines) {
    return std::views::zip(std::views::iota(std::size_t{1}), lines);
}

// The next size bytes of in. A read that fails can look like the end of the file, with no error
// flag set (the MSVC library does this), so a stream that holds fewer bytes than size, or has
// gone bad, is an unreadable input.
[[nodiscard]] std::string read_exact(std::istream& in, std::size_t size, const fs::path& path) {
    std::string text(size, '\0');
    in.read(text.data(), static_cast<std::streamsize>(size));
    if (in.bad() || std::cmp_not_equal(in.gcount(), size)) {
        throw std::runtime_error(std::format("cannot read {}", path.string()));
    }
    return text;
}

[[nodiscard]] std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::streamoff size = -1;
    if (in && fs::is_regular_file(path)) {
        in.seekg(0, std::ios::end);
        size = in.tellg();
        in.seekg(0, std::ios::beg);
    }
    if (!in || size < 0) {
        throw std::runtime_error(std::format("cannot read {}", path.string()));
    }
    std::string text = read_exact(in, static_cast<std::size_t>(size), path);
    // A UTF-8 byte order mark is not part of the text.
    if (text.starts_with(kUtf8Bom)) {
        text.erase(0, kUtf8Bom.size());
    }
    return text;
}

// The path in UTF-8 with '/' separators. Unlike generic_string it does not go through the Windows
// code page, which cannot hold every file name and throws for the ones it cannot.
[[nodiscard]] std::string generic_utf8(const fs::path& path) {
    return path.generic_u8string() |
           std::views::transform([](char8_t c) { return static_cast<char>(c); }) |
           std::ranges::to<std::string>();
}

// What an entry is itself, without following a symbolic link. A link is `other`, like a socket
// or a Windows junction, so a link never stands in for a file or a directory.
[[nodiscard]] EntryKind kind_of(const fs::path& path) {
    const fs::file_status status = fs::symlink_status(path);
    if (fs::is_regular_file(status)) {
        return EntryKind::file;
    }
    return fs::is_directory(status) ? EntryKind::directory : EntryKind::other;
}

// Which revision directory a file below the case directory belongs to.
[[nodiscard]] constexpr std::optional<Revision> revision_of(std::string_view name) noexcept {
    if (name.starts_with("src/")) {
        return Revision::src;
    }
    if (name.starts_with("rev1/src/")) {
        return Revision::rev1;
    }
    if (name.starts_with("rev2/src/")) {
        return Revision::rev2;
    }
    return std::nullopt;
}

struct FoundFile {
    std::string name;  // relative to the case directory, '/' separated
    fs::path path;
};

// Every file and directory below dir, in byte order of the relative path, so
// reports are deterministic.
[[nodiscard]] std::vector<FoundFile> list_tree(const fs::path& dir) {
    std::vector<FoundFile> found;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(dir)) {
        found.push_back(
            {.name = generic_utf8(entry.path().lexically_relative(dir)), .path = entry.path()});
    }
    std::ranges::sort(found, {}, &FoundFile::name);
    return found;
}

// Reports bad-layout, naming the offender, when the last part of path is not a valid name.
// Returns whether the name is valid.
[[nodiscard]] bool report_bad_name(const fs::path& path, std::string_view where, Report& report) {
    const std::string name = generic_utf8(path.filename());
    if (is_valid_name(name)) {
        return true;
    }
    report.add(
        where, 1, "bad-layout",
        std::format("the name '{}' may use only ASCII letters, digits, '_', '.' and '-'", name));
    return false;
}

// Loads the sources of a directory case. Reports bad-layout for each breach and
// returns nullopt.
[[nodiscard]] std::optional<std::vector<Source>>
load_directory_sources(const fs::path& dir, std::string_view shown, Report& report) {
    std::set<Revision> revisions;
    std::vector<Source> sources;
    bool files_ok = true;
    for (const auto& [name, path] : list_tree(dir)) {
        const std::string where = std::format("{}/{}", shown, name);
        if (!report_bad_name(path, where, report)) {
            files_ok = false;
            continue;
        }
        const EntryKind kind = kind_of(path);
        if (kind == EntryKind::other) {
            report.add(where, 1, "bad-layout",
                       "a case directory holds only regular files and directories");
            files_ok = false;
            continue;
        }
        if (kind == EntryKind::directory) {
            continue;
        }
        const std::optional<Revision> revision = revision_of(name);
        if (!revision || path.extension().generic_string() != ".nex") {
            report.add(where, 1, "bad-layout",
                       "a directory case holds only .nex files under src/, or under rev1/src/ and "
                       "rev2/src/");
            files_ok = false;
            continue;
        }
        revisions.insert(*revision);
        sources.push_back({.name = name, .shown = where, .lines = split_lines(read_file(path))});
    }
    const bool one_revision = revisions.contains(Revision::src);
    const bool two_revisions =
        revisions.contains(Revision::rev1) && revisions.contains(Revision::rev2);
    const bool mixed =
        one_revision && (revisions.contains(Revision::rev1) || revisions.contains(Revision::rev2));
    if (mixed || !(one_revision || two_revisions)) {
        report.add(shown, 1, "bad-layout",
                   "a case needs src/ with .nex files, or rev1/src/ and rev2/src/ with .nex files");
        files_ok = false;
    }
    if (!files_ok) {
        return std::nullopt;
    }
    std::ranges::sort(sources, {}, &Source::name);
    return sources;
}

// Loads the case at entry, a file or directory directly under pass/ or fail/.
// Reports bad-layout and returns nullopt when the layout is wrong.
[[nodiscard]] std::optional<Case> load_case(const fs::path& entry, bool pass, std::string shown,
                                            Report& report) {
    if (!report_bad_name(entry, shown, report)) {
        return std::nullopt;
    }
    const EntryKind kind = kind_of(entry);
    if (kind == EntryKind::directory) {
        std::optional<std::vector<Source>> sources = load_directory_sources(entry, shown, report);
        if (!sources) {
            return std::nullopt;
        }
        return Case{.pass = pass,
                    .directory = true,
                    .shown = std::move(shown),
                    .sources = *std::move(sources)};
    }
    if (kind == EntryKind::file && entry.extension().generic_string() == ".nex") {
        std::vector<Source> sources;
        sources.push_back({.name = generic_utf8(entry.filename()),
                           .shown = shown,
                           .lines = split_lines(read_file(entry))});
        return Case{.pass = pass,
                    .directory = false,
                    .shown = std::move(shown),
                    .sources = std::move(sources)};
    }
    report.add(shown, 1, "bad-layout", "an entry must be a .nex file or a case directory");
    return std::nullopt;
}

[[nodiscard]] Registry read_registry(const fs::path& path, Report& report) {
    Registry codes;
    const std::string shown = path.generic_string();
    const std::vector<std::string> lines = split_lines(read_file(path));
    for (const auto [number, line] : numbered(lines)) {
        if (!is_registry_row(line)) {
            continue;
        }
        const std::string code = line.substr(2, 6);
        const auto [first, inserted] = codes.emplace(code, number);
        if (!inserted) {
            report.add(shown, number, "registry",
                       std::format("duplicate row for {}, first at line {}", code, first->second));
        }
    }
    return codes;
}

[[nodiscard]] std::vector<Entry> read_manifest(const fs::path& path, Report& report) {
    std::vector<Entry> manifest;
    if (!fs::is_regular_file(path)) {
        report.add("coverage.txt", 1, "bad-layout", "coverage.txt is missing");
        return manifest;
    }
    const std::vector<std::string> lines = split_lines(read_file(path));
    for (const auto [number, line] : numbered(lines)) {
        const std::string_view text = trim(line);
        if (text.empty() || text.starts_with('#')) {
            continue;
        }
        const std::size_t space = text.find_first_of(kBlanks);
        const std::string_view id = text.substr(0, space);
        const std::string_view description =
            space == std::string_view::npos ? std::string_view() : trim(text.substr(space));
        if (!is_valid_id(id) || description.empty()) {
            report.add("coverage.txt", number, "bad-layout",
                       "a manifest line is <id> <description>, with a valid id");
            continue;
        }
        if (std::ranges::contains(manifest, id, &Entry::id)) {
            report.add("coverage.txt", number, "duplicate-id",
                       std::format("{} is listed more than once", id));
            continue;
        }
        manifest.push_back({.id = std::string(id), .line = number, .programs = 0});
    }
    return manifest;
}

// Parses one header line into header. Reports bad-header for a line with no
// colon or with an unknown key.
void parse_header_line(const Source& source, std::size_t line, std::string_view text,
                       Header& header, Report& report) {
    const std::string_view body = text.substr(kHeaderPrefix.size());
    const std::size_t colon = body.find(':');
    if (colon == std::string_view::npos) {
        report.add(source.shown, line, "bad-header", "a header line must be key: value");
        return;
    }
    const std::string_view key = body.substr(0, colon);
    Directive directive{.value = std::string(trim(body.substr(colon + 1))), .line = line};
    if (key == "expect") {
        header.expects.push_back(std::move(directive));
    } else if (key == "covers") {
        header.covers.push_back(std::move(directive));
    } else if (key == "runs") {
        header.runs.push_back(std::move(directive));
    } else {
        report.add(source.shown, line, "bad-header", std::format("unknown key {}", key));
    }
}

// The expect: value, or nullopt when it has none of the three forms.
[[nodiscard]] std::optional<Expect> parse_expect(std::string_view text) {
    const std::vector<std::string_view> parts = words(text);
    if (parts.size() == 1 && parts[0] == "ok") {
        return Expect{.kind = Expect::Kind::ok, .code = {}, .path = {}, .line = 0};
    }
    if (parts.size() == 3 && is_code(parts[0]) && parts[1] == "line") {
        return parse_number(parts[2]).transform([&](std::uint64_t line) {
            return Expect{.kind = Expect::Kind::at_line,
                          .code = std::string(parts[0]),
                          .path = {},
                          .line = line};
        });
    }
    if (parts.size() == 2 && is_code(parts[0])) {
        const std::size_t colon = parts[1].rfind(':');
        if (colon == std::string_view::npos || colon == 0) {
            return std::nullopt;
        }
        return parse_number(parts[1].substr(colon + 1)).transform([&](std::uint64_t line) {
            return Expect{.kind = Expect::Kind::at_path,
                          .code = std::string(parts[0]),
                          .path = std::string(parts[1].substr(0, colon)),
                          .line = line};
        });
    }
    return std::nullopt;
}

// Reports line-out-of-range when the expected line is not a line of target.
void check_line_range(const Source& target, const Expect& expect, std::string_view file,
                      const Directive& directive, Report& report) {
    if (expect.line == 0 || expect.line > target.lines.size()) {
        report.add(file, directive.line, "line-out-of-range",
                   std::format("line {} is outside 1 to {} in {}", expect.line, target.lines.size(),
                               target.shown));
    }
}

void check_expect(const Case& c, const Directive& directive, const Registry& codes,
                  Report& report) {
    const std::string& file = c.sources.front().shown;
    const std::optional<Expect> parsed = parse_expect(directive.value);
    if (!parsed) {
        report.add(file, directive.line, "bad-expect",
                   "expect must be ok, NXnnnn line N, or NXnnnn <path>:N");
        return;
    }
    const Expect& expect = *parsed;
    if (c.pass) {
        if (expect.kind != Expect::Kind::ok) {
            report.add(file, directive.line, "pass-not-ok", "a pass/ program must expect ok");
        }
        return;
    }
    if (expect.kind == Expect::Kind::ok) {
        report.add(file, directive.line, "fail-needs-code",
                   "a fail/ program must expect a diagnostic code");
        return;
    }
    if (!codes.contains(expect.code)) {
        report.add(file, directive.line, "unregistered-code",
                   std::format("{} is not in the registry", expect.code));
    }
    if (!c.directory) {
        if (expect.kind != Expect::Kind::at_line) {
            report.add(file, directive.line, "bad-expect",
                       "a single-file case expects NXnnnn line N");
            return;
        }
        check_line_range(c.sources.front(), expect, file, directive, report);
        return;
    }
    if (expect.kind != Expect::Kind::at_path) {
        report.add(file, directive.line, "bad-expect", "a directory case expects NXnnnn <path>:N");
        return;
    }
    const auto target = std::ranges::find(c.sources, expect.path, &Source::name);
    if (target == c.sources.end()) {
        report.add(file, directive.line, "bad-path",
                   std::format("{} is not a .nex file of this case", expect.path));
        return;
    }
    check_line_range(*target, expect, file, directive, report);
}

void check_covers(const Case& c, const std::vector<Directive>& covers, std::vector<Entry>& manifest,
                  Report& report) {
    const std::string& file = c.sources.front().shown;
    std::set<std::string_view> counted;
    for (const Directive& directive : covers) {
        for (const std::string_view id : split_commas(directive.value)) {
            if (id.empty()) {
                report.add(file, directive.line, "bad-header", "covers has an empty id");
                continue;
            }
            const auto entry = std::ranges::find(manifest, id, &Entry::id);
            if (entry == manifest.end()) {
                report.add(file, directive.line, "unknown-cover",
                           std::format("{} is not in coverage.txt", id));
            } else if (counted.insert(id).second) {
                ++entry->programs;
            }
        }
    }
}

// The N of "slice N", or nullopt for any other text.
[[nodiscard]] std::optional<std::uint64_t> parse_slice(std::string_view text) {
    const std::vector<std::string_view> parts = words(text);
    if (parts.size() != 2 || parts[0] != "slice") {
        return std::nullopt;
    }
    return parse_number(parts[1]);
}

void check_runs(const Case& c, const std::vector<Directive>& runs, Report& report) {
    const std::string& file = c.sources.front().shown;
    for (const Directive& extra : runs | std::views::drop(1)) {
        report.add(file, extra.line, "bad-header", "runs: is given more than once");
    }
    if (runs.empty()) {
        return;
    }
    if (!c.pass) {
        report.add(file, runs.front().line, "bad-runs", "runs: is allowed only in pass/");
    } else if (parse_slice(runs.front().value).value_or(0) == 0) {
        report.add(file, runs.front().line, "bad-runs",
                   "runs: needs slice N with N a positive integer");
    }
}

// Reports each //! line after the first skip lines of source. It is outside the
// header block, so it is not read.
void report_late_headers(const Source& source, std::ptrdiff_t skip, Report& report) {
    for (const auto [number, text] : numbered(source.lines) | std::views::drop(skip)) {
        if (is_header_line(text)) {
            report.add(source.shown, number, "late-header",
                       "a //! line outside the header block is not read");
        }
    }
}

// Checks one loaded case. Its covers lines count toward the manifest even when
// other checks fail.
void check_case(const Case& c, const Registry& codes, std::vector<Entry>& manifest,
                Report& report) {
    const Source& header_file = c.sources.front();
    const auto block_end = std::ranges::find_if_not(header_file.lines, is_header_line);
    const std::ptrdiff_t block_size = block_end - header_file.lines.begin();

    Header header;
    for (const auto [number, text] : numbered(header_file.lines) | std::views::take(block_size)) {
        parse_header_line(header_file, number, text, header, report);
    }
    report_late_headers(header_file, block_size, report);

    if (header.expects.empty()) {
        report.add(header_file.shown, 1, "missing-expect", "the header has no expect: line");
    } else {
        for (const Directive& extra : header.expects | std::views::drop(1)) {
            report.add(header_file.shown, extra.line, "bad-header",
                       "expect: is given more than once");
        }
        check_expect(c, header.expects.front(), codes, report);
    }
    if (header.covers.empty()) {
        report.add(header_file.shown, 1, "missing-covers", "the header has no covers: line");
    } else {
        check_covers(c, header.covers, manifest, report);
    }
    check_runs(c, header.runs, report);
    // Every problem so far is in the header file. The other files follow in byte order.
    for (const Source& source : c.sources | std::views::drop(1)) {
        report_late_headers(source, 0, report);
    }
}

// The entries directly under dir, in byte order of their file names.
[[nodiscard]] std::vector<fs::path> list_entries(const fs::path& dir) {
    auto entries =
        fs::directory_iterator(dir) |
        std::views::transform([](const fs::directory_entry& entry) { return entry.path(); }) |
        std::ranges::to<std::vector>();
    std::ranges::sort(entries, {},
                      [](const fs::path& path) { return generic_utf8(path.filename()); });
    return entries;
}

}  // namespace

// NOLINTNEXTLINE(misc-use-internal-linkage): the test includes this file and calls it directly.
[[nodiscard]] int corpus_lint_run(const fs::path& conformance, const fs::path& registry_path,
                                  std::ostream& out) {
    if (!fs::is_directory(conformance)) {
        throw std::runtime_error(std::format("not a directory: {}", conformance.string()));
    }
    Report report(out);
    const Registry codes = read_registry(registry_path, report);
    std::vector<Entry> manifest = read_manifest(conformance / "coverage.txt", report);
    std::size_t pass_count = 0;
    std::size_t fail_count = 0;

    for (const bool pass : {true, false}) {
        const std::string prefix = pass ? "pass" : "fail";
        const fs::path dir = conformance / prefix;
        if (!fs::is_directory(dir)) {
            report.add(prefix, 1, "bad-layout",
                       std::format("the {}/ directory is missing", prefix));
            continue;
        }
        for (const fs::path& entry : list_entries(dir)) {
            const std::string shown = std::format("{}/{}", prefix, generic_utf8(entry.filename()));
            const std::optional<Case> loaded = load_case(entry, pass, shown, report);
            if (!loaded) {
                continue;
            }
            if (pass) {
                ++pass_count;
            } else {
                ++fail_count;
            }
            check_case(*loaded, codes, manifest, report);
        }
    }

    for (const Entry& entry : manifest) {
        if (entry.programs == 0) {
            report.add("coverage.txt", entry.line, "uncovered-entry",
                       std::format("no program covers {}", entry.id));
        }
    }
    if (report.count() > 0) {
        std::println(out, "corpus_lint: {} problem(s)", report.count());
        return 1;
    }
    for (const Entry& entry : manifest) {
        std::println(out, "covered {}: {} program(s)", entry.id, entry.programs);
    }
    std::println(out, "corpus_lint: ok ({} pass, {} fail, {} manifest entries)", pass_count,
                 fail_count, manifest.size());
    return 0;
}

namespace {

// The command line without the program name. The report goes to out. A usage error and
// unreadable input are messages on err. Returns the exit code.
[[nodiscard]] int run_cli(std::span<const std::string_view> arguments, std::ostream& out,
                          std::ostream& err) {
    if (arguments.size() != 2) {
        std::println(err, "usage: corpus_lint <conformance-dir> <registry>");
        return 1;
    }
    try {
        return corpus_lint_run(arguments[0], arguments[1], out);
    } catch (const std::exception& error) {
        std::println(err, "corpus_lint: {}", error.what());
        return 1;
    }
}

}  // namespace

#ifndef CORPUS_LINT_NO_MAIN
int main(int argc, char** argv) {
    const std::span<char* const> args(argv, static_cast<std::size_t>(argc));
    const auto arguments =
        args | std::views::drop(1) | std::ranges::to<std::vector<std::string_view>>();
    return run_cli(arguments, std::cout, std::cerr);
}
#endif
