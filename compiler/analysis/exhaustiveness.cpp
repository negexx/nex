// A row is a chain of parts, so that a row that is specialized shares what follows its first
// column: placing a row costs the same however wide it is, and so does a wildcard over a wide
// payload.
#include "analysis/exhaustiveness.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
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
};

class Search {
public:
    Search(std::vector<PatternShape> shapes, std::uint64_t limit)
        : shapes_{std::move(shapes)}, limit_{limit} {}

    [[nodiscard]] Coverage run(const std::vector<std::uint32_t>& arms);

private:
    [[nodiscard]] bool wild_from(Row row) const noexcept { return !row || parts_[*row].wild; }

    // The shape of the first column of a row; nullopt for a wildcard of a run.
    [[nodiscard]] std::optional<std::uint32_t> head(std::uint32_t row) const noexcept;
    // The row without its first column.
    [[nodiscard]] Row tail(std::uint32_t row);
    [[nodiscard]] Row payload(std::uint32_t owner, std::uint32_t at, Row next);
    [[nodiscard]] Row wildcards(std::uint32_t count, Row next);
    // Puts the matrices that the rows of a matrix are split into on the stack; false past the
    // limit.
    [[nodiscard]] bool split(const std::vector<std::uint32_t>& rows);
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

Coverage Search::run(const std::vector<std::uint32_t>& arms) {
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
    Matrix first;
    first.rows.reserve(arms.size());
    for (std::size_t owner = pattern_count; owner < shapes_.size(); ++owner) {
        const Row row = payload(static_cast<std::uint32_t>(owner), 0, std::nullopt);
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
            return Coverage::missing;
        }
        if (!split(matrix.rows)) {
            return Coverage::over_limit;
        }
    }
    return Coverage::complete;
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
bool Search::split(const std::vector<std::uint32_t>& rows) {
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
    for (Matrix& each : split_into | std::views::reverse) {
        stack_.push_back(std::move(each));
    }
    return true;
}

}  // namespace

Coverage coverage(std::vector<PatternShape> shapes, const std::vector<std::uint32_t>& arms,
                  std::uint64_t limit) {
    return Search{std::move(shapes), limit}.run(arms);
}

}  // namespace nex::analysis::detail
