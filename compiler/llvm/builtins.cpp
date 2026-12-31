#include "ir/ir.hpp"
#include "llvm/function.hpp"
#include "runtime/nex_rt.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constant.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Value.h>
#include <llvm/Support/Alignment.h>

#include <cstddef>
#include <expected>
#include <string>
#include <vector>

namespace nex::native {

Done FunctionEmitter::lower(const ir::CallBuiltin& call) {
    switch (call.builtin) {
        case ir::Builtin::file_open:
            return lower_open(call);
        case ir::Builtin::file_close:
            return lower_close(call);
        case ir::Builtin::get:
            return lower_get(call);
        case ir::Builtin::allocator_heap:
            return lower_heap(call);
        case ir::Builtin::vec_new:
            return lower_new_vec(call);
        case ir::Builtin::vec_allocator:
            return lower_allocator(call);
        case ir::Builtin::vec_reserve:
            return lower_reserve(call);
        case ir::Builtin::vec_push:
            return lower_push(call);
        case ir::Builtin::vec_push_reserved:
            return lower_push_reserved(call);
        case ir::Builtin::vec_clear:
            return lower_clear(call);
        default:
            return not_lowered(ir::to_string(call.builtin));
    }
}

// Allocator.heap() is the address of the provider of nex_rt.
Done FunctionEmitter::lower_heap(const ir::CallBuiltin& call) {
    if (!call.dst) {
        return std::unexpected("a built-in has no destination");
    }
    llvm::Constant* const heap = program_->out->getOrInsertGlobal(
        "nex_rt_heap", llvm::ArrayType::get(builder_.getPtrTy(), 2));
    return locate(*call.dst).transform(
        [&](const Located& dst) { store_to(dst.address, dst.type, {heap}); });
}

// Without a block: no data, no length, no room and the provider that it is given.
Done FunctionEmitter::lower_new_vec(const ir::CallBuiltin& call) {
    if (!call.dst) {
        return std::unexpected("a built-in has no destination");
    }
    const auto dst = locate(*call.dst);
    if (!dst) {
        return std::unexpected(dst.error());
    }
    llvm::Value* const provider = load(call.arguments[0]);
    const llvm::Align align{kWordBytes};
    builder_.CreateAlignedStore(llvm::Constant::getNullValue(builder_.getPtrTy()), dst->address,
                                align);
    for (const std::size_t word : {offsetof(RtVec, length), offsetof(RtVec, capacity)}) {
        builder_.CreateAlignedStore(builder_.getInt64(0), offset_by(builder_, dst->address, word),
                                    align);
    }
    builder_.CreateAlignedStore(
        provider, offset_by(builder_, dst->address, offsetof(RtVec, provider)), align);
    return {};
}

// The argument is a reference to the Vec.
Done FunctionEmitter::lower_allocator(const ir::CallBuiltin& call) {
    if (!call.dst) {
        return std::unexpected("a built-in has no destination");
    }
    llvm::Value* const provider =
        load_pointer(offset_by(builder_, load(call.arguments[0]), offsetof(RtVec, provider)));
    return locate(*call.dst).transform(
        [&](const Located& dst) { store_to(dst.address, dst.type, {provider}); });
}

FunctionEmitter::VecOf FunctionEmitter::vec_of(const ir::CallBuiltin& call) {
    const ir::TypeTable& types = program_->module->types;
    const ir::TypeId vec = types.get(type_of(call.arguments[0])).element;
    return {.address = load(call.arguments[0]), .element = types.get(vec).element};
}

llvm::Value* FunctionEmitter::reserve_room(const VecOf& vec, llvm::Value* additional) {
    const llvm::FunctionCallee reserve = program_->out->getOrInsertFunction(
        "nex_rt_vec_reserve", builder_.getInt32Ty(), builder_.getPtrTy(), builder_.getInt64Ty(),
        builder_.getInt64Ty(), builder_.getInt64Ty());
    const ir::TypeLayout layout = program_->layouts.of(vec.element);
    return builder_.CreateCall(reserve, {vec.address, additional, builder_.getInt64(layout.size),
                                         builder_.getInt64(layout.align)});
}

Done FunctionEmitter::append(const VecOf& vec, ir::SlotId value) {
    llvm::Value* const length_at = offset_by(builder_, vec.address, offsetof(RtVec, length));
    llvm::Value* const length = load_length(vec.address);
    Done done = copy_value(element_at(load_pointer(vec.address), vec.element, length),
                           slots_[value.index], vec.element);
    builder_.CreateAlignedStore(builder_.CreateAdd(length, builder_.getInt64(1)), length_at,
                                llvm::Align{kWordBytes});
    return done;
}

Done FunctionEmitter::lower_reserve(const ir::CallBuiltin& call) {
    const auto result = start_building(call);
    if (!result) {
        return std::unexpected(result.error());
    }
    return finish_result(*result, reserve_room(vec_of(call), load(call.arguments[1])));
}

// The value is taken either way: where there is no room it is cleaned up here.
Done FunctionEmitter::lower_push(const ir::CallBuiltin& call) {
    const auto result = start_building(call);
    if (!result) {
        return std::unexpected(result.error());
    }
    const VecOf vec = vec_of(call);
    llvm::Value* const status = reserve_room(vec, builder_.getInt64(1));
    llvm::BasicBlock* const room = new_block("room");
    llvm::BasicBlock* const none = new_block("none");
    llvm::BasicBlock* const taken = new_block("taken");
    builder_.CreateCondBr(builder_.CreateICmpEQ(status, builder_.getInt32(1)), room, none);

    builder_.SetInsertPoint(room);
    if (Done done = append(vec, call.arguments[1]); !done) {
        return done;
    }
    builder_.CreateBr(taken);

    builder_.SetInsertPoint(none);
    if (Done done = drop_value(*program_, builder_, slots_[call.arguments[1].index], vec.element);
        !done) {
        return done;
    }
    builder_.CreateBr(taken);

    builder_.SetInsertPoint(taken);
    return finish_result(*result, status);
}

Done FunctionEmitter::lower_push_reserved(const ir::CallBuiltin& call) {
    const VecOf vec = vec_of(call);
    llvm::Value* const capacity = builder_.CreateAlignedLoad(
        builder_.getInt64Ty(), offset_by(builder_, vec.address, offsetof(RtVec, capacity)),
        llvm::Align{kWordBytes});
    llvm::Value* const spare = builder_.CreateICmpULT(load_length(vec.address), capacity);
    if (Done done = trap_unless(spare, ir::TrapKind::no_capacity); !done) {
        return done;
    }
    return append(vec, call.arguments[1]);
}

// The elements are cleaned up from the last one, and the block stays.
Done FunctionEmitter::lower_clear(const ir::CallBuiltin& call) {
    const VecOf vec = vec_of(call);
    Done done = drop_elements(*program_, builder_, load_pointer(vec.address),
                              load_length(vec.address), vec.element);
    builder_.CreateAlignedStore(builder_.getInt64(0),
                                offset_by(builder_, vec.address, offsetof(RtVec, length)),
                                llvm::Align{kWordBytes});
    return done;
}

std::expected<FunctionEmitter::Building, std::string>
FunctionEmitter::start_building(const ir::CallBuiltin& call) {
    if (!call.dst) {
        return std::unexpected("a built-in has no destination");
    }
    const auto dst = locate(*call.dst);
    if (!dst) {
        return std::unexpected(dst.error());
    }
    return temporary(dst->type).transform([&](llvm::Value* made) {
        return Building{
            .dst = *dst, .made = made, .of = program_->module->types.get(dst->type).enumeration};
    });
}

// nex_rt_file_open of runtime/nex_rt.hpp, which writes the File where the payload of ok is.
Done FunctionEmitter::lower_open(const ir::CallBuiltin& call) {
    const auto result = start_building(call);
    if (!result) {
        return std::unexpected(result.error());
    }
    const llvm::FunctionCallee open = program_->out->getOrInsertFunction(
        "nex_rt_file_open", builder_.getInt32Ty(), builder_.getPtrTy(), builder_.getInt64Ty(),
        builder_.getPtrTy());
    llvm::Value* const path = slots_[call.arguments[0].index];
    llvm::Value* const file = offset_by(
        builder_, result->made, program_->layouts.payload_offset(result->of, ir::kResultOk, 0));
    return finish_result(*result,
                         builder_.CreateCall(open, {load_pointer(path), load_length(path), file}));
}

// nex_rt_file_close. The File is gone also where that fails, so nothing is dropped here.
Done FunctionEmitter::lower_close(const ir::CallBuiltin& call) {
    const auto result = start_building(call);
    if (!result) {
        return std::unexpected(result.error());
    }
    const llvm::FunctionCallee close = program_->out->getOrInsertFunction(
        "nex_rt_file_close", builder_.getInt32Ty(), builder_.getPtrTy());
    return finish_result(*result, builder_.CreateCall(close, {load(call.arguments[0])}));
}

Done FunctionEmitter::finish_result(const Building& result, llvm::Value* status) {
    const ir::Module& module = *program_->module;
    const ir::TypeId error = module.enums[result.of.index].cases[ir::kResultErr].payloads[0];
    // No program names a case of IoError, so the error is its first.
    if (kind_of(error) != ir::TypeKind::enumeration ||
        !module.enums[module.types.get(error).enumeration.index].cases.front().payloads.empty()) {
        return std::unexpected("the error of a built-in is no enum whose first case is bare");
    }
    llvm::BasicBlock* const succeeded = new_block("succeeded");
    llvm::BasicBlock* const failed = new_block("failed");
    llvm::BasicBlock* const finished = new_block("finished");
    builder_.CreateCondBr(builder_.CreateICmpEQ(status, builder_.getInt32(1)), succeeded, failed);

    builder_.SetInsertPoint(succeeded);
    store_tag(result.made, result.of, ir::kResultOk);
    builder_.CreateBr(finished);

    builder_.SetInsertPoint(failed);
    store_tag(offset_by(builder_, result.made,
                        program_->layouts.payload_offset(result.of, ir::kResultErr, 0)),
              module.types.get(error).enumeration, 0);
    store_tag(result.made, result.of, ir::kResultErr);
    builder_.CreateBr(finished);

    builder_.SetInsertPoint(finished);
    return copy_value(result.dst.address, result.made, result.dst.type);
}

}  // namespace nex::native
