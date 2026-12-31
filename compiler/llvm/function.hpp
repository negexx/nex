// The LLVM IR of the functions of a module: function.cpp has their signatures, slots, blocks and
// calls, values.cpp the instructions that compute, aggregates.cpp places, structs, arrays, enums
// and views, builtins.cpp the calls of built-ins, cleanup.cpp drops, constants.cpp the read-only
// data, traps.cpp the checks and the calls of the runtime's trap, entry.cpp the C main of a
// program, and exports.cpp what C calls in a library. Internal to nex_llvm and its tests.
//
// Where a part of a value is comes from ir::Layouts alone. LLVM sees a value of more than two
// scalars as bytes, so no offset or size is ever that of an LLVM struct. The words of a Vec are
// those of RtVec in runtime/nex_rt.hpp.
#pragma once

#include "ir/ir.hpp"
#include "ir/layout.hpp"
#include "support/source_map.hpp"

#include <llvm/ADT/ArrayRef.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/ADT/StringMap.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Intrinsics.h>

#include <cstdint>
#include <expected>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace llvm {
class AllocaInst;
class BasicBlock;
class Constant;
class DISubprogram;
class Function;
class LLVMContext;
class Module;
class Type;
class Value;
}  // namespace llvm

namespace nex::native {

class LineTables;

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
    ir::Layouts layouts;
    std::vector<llvm::Function*> functions;  // by FunctionId, once they are declared
    std::vector<llvm::Constant*> globals;    // by GlobalId, once they are defined
    llvm::StringMap<llvm::Constant*> texts;  // the bytes of the str constants, each once
    ir::CleanupMemo cleanup;
    std::map<ir::TypeId, llvm::Function*> drops;  // those that something calls
    std::vector<ir::TypeId> undefined_drops;      // those of them that have no body yet
    LineTables* lines{};                          // of a debug build, else null
};

// The most bytes of one value and of one constant. Each part of a constant counts where it is
// used, so a spread counts as what it stands for.
inline constexpr std::uint64_t kMostObjectBytes = (std::uint64_t{1} << 31U) - 1;
inline constexpr std::uint64_t kMostConstantBytes = std::uint64_t{64} << 20U;

// ----- Values: function.cpp -----

// The pointer and the length of a view and a str are this many bytes apart.
inline constexpr std::uint64_t kWordBytes = 8;

// A value outside of memory, as it is computed with and passed: nothing for void; one scalar for an
// integer, a bool, a reference, a File and an Allocator; and a pointer and an i64 for a view and a
// str. An array, a struct, an enum and a Vec are only ever in memory, and are passed by its
// address.
using Scalars = llvm::SmallVector<llvm::Value*, 2>;

[[nodiscard]] constexpr bool is_in_memory(ir::TypeKind kind) noexcept {
    return kind == ir::TypeKind::array || kind == ir::TypeKind::structure ||
           kind == ir::TypeKind::enumeration || kind == ir::TypeKind::vec;
}

// The types of the scalars of a kind; none for one that is in memory. The error is a kind that is
// not lowered yet.
[[nodiscard]] std::expected<llvm::SmallVector<llvm::Type*, 2>, std::string>
scalars_of(llvm::LLVMContext& context, ir::TypeKind kind);

// The scalars at an address and back. The alignment is that of the type of the value.
[[nodiscard]] Scalars load_scalars(llvm::IRBuilder<>& builder, llvm::ArrayRef<llvm::Type*> types,
                                   llvm::Value* address, std::uint32_t align);
void store_scalars(llvm::IRBuilder<>& builder, llvm::ArrayRef<llvm::Value*> scalars,
                   llvm::Value* address, std::uint32_t align);

// The address this many bytes further on.
[[nodiscard]] llvm::Value* offset_by(llvm::IRBuilder<>& builder, llvm::Value* address,
                                     std::uint64_t bytes);

// A call of a function on arguments that are ready: scalars, and addresses of what is in memory. A
// result in memory is written to the address given, which is null for any other result. No argument
// may lead to that memory.
[[nodiscard]] Scalars call_function(llvm::IRBuilder<>& builder, llvm::Function* callee,
                                    llvm::ArrayRef<llvm::Value*> arguments, llvm::Value* result);

// One of the two values of a pair that an LLVM instruction gives.
[[nodiscard]] llvm::Value* extract(const llvm::IRBuilder<>& builder, const llvm::Value* pair,
                                   unsigned index);

// ----- Constants: constants.cpp -----

// Defines every global as read-only bytes. One that is too large is left out with a null in its
// place, and is an error only where something reads it.
void define_globals(Program& program);
// The message for a constant that is too large to define.
[[nodiscard]] std::string too_large_constant(std::string_view name);

// The bytes of a str constant, which every use of the same text shares.
[[nodiscard]] llvm::Constant* text_data(Program& program, std::string_view text);

// ----- Cleanup: cleanup.cpp -----

// Cleans up a value of the type at the address, its parts from the last to the first and of an enum
// those of its active case. Nothing where the type owns nothing. What is there is never read again.
[[nodiscard]] Done drop_value(Program& program, llvm::IRBuilder<>& builder, llvm::Value* address,
                              ir::TypeId type);

// Cleans up that many elements of the type from the first one on, from the last to the first, in a
// loop. Nothing where the element owns nothing.
[[nodiscard]] Done drop_elements(Program& program, llvm::IRBuilder<>& builder, llvm::Value* first,
                                 llvm::Value* count, ir::TypeId element);

// Each type but File is cleaned up by an internal function of its own. This defines those that
// drop_value called, so it comes after the last code that drops.
[[nodiscard]] Done define_drops(Program& program);

// ----- The entry: entry.cpp -----

// Defines the C main of a hosted program, which runs the entry of the module, and makes every other
// function internal. An error that the entry gives is cleaned up and then reported by its name, and
// the status is 1. It drops, so it comes before define_drops.
[[nodiscard]] Done define_main(Program& program);

// ----- Exports: exports.cpp -----

// Defines the C function of each export of the module, which calls the Nex function. The symbol is
// the name of the export. It comes after declare_functions and before everything else that makes a
// symbol: LLVM renames the later one of two that have a name, and the constants, which are private,
// have names that an export may have too.
[[nodiscard]] Done define_exports(Program& program);

// ----- Functions -----

// Declares every function, so that one can call another before that is defined.
[[nodiscard]] Done declare_functions(Program& program);

// Builds the body of one function, once.
//
// Every slot is in memory, in an alloca of the entry block, and LLVM's passes promote what they
// can. An integer has the LLVM type of its width in memory and in a call, and a bool is an i8 of 0
// or 1. Only where a bool is computed with is it an i1. Nothing built here has a flag or attribute
// by which LLVM may assume more than Nex promises, such as nsw, inbounds or noalias.
//
// A function takes a value in memory by its address, which belongs to the caller: the callee
// copies it and does not write to it. It gives one through a pointer that comes before its
// parameters. An instruction finds the address of its destination first, then reads its operands,
// and builds a value in memory in a temporary before it copies that to the destination, which an
// operand may be a part of.
class FunctionEmitter {
public:
    FunctionEmitter(Program& program, ir::FunctionId id);

    [[nodiscard]] Done run();

private:
    // ----- Slots, blocks and calls: function.cpp -----

    [[nodiscard]] Done add_entry();
    [[nodiscard]] Done take_parameters();
    [[nodiscard]] Done lower(const ir::Block& block);
    [[nodiscard]] Done lower(const ir::Instruction& instruction);
    [[nodiscard]] Done lower(const ir::Copy& copy);
    [[nodiscard]] Done lower(const ir::Move& move);
    [[nodiscard]] Done lower(const ir::Call& call);
    [[nodiscard]] Done finish(const ir::Terminator& terminator);
    [[nodiscard]] Done finish(const ir::CaseTest& test);
    [[nodiscard]] Done give_back();

    [[nodiscard]] llvm::BasicBlock* new_block(const char* name);
    // Says where the code that is built from here on comes from.
    void locate_code(Span span);
    [[nodiscard]] ir::TypeKind kind_of(ir::TypeId type) const;
    [[nodiscard]] ir::TypeKind kind_of(ir::SlotId slot) const;
    [[nodiscard]] ir::TypeId type_of(ir::SlotId slot) const;
    // Memory for a value of the type, in the entry block.
    [[nodiscard]] std::expected<llvm::AllocaInst*, std::string> allocate(ir::TypeId type,
                                                                         const std::string& name);
    // The one of the type that instructions build their values in. No value stays there after the
    // instruction.
    [[nodiscard]] std::expected<llvm::Value*, std::string> temporary(ir::TypeId type);
    // The one scalar of a slot as it is in memory, and the i1 of one that is a bool.
    [[nodiscard]] llvm::Value* load(ir::SlotId slot);
    [[nodiscard]] llvm::Value* load_bool(ir::SlotId slot);
    void store(ir::SlotId slot, llvm::Value* value);
    void store_bool(ir::SlotId slot, llvm::Value* value);
    // The scalars of a value that is not in memory, from its address and back.
    [[nodiscard]] std::expected<Scalars, std::string> load_from(llvm::Value* address,
                                                                ir::TypeId type);
    void store_to(llvm::Value* address, ir::TypeId type, llvm::ArrayRef<llvm::Value*> scalars);
    // Copies a value of any type. The two may be the same place or overlap.
    [[nodiscard]] Done copy_value(llvm::Value* to, llvm::Value* from, ir::TypeId type);

    // ----- Places, aggregates and views: aggregates.cpp -----

    // Where a place is, and the type of what is there.
    struct Located {
        llvm::Value* address{};
        ir::TypeId type{};
    };

    [[nodiscard]] std::expected<Located, std::string> locate(const ir::Place& place);
    // What a step leads to from there.
    [[nodiscard]] std::expected<llvm::Value*, std::string> take_step(const Located& from,
                                                                     const ir::Step& step);
    // The pointer and the length of the view or the str at the address.
    [[nodiscard]] llvm::Value* load_pointer(llvm::Value* address);
    [[nodiscard]] llvm::Value* load_length(llvm::Value* address);
    // The address of an element, that many elements of the type on.
    [[nodiscard]] llvm::Value* element_at(llvm::Value* first, ir::TypeId element,
                                          llvm::Value* index);
    [[nodiscard]] llvm::Type* tag_type(ir::EnumId of);
    void store_tag(llvm::Value* address, ir::EnumId of, std::uint32_t case_index);
    [[nodiscard]] Done lower(const ir::Aggregate& made);
    [[nodiscard]] Done build_array(llvm::Value* into, std::span<const ir::Operand> parts);
    [[nodiscard]] Done lower(const ir::SetCase& set);
    [[nodiscard]] Done lower(const ir::Ref& ref);
    [[nodiscard]] Done lower(const ir::View& view);
    [[nodiscard]] Done lower(const ir::Subview& cut);
    [[nodiscard]] Done lower(const ir::Len& len);
    [[nodiscard]] Done lower_get(const ir::CallBuiltin& call);

    // ----- Built-ins: builtins.cpp -----

    [[nodiscard]] Done lower(const ir::CallBuiltin& call);
    [[nodiscard]] Done lower_open(const ir::CallBuiltin& call);
    [[nodiscard]] Done lower_close(const ir::CallBuiltin& call);
    [[nodiscard]] Done lower_heap(const ir::CallBuiltin& call);
    [[nodiscard]] Done lower_new_vec(const ir::CallBuiltin& call);
    [[nodiscard]] Done lower_allocator(const ir::CallBuiltin& call);

    // The Vec that the first argument is a reference to, and the type of its elements.
    struct VecOf {
        llvm::Value* address{};
        ir::TypeId element{};
    };

    [[nodiscard]] VecOf vec_of(const ir::CallBuiltin& call);
    // The status of nex_rt_vec_reserve: 1 where there is room for that many more elements.
    [[nodiscard]] llvm::Value* reserve_room(const VecOf& vec, llvm::Value* additional);
    // Copies the value in the slot to the element at the index, behind which all elements have
    // moved up already, and counts it. There is room.
    [[nodiscard]] Done put(const VecOf& vec, llvm::Value* index, ir::SlotId value);
    // Moves the elements from the index to the length, of which there are none at the length, by
    // one element up or down.
    void shift_elements(const VecOf& vec, llvm::Value* index, bool up);
    [[nodiscard]] Done lower_reserve(const ir::CallBuiltin& call);
    [[nodiscard]] Done lower_push(const ir::CallBuiltin& call);
    [[nodiscard]] Done lower_push_reserved(const ir::CallBuiltin& call);
    [[nodiscard]] Done lower_clear(const ir::CallBuiltin& call);
    [[nodiscard]] Done lower_clone(const ir::CallBuiltin& call);
    [[nodiscard]] Done lower_remove(const ir::CallBuiltin& call);
    [[nodiscard]] Done lower_extend(const ir::CallBuiltin& call);
    [[nodiscard]] Done lower_pop(const ir::CallBuiltin& call);
    // Copies that many elements of the type, which have no cleanup, to where none are.
    void copy_elements(llvm::Value* to, llvm::Value* from, llvm::Value* count, ir::TypeId element);
    // A Vec without a block at the address: no data, no length, no room and the provider.
    void store_empty_vec(llvm::Value* address, llvm::Value* provider);

    // The Result of a built-in, until it is copied from its temporary to its destination.
    struct Building {
        Located dst;
        llvm::Value* made{};
        ir::EnumId of{};
    };

    [[nodiscard]] std::expected<Building, std::string> start_building(const ir::CallBuiltin& call);
    // ok where the status that the runtime gave is 1, with the payload that is there; else err.
    [[nodiscard]] Done finish_result(const Building& result, llvm::Value* status);

    // ----- Cleanup: cleanup.cpp -----

    [[nodiscard]] Done lower(const ir::Drop& drop);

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
    [[nodiscard]] Done lower(const ir::CheckBoundary& check);
    [[nodiscard]] Done lower(const ir::CheckAssert& check);
    // Goes on where the condition holds and else traps, at the source of the instruction.
    [[nodiscard]] Done trap_unless(llvm::Value* holds, ir::TrapKind kind);
    [[nodiscard]] llvm::Function* trap_function();
    [[nodiscard]] std::expected<llvm::Constant*, std::string> site();
    // Stops the program for good, at the end of a block.
    void stop();

    Program* program_;
    const ir::Function* from_;
    llvm::Function* into_;
    llvm::IRBuilder<> builder_;
    llvm::DISubprogram* scope_ = nullptr;  // where there are line tables
    std::vector<llvm::AllocaInst*> slots_;
    std::map<ir::TypeId, llvm::AllocaInst*> temporaries_;
    std::vector<llvm::BasicBlock*> blocks_;
    Span span_{};                     // of the instruction that is lowered
    llvm::Constant* site_ = nullptr;  // of that instruction, once one of its traps needed it
};

// The error for a construct that this backend has no code for.
[[nodiscard]] std::unexpected<std::string> not_lowered(std::string_view what);

}  // namespace nex::native
