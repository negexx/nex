#include "ir/ir.hpp"
#include "llvm/function.hpp"
#include "runtime/nex_rt.hpp"
#include "support/source_map.hpp"

#include <llvm/IR/Attributes.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constant.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalValue.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Value.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace nex::native {
namespace {

[[nodiscard]] constexpr bool is_same(ir::TrapKind kind, RtTrap trap) noexcept {
    return std::to_underlying(kind) == std::to_underlying(trap);
}

// The number of a kind goes to the runtime as it is.
static_assert(is_same(ir::TrapKind::overflow, RtTrap::overflow));
static_assert(is_same(ir::TrapKind::zero_divisor, RtTrap::zero_divisor));
static_assert(is_same(ir::TrapKind::index, RtTrap::index));
static_assert(is_same(ir::TrapKind::range, RtTrap::range));
static_assert(is_same(ir::TrapKind::assertion, RtTrap::assertion));
static_assert(is_same(ir::TrapKind::no_capacity, RtTrap::no_capacity));
static_assert(sizeof(RtTrap) == 1);

// site() writes a pointer, an i64 and four i32 in this order, with no space between them.
static_assert(std::is_standard_layout_v<RtSite> && sizeof(RtSite) == 32 && alignof(RtSite) == 8);
static_assert(offsetof(RtSite, path) == 0 && sizeof(RtSite::path) == 8);
static_assert(offsetof(RtSite, path_length) == 8 && sizeof(RtSite::path_length) == 8);
static_assert(offsetof(RtSite, begin_line) == 16 && sizeof(RtSite::begin_line) == 4);
static_assert(offsetof(RtSite, begin_column) == 20 && sizeof(RtSite::begin_column) == 4);
static_assert(offsetof(RtSite, end_line) == 24 && sizeof(RtSite::end_line) == 4);
static_assert(offsetof(RtSite, end_column) == 28 && sizeof(RtSite::end_column) == 4);

[[nodiscard]] constexpr std::uint32_t saturated(std::uint64_t number) noexcept {
    return static_cast<std::uint32_t>(
        std::min<std::uint64_t>(number, std::numeric_limits<std::uint32_t>::max()));
}

}  // namespace

Done FunctionEmitter::lower(const ir::CheckIndex& check) {
    llvm::Value* const index = load(check.index);
    return trap_unless(builder_.CreateICmpULT(index, load(check.length)), ir::TrapKind::index);
}

Done FunctionEmitter::lower(const ir::CheckRange& check) {
    llvm::Value* const lower = load(check.lower);
    llvm::Value* const upper = load(check.upper);
    llvm::Value* const ordered = builder_.CreateICmpULE(lower, upper);
    llvm::Value* const within = builder_.CreateICmpULE(upper, load(check.length));
    return trap_unless(builder_.CreateAnd(ordered, within), ir::TrapKind::range);
}

Done FunctionEmitter::lower(const ir::CheckBound& check) {
    llvm::Value* const offset = load(check.offset);
    return trap_unless(builder_.CreateICmpULE(offset, load(check.length)), check.kind);
}

// The byte at the offset is read only where there is one: not at the end of the text.
Done FunctionEmitter::lower(const ir::CheckBoundary& check) {
    llvm::Value* const text = slots_[check.text.index];
    llvm::Value* const offset = load(check.offset);
    llvm::BasicBlock* const inside = new_block("inside");
    llvm::BasicBlock* const boundary = new_block("boundary");
    builder_.CreateCondBr(builder_.CreateICmpEQ(offset, load_length(text)), boundary, inside);
    builder_.SetInsertPoint(inside);
    llvm::Value* const byte = builder_.CreateLoad(
        builder_.getInt8Ty(), builder_.CreateGEP(builder_.getInt8Ty(), load_pointer(text), offset));
    // 10xxxxxx continues a character.
    llvm::Value* const starts = builder_.CreateICmpNE(
        builder_.CreateAnd(byte, builder_.getInt8(0xC0)), builder_.getInt8(0x80));
    if (Done done = trap_unless(starts, ir::TrapKind::range); !done) {
        return done;
    }
    builder_.CreateBr(boundary);
    builder_.SetInsertPoint(boundary);
    return {};
}

Done FunctionEmitter::lower(const ir::CheckAssert& check) {
    return trap_unless(load_bool(check.condition), ir::TrapKind::assertion);
}

Done FunctionEmitter::trap_unless(llvm::Value* holds, ir::TrapKind kind) {
    const auto where = site();
    if (!where) {
        return std::unexpected(where.error());
    }
    llvm::BasicBlock* const trap = new_block("trap");
    llvm::BasicBlock* const next = new_block("next");
    builder_.CreateCondBr(holds, next, trap);
    builder_.SetInsertPoint(trap);
    builder_.CreateCall(trap_function(), {builder_.getInt8(std::to_underlying(kind)), *where});
    stop();
    builder_.SetInsertPoint(next);
    return {};
}

void FunctionEmitter::stop() {
    builder_.CreateIntrinsicWithoutFolding(llvm::Intrinsic::trap, {});
    builder_.CreateUnreachable();
}

// nex_rt_trap of runtime/nex_rt.hpp.
llvm::Function* FunctionEmitter::trap_function() {
    constexpr const char* kName = "nex_rt_trap";
    if (llvm::Function* const declared = program_->out->getFunction(kName); declared != nullptr) {
        return declared;
    }
    llvm::Function* const trap = llvm::Function::Create(
        llvm::FunctionType::get(builder_.getVoidTy(), {builder_.getInt8Ty(), builder_.getPtrTy()},
                                false),
        llvm::GlobalValue::ExternalLinkage, kName, *program_->out);
    trap->setDoesNotReturn();
    trap->addFnAttr(llvm::Attribute::Cold);
    // C compilers disagree on who extends a narrow argument, so the caller does.
    trap->addParamAttr(0, llvm::Attribute::ZExt);
    return trap;
}

// An RtSite, as read-only data.
std::expected<llvm::Constant*, std::string> FunctionEmitter::site() {
    if (site_ != nullptr) {
        return site_;
    }
    const SourceMap& sources = *program_->sources;
    const auto path = sources.path(span_.file);
    const auto begin = sources.locate(span_.file, span_.begin);
    const auto end = sources.locate(span_.file, span_.end);
    if (!path || !begin || !end) {
        return std::unexpected("an instruction that can trap has no valid source range");
    }
    std::string_view shown = *path;
    if (shown.starts_with(program_->path_prefix)) {
        shown.remove_prefix(program_->path_prefix.size());
    }
    const auto number = [this](std::uint64_t value) -> llvm::Constant* {
        return builder_.getInt32(saturated(value));
    };
    const std::array<llvm::Constant*, 6> members{
        builder_.CreateGlobalString(shown, "path", 0, nullptr, false),
        builder_.getInt64(shown.size()),
        number(begin->line),
        number(begin->column),
        number(end->line),
        number(end->column)};
    llvm::Constant* const value = llvm::ConstantStruct::getAnon(members);
    auto made = std::make_unique<llvm::GlobalVariable>(
        value->getType(), true, llvm::GlobalValue::PrivateLinkage, value, "site");
    made->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
    llvm::GlobalVariable* const placed = made.release();  // the module owns it from here
    program_->out->insertGlobalVariable(placed);
    site_ = placed;
    return placed;
}

}  // namespace nex::native
