// The types of the bindings of a module, by the site that makes each one. Part of analysis.hpp,
// which most files include.
#pragma once

#include "analysis/flat_map.hpp"
#include "frontend/syntax.hpp"
#include "support/compact_optional.hpp"

#include <algorithm>
#include <compare>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis {

// An index into a TypeTable.
struct TypeRef {
    std::uint32_t index{};

    friend auto operator<=>(const TypeRef&, const TypeRef&) = default;
};

struct ParameterSite {
    FnId fn;
    std::uint32_t index{};

    friend auto operator<=>(const ParameterSite&, const ParameterSite&) = default;
};

// A let, var, const or for statement; a pattern that binds; a catch that names the error; a
// parameter.
using BindingSite = std::variant<StmtId, PatternId, ExprId, ParameterSite>;

// Dense by statement and by pattern, one run for the parameters of each function, and a hash map
// for the catches, which are few. The order of the hashes never reaches entries. A module where no
// statement binds has no array for them, and the same goes for patterns.
class BindingTable {
public:
    // The nodes of a module that can have a binding, but for the catches.
    struct Sizes {
        std::uint32_t statements{};
        std::uint32_t patterns{};
        std::uint32_t functions{};
    };

    BindingTable() = default;

    explicit BindingTable(const Sizes& sizes) : sizes_{sizes}, parameters_(sizes.functions) {}

    // Throws std::out_of_range where the site has none.
    [[nodiscard]] TypeRef at(const BindingSite& site) const {
        const std::optional<TypeRef> found = find(site);
        if (!found) {
            throw std::out_of_range{"no binding at the site"};
        }
        return *found;
    }

    [[nodiscard]] std::optional<TypeRef> find(const BindingSite& site) const {
        return std::visit([this](const auto& id) { return held(id); }, site);
    }

    // Each gives the site its type, in place of one that it had, and throws std::out_of_range for
    // a statement, a pattern or a function that the module does not have.
    void set(StmtId stmt, TypeRef type) { put(statements_, sizes_.statements, stmt.index, type); }

    void set(PatternId pattern, TypeRef type) {
        put(patterns_, sizes_.patterns, pattern.index, type);
    }

    void set(ExprId caught, TypeRef type) {
        if (const auto number = catch_numbers_.find({caught.index})) {
            catches_[*number].second = type;
            return;
        }
        catch_numbers_.insert({caught.index}, static_cast<std::uint32_t>(catches_.size()));
        catches_.emplace_back(caught, type);
    }

    // All the parameters of the function, in order, or none, which changes nothing. A function has
    // as many each time: another number throws std::logic_error.
    void set_parameters(FnId fn, std::span<const TypeRef> types) {
        if (types.empty()) {
            return;
        }
        Run& run = parameters_.at(fn.index);
        if (run.size == 0) {
            run = Run{.first = static_cast<std::uint32_t>(parameter_types_.size()),
                      .size = static_cast<std::uint32_t>(types.size())};
            parameter_types_.append_range(types);
            return;
        }
        if (types.size() != run.size) {
            throw std::logic_error{"a function cannot change its number of parameters"};
        }
        std::ranges::copy(types, std::span{parameter_types_}.subspan(run.first, run.size).begin());
    }

    // All of them in the order of their sites, for the tests and the dumps.
    [[nodiscard]] std::vector<std::pair<BindingSite, TypeRef>> entries() const {
        std::vector<std::pair<BindingSite, TypeRef>> all;
        for (std::uint32_t at = 0; at < statements_.size(); ++at) {
            if (const auto type = statements_[at]) {
                all.emplace_back(StmtId{.index = at}, *type);
            }
        }
        for (std::uint32_t at = 0; at < patterns_.size(); ++at) {
            if (const auto type = patterns_[at]) {
                all.emplace_back(PatternId{.index = at}, *type);
            }
        }
        auto catches = catches_;
        std::ranges::sort(catches);
        all.append_range(catches);
        for (std::uint32_t fn = 0; fn < parameters_.size(); ++fn) {
            for (std::uint32_t at = 0; at < parameters_[fn].size; ++at) {
                all.emplace_back(ParameterSite{.fn = {.index = fn}, .index = at},
                                 parameter_types_[parameters_[fn].first + at]);
            }
        }
        return all;
    }

private:
    // The parameters of a function among all; none where size is 0.
    struct Run {
        std::uint32_t first{};
        std::uint32_t size{};
    };

    // Makes the array, of size types, for the first one that is put in it.
    static void put(std::vector<CompactOptional<TypeRef>>& types, std::uint32_t size,
                    std::uint32_t at, TypeRef type) {
        if (types.empty()) {
            types.resize(size);
        }
        types.at(at) = type;
    }

    [[nodiscard]] std::optional<TypeRef> held(StmtId stmt) const noexcept {
        return stmt.index < statements_.size() ? statements_[stmt.index] : std::nullopt;
    }

    [[nodiscard]] std::optional<TypeRef> held(PatternId pattern) const noexcept {
        return pattern.index < patterns_.size() ? patterns_[pattern.index] : std::nullopt;
    }

    [[nodiscard]] std::optional<TypeRef> held(ExprId caught) const noexcept {
        return catch_numbers_.find({caught.index}).transform([this](std::uint32_t number) {
            return catches_[number].second;
        });
    }

    [[nodiscard]] std::optional<TypeRef> held(const ParameterSite& site) const noexcept {
        if (site.fn.index >= parameters_.size() || site.index >= parameters_[site.fn.index].size) {
            return std::nullopt;
        }
        return parameter_types_[parameters_[site.fn.index].first + site.index];
    }

    Sizes sizes_;
    std::vector<CompactOptional<TypeRef>> statements_;  // by StmtId.index, or empty
    std::vector<CompactOptional<TypeRef>> patterns_;    // by PatternId.index, or empty
    std::vector<Run> parameters_;                       // by FnId.index
    std::vector<TypeRef> parameter_types_;
    std::vector<std::pair<ExprId, TypeRef>> catches_;  // in the order first set
    FlatMap<1, std::uint32_t> catch_numbers_;          // by ExprId.index: the place in catches_
};

}  // namespace nex::analysis
