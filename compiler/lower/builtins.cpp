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
    Member{.owner = "Allocator", .name = "heap", .builtin = ir::Builtin::allocator_heap},
    // Vec.new takes no allocator: the heap one is made for it.
    Member{.owner = "Vec", .name = "new", .builtin = ir::Builtin::vec_new},
    Member{.owner = "Vec", .name = "new_in", .builtin = ir::Builtin::vec_new},
    Member{.owner = "Vec", .name = "allocator", .builtin = ir::Builtin::vec_allocator},
    Member{.owner = "Vec", .name = "clone", .builtin = ir::Builtin::vec_clone},
    Member{.owner = "Vec", .name = "insert", .builtin = ir::Builtin::vec_insert},
    Member{.owner = "Vec", .name = "remove", .builtin = ir::Builtin::vec_remove},
    Member{.owner = "Vec", .name = "extend", .builtin = ir::Builtin::vec_extend},
    Member{.owner = "Vec", .name = "pop", .builtin = ir::Builtin::vec_pop},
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

bool is_replace(const flow::Callee& callee) noexcept {
    return !callee.symbol && callee.owner.empty() && callee.name == "replace";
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
    if (is_replace(callee)) {
        replace(call, point);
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
    // Vec.new() is the heap allocator and then a Vec made with it.
    if (*known == ir::Builtin::vec_new && made.arguments.empty()) {
        const ir::SlotId heap = new_slot(module_.types.of(ir::TypeKind::allocator));
        emit(ir::CallBuiltin{.dst = ir::Place{.root = heap, .steps = {}},
                             .builtin = ir::Builtin::allocator_heap,
                             .arguments = {}});
        made.arguments.push_back(heap);
    }
    if (call.result && !is_void(*call.result)) {
        made.dst = destination(*call.result, point);
    }
    emit(std::move(made));
}

// Two moves through the reference: the old value is the result, then the new one goes into the
// place (ADR 0055, row 33). The place is lent and both arguments are made before the call, so
// nothing between the two can trap or call, and neither drops: the place is held before and after.
void Lowerer::replace(const flow::CallInstr& call, Point point) {
    // A void value has nothing to move. Its arguments were evaluated before the call.
    if (!call.result || is_void(*call.result)) {
        return;
    }
    if (call.arguments.size() != 2) {
        fault(std::format("{} has a replace without its two values", body_.name));
        return;
    }
    const ir::Place held = behind(operand(call.arguments.front().value));
    emit(ir::Move{.dst = destination(*call.result, point), .source = held});
    put(held, call.arguments.back().value);
}

// An Allocator is a Copy value that a read parameter lends, so a built-in loads it.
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
        case vec_allocator:
        case vec_insert:
        case vec_remove:
        case vec_pop:
            return at == 0 ? referred(value) : operand(value);
        case vec_clone:
            return at == 0 ? referred(value) : loaded(value);
        case vec_extend:
            return at == 0 ? referred(value) : viewed(value);
        case vec_new:
            return loaded(value);
        case file_open:
        case file_close:
        case expect_equal:
        case allocator_heap:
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
    const ir::SlotId made =
        new_slot(module_.types.intern({.kind = ir::TypeKind::view, .element = owner.element}));
    emit(ir::View{.dst = made, .source = whole(value)});
    return made;
}

}  // namespace nex::lower::detail
