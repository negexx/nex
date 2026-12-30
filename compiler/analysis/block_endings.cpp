// Whether a block can complete (slice 5 spec, Results, throw and return).
#include "analysis/block_endings.hpp"

#include "analysis/context.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

namespace nex::analysis::detail {

namespace {

// How a statement completes, by the statements that it holds.
enum class Ending : std::uint8_t { always, never, if_all, if_any };

// The value that a statement takes as it is, so that a match there is run with the statement.
[[nodiscard]] std::optional<ExprId> value_of(const StmtData& data) noexcept {
    if (const auto* statement = std::get_if<ExprStmt>(&data)) {
        return statement->expr;
    }
    if (const auto* discard = std::get_if<Discard>(&data)) {
        return discard->expr;
    }
    if (const auto* binding = std::get_if<Binding>(&data)) {
        return binding->init;
    }
    if (const auto* constant = std::get_if<ConstStmt>(&data)) {
        return constant->init;
    }
    if (const auto* assignment = std::get_if<Assignment>(&data)) {
        return assignment->value;
    }
    return std::nullopt;
}

// A match completes when one of its arms that a value reaches does: a block when its statements do,
// another match when one of its arms does, and any other expression always. Appends the blocks of
// those arms to parts.
[[nodiscard]] Ending match_ending(const SyntaxTree& syntax, const Context& context,
                                  names::ModuleId module, ExprId expr, std::vector<StmtId>& parts) {
    std::vector<ExprId> stack{expr};
    while (!stack.empty()) {
        const ExprData& data = syntax.expr(stack.back()).data;
        stack.pop_back();
        if (const auto* paren = std::get_if<Paren>(&data)) {
            stack.push_back(paren->inner);
        } else if (const auto* match = std::get_if<Match>(&data)) {
            for (const Arm arm : syntax.list(match->arms)) {
                if (!context.unreached_arms.contains({module.index, arm.body.index})) {
                    stack.push_back(arm.body);
                }
            }
        } else if (const auto* block = std::get_if<BlockExpr>(&data)) {
            parts.push_back(block->block);
        } else {
            return Ending::always;
        }
    }
    return Ending::if_any;
}

// Appends to parts the statements that decide how this one completes.
[[nodiscard]] Ending ending_of(const SyntaxTree& syntax, const Context& context,
                               names::ModuleId module, StmtId at, std::vector<StmtId>& parts) {
    const StmtData& data = syntax.stmt(at).data;
    if (std::holds_alternative<Return>(data) || std::holds_alternative<Throw>(data)) {
        return Ending::never;
    }
    if (const auto* block = std::get_if<BlockStmt>(&data)) {
        const auto statements = syntax.list(block->statements);
        parts.insert(parts.end(), statements.begin(), statements.end());
        return Ending::if_all;
    }
    if (const auto* branch = std::get_if<If>(&data); branch != nullptr && branch->else_branch) {
        parts.push_back(branch->then_block);
        parts.push_back(*branch->else_branch);
        return Ending::if_any;
    }
    // A match ends a path where every arm does. One inside a larger expression is not looked for:
    // such a match has no value, which no operator or parameter of a concrete type takes.
    if (const std::optional<ExprId> value = value_of(data)) {
        return match_ending(syntax, context, module, *value, parts);
    }
    return Ending::always;
}

}  // namespace

bool is_blocks_alone(const SyntaxTree& syntax, ExprId body) {
    // Most arms are a value or a block, which take no stack.
    const ExprData& root = syntax.expr(body).data;
    if (std::holds_alternative<BlockExpr>(root)) {
        return true;
    }
    if (!std::holds_alternative<Paren>(root) && !std::holds_alternative<Match>(root)) {
        return false;
    }
    std::vector<ExprId> stack{body};
    while (!stack.empty()) {
        const ExprData& data = syntax.expr(stack.back()).data;
        stack.pop_back();
        if (const auto* paren = std::get_if<Paren>(&data)) {
            stack.push_back(paren->inner);
        } else if (const auto* match = std::get_if<Match>(&data)) {
            const auto arms = syntax.list(match->arms);
            if (arms.empty()) {
                return false;
            }
            for (const Arm arm : arms) {
                stack.push_back(arm.body);
            }
        } else if (!std::holds_alternative<BlockExpr>(data)) {
            return false;
        }
    }
    return true;
}

bool BlockEndings::completes(names::ModuleId module, ExprId value) {
    const SyntaxTree& syntax_tree = tree(context_, module);
    const ExprData& data = syntax_tree.expr(value).data;
    if (const auto* block = std::get_if<BlockExpr>(&data)) {
        return completes(module, block->block);
    }
    if (!std::holds_alternative<Paren>(data) && !std::holds_alternative<Match>(data)) {
        return true;
    }
    std::vector<StmtId> parts;
    if (match_ending(syntax_tree, context_, module, value, parts) == Ending::always) {
        return true;
    }
    return std::ranges::any_of(parts, [&](StmtId part) { return completes(module, part); });
}

BlockEndings::BlockEndings(const Context& context) : context_{context} {
    for (const names::ParsedModule& parsed : context.package.get().modules) {
        known_.emplace_back(parsed.tree.stmt_count());
    }
}

bool BlockEndings::completes(names::ModuleId module, StmtId block) {
    const SyntaxTree& syntax_tree = tree(context_, module);
    std::vector<std::optional<bool>>& known = known_[module.index];
    std::vector<StmtId> stack{block};
    std::vector<StmtId> parts;
    while (!stack.empty()) {
        const StmtId at = stack.back();
        if (known[at.index]) {
            stack.pop_back();
            continue;
        }
        parts.clear();
        const Ending ending = ending_of(syntax_tree, context_, module, at, parts);
        bool waits = false;
        for (const StmtId part : parts) {
            if (!known[part.index]) {
                stack.push_back(part);
                waits = true;
            }
        }
        if (waits) {
            continue;
        }
        const auto completes = [&known](StmtId part) { return known[part.index].value_or(true); };
        switch (ending) {
            case Ending::always:
                known[at.index] = true;
                break;
            case Ending::never:
                known[at.index] = false;
                break;
            case Ending::if_all:
                known[at.index] = std::ranges::all_of(parts, completes);
                break;
            case Ending::if_any:
                known[at.index] = std::ranges::any_of(parts, completes);
                break;
        }
        stack.pop_back();
    }
    return known[block.index].value_or(true);
}

}  // namespace nex::analysis::detail
