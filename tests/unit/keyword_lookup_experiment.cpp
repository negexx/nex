// The keyword lookup experiment of slice 3, step 14b (architecture review, item 21). The lexer
// classifies every name with a linear search of its word table (classify_word in
// detail/lexer_words.hpp: `_`, then std::ranges::find over 39 entries). This program compares that
// lookup with buckets by length, generated at compile time from the same table: a name of a length
// that no word has is an ident at once, and any other is compared with the few words of its length.
//
// The experiment does not change the lexer. It has a copy of the table (the one in lexer_words.hpp
// is the lexer's own). What is checked:
//   - every copied word and every near miss of it gets the same kind from the current lookup, from
//     the buckets and from the real lexer. A near miss is a word with one character changed, one
//     appended, one removed, and every prefix and every suffix;
//   - every keyword kind of TokenKind belongs to some word of the copy;
//   - with --check, the words of the copy are exactly the `word("...")` entries in the source of
//     lexer_words.hpp, so a word added to that table and not here is reported.
// Not proven: that the lexer classifies no name outside that table, for example by a new
// comparison in classify_word that returns a kind that a copied word already has.
//
// Then the throughput on four texts, as megabytes of text a second over one scan that splits names
// exactly as the lexer does: identifiers, keywords, near misses of keywords and the names of
// generated valid programs. A floor that classifies nothing (every name an ident) is timed too, so
// that the cost of the classification is what a lookup adds to the floor. Each figure is the
// median of the repetitions; the three lookups run in turn in each repetition, so that a change of
// the machine's load falls on all of them.
//
// The throughput run is not a test. CTest runs --check, which times nothing. Exit status 0 when
// every check passes (and the lookups give the same sums), 1 when one fails, 2 for a usage error.
//
//   nex_keyword_lookup_experiment [megabytes [repetitions]]
//   nex_keyword_lookup_experiment --check <path of lexer_words.hpp>
#include "file_text.hpp"
#include "frontend/lexer.hpp"
#include "frontend/token.hpp"
#include "measure_core.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <print>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using nex::TokenKind;

struct Word {
    std::string_view spelling;
    TokenKind kind;
};

[[nodiscard]] constexpr Word word(std::string_view spelling, TokenKind kind) noexcept {
    return Word{.spelling = spelling, .kind = kind};
}

// A copy of kWords of lexer_words.hpp, in the same order.
constexpr std::array kWords{
    word("as", TokenKind::kw_as),
    word("catch", TokenKind::kw_catch),
    word("comptime", TokenKind::kw_comptime),
    word("const", TokenKind::kw_const),
    word("else", TokenKind::kw_else),
    word("enum", TokenKind::kw_enum),
    word("false", TokenKind::kw_false),
    word("fn", TokenKind::kw_fn),
    word("for", TokenKind::kw_for),
    word("from", TokenKind::kw_from),
    word("if", TokenKind::kw_if),
    word("impl", TokenKind::kw_impl),
    word("import", TokenKind::kw_import),
    word("in", TokenKind::kw_in),
    word("interface", TokenKind::kw_interface),
    word("let", TokenKind::kw_let),
    word("match", TokenKind::kw_match),
    word("pub", TokenKind::kw_pub),
    word("return", TokenKind::kw_return),
    word("self", TokenKind::kw_self),
    word("static", TokenKind::kw_static),
    word("struct", TokenKind::kw_struct),
    word("throw", TokenKind::kw_throw),
    word("throws", TokenKind::kw_throws),
    word("true", TokenKind::kw_true),
    word("type", TokenKind::kw_type),
    word("var", TokenKind::kw_var),
    word("alignof", TokenKind::reserved_word),
    word("async", TokenKind::reserved_word),
    word("await", TokenKind::reserved_word),
    word("dyn", TokenKind::reserved_word),
    word("init", TokenKind::reserved_word),
    word("meta", TokenKind::reserved_word),
    word("nameof", TokenKind::reserved_word),
    word("offsetof", TokenKind::reserved_word),
    word("sizeof", TokenKind::reserved_word),
    word("typeof", TokenKind::reserved_word),
    word("unsafe", TokenKind::reserved_word),
    word("where", TokenKind::reserved_word),
};

// The lookup of lexer_words.hpp, as it is.
[[nodiscard]] constexpr TokenKind current_kind(std::string_view name) noexcept {
    if (name == "_") {
        return TokenKind::underscore;
    }
    const auto found = std::ranges::find(kWords, name, &Word::spelling);
    return found == kWords.end() ? TokenKind::ident : found->kind;
}

// ----- The buckets, generated from the table -----

// The table and the wildcard, which the lookup above handles before the table.
constexpr std::array kBucketWords = [] {
    std::array<Word, kWords.size() + 1> all{};
    std::ranges::copy(kWords, all.begin());
    all.back() = word("_", TokenKind::underscore);
    return all;
}();

[[nodiscard]] consteval std::size_t longest_word() {
    std::size_t longest = 0;
    for (const Word& entry : kBucketWords) {
        longest = std::max(longest, entry.spelling.size());
    }
    return longest;
}

constexpr std::size_t kLongest = longest_word();

[[nodiscard]] consteval std::size_t most_words_of_one_length() {
    std::array<std::size_t, kLongest + 1> counts{};
    for (const Word& entry : kBucketWords) {
        ++counts.at(entry.spelling.size());
    }
    return std::ranges::max(counts);
}

constexpr std::size_t kMostPerLength = most_words_of_one_length();

struct Bucket {
    std::array<Word, kMostPerLength> words{};
    std::size_t count = 0;
};

constexpr std::array<Bucket, kLongest + 1> kBuckets = [] {
    std::array<Bucket, kLongest + 1> buckets{};
    for (const Word& entry : kBucketWords) {
        Bucket& bucket = buckets.at(entry.spelling.size());
        bucket.words.at(bucket.count++) = entry;
    }
    return buckets;
}();

[[nodiscard]] constexpr TokenKind bucket_kind(std::string_view name) noexcept {
    if (name.size() > kLongest) {
        return TokenKind::ident;
    }
    // A span, whose operator[] throws nothing; the size is checked above.
    const std::span<const Bucket> buckets{kBuckets};
    const Bucket& bucket = buckets[name.size()];
    for (const Word& entry : std::span{bucket.words}.first(bucket.count)) {
        if (entry.spelling == name) {
            return entry.kind;
        }
    }
    return TokenKind::ident;
}

[[nodiscard]] constexpr TokenKind floor_kind(std::string_view /*name*/) noexcept {
    return TokenKind::ident;
}

// Each lookup as a closure type of its own, so that scan_names is instantiated once for each and
// calls it directly: through function pointers of one type the three would share one instantiation.
constexpr auto kFloorLookup = [](std::string_view name) noexcept { return floor_kind(name); };
constexpr auto kCurrentLookup = [](std::string_view name) noexcept { return current_kind(name); };
constexpr auto kBucketLookup = [](std::string_view name) noexcept { return bucket_kind(name); };

// ----- Correctness -----

[[nodiscard]] constexpr bool starts_with_digit(std::string_view name) noexcept {
    return !name.empty() && name.front() >= '0' && name.front() <= '9';
}

// The words, and every near miss of every word: one character changed (to each of a, b, z, _, A and
// 0), one appended (the same six), one removed, every prefix and every suffix. A name that starts
// with a digit is left out: it is a number to the lexer, not a name.
[[nodiscard]] std::vector<std::string> names_to_check() {
    constexpr std::string_view kChars = "abz_A0";
    std::vector<std::string> names;
    for (const Word& entry : kWords) {
        const std::string spelling{entry.spelling};
        names.push_back(spelling);
        for (std::size_t at = 0; at < spelling.size(); ++at) {
            for (const char replacement : kChars) {
                std::string changed = spelling;
                changed[at] = replacement;
                names.push_back(std::move(changed));
            }
            std::string removed = spelling;
            removed.erase(at, 1);
            names.push_back(std::move(removed));
            names.push_back(spelling.substr(0, at));
            names.push_back(spelling.substr(at));
        }
        for (const char appended : kChars) {
            names.push_back(spelling + appended);
        }
    }
    names.emplace_back("_");
    names.emplace_back("__");
    std::erase_if(names,
                  [](std::string_view name) { return name.empty() || starts_with_digit(name); });
    return names;
}

struct Verdict {
    std::size_t names = 0;
    std::size_t keywords = 0;
    std::size_t disagreements = 0;
};

// The kinds that the real lexer gives to the names, one per name: the names joined with spaces.
[[nodiscard]] std::vector<TokenKind> lexer_kinds(std::span<const std::string> names) {
    std::string text;
    for (const std::string& name : names) {
        text += name;
        text += ' ';
    }
    nex::SourceMap map;
    const std::expected<nex::FileId, nex::SourceError> file = map.add("names.nex", std::move(text));
    std::vector<TokenKind> kinds;
    if (!file) {
        return kinds;
    }
    const std::expected<nex::LexResult, nex::SourceError> lexed = nex::lex(map, *file);
    if (lexed) {
        for (const nex::Token& token : lexed->tokens) {
            kinds.push_back(token.kind);
        }
    }
    return kinds;
}

[[nodiscard]] Verdict check_agreement() {
    const std::vector<std::string> names = names_to_check();
    const std::vector<TokenKind> real = lexer_kinds(names);
    Verdict verdict{.names = names.size()};
    // One token per name, then the end of file.
    if (real.size() != names.size() + 1) {
        std::println(stderr, "the lexer made {} tokens for {} names", real.size(), names.size());
        verdict.disagreements = names.size();
        return verdict;
    }
    for (std::size_t index = 0; index < names.size(); ++index) {
        const TokenKind current = current_kind(names[index]);
        const TokenKind buckets = bucket_kind(names[index]);
        verdict.keywords += current == TokenKind::ident ? 0 : 1;
        if (current != buckets || current != real[index]) {
            ++verdict.disagreements;
            std::println(stderr, "disagreement on `{}`: current {} buckets {} lexer {}",
                         names[index], std::to_underlying(current), std::to_underlying(buckets),
                         std::to_underlying(real[index]));
        }
    }
    return verdict;
}

// ----- The words of the lexer's source -----

[[nodiscard]] constexpr bool is_digit(char character) noexcept {
    return character >= '0' && character <= '9';
}

[[nodiscard]] constexpr bool is_name_start(char character) noexcept {
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
           character == '_';
}

[[nodiscard]] constexpr bool is_name_part(char character) noexcept {
    return is_name_start(character) || is_digit(character);
}

// The keyword kinds (the first of TokenKind, up to the punctuation) that no word of the copy has.
[[nodiscard]] std::size_t uncovered_keyword_kinds() {
    std::size_t uncovered = 0;
    for (int value = 0; value < std::to_underlying(TokenKind::l_paren); ++value) {
        if (!std::ranges::contains(kWords, static_cast<TokenKind>(value), &Word::kind)) {
            ++uncovered;
            std::println(stderr, "no word of the copy has the keyword kind {}", value);
        }
    }
    return uncovered;
}

// The spellings of the `word("...")` entries in a source text.
[[nodiscard]] std::vector<std::string_view> words_of_source(std::string_view source) {
    constexpr std::string_view kEntry = "word(\"";
    std::vector<std::string_view> words;
    for (std::size_t at = source.find(kEntry); at != std::string_view::npos;
         at = source.find(kEntry, at + 1)) {
        const std::size_t begin = at + kEntry.size();
        const std::size_t end = source.find('"', begin);
        const bool part_of_a_longer_name = at > 0 && is_name_part(source[at - 1]);
        if (!part_of_a_longer_name && end != std::string_view::npos) {
            words.push_back(source.substr(begin, end - begin));
        }
    }
    return words;
}

// Whether the words of the copy are those of the table in the source of lexer_words.hpp. Each word
// that one of the two lacks is reported.
[[nodiscard]] bool same_table(std::string_view source) {
    const std::vector<std::string_view> words = words_of_source(source);
    bool same = true;
    for (const std::string_view spelling : words) {
        if (!std::ranges::contains(kWords, spelling, &Word::spelling)) {
            std::println(stderr, "lexer_words.hpp has a word that the copy lacks: {}", spelling);
            same = false;
        }
    }
    for (const Word& entry : kWords) {
        if (!std::ranges::contains(words, entry.spelling)) {
            std::println(stderr, "the copy has a word that lexer_words.hpp lacks: {}",
                         entry.spelling);
            same = false;
        }
    }
    return same;
}

// The agreement of the lookups and the lexer on the copied words and their near misses, and the
// coverage of the keyword kinds.
[[nodiscard]] bool check_copy() {
    const Verdict verdict = check_agreement();
    std::println("correctness: {} names ({} of them words), {} disagreements; buckets: {} lengths, "
                 "at most {} words of one length",
                 verdict.names, verdict.keywords, verdict.disagreements, kBuckets.size(),
                 kMostPerLength);
    const std::size_t uncovered = uncovered_keyword_kinds();
    return verdict.disagreements == 0 && uncovered == 0;
}

// The --check mode: the checks of the copy and the comparison of its words with lexer_words.hpp.
[[nodiscard]] int run_check(const std::filesystem::path& lexer_source) {
    const std::optional<std::string> source = nex_test::read_file_text(lexer_source);
    if (!source) {
        std::println(stderr, "cannot read {}", lexer_source.string());
        return 1;
    }
    const bool copy_agrees = check_copy();
    const bool table_is_the_same = same_table(*source);
    return copy_agrees && table_is_the_same ? 0 : 1;
}

// ----- Throughput -----

// Splits the names of the text as the lexer's scan_word does (a name starts at a letter or `_` and
// runs over letters, digits and `_`; a digit or anything else is skipped) and adds the kind of each
// to a sum, which is what keeps the compiler from dropping the lookup.
template <typename Classify>
[[nodiscard]] std::uint64_t scan_names(std::string_view text, Classify classify) {
    std::uint64_t sum = 0;
    std::size_t at = 0;
    while (at < text.size()) {
        const char character = text[at];
        if (is_name_start(character)) {
            std::size_t end = at + 1;
            while (end < text.size() && is_name_part(text[end])) {
                ++end;
            }
            sum += static_cast<std::uint64_t>(classify(text.substr(at, end - at)));
            at = end;
        } else {
            ++at;
        }
    }
    return sum;
}

// Names of random lowercase letters, 2 to 9 long (the lengths that have words), a space after each.
[[nodiscard]] std::string identifier_text(std::size_t bytes) {
    std::seed_seq seed{1, 2, 3};
    std::mt19937_64 random{seed};
    std::string text;
    text.reserve(bytes + 16);
    while (text.size() < bytes) {
        const std::size_t length = 2 + (random() % 8);
        for (std::size_t index = 0; index < length; ++index) {
            text += static_cast<char>('a' + (random() % 26));
        }
        text += ' ';
    }
    return text;
}

// The words of the table in turn, a space after each.
[[nodiscard]] std::string keyword_text(std::size_t bytes) {
    std::string text;
    text.reserve(bytes + 16);
    for (std::size_t index = 0; text.size() < bytes; ++index) {
        text += kWords.at(index % kWords.size()).spelling;
        text += ' ';
    }
    return text;
}

// A word with its last character changed to `z` (or to `a` when it ends in z): the same length as a
// word, and the same start, so a lookup compares to the end of it.
[[nodiscard]] std::string near_miss_text(std::size_t bytes) {
    std::string text;
    text.reserve(bytes + 16);
    for (std::size_t index = 0; text.size() < bytes; ++index) {
        std::string name{kWords.at(index % kWords.size()).spelling};
        name.back() = name.ends_with('z') ? 'a' : 'z';
        text += name;
        text += ' ';
    }
    return text;
}

// A generated valid program, as the harness makes it: the names and keywords of real code, and the
// punctuation, numbers and strings between them.
[[nodiscard]] std::string program_text(std::size_t bytes) {
    return nex_test::valid_programs_of_size(bytes);
}

struct Timed {
    nex_test::Spread floor;
    nex_test::Spread current;
    nex_test::Spread buckets;
    // The median of the per-repetition ratios of the throughputs, buckets / current, which pairs
    // each repetition's figures, so that a slow repetition cancels.
    double paired_speedup = 0;
};

// `checksum` is an accumulator: each sum is added to it, which the contract's Values row allows.
template <typename Classify>
[[nodiscard]] double megabytes_per_second(std::string_view text, Classify classify,
                                          std::uint64_t& checksum) {
    const nex_test::Clock::time_point start = nex_test::Clock::now();
    const std::uint64_t sum = scan_names(text, classify);
    // The sum is written to a volatile before the clock stops: a compiler may otherwise move a pure
    // scan past the second reading of the clock (g++ did, and timed the floor at zero).
    const volatile std::uint64_t observed = sum;
    static_cast<void>(observed);
    const nex_test::Clock::time_point stop = nex_test::Clock::now();
    checksum += sum;
    const double seconds = nex_test::milliseconds_between(start, stop) / 1000.0;
    return static_cast<double>(text.size()) / (1024.0 * 1024.0) / seconds;
}

// `checksums` is an accumulator, as in megabytes_per_second: each lookup adds its sums to it.
[[nodiscard]] Timed time_text(std::string_view text, std::size_t repetitions,
                              std::array<std::uint64_t, 3>& checksums) {
    std::vector<double> floor;
    std::vector<double> current;
    std::vector<double> buckets;
    std::vector<double> ratios;
    for (std::size_t repetition = 0; repetition < repetitions; ++repetition) {
        // The order rotates, so that none of the three is always first.
        for (std::size_t turn = 0; turn < 3; ++turn) {
            switch ((repetition + turn) % 3) {
                case 0:
                    floor.push_back(megabytes_per_second(text, kFloorLookup, checksums[0]));
                    break;
                case 1:
                    current.push_back(megabytes_per_second(text, kCurrentLookup, checksums[1]));
                    break;
                default:
                    buckets.push_back(megabytes_per_second(text, kBucketLookup, checksums[2]));
                    break;
            }
        }
    }
    for (const auto [slow, fast] : std::views::zip(current, buckets)) {
        ratios.push_back(fast / slow);
    }
    return Timed{.floor = nex_test::spread_of(std::move(floor)),
                 .current = nex_test::spread_of(std::move(current)),
                 .buckets = nex_test::spread_of(std::move(buckets)),
                 .paired_speedup = nex_test::spread_of(std::move(ratios)).median};
}

[[nodiscard]] std::string series_line(std::string_view label, const nex_test::Spread& spread) {
    return std::format("  {:<8} {:>9.1f} MB/s  [{:.1f} .. {:.1f}]  spread {:.1f}%", label,
                       spread.median, spread.min, spread.max, nex_test::spread_percent(spread));
}

// Whether the two lookups gave the same sum on this text.
[[nodiscard]] bool report(std::string_view label, std::string_view text, std::size_t repetitions) {
    std::array<std::uint64_t, 3> checksums{};
    const Timed timed = time_text(text, repetitions, checksums);
    std::println("{}: {} bytes", label, text.size());
    std::println("{}", series_line("floor", timed.floor));
    std::println("{}", series_line("current", timed.current));
    std::println("{}", series_line("buckets", timed.buckets));
    std::println("  buckets over current: {:.3f}x (paired median of {} repetitions)",
                 timed.paired_speedup, repetitions);
    // What each lookup adds to the floor, in nanoseconds a byte, and the share the buckets save.
    const auto cost = [&](const nex_test::Spread& spread) {
        return (1e9 / (spread.median * 1024.0 * 1024.0)) -
               (1e9 / (timed.floor.median * 1024.0 * 1024.0));
    };
    std::println(
        "  classification cost over the floor: current {:.3f} ns/byte, buckets {:.3f} ns/byte",
        cost(timed.current), cost(timed.buckets));
    // The floor sums idents only, so it differs; the two lookups must give the same sum.
    return checksums[1] == checksums[2];
}

}  // namespace

int main(int argc, char** argv) {
    const std::span<char*> raw{argv, static_cast<std::size_t>(argc)};
    if (raw.size() == 3 && std::string_view{raw[1]} == "--check") {
        return run_check(raw[2]);
    }
    const std::optional<std::size_t> megabytes =
        raw.size() > 1 ? nex_test::count_of(raw[1], 1) : std::optional<std::size_t>{std::size_t{8}};
    const std::optional<std::size_t> repetitions =
        raw.size() > 2 ? nex_test::count_of(raw[2], 1) : std::optional<std::size_t>{std::size_t{7}};
    if (raw.size() > 3 || !megabytes || !repetitions) {
        std::println(stderr,
                     "usage: nex_keyword_lookup_experiment [megabytes [repetitions]]\n"
                     "       nex_keyword_lookup_experiment --check <path of lexer_words.hpp>");
        return 2;
    }
    if (!check_copy()) {
        return 1;
    }
    const std::size_t bytes = *megabytes * 1024 * 1024;
    // Each report runs before the sums are combined, so that every text is timed.
    const bool identifiers = report("identifiers", identifier_text(bytes), *repetitions);
    const bool keywords = report("keywords", keyword_text(bytes), *repetitions);
    const bool near_misses = report("near-misses", near_miss_text(bytes), *repetitions);
    const bool program = report("program", program_text(bytes), *repetitions);
    const bool same_sums = identifiers && keywords && near_misses && program;
    std::println("the two lookups gave the same sum on every text: {}", same_sums ? "yes" : "NO");
    return same_sums ? 0 : 1;
}
