#pragma once

// Private to the checker and its in-process test. Unreadable input is fatal to a run.
// Other problems go to Report in the order specified by conformance-corpus.md.

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <ios>
#include <istream>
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

namespace corpus_lint {
namespace fs = std::filesystem;

// Larger numbers are capped. No real file has that many lines.
inline constexpr std::uint64_t kMaxNumber = 1'000'000'000'000'000;

inline constexpr std::string_view kBlanks = " \t";
inline constexpr std::string_view kNamePunctuation = "_.-";
inline constexpr std::string_view kHeaderPrefix = "//! ";
inline constexpr std::string_view kUtf8Bom = "\xEF\xBB\xBF";
inline constexpr std::string_view kCodePrefix = "NX";
inline constexpr std::size_t kCodeDigits = 4;
inline constexpr std::size_t kCodeWidth = kCodePrefix.size() + kCodeDigits;
// The code of a file name that is no module path. It has no range, so no line is written for it.
inline constexpr std::string_view kPathOnlyCode = "NX0306";

// Code -> line of its first registry row.
using Registry = std::map<std::string, std::size_t, std::less<>>;

class Report {
public:
    constexpr explicit Report(std::ostream& out) noexcept : out_(out) {}

    void add(std::string_view path, std::size_t line, std::string_view id,
             std::string_view message) {
        std::println(out_.get(), "{}:{}: [{}] {}", path, line, id, message);
        ++count_;
    }

    [[nodiscard]] constexpr std::size_t count() const noexcept { return count_; }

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
    std::vector<Source> sources;  // sorted by name; sources.front() is the header file
};

struct Entry {
    std::string id;
    std::size_t line = 0;
    std::size_t programs = 0;
};

// Header directives and parsed expectations borrow the loaded source lines.
struct Directive {
    std::string_view value;
    std::size_t line = 0;
};

struct Header {
    std::vector<Directive> expects;
    std::vector<Directive> covers;
    std::vector<Directive> runs;
};

struct Expect {
    enum class Kind { ok, at_line, at_path, path_only };
    Kind kind = Kind::ok;
    std::string_view code;
    std::string_view path;  // at_path and path_only
    std::uint64_t line = 0;
};

enum class EntryKind { file, directory, other };

[[nodiscard]] constexpr bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

[[nodiscard]] constexpr bool is_lowercase(char c) noexcept { return c >= 'a' && c <= 'z'; }

[[nodiscard]] constexpr bool is_uppercase(char c) noexcept { return c >= 'A' && c <= 'Z'; }

[[nodiscard]] constexpr bool all_digits(std::string_view text) noexcept {
    return !text.empty() && std::ranges::all_of(text, is_digit);
}

[[nodiscard]] constexpr bool is_id_character(char c) noexcept {
    return is_lowercase(c) || is_digit(c) || kNamePunctuation.contains(c);
}

// [a-z][a-z0-9_.-]*
[[nodiscard]] constexpr bool is_valid_id(std::string_view id) noexcept {
    return !id.empty() && is_lowercase(id.front()) &&
           std::ranges::all_of(id.substr(1), is_id_character);
}

// [A-Za-z0-9_.-]+
[[nodiscard]] constexpr bool is_valid_name(std::string_view name) noexcept {
    return !name.empty() &&
           std::ranges::all_of(name, [](char c) { return is_uppercase(c) || is_id_character(c); });
}

[[nodiscard]] constexpr bool is_code(std::string_view text) noexcept {
    return text.size() == kCodeWidth && text.starts_with(kCodePrefix) &&
           all_digits(text.substr(kCodePrefix.size()));
}

[[nodiscard]] constexpr std::optional<std::string_view>
registry_code(std::string_view line) noexcept {
    constexpr std::string_view kRowStart = "| ";
    if (!line.starts_with(kRowStart)) {
        return std::nullopt;
    }
    line.remove_prefix(kRowStart.size());
    const std::string_view code = line.substr(0, kCodeWidth);
    if (!is_code(code) || !line.substr(kCodeWidth).starts_with(" |")) {
        return std::nullopt;
    }
    return code;
}

[[nodiscard]] constexpr bool is_header_line(std::string_view line) noexcept {
    return line.starts_with(kHeaderPrefix);
}

// Decimal number, or nullopt when text is empty or has a non-digit.
[[nodiscard]] constexpr std::optional<std::uint64_t> parse_number(std::string_view text) noexcept {
    if (!all_digits(text)) {
        return std::nullopt;
    }
    return std::ranges::fold_left(text, std::uint64_t{0}, [](std::uint64_t value, char c) {
        constexpr std::uint64_t kDecimalBase = 10;
        return std::min((value * kDecimalBase) + static_cast<std::uint64_t>(c - '0'), kMaxNumber);
    });
}

[[nodiscard]] constexpr std::string_view trim(std::string_view text) noexcept {
    const std::size_t first = text.find_first_not_of(kBlanks);
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(kBlanks) - first + 1);
}

[[nodiscard]] constexpr std::pair<std::string_view, std::string_view>
split_word(std::string_view text) noexcept {
    text = trim(text);
    const std::size_t end = text.find_first_of(kBlanks);
    if (end == std::string_view::npos) {
        return {text, {}};
    }
    return {text.substr(0, end), trim(text.substr(end))};
}

// Physical lines. A final line without a newline counts; a trailing newline
// adds no line. A CR is removed only when an LF follows it, so a lone CR stays in the text.
[[nodiscard]] inline std::vector<std::string> split_lines(std::string_view text) {
    std::vector<std::string> lines;
    while (!text.empty()) {
        const std::size_t end = std::min(text.find('\n'), text.size());
        std::string_view line = text.substr(0, end);
        const bool ended_by_lf = end < text.size();
        text.remove_prefix(std::min(end + 1, text.size()));
        if (ended_by_lf && line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        lines.emplace_back(line);
    }
    return lines;
}

// The lines of a file with their 1-based line numbers.
[[nodiscard]] constexpr auto numbered(std::span<const std::string> lines) noexcept {
    return std::views::zip(std::views::iota(std::size_t{1}), lines);
}

// The path in UTF-8 with '/' separators. Unlike generic_string it does not go through the Windows
// code page, which cannot hold every file name and throws for the ones it cannot.
[[nodiscard]] inline std::string generic_utf8(const fs::path& path) {
    return path.generic_u8string() |
           std::views::transform([](char8_t c) { return static_cast<char>(c); }) |
           std::ranges::to<std::string>();
}

[[noreturn]] inline void cannot_read(const fs::path& path) {
    throw std::runtime_error(std::format("cannot read {}", generic_utf8(path)));
}

// A read that fails can look like the end of the file, with no error
// flag set (the MSVC library does this), so a stream that holds fewer bytes than size, or has
// gone bad, is an unreadable input.
[[nodiscard]] inline std::string read_exact(std::istream& in, std::size_t size,
                                            const fs::path& path) {
    std::string text(size, '\0');
    in.read(text.data(), static_cast<std::streamsize>(size));
    if (in.bad() || std::cmp_not_equal(in.gcount(), size)) {
        cannot_read(path);
    }
    return text;
}

[[nodiscard]] inline std::string read_file(const fs::path& path) {
    if (!fs::is_regular_file(fs::symlink_status(path))) {
        cannot_read(path);
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        cannot_read(path);
    }
    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    in.seekg(0, std::ios::beg);
    if (!in || size < 0) {
        cannot_read(path);
    }
    std::string text = read_exact(in, static_cast<std::size_t>(size), path);
    if (text.starts_with(kUtf8Bom)) {
        text.erase(0, kUtf8Bom.size());
    }
    return text;
}

// What an entry is itself, without following a symbolic link. A link is `other`, like a socket
// or a Windows junction, so a link never stands in for a file or a directory.
[[nodiscard]] inline EntryKind kind_of(const fs::path& path) {
    const fs::file_status status = fs::symlink_status(path);
    if (fs::is_regular_file(status)) {
        return EntryKind::file;
    }
    return fs::is_directory(status) ? EntryKind::directory : EntryKind::other;
}

struct FoundEntry {
    std::string name;  // relative to the case directory, '/' separated
    fs::path path;
};

// Convert each relative path once, before sorting it in byte order.
[[nodiscard]] std::vector<FoundEntry> sorted_entries(const fs::path& dir,
                                                     const std::ranges::input_range auto& entries) {
    std::vector<FoundEntry> found;
    for (const fs::directory_entry& entry : entries) {
        found.push_back(
            {.name = generic_utf8(entry.path().lexically_relative(dir)), .path = entry.path()});
    }
    std::ranges::sort(found, {}, &FoundEntry::name);
    return found;
}

[[nodiscard]] inline bool check_name(std::string_view name, std::string_view where,
                                     Report& report) {
    if (is_valid_name(name)) {
        return true;
    }
    report.add(
        where, 1, "bad-layout",
        std::format("the name '{}' may use only ASCII letters, digits, '_', '.' and '-'", name));
    return false;
}

// Track only the layouts of valid .nex files. Invalid entries still get their own reports.
class Revisions {
public:
    [[nodiscard]] constexpr bool record(std::string_view name) noexcept {
        if (name.starts_with("src/")) {
            src_ = true;
        } else if (name.starts_with("rev1/src/")) {
            rev1_ = true;
        } else if (name.starts_with("rev2/src/")) {
            rev2_ = true;
        } else {
            return false;
        }
        return true;
    }

    [[nodiscard]] constexpr bool valid() const noexcept {
        return src_ ? !rev1_ && !rev2_ : rev1_ && rev2_;
    }

private:
    bool src_ = false;
    bool rev1_ = false;
    bool rev2_ = false;
};

[[nodiscard]] inline std::optional<std::vector<Source>>
load_directory_sources(const fs::path& dir, std::string_view shown, Report& report) {
    Revisions revisions;
    std::vector<Source> sources;
    bool files_ok = true;
    for (auto& [name, path] : sorted_entries(dir, fs::recursive_directory_iterator(dir))) {
        std::string where = std::format("{}/{}", shown, name);
        if (!check_name(generic_utf8(path.filename()), where, report)) {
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
        if (path.extension().generic_string() != ".nex" || !revisions.record(name)) {
            report.add(where, 1, "bad-layout",
                       "a directory case holds only .nex files under src/, or under rev1/src/ and "
                       "rev2/src/");
            files_ok = false;
            continue;
        }
        sources.push_back({.name = std::move(name),
                           .shown = std::move(where),
                           .lines = split_lines(read_file(path))});
    }
    if (!revisions.valid()) {
        report.add(shown, 1, "bad-layout",
                   "a case needs src/ with .nex files, or rev1/src/ and rev2/src/ with .nex files");
        files_ok = false;
    }
    if (!files_ok) {
        return std::nullopt;
    }
    return sources;
}

[[nodiscard]] inline std::optional<Case> load_case(FoundEntry entry, bool pass,
                                                   std::string_view prefix, Report& report) {
    std::string shown = std::format("{}/{}", prefix, entry.name);
    if (!check_name(entry.name, shown, report)) {
        return std::nullopt;
    }
    const EntryKind kind = kind_of(entry.path);
    if (kind == EntryKind::directory) {
        std::optional<std::vector<Source>> sources =
            load_directory_sources(entry.path, shown, report);
        if (!sources) {
            return std::nullopt;
        }
        return Case{.pass = pass, .directory = true, .sources = *std::move(sources)};
    }
    if (kind == EntryKind::file && entry.path.extension().generic_string() == ".nex") {
        std::vector<Source> sources;
        sources.push_back({.name = std::move(entry.name),
                           .shown = std::move(shown),
                           .lines = split_lines(read_file(entry.path))});
        return Case{.pass = pass, .directory = false, .sources = std::move(sources)};
    }
    report.add(shown, 1, "bad-layout", "an entry must be a .nex file or a case directory");
    return std::nullopt;
}

[[nodiscard]] inline Registry read_registry(const fs::path& path, Report& report) {
    Registry codes;
    const std::string shown = generic_utf8(path);
    const std::vector<std::string> lines = split_lines(read_file(path));
    for (const auto [number, line] : numbered(lines)) {
        const std::optional<std::string_view> code = registry_code(line);
        if (!code) {
            continue;
        }
        const auto [first, inserted] = codes.try_emplace(std::string(*code), number);
        if (!inserted) {
            const auto& [id, first_line] = *first;
            report.add(shown, number, "registry",
                       std::format("duplicate row for {}, first at line {}", id, first_line));
        }
    }
    return codes;
}

[[nodiscard]] inline std::vector<Entry> read_manifest(const fs::path& path, Report& report) {
    std::vector<Entry> manifest;
    const fs::file_status status = fs::symlink_status(path);
    if (status.type() == fs::file_type::not_found) {
        report.add("coverage.txt", 1, "bad-layout", "coverage.txt is missing");
        return manifest;
    }
    if (!fs::is_regular_file(status)) {
        report.add("coverage.txt", 1, "bad-layout", "coverage.txt is not a regular file");
        return manifest;
    }
    const std::vector<std::string> lines = split_lines(read_file(path));
    for (const auto [number, line] : numbered(lines)) {
        const auto [id, description] = split_word(line);
        if (id.empty() || id.starts_with('#')) {
            continue;
        }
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

inline void parse_header_line(std::string_view file, std::size_t line, std::string_view text,
                              Header& header, Report& report) {
    const std::string_view body = text.substr(kHeaderPrefix.size());
    const std::size_t colon = body.find(':');
    if (colon == std::string_view::npos) {
        report.add(file, line, "bad-header", "a header line must be key: value");
        return;
    }
    const std::string_view key = body.substr(0, colon);
    const Directive directive{.value = trim(body.substr(colon + 1)), .line = line};
    if (key == "expect") {
        header.expects.push_back(directive);
    } else if (key == "covers") {
        header.covers.push_back(directive);
    } else if (key == "runs") {
        header.runs.push_back(directive);
    } else {
        report.add(file, line, "bad-header", std::format("unknown key {}", key));
    }
}

[[nodiscard]] constexpr std::optional<Expect> parse_expect(std::string_view text) noexcept {
    const auto [code, location] = split_word(text);
    if (code == "ok" && location.empty()) {
        return Expect{};
    }
    if (!is_code(code)) {
        return std::nullopt;
    }
    const auto [target, number] = split_word(location);
    // Only this code is written without a line, and it has no other form.
    if (code == kPathOnlyCode) {
        if (!number.empty() || target.empty() || target == "line" || target.contains(':')) {
            return std::nullopt;
        }
        return Expect{.kind = Expect::Kind::path_only, .code = code, .path = target, .line = 0};
    }
    if (target == "line") {
        return parse_number(number).transform([&](std::uint64_t line) {
            return Expect{.kind = Expect::Kind::at_line, .code = code, .path = {}, .line = line};
        });
    }
    const std::size_t colon = target.rfind(':');
    if (!number.empty() || colon == std::string_view::npos || colon == 0) {
        return std::nullopt;
    }
    return parse_number(target.substr(colon + 1)).transform([&](std::uint64_t line) {
        return Expect{.kind = Expect::Kind::at_path,
                      .code = code,
                      .path = target.substr(0, colon),
                      .line = line};
    });
}

inline void check_location(const Case& program, const Expect& expect, std::size_t header_line,
                           Report& report) {
    const Source& header = program.sources.front();
    auto target = program.sources.begin();
    if (program.directory) {
        if (expect.kind == Expect::Kind::at_line) {
            report.add(header.shown, header_line, "bad-expect",
                       "a directory case expects NXnnnn <path>:N");
            return;
        }
        target = std::ranges::find(program.sources, expect.path, &Source::name);
        if (target == program.sources.end()) {
            report.add(header.shown, header_line, "bad-path",
                       std::format("{} is not a .nex file of this case", expect.path));
            return;
        }
    } else if (expect.kind != Expect::Kind::at_line) {
        report.add(header.shown, header_line, "bad-expect",
                   "a single-file case expects NXnnnn line N");
        return;
    }
    if (expect.kind != Expect::Kind::path_only &&
        (expect.line == 0 || expect.line > target->lines.size())) {
        report.add(header.shown, header_line, "line-out-of-range",
                   std::format("line {} is outside 1 to {} in {}", expect.line,
                               target->lines.size(), target->shown));
    }
}

inline void check_expect(const Case& program, const Directive& directive, const Registry& codes,
                         Report& report) {
    const std::string_view file = program.sources.front().shown;
    const std::optional<Expect> parsed = parse_expect(directive.value);
    if (!parsed) {
        report.add(file, directive.line, "bad-expect",
                   "expect must be ok, NXnnnn line N, NXnnnn <path>:N, or NX0306 <path>");
        return;
    }
    const Expect& expect = *parsed;
    if (program.pass) {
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
    check_location(program, expect, directive.line, report);
}

inline void check_covers(std::string_view file, std::span<const Directive> covers,
                         std::span<Entry> manifest, Report& report) {
    std::set<std::string_view> counted;
    for (const Directive& directive : covers) {
        // Even an empty value or a trailing comma contributes an empty field.
        std::string_view remaining = directive.value;
        while (true) {
            const std::size_t comma = remaining.find(',');
            const std::string_view id = trim(remaining.substr(0, comma));
            if (id.empty()) {
                report.add(file, directive.line, "bad-header", "covers has an empty id");
            } else if (const auto entry = std::ranges::find(manifest, id, &Entry::id);
                       entry == manifest.end()) {
                report.add(file, directive.line, "unknown-cover",
                           std::format("{} is not in coverage.txt", id));
            } else {
                const auto [position, inserted] = counted.insert(id);
                if (inserted) {
                    ++entry->programs;
                }
            }
            if (comma == std::string_view::npos) {
                break;
            }
            remaining.remove_prefix(comma + 1);
        }
    }
}

[[nodiscard]] constexpr std::optional<std::uint64_t> parse_slice(std::string_view text) noexcept {
    const auto [keyword, number] = split_word(text);
    if (keyword != "slice") {
        return std::nullopt;
    }
    return parse_number(number);
}

inline void report_repeats(std::string_view file, std::string_view key,
                           std::span<const Directive> directives, Report& report) {
    for (const Directive& extra : directives | std::views::drop(1)) {
        report.add(file, extra.line, "bad-header", std::format("{}: is given more than once", key));
    }
}

inline void check_runs(const Case& program, std::span<const Directive> runs, Report& report) {
    if (runs.empty()) {
        return;
    }
    const std::string_view file = program.sources.front().shown;
    report_repeats(file, "runs", runs, report);
    if (!program.pass) {
        report.add(file, runs.front().line, "bad-runs", "runs: is allowed only in pass/");
    } else if (parse_slice(runs.front().value).value_or(0) == 0) {
        report.add(file, runs.front().line, "bad-runs",
                   "runs: needs slice N with N a positive integer");
    }
}

inline void report_late_headers(const Source& source, std::ptrdiff_t skip, Report& report) {
    for (const auto [number, text] : numbered(source.lines) | std::views::drop(skip)) {
        if (is_header_line(text)) {
            report.add(source.shown, number, "late-header",
                       "a //! line outside the header block is not read");
        }
    }
}

// Checks one loaded case. Its covers lines count toward the manifest even when
// other checks fail.
inline void check_case(const Case& program, const Registry& codes, std::span<Entry> manifest,
                       Report& report) {
    const Source& header_file = program.sources.front();
    const auto block_end = std::ranges::find_if_not(header_file.lines, is_header_line);
    const std::ptrdiff_t block_size = block_end - header_file.lines.begin();

    Header header;
    for (const auto [number, text] : numbered(header_file.lines) | std::views::take(block_size)) {
        parse_header_line(header_file.shown, number, text, header, report);
    }
    report_late_headers(header_file, block_size, report);

    if (header.expects.empty()) {
        report.add(header_file.shown, 1, "missing-expect", "the header has no expect: line");
    } else {
        report_repeats(header_file.shown, "expect", header.expects, report);
        check_expect(program, header.expects.front(), codes, report);
    }
    if (header.covers.empty()) {
        report.add(header_file.shown, 1, "missing-covers", "the header has no covers: line");
    } else {
        check_covers(header_file.shown, header.covers, manifest, report);
    }
    check_runs(program, header.runs, report);
    // Every problem so far is in the header file. The other files follow in byte order.
    for (const Source& source : program.sources | std::views::drop(1)) {
        report_late_headers(source, 0, report);
    }
}

[[nodiscard]] inline std::size_t check_directory(const fs::path& conformance, bool pass,
                                                 const Registry& codes, std::span<Entry> manifest,
                                                 Report& report) {
    const std::string_view prefix = pass ? "pass" : "fail";
    const fs::path dir = conformance / prefix;
    if (!fs::is_directory(dir)) {
        report.add(prefix, 1, "bad-layout", std::format("the {}/ directory is missing", prefix));
        return 0;
    }
    std::size_t count = 0;
    for (FoundEntry& entry : sorted_entries(dir, fs::directory_iterator(dir))) {
        if (const std::optional<Case> program = load_case(std::move(entry), pass, prefix, report)) {
            ++count;
            check_case(*program, codes, manifest, report);
        }
    }
    return count;
}

[[nodiscard]] inline int corpus_lint_run(const fs::path& conformance, const fs::path& registry_path,
                                         std::ostream& out) {
    if (!fs::is_directory(conformance)) {
        throw std::runtime_error(std::format("not a directory: {}", generic_utf8(conformance)));
    }
    Report report(out);
    const Registry codes = read_registry(registry_path, report);
    std::vector<Entry> manifest = read_manifest(conformance / "coverage.txt", report);
    const std::size_t pass_count = check_directory(conformance, true, codes, manifest, report);
    const std::size_t fail_count = check_directory(conformance, false, codes, manifest, report);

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

// The executable borrows argv. Tests pass views of the argument strings.
template <typename Argument>
    requires std::constructible_from<fs::path, const Argument&>
[[nodiscard]] int run_cli(std::span<const Argument> arguments, std::ostream& out,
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

}  // namespace corpus_lint
