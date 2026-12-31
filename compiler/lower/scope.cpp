// What has no IR yet. This is a limit of the compiler: the program is a right one.
#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "ir/ir.hpp"
#include "lower/lowerer.hpp"
#include "support/source_map.hpp"

#include <format>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::lower::detail {
namespace {

// Keeps the first of what is found, by its place in the source. Of two that begin at one place,
// the inner one comes first, as it is evaluated first.
class First {
public:
    void offer(Span at, std::optional<std::string> what) {
        if (what && (!found_ ||
                     std::tuple{at.begin, at.end} < std::tuple{found_->at.begin, found_->at.end})) {
            found_ = Unlowered{.at = at, .what = *std::move(what)};
        }
    }

    [[nodiscard]] std::optional<Unlowered> take() { return std::move(found_); }

    [[nodiscard]] bool empty() const noexcept { return !found_; }

private:
    std::optional<Unlowered> found_;
};

}  // namespace

std::optional<Unlowered> Lowerer::outside_scope(const flow::Graph& graph) {
    First first;
    for (const flow::Local& local : graph.locals) {
        if (local.kind != flow::LocalKind::result) {
            first.offer(local.span, outside_scope(local.type));
        }
    }
    for (const flow::Temp& temp : graph.temps) {
        first.offer(temp.span, outside_scope(temp.type));
    }
    std::vector<bool> made(graph.temps.size());
    for (const flow::Block& block : graph.blocks) {
        for (const flow::Instruction& instruction : block.instructions) {
            first.offer(instruction.span, outside_scope(graph, instruction.data));
            first.offer(instruction.span, view_of_made(instruction.data, made));
        }
    }
    // The span of the result is the name of the function, so it is named only where nothing in the
    // body says more.
    if (graph.result && first.empty()) {
        const flow::Local& result = graph.locals[graph.result->index];
        first.offer(result.span, outside_scope(result.type));
    }
    return first.take();
}

std::optional<std::string> Lowerer::outside_scope(analysis::TypeRef type) {
    if (type_of(type)) {
        return std::nullopt;
    }
    return std::format("a value of type {}", analysis_.get().types.spell(type, resolution_.get()));
}

std::optional<std::string> Lowerer::outside_scope(const flow::Graph& graph,
                                                  const flow::InstructionData& instruction) {
    if (const auto* call = std::get_if<flow::CallInstr>(&instruction)) {
        return outside_scope(graph, *call);
    }
    // Each use would need a value of its own to clean up, and the IR copies none.
    if (const auto* constant = std::get_if<flow::Const>(&instruction)) {
        const analysis::TypeRef type = graph.temps[constant->result.index].type;
        if (cleanup_types_.needs(type)) {
            return std::format("a constant of type {}",
                               analysis_.get().types.spell(type, resolution_.get()));
        }
    }
    return std::nullopt;
}

std::optional<std::string> Lowerer::view_of_made(const flow::InstructionData& instruction,
                                                 std::vector<bool>& made) {
    bool viewed = false;
    if (const auto* constant = std::get_if<flow::Const>(&instruction)) {
        const auto part = parts_read_.find(constant->result);
        made[constant->result.index] = part != parts_read_.end() && part->second.made;
    } else if (const auto* read = std::get_if<flow::Read>(&instruction)) {
        const auto* root = std::get_if<flow::TempId>(&read->place.root);
        const bool of_made = root != nullptr && made[root->index];
        viewed = of_made && (read->access == flow::Access::view_read ||
                             read->access == flow::Access::view_edit);
        made[read->result.index] = of_made && read->access == flow::Access::borrow_read;
    } else if (const auto* cut = std::get_if<flow::Subview>(&instruction)) {
        viewed = made[cut->base.index];
    } else if (const auto* call = std::get_if<flow::CallInstr>(&instruction)) {
        viewed = call->origin && made[call->arguments[*call->origin].value.index];
    }
    return viewed ? std::optional<std::string>{"a view of a constant that leaves out the default "
                                               "of a field"}
                  : std::nullopt;
}

std::optional<std::string> Lowerer::outside_scope(const flow::Graph& graph,
                                                  const flow::CallInstr& call) {
    const flow::Callee& callee = graph.callees[call.callee.index];
    if (callee.symbol) {
        // A signature with a type that has no IR needs no report of its own: a value of that type
        // is an operand or the result.
        const auto found = callees_.find(*callee.symbol);
        return found != callees_.end() && found->second.generic
                   ? std::optional<std::string>{"a call of a generic function"}
                   : std::nullopt;
    }
    const std::optional<ir::Builtin> builtin = builtin_of(callee);
    // An error of void has no value to refer to. An argument of void is given or left out.
    if (builtin == ir::Builtin::expect_error &&
        (call.arguments.size() < 2 ||
         kind_of(graph.temps[call.arguments.back().value.index].type) ==
             analysis::TypeKind::void_type)) {
        return "a call of expect.error for an error of void";
    }
    if (is_assert(callee) || is_replace(callee) || builtin) {
        return std::nullopt;
    }
    return std::format("a call of {}{}{}", callee.owner, callee.owner.empty() ? "" : ".",
                       callee.name);
}

}  // namespace nex::lower::detail
