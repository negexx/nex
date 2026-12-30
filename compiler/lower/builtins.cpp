// The calls of the built-in functions and members that have IR.
#include "analysis/flow/graph.hpp"
#include "ir/ir.hpp"
#include "lower/lowerer.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <optional>
#include <string_view>
#include <utility>

namespace nex::lower::detail {
namespace {

// A member of a built-in type.
struct Member {
    std::string_view owner;
    std::string_view name;
    ir::Builtin builtin{};
};

constexpr std::array kMembers{
    Member{.owner = "File", .name = "open", .builtin = ir::Builtin::file_open},
    Member{.owner = "File", .name = "close", .builtin = ir::Builtin::file_close},
    Member{.owner = "Vec", .name = "clear", .builtin = ir::Builtin::vec_clear},
    Member{.owner = "Vec", .name = "push", .builtin = ir::Builtin::vec_push},
    Member{.owner = "Vec", .name = "reserve", .builtin = ir::Builtin::vec_reserve},
    Member{.owner = "Vec", .name = "push_reserved", .builtin = ir::Builtin::vec_push_reserved},
    Member{.owner = "Vec", .name = "get", .builtin = ir::Builtin::get},
    Member{.owner = "View", .name = "get", .builtin = ir::Builtin::get},
    Member{.owner = "[T; n]", .name = "get", .builtin = ir::Builtin::get},
    Member{.owner = "expect", .name = "equal", .builtin = ir::Builtin::expect_equal},
    Member{.owner = "expect", .name = "error", .builtin = ir::Builtin::expect_error},
};

}  // namespace

bool is_assert(const flow::Callee& callee) noexcept {
    return !callee.symbol && callee.owner.empty() && callee.name == "assert";
}

std::optional<ir::Builtin> builtin_of(const flow::Callee& callee) noexcept {
    const auto found = std::ranges::find_if(kMembers, [&callee](const Member& member) {
        return member.owner == callee.owner && member.name == callee.name;
    });
    return callee.symbol || found == kMembers.end() ? std::nullopt : std::optional{found->builtin};
}

void Lowerer::builtin(const flow::CallInstr& call, Point point) {
    const flow::Callee& callee = graph_->callees[call.callee.index];
    if (is_assert(callee)) {
        emit(ir::CheckAssert{.condition = operand(call.arguments.front().value)});
        return;
    }
    const std::optional<ir::Builtin> known = builtin_of(callee);
    if (!known) {
        fault(std::format("{} calls a built-in with no IR", body_.name));
        return;
    }
    ir::CallBuiltin made{.builtin = *known, .arguments = {}};
    for (const flow::Argument& argument : call.arguments) {
        made.arguments.push_back(builtin_argument(*known, made.arguments.size(), argument.value));
    }
    if (call.result && !is_void(*call.result)) {
        made.dst = destination(*call.result, point);
    }
    emit(std::move(made));
}

ir::SlotId Lowerer::builtin_argument(ir::Builtin builtin, std::size_t at, flow::TempId value) {
    using enum ir::Builtin;
    switch (builtin) {
        case get:
            return at == 0 ? viewed(value) : operand(value);
        case expect_error:
            return referred(value);
        case vec_clear:
        case vec_push:
        case vec_reserve:
        case vec_push_reserved:
            return at == 0 ? referred(value) : operand(value);
        case file_open:
        case file_close:
        case expect_equal:
            return operand(value);
        case allocator_heap:
        case vec_new:
        case vec_allocator:
        case vec_clone:
        case vec_insert:
        case vec_remove:
        case vec_extend:
        case vec_pop:
            fault(std::format("{} calls a built-in that is not lowered", body_.name));
            return operand(value);
    }
    std::unreachable();
}

ir::SlotId Lowerer::referred(flow::TempId value) {
    const ir::TypeId type = body_.slots[slot_of(value).index].type;
    if (module_.types.get(type).kind == ir::TypeKind::reference) {
        return operand(value);
    }
    return argument_for(module_.types.intern({.kind = ir::TypeKind::reference, .element = type}),
                        value);
}

ir::SlotId Lowerer::viewed(flow::TempId value) {
    ir::Type owner = type_in(slot_of(value));
    if (owner.kind == ir::TypeKind::view) {
        return operand(value);
    }
    if (owner.kind == ir::TypeKind::reference) {
        owner = module_.types.get(owner.element);
    }
    const ir::SlotId view =
        new_slot(module_.types.intern({.kind = ir::TypeKind::view, .element = owner.element}));
    emit(ir::View{.dst = view, .source = whole(value)});
    return view;
}

}  // namespace nex::lower::detail
