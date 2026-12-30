// A row is a chain of parts, so that a row that is specialized shares what follows its first
// column: placing a row costs the same however wide it is, and so does a wildcard over a wide
// payload.
#include "analysis/exhaustiveness.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <numeric>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

namespace {

// A row of a matrix is its first part, and nothing once no column is left.
using Row = std::optional<std::uint32_t>;

// The payload patterns of a shape from one of them on, or a run of wildcards, and then what
// follows.
struct Part {
    std::optional<std::uint32_t> owner;  // the shape whose payload it is; none for wildcards
    std::uint32_t at{};                  // the position in the payload, or the wildcards left
    Row next;
    bool wild{};  // no case is named from here on
};

// The rows of a matrix are equally wide. One that names no case from here on covers all that is
// left, so it is only noted. The rows of a covered matrix are never read, so it takes no more.
struct Matrix {
    std::vector<std::uint32_t> rows;
    bool covered{};
    std::optional<std::uint32_t> from{};  // the decision that leads to it; none for the first
};

// How a matrix was split off: the case that its first columns are the payload of, or that no row
// names, and the decision before. The first of these columns is the column that was split.
struct Decision {
    std::optional<std::uint32_t> parent;
    std::optional<std::uint32_t> constructor;  // none for any value
    std::uint32_t arity{};                     // the columns that the case added
};

// The rows of a matrix in the order of their arms, each with its arm. None follows one that covers
// all that is left.
struct Ranked {
    std::vector<std::pair<Row, std::uint32_t>> rows;  // the row and its arm
    std::uint32_t arity{};                            // the columns that its case adds
    bool covered{};
};

class Search {
public:
    Search(std::vector<PatternShape> shapes, std::uint64_t limit)
        : shapes_{std::move(shapes)}, limit_{limit} {}

    [[nodiscard]] Covered run(const std::vector<std::uint32_t>& arms);
    [[nodiscard]] std::optional<std::vector<bool>> reach(const std::vector<std::uint32_t>& arms);

private:
    // The row of each arm: one column, which holds its pattern.
    [[nodiscard]] std::vector<Row> arm_rows(const std::vector<std::uint32_t>& arms);
    // As split, for matrices whose rows keep their arms: every case that is named has a matrix, and
    // a row with a wildcard goes to each, in its place.
    [[nodiscard]] bool split_ranked(const Ranked& matrix, std::vector<Ranked>& stack);

    [[nodiscard]] bool place(Ranked& into, Row row, std::uint32_t arm) {
        if (into.covered) {
            return true;
        }
        into.rows.emplace_back(row, arm);
        into.covered = wild_from(row);
        return ++units_ <= limit_;
    }

    [[nodiscard]] bool wild_from(Row row) const noexcept { return !row || parts_[*row].wild; }

    // The shape of the first column of a row; nullopt for a wildcard of a run.
    [[nodiscard]] std::optional<std::uint32_t> head(std::uint32_t row) const noexcept;
    // The row without its first column.
    [[nodiscard]] Row tail(std::uint32_t row);
    [[nodiscard]] Row payload(std::uint32_t owner, std::uint32_t at, Row next);
    [[nodiscard]] Row wildcards(std::uint32_t count, Row next);
    // Puts the matrices that a matrix is split into on the stack; false past the limit.
    [[nodiscard]] bool split(const Matrix& matrix);
    // The first case of the enum of the first column that no row names; nullopt where no row names
    // one.
    [[nodiscard]] std::optional<std::uint32_t>
    unnamed_case(const std::vector<std::uint32_t>& rows) const;
    // A value for a matrix with no row: any value in each of its columns, taken back through the
    // decisions that lead to it.
    [[nodiscard]] std::vector<Witness> witness(std::optional<std::uint32_t> from) const;
    // The payload values of each case of the enum of the first column, where there is a row for
    // every case; else empty.
    [[nodiscard]] std::vector<std::optional<std::uint32_t>>
    arities(const std::vector<std::uint32_t>& rows) const;
    // Puts what follows a wildcard of the first column in every matrix; false past the limit.
    // open: the places of the matrices that were not covered at the last wildcard.
    [[nodiscard]] bool place_wildcard(std::vector<Matrix>& into, std::vector<std::size_t>& open,
                                      const std::vector<std::optional<std::uint32_t>>& arity,
                                      Row rest);

    static void add(Matrix& into, Row row, bool wild) {
        if (row && !wild) {
            into.rows.push_back(*row);
        } else {
            into.covered = true;
        }
    }

    // Puts the row in the matrix, which is one unit of work unless the matrix is covered; false
    // past the limit.
    [[nodiscard]] bool place(Matrix& into, Row row) {
        if (into.covered) {
            return true;
        }
        add(into, row, wild_from(row));
        return ++units_ <= limit_;
    }

    std::vector<PatternShape> shapes_;
    std::vector<std::uint32_t> wild_at_;  // by shape: its payload from here on names no case
    std::vector<Part> parts_;
    std::vector<Matrix> stack_;
    std::vector<Decision> decisions_;
    std::uint64_t limit_;
    std::uint64_t units_{};
};

std::optional<std::uint32_t> Search::head(std::uint32_t row) const noexcept {
    const Part& part = parts_[row];
    if (!part.owner) {
        return std::nullopt;
    }
    return shapes_[*part.owner].payload[part.at];
}

Row Search::tail(std::uint32_t row) {
    const Part part = parts_[row];  // a copy: a new part moves the storage
    return part.owner ? payload(*part.owner, part.at + 1, part.next)
                      : wildcards(part.at - 1, part.next);
}

Row Search::payload(std::uint32_t owner, std::uint32_t at, Row next) {
    if (at == shapes_[owner].payload.size()) {
        return next;
    }
    const bool wild = at >= wild_at_[owner] && wild_from(next);
    parts_.push_back(Part{.owner = owner, .at = at, .next = next, .wild = wild});
    return static_cast<std::uint32_t>(parts_.size() - 1);
}

Row Search::wildcards(std::uint32_t count, Row next) {
    if (count == 0) {
        return next;
    }
    parts_.push_back(
        Part{.owner = std::nullopt, .at = count, .next = next, .wild = wild_from(next)});
    return static_cast<std::uint32_t>(parts_.size() - 1);
}

std::vector<Row> Search::arm_rows(const std::vector<std::uint32_t>& arms) {
    // Each arm is the one payload pattern of a shape of its own, and so a row of one column.
    const auto pattern_count = shapes_.size();
    for (const std::uint32_t arm : arms) {
        shapes_.push_back(
            PatternShape{.constructor = std::nullopt, .constructors = 0, .payload = {arm}});
    }
    wild_at_.reserve(shapes_.size());
    for (const PatternShape& shape : shapes_) {
        const auto named =
            std::ranges::find_if(shape.payload | std::views::reverse, [this](std::uint32_t part) {
                return shapes_[part].constructor.has_value();
            });
        wild_at_.push_back(static_cast<std::uint32_t>(named.base() - shape.payload.begin()));
    }
    std::vector<Row> rows;
    rows.reserve(arms.size());
    for (std::size_t owner = pattern_count; owner < shapes_.size(); ++owner) {
        rows.push_back(payload(static_cast<std::uint32_t>(owner), 0, std::nullopt));
    }
    return rows;
}

Covered Search::run(const std::vector<std::uint32_t>& arms) {
    Matrix first;
    first.rows.reserve(arms.size());
    for (const Row row : arm_rows(arms)) {
        add(first, row, wild_from(row));
    }

    stack_.push_back(std::move(first));
    while (!stack_.empty()) {
        const Matrix matrix = std::move(stack_.back());
        stack_.pop_back();
        if (matrix.covered) {
            continue;
        }
        if (matrix.rows.empty()) {
            return {.coverage = Coverage::missing, .missing = witness(matrix.from)};
        }
        if (!split(matrix)) {
            return {.coverage = Coverage::over_limit, .missing = {}};
        }
    }
    return {.coverage = Coverage::complete, .missing = {}};
}

std::optional<std::uint32_t> Search::unnamed_case(const std::vector<std::uint32_t>& rows) const {
    std::vector<std::uint32_t> named;
    std::uint32_t total = 0;
    for (const std::uint32_t row : rows) {
        const std::optional<std::uint32_t> shape = head(row);
        if (!shape) {
            continue;
        }
        if (const std::optional<std::uint32_t> constructor = shapes_[*shape].constructor) {
            named.push_back(*constructor);
            total = shapes_[*shape].constructors;
        }
    }
    std::ranges::sort(named);
    std::uint32_t first = 0;
    for (const std::uint32_t constructor : named) {
        if (constructor > first) {
            break;
        }
        first = constructor + 1;
    }
    return first < total ? std::optional{first} : std::nullopt;
}

std::vector<Witness> Search::witness(std::optional<std::uint32_t> from) const {
    std::vector<Witness> nodes;
    std::vector<std::uint32_t> columns;  // the first column last
    const auto add = [&nodes](Witness node) {
        nodes.push_back(std::move(node));
        return static_cast<std::uint32_t>(nodes.size() - 1);
    };
    while (from) {
        const Decision& made = decisions_[*from];
        Witness node{.constructor = made.constructor, .payload = {}};
        node.payload.reserve(made.arity);
        for (std::uint32_t at = 0; at < made.arity; ++at) {
            if (columns.empty()) {
                node.payload.push_back(add(Witness{}));
            } else {
                node.payload.push_back(columns.back());
                columns.pop_back();
            }
        }
        columns.push_back(add(std::move(node)));
        from = made.parent;
    }
    if (nodes.empty()) {
        nodes.emplace_back();
    }
    return nodes;
}

// The first row of a matrix is reached where it names no case from there on, and where it is alone.
// Else the matrix is split, and every value goes to one of the parts.
std::optional<std::vector<bool>> Search::reach(const std::vector<std::uint32_t>& arms) {
    std::vector<bool> reached(arms.size(), false);
    Ranked first;
    std::uint32_t arm = 0;
    for (const Row row : arm_rows(arms)) {
        if (!first.covered) {
            first.rows.emplace_back(row, arm);
            first.covered = wild_from(row);
        }
        ++arm;
    }
    std::vector<Ranked> stack;
    stack.push_back(std::move(first));
    while (!stack.empty()) {
        const Ranked matrix = std::move(stack.back());
        stack.pop_back();
        if (matrix.rows.empty()) {
            continue;  // no arm takes these values
        }
        const auto [row, taken] = matrix.rows.front();
        if (matrix.rows.size() == 1 || wild_from(row)) {
            reached[taken] = true;
        } else if (!split_ranked(matrix, stack)) {
            return std::nullopt;
        }
    }
    return reached;
}

bool Search::split_ranked(const Ranked& matrix, std::vector<Ranked>& stack) {
    // The first row has a column, and the rows are equally wide, so each has a first column.
    const auto case_of = [this](Row row) -> std::optional<std::uint32_t> {
        const std::optional<std::uint32_t> shape = head(row.value_or(0));
        return shape && shapes_[*shape].constructor ? shape : std::nullopt;
    };
    std::map<std::uint32_t, std::size_t> places;  // of each case that is named, by its position
    std::vector<Ranked> split_into;
    std::uint32_t total = 0;
    for (const auto& [row, arm] : matrix.rows) {
        const std::optional<std::uint32_t> shape = case_of(row);
        if (!shape) {
            continue;
        }
        const PatternShape& named = shapes_[*shape];
        total = named.constructors;
        if (places.try_emplace(named.constructor.value_or(0), split_into.size()).second) {
            split_into.push_back(Ranked{.rows = {},
                                        .arity = static_cast<std::uint32_t>(named.payload.size()),
                                        .covered = false});
        }
    }
    // A case that no row names takes the rows with a wildcard alone.
    std::optional<std::size_t> others;
    if (total == 0 || places.size() < total) {
        others = split_into.size();
        split_into.emplace_back();
    }
    std::vector<std::size_t> open(places.size());
    std::ranges::iota(open, std::size_t{0});
    for (const auto& [row, arm] : matrix.rows) {
        const std::optional<std::uint32_t> shape = case_of(row);
        const Row rest = tail(row.value_or(0));
        if (shape) {
            Ranked& into = split_into[places.at(shapes_[*shape].constructor.value_or(0))];
            if (!into.covered && !place(into, payload(*shape, 0, rest), arm)) {
                return false;
            }
            continue;
        }
        if (others && !place(split_into[*others], rest, arm)) {
            return false;
        }
        // A matrix that is covered is taken out once, so that no later row looks at it.
        std::erase_if(open, [&split_into](std::size_t at) { return split_into[at].covered; });
        for (const std::size_t at : open) {
            if (!place(split_into[at], wildcards(split_into[at].arity, rest), arm)) {
                return false;
            }
        }
    }
    std::ranges::move(split_into, std::back_inserter(stack));
    return true;
}

std::vector<std::optional<std::uint32_t>>
Search::arities(const std::vector<std::uint32_t>& rows) const {
    std::uint32_t total = 0;
    std::size_t naming = 0;
    for (const std::uint32_t row : rows) {
        const std::optional<std::uint32_t> shape = head(row);
        if (shape && shapes_[*shape].constructor) {
            total = shapes_[*shape].constructors;
            ++naming;
        }
    }
    if (total == 0 || naming < total) {
        return {};
    }
    std::vector<std::optional<std::uint32_t>> arity(total);
    std::uint32_t named = 0;
    for (const std::uint32_t row : rows) {
        const std::optional<std::uint32_t> shape = head(row);
        const std::optional<std::uint32_t> constructor =
            shape ? shapes_[*shape].constructor : std::nullopt;
        if (!shape || !constructor) {
            continue;
        }
        std::optional<std::uint32_t>& values = arity[*constructor];
        if (!values) {
            values = static_cast<std::uint32_t>(shapes_[*shape].payload.size());
            ++named;
        }
    }
    if (named != total) {
        arity.clear();
    }
    return arity;
}

bool Search::place_wildcard(std::vector<Matrix>& into, std::vector<std::size_t>& open,
                            const std::vector<std::optional<std::uint32_t>>& arity, Row rest) {
    if (arity.empty()) {
        return place(into.front(), rest);
    }
    // A matrix that is covered is taken out once, so that no later row looks at it.
    std::erase_if(open, [&into](std::size_t at) { return into[at].covered; });
    for (const std::size_t at : open) {
        if (!place(into[at], wildcards(arity[at].value_or(0), rest))) {
            return false;
        }
    }
    return true;
}

// Where every case of the enum of the first column is named, there is one matrix for each case.
// Else a case is missing, and only the rows with a wildcard there can cover it. The rows that name
// a case go first: they alone can cover a matrix, which then takes no wildcard, whatever the order
// of the arms.
bool Search::split(const Matrix& matrix) {
    const std::vector<std::uint32_t>& rows = matrix.rows;
    const std::vector<std::optional<std::uint32_t>> arity = arities(rows);
    std::vector<Matrix> split_into(arity.empty() ? 1 : arity.size());
    std::vector<std::uint32_t> unnamed;
    for (const std::uint32_t row : rows) {
        const std::optional<std::uint32_t> shape = head(row);
        const std::optional<std::uint32_t> constructor =
            shape ? shapes_[*shape].constructor : std::nullopt;
        if (!shape || !constructor) {
            unnamed.push_back(row);
        } else if (!arity.empty() &&
                   !place(split_into[*constructor], payload(*shape, 0, tail(row)))) {
            return false;
        }
    }
    std::vector<std::size_t> open(split_into.size());
    std::ranges::iota(open, std::size_t{0});
    for (const std::uint32_t row : unnamed) {
        if (!place_wildcard(split_into, open, arity, tail(row))) {
            return false;
        }
    }
    for (std::size_t at = split_into.size(); at-- > 0;) {
        Matrix& each = split_into[at];
        if (!each.covered) {
            const auto position = static_cast<std::uint32_t>(at);
            each.from = static_cast<std::uint32_t>(decisions_.size());
            decisions_.push_back(
                arity.empty()
                    ? Decision{.parent = matrix.from, .constructor = unnamed_case(rows), .arity = 0}
                    : Decision{.parent = matrix.from,
                               .constructor = position,
                               .arity = arity[at].value_or(0)});
        }
        stack_.push_back(std::move(each));
    }
    return true;
}

}  // namespace

Covered coverage(std::vector<PatternShape> shapes, const std::vector<std::uint32_t>& arms,
                 std::uint64_t limit) {
    return Search{std::move(shapes), limit}.run(arms);
}

std::optional<std::vector<bool>> reached_arms(std::vector<PatternShape> shapes,
                                              const std::vector<std::uint32_t>& arms,
                                              std::uint64_t limit) {
    return Search{std::move(shapes), limit}.reach(arms);
}

}  // namespace nex::analysis::detail
