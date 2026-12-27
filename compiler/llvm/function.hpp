// The LLVM IR of the functions of a module: function.cpp has their signatures, slots, blocks and
// calls, values.cpp the instructions that compute, and traps.cpp the checks and the calls of the
// runtime's trap. Internal to nex_llvm and its tests.
#pragma once

#include "ir/ir.hpp"
#include "support/source_map.hpp"

#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Intrinsics.h>

#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace llvm {
class AllocaInst;
class BasicBlock;
class Constant;
class Function;
class LLVMContext;
class Module;
class Value;
}  // namespace llvm

namespace nex::native {

// Nothing, or the fault of the compiler that stops it.
using Done = std::expected<void, std::string>;

// Appends each error that LLVM reports while it works in the context, which outlives it. Without
// this LLVM ends the process at the first one. What is no error is printed by LLVM as before.
void collect_errors(llvm::LLVMContext& context, std::string& errors);

// What the functions of one module share.
struct Program {
    const ir::Module* module{};
    const SourceMap* sources{};
    std::string_view path_prefix;  // cut from source paths in traps
    llvm::Module* out{};
    std::vector<llvm::Function*> functions;  // by FunctionId, once they are declared
};

// Declares every function, so that one can call another before that is defined.
[[nodiscard]] Done declare_functions(Program& program);

// Builds the body of one function, once.
//
// Every slot is in memory, in an alloca of the entry block, and LLVM's passes promote what they
// can. A value of a slot in memory, a parameter and a result have one LLVM type: that of the
// width of an integer, and i8 for a bool, which is 0 or 1. Only where a bool is computed with is
// it an i1. Nothing built here has a flag or attribute by which LLVM may assume more than Nex
// promises, such as nsw or noalias.
class FunctionEmitter {
public:
    FunctionEmitter(const Program& program, ir::FunctionId id);

    [[nodiscard]] Done run();

private:
    // ----- Slots, blocks and calls: function.cpp -----

    [[nodiscard]] Done add_entry();
    [[nodiscard]] Done lower(const ir::Block& block);
    [[nodiscard]] Done lower(const ir::Instruction& instruction);
    [[nodiscard]] Done lower(const ir::Copy& copy);
    [[nodiscard]] Done lower(const ir::Move& move);
    [[nodiscard]] Done lower(const ir::Call& call);
    [[nodiscard]] static Done lower(const ir::CallBuiltin& call);
    [[nodiscard]] Done finish(const ir::Terminator& terminator);

    [[nodiscard]] llvm::BasicBlock* new_block(const char* name);
    [[nodiscard]] ir::TypeKind kind_of(ir::SlotId slot) const;
    // The slot that a place is, as long as no place has a step.
    [[nodiscard]] static std::expected<ir::SlotId, std::string> slot_of(const ir::Place& place);
    // The value of a slot as it is in memory, and the i1 of one that is a bool.
    [[nodiscard]] llvm::Value* load(ir::SlotId slot);
    [[nodiscard]] llvm::Value* load_bool(ir::SlotId slot);
    void store(ir::SlotId slot, llvm::Value* value);
    void store_bool(ir::SlotId slot, llvm::Value* value);

    // ----- Instructions that compute: values.cpp -----

    [[nodiscard]] Done lower(const ir::Const& made);
    [[nodiscard]] Done lower(const ir::Unary& unary);
    [[nodiscard]] Done lower(const ir::Binary& binary);
    [[nodiscard]] Done lower(const ir::Compare& compare);
    [[nodiscard]] Done lower(const ir::Convert& convert);
    // One of LLVM's operations that give a result and whether it overflowed, which traps.
    [[nodiscard]] Done compute(llvm::Intrinsic::ID operation, ir::SlotId dst, llvm::Value* lhs,
                               llvm::Value* rhs);
    [[nodiscard]] Done divide(const ir::Binary& binary);

    // ----- Checks and traps: traps.cpp -----

    [[nodiscard]] Done lower(const ir::CheckIndex& check);
    [[nodiscard]] Done lower(const ir::CheckRange& check);
    [[nodiscard]] Done lower(const ir::CheckBound& check);
    [[nodiscard]] Done lower(const ir::CheckAssert& check);
    // Goes on where the condition holds and else traps, at the source of the instruction.
    [[nodiscard]] Done trap_unless(llvm::Value* holds, ir::TrapKind kind);
    [[nodiscard]] llvm::Function* trap_function();
    [[nodiscard]] std::expected<llvm::Constant*, std::string> site();
    // Stops the program for good, at the end of a block.
    void stop();

    const Program* program_;
    const ir::Function* from_;
    llvm::Function* into_;
    llvm::IRBuilder<> builder_;
    std::vector<llvm::AllocaInst*> slots_;
    std::vector<llvm::BasicBlock*> blocks_;
    Span span_{};                     // of the instruction that is lowered
    llvm::Constant* site_ = nullptr;  // of that instruction, once one of its traps needed it
};

// The error for a construct that this backend has no code for.
[[nodiscard]] std::unexpected<std::string> not_lowered(std::string_view what);

}  // namespace nex::native
