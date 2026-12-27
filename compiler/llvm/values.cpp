#include "ir/ir.hpp"
#include "llvm/function.hpp"

#include <llvm-c/Core.h>
#include <llvm/ADT/APInt.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/InstrTypes.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>

#include <utility>
#include <variant>

namespace nex::native {
namespace {

// The operands are of one integer type. The remaining operators have no such intrinsic.
[[nodiscard]] llvm::Intrinsic::ID checked_operation(ir::BinaryOp op, bool is_signed) noexcept {
    using enum ir::BinaryOp;
    switch (op) {
        case add:
            return is_signed ? llvm::Intrinsic::sadd_with_overflow
                             : llvm::Intrinsic::uadd_with_overflow;
        case sub:
            return is_signed ? llvm::Intrinsic::ssub_with_overflow
                             : llvm::Intrinsic::usub_with_overflow;
        case mul:
            return is_signed ? llvm::Intrinsic::smul_with_overflow
                             : llvm::Intrinsic::umul_with_overflow;
        case div:
        case rem:
            break;
    }
    std::unreachable();
}

[[nodiscard]] llvm::CmpInst::Predicate predicate_of(ir::CompareOp op, bool is_signed) noexcept {
    using enum ir::CompareOp;
    switch (op) {
        case eq:
            return llvm::CmpInst::ICMP_EQ;
        case ne:
            return llvm::CmpInst::ICMP_NE;
        case lt:
            return is_signed ? llvm::CmpInst::ICMP_SLT : llvm::CmpInst::ICMP_ULT;
        case le:
            return is_signed ? llvm::CmpInst::ICMP_SLE : llvm::CmpInst::ICMP_ULE;
        case gt:
            return is_signed ? llvm::CmpInst::ICMP_SGT : llvm::CmpInst::ICMP_UGT;
        case ge:
            return is_signed ? llvm::CmpInst::ICMP_SGE : llvm::CmpInst::ICMP_UGE;
    }
    std::unreachable();
}

}  // namespace

Done FunctionEmitter::lower(const ir::Const& made) {
    if (const auto* integer = std::get_if<ir::Integer>(&made.value)) {
        // Unsigned arithmetic wraps, so this is the two's complement of a negative number.
        const llvm::APInt wide(64, integer->negative ? 0 - integer->magnitude : integer->magnitude);
        store(made.dst, builder_.getInt(wide.trunc(ir::bit_width(kind_of(made.dst)))));
        return {};
    }
    if (const auto* flag = std::get_if<bool>(&made.value)) {
        store_bool(made.dst, builder_.getInt1(*flag));
        return {};
    }
    return not_lowered("a str constant");
}

Done FunctionEmitter::lower(const ir::Unary& unary) {
    if (unary.op == ir::UnaryOp::logical_not) {
        store_bool(unary.dst, builder_.CreateNot(load_bool(unary.operand)));
        return {};
    }
    llvm::Value* const operand = load(unary.operand);
    return compute(llvm::Intrinsic::ssub_with_overflow, unary.dst,
                   llvm::ConstantInt::get(operand->getType(), 0), operand);
}

Done FunctionEmitter::lower(const ir::Binary& binary) {
    if (binary.op == ir::BinaryOp::div || binary.op == ir::BinaryOp::rem) {
        return divide(binary);
    }
    llvm::Value* const lhs = load(binary.lhs);
    llvm::Value* const rhs = load(binary.rhs);
    return compute(checked_operation(binary.op, ir::is_signed(kind_of(binary.dst))), binary.dst,
                   lhs, rhs);
}

Done FunctionEmitter::compute(llvm::Intrinsic::ID operation, ir::SlotId dst, llvm::Value* lhs,
                              llvm::Value* rhs) {
    const llvm::Value* const pair = builder_.CreateBinaryIntrinsic(operation, lhs, rhs);
    // This goes through LLVM's C interface, as clang-tidy takes the way that the inline C++ one
    // finds the operand of its instruction for an access out of bounds.
    const auto part = [this, pair](unsigned index) {
        return llvm::unwrap(
            LLVMBuildExtractValue(llvm::wrap(&builder_), llvm::wrap(pair), index, ""));
    };
    llvm::Value* const overflowed = part(1);
    if (Done done = trap_unless(builder_.CreateNot(overflowed), ir::TrapKind::overflow); !done) {
        return done;
    }
    store(dst, part(0));
    return {};
}

// LLVM leaves a division by zero, and the signed minimum by -1, undefined in both operations.
Done FunctionEmitter::divide(const ir::Binary& binary) {
    llvm::Value* const dividend = load(binary.lhs);
    llvm::Value* divisor = load(binary.rhs);
    llvm::Type* const type = dividend->getType();
    const bool is_signed = ir::is_signed(kind_of(binary.dst));
    const bool quotient = binary.op == ir::BinaryOp::div;
    llvm::Value* const nonzero = builder_.CreateICmpNE(divisor, llvm::ConstantInt::get(type, 0));
    if (Done done = trap_unless(nonzero, ir::TrapKind::zero_divisor); !done) {
        return done;
    }
    if (!is_signed) {
        store(binary.dst, quotient ? builder_.CreateUDiv(dividend, divisor)
                                   : builder_.CreateURem(dividend, divisor));
        return {};
    }
    llvm::Constant* const minus_one = llvm::Constant::getAllOnesValue(type);
    if (!quotient) {
        // Every remainder by -1 is 0, and so is every one by 1.
        divisor = builder_.CreateSelect(builder_.CreateICmpEQ(divisor, minus_one),
                                        llvm::ConstantInt::get(type, 1), divisor);
        store(binary.dst, builder_.CreateSRem(dividend, divisor));
        return {};
    }
    llvm::Value* const least =
        builder_.getInt(llvm::APInt::getSignedMinValue(type->getIntegerBitWidth()));
    llvm::Value* const above_least = builder_.CreateICmpNE(dividend, least);
    llvm::Value* const other_divisor = builder_.CreateICmpNE(divisor, minus_one);
    llvm::Value* const fits = builder_.CreateOr(above_least, other_divisor);
    if (Done done = trap_unless(fits, ir::TrapKind::overflow); !done) {
        return done;
    }
    store(binary.dst, builder_.CreateSDiv(dividend, divisor));
    return {};
}

Done FunctionEmitter::lower(const ir::Compare& compare) {
    const ir::TypeKind kind = kind_of(compare.lhs);
    const bool bools = kind == ir::TypeKind::boolean;
    llvm::Value* const lhs = bools ? load_bool(compare.lhs) : load(compare.lhs);
    llvm::Value* const rhs = bools ? load_bool(compare.rhs) : load(compare.rhs);
    store_bool(compare.dst,
               builder_.CreateICmp(predicate_of(compare.op, ir::is_signed(kind)), lhs, rhs));
    return {};
}

Done FunctionEmitter::lower(const ir::Convert& convert) {
    const bool is_signed = ir::is_signed(kind_of(convert.operand));
    llvm::Type* const target = builder_.getIntNTy(ir::bit_width(kind_of(convert.dst)));
    store(convert.dst, builder_.CreateIntCast(load(convert.operand), target, is_signed));
    return {};
}

}  // namespace nex::native
