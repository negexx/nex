#include "ir/ir.hpp"
#include "ir/layout.hpp"
#include "llvm/function.hpp"
#include "runtime/nex_rt.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constant.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Value.h>
#include <llvm/Support/Alignment.h>

#include <cstddef>
#include <cstdint>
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
        case ir::Builtin::vec_clone:
            return lower_clone(call);
        case ir::Builtin::vec_insert:
            return lower_push(call);
        case ir::Builtin::vec_remove:
            return lower_remove(call);
        case ir::Builtin::vec_extend:
            return lower_extend(call);
        case ir::Builtin::vec_pop:
            return lower_pop(call);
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
    store_empty_vec(dst->address, load(call.arguments[0]));
    return {};
}

void FunctionEmitter::store_empty_vec(llvm::Value* address, llvm::Value* provider) {
    const llvm::Align align{kWordBytes};
    builder_.CreateAlignedStore(llvm::Constant::getNullValue(builder_.getPtrTy()), address, align);
    for (const std::size_t word : {offsetof(RtVec, length), offsetof(RtVec, capacity)}) {
        builder_.CreateAlignedStore(builder_.getInt64(0), offset_by(builder_, address, word),
                                    align);
    }
    builder_.CreateAlignedStore(provider, offset_by(builder_, address, offsetof(RtVec, provider)),
                                align);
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

Done FunctionEmitter::put(const VecOf& vec, llvm::Value* index, ir::SlotId value) {
    llvm::Value* const length_at = offset_by(builder_, vec.address, offsetof(RtVec, length));
    Done done = copy_value(element_at(load_pointer(vec.address), vec.element, index),
                           slots_[value.index], vec.element);
    builder_.CreateAlignedStore(builder_.CreateAdd(load_length(vec.address), builder_.getInt64(1)),
                                length_at, llvm::Align{kWordBytes});
    return done;
}

void FunctionEmitter::shift_elements(const VecOf& vec, llvm::Value* index, bool up) {
    const ir::TypeLayout layout = program_->layouts.of(vec.element);
    llvm::Value* const data = load_pointer(vec.address);
    llvm::Value* const next = builder_.CreateAdd(index, builder_.getInt64(1));
    llvm::Value* const here = element_at(data, vec.element, index);
    llvm::Value* const after = element_at(data, vec.element, next);
    // Up, all from the index move. Down, all but the one at the index, which is taken out.
    llvm::Value* const count = builder_.CreateSub(load_length(vec.address), up ? index : next);
    const llvm::Align align{layout.align};
    builder_.CreateMemMove(up ? after : here, align, up ? here : after, align,
                           builder_.CreateMul(count, builder_.getInt64(layout.size)));
}

Done FunctionEmitter::lower_reserve(const ir::CallBuiltin& call) {
    const auto result = start_building(call);
    if (!result) {
        return std::unexpected(result.error());
    }
    return finish_result(*result, reserve_room(vec_of(call), load(call.arguments[1])));
}

// push and insert. The value is taken either way: where there is no room it is cleaned up here. An
// index past the length traps before any memory is asked for.
Done FunctionEmitter::lower_push(const ir::CallBuiltin& call) {
    const bool inserts = call.builtin == ir::Builtin::vec_insert;
    const ir::SlotId value = call.arguments[inserts ? 2 : 1];
    const auto result = start_building(call);
    if (!result) {
        return std::unexpected(result.error());
    }
    const VecOf vec = vec_of(call);
    llvm::Value* at = load_length(vec.address);
    if (inserts) {
        llvm::Value* const index = load(call.arguments[1]);
        if (Done done = trap_unless(builder_.CreateICmpULE(index, at), ir::TrapKind::index);
            !done) {
            return done;
        }
        at = index;
    }
    llvm::Value* const status = reserve_room(vec, builder_.getInt64(1));
    llvm::BasicBlock* const room = new_block("room");
    llvm::BasicBlock* const none = new_block("none");
    llvm::BasicBlock* const taken = new_block("taken");
    builder_.CreateCondBr(builder_.CreateICmpEQ(status, builder_.getInt32(1)), room, none);

    builder_.SetInsertPoint(room);
    if (inserts) {
        shift_elements(vec, at, true);
    }
    if (Done done = put(vec, at, value); !done) {
        return done;
    }
    builder_.CreateBr(taken);

    builder_.SetInsertPoint(none);
    if (Done done = drop_value(*program_, builder_, slots_[value.index], vec.element); !done) {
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
    return put(vec, load_length(vec.address), call.arguments[1]);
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

// The element is in a temporary while the ones behind it move down.
Done FunctionEmitter::lower_remove(const ir::CallBuiltin& call) {
    if (!call.dst) {
        return std::unexpected("a built-in has no destination");
    }
    const auto dst = locate(*call.dst);
    if (!dst) {
        return std::unexpected(dst.error());
    }
    const auto taken = temporary(dst->type);
    if (!taken) {
        return std::unexpected(taken.error());
    }
    const VecOf vec = vec_of(call);
    llvm::Value* const index = load(call.arguments[1]);
    llvm::Value* const inside = builder_.CreateICmpULT(index, load_length(vec.address));
    if (Done done = trap_unless(inside, ir::TrapKind::index); !done) {
        return done;
    }
    if (Done done = copy_value(*taken, element_at(load_pointer(vec.address), vec.element, index),
                               vec.element);
        !done) {
        return done;
    }
    shift_elements(vec, index, false);
    builder_.CreateAlignedStore(builder_.CreateSub(load_length(vec.address), builder_.getInt64(1)),
                                offset_by(builder_, vec.address, offsetof(RtVec, length)),
                                llvm::Align{kWordBytes});
    return copy_value(dst->address, *taken, dst->type);
}

// The Option of the last element, which is no longer one of the Vec. The block stays.
Done FunctionEmitter::lower_pop(const ir::CallBuiltin& call) {
    if (!call.dst) {
        return std::unexpected("a built-in has no destination");
    }
    const auto dst = locate(*call.dst);
    if (!dst) {
        return std::unexpected(dst.error());
    }
    const auto built = temporary(dst->type);
    if (!built) {
        return std::unexpected(built.error());
    }
    const ir::EnumId option = program_->module->types.get(dst->type).enumeration;
    const VecOf vec = vec_of(call);
    llvm::Value* const length = load_length(vec.address);
    llvm::BasicBlock* const some = new_block("some");
    llvm::BasicBlock* const none = new_block("none");
    llvm::BasicBlock* const got = new_block("got");
    builder_.CreateCondBr(builder_.CreateICmpEQ(length, builder_.getInt64(0)), none, some);

    builder_.SetInsertPoint(some);
    llvm::Value* const last = builder_.CreateSub(length, builder_.getInt64(1));
    const std::uint64_t offset = program_->layouts.payload_offset(option, ir::kOptionSome, 0);
    if (Done done =
            copy_value(offset_by(builder_, *built, offset),
                       element_at(load_pointer(vec.address), vec.element, last), vec.element);
        !done) {
        return done;
    }
    builder_.CreateAlignedStore(last, offset_by(builder_, vec.address, offsetof(RtVec, length)),
                                llvm::Align{kWordBytes});
    store_tag(*built, option, ir::kOptionSome);
    builder_.CreateBr(got);

    builder_.SetInsertPoint(none);
    store_tag(*built, option, ir::kOptionNone);
    builder_.CreateBr(got);

    builder_.SetInsertPoint(got);
    return copy_value(dst->address, *built, dst->type);
}

void FunctionEmitter::copy_elements(llvm::Value* to, llvm::Value* from, llvm::Value* count,
                                    ir::TypeId element) {
    const ir::TypeLayout layout = program_->layouts.of(element);
    const llvm::Align align{layout.align};
    builder_.CreateMemCpy(to, align, from, align,
                          builder_.CreateMul(count, builder_.getInt64(layout.size)));
}

// The new Vec is made where the payload of ok is. Its room is for exactly the elements, as it had
// none before, and a failure leaves it without a block.
Done FunctionEmitter::lower_clone(const ir::CallBuiltin& call) {
    const auto result = start_building(call);
    if (!result) {
        return std::unexpected(result.error());
    }
    const VecOf vec = vec_of(call);
    llvm::Value* const length = load_length(vec.address);
    llvm::Value* const made = offset_by(
        builder_, result->made, program_->layouts.payload_offset(result->of, ir::kResultOk, 0));
    store_empty_vec(made, load(call.arguments[1]));
    llvm::Value* const status = reserve_room({.address = made, .element = vec.element}, length);
    llvm::BasicBlock* const room = new_block("room");
    llvm::BasicBlock* const copied = new_block("copied");
    builder_.CreateCondBr(builder_.CreateICmpEQ(status, builder_.getInt32(1)), room, copied);

    builder_.SetInsertPoint(room);
    copy_elements(load_pointer(made), load_pointer(vec.address), length, vec.element);
    builder_.CreateAlignedStore(length, offset_by(builder_, made, offsetof(RtVec, length)),
                                llvm::Align{kWordBytes});
    builder_.CreateBr(copied);

    builder_.SetInsertPoint(copied);
    return finish_result(*result, status);
}

// One request for all of the view, which does not borrow the Vec, before any element is copied.
Done FunctionEmitter::lower_extend(const ir::CallBuiltin& call) {
    const auto result = start_building(call);
    if (!result) {
        return std::unexpected(result.error());
    }
    const VecOf vec = vec_of(call);
    llvm::Value* const source = slots_[call.arguments[1].index];
    llvm::Value* const count = load_length(source);
    llvm::Value* const status = reserve_room(vec, count);
    llvm::BasicBlock* const room = new_block("room");
    llvm::BasicBlock* const extended = new_block("extended");
    builder_.CreateCondBr(builder_.CreateICmpEQ(status, builder_.getInt32(1)), room, extended);

    builder_.SetInsertPoint(room);
    llvm::Value* const length = load_length(vec.address);
    copy_elements(element_at(load_pointer(vec.address), vec.element, length), load_pointer(source),
                  count, vec.element);
    builder_.CreateAlignedStore(builder_.CreateAdd(length, count),
                                offset_by(builder_, vec.address, offsetof(RtVec, length)),
                                llvm::Align{kWordBytes});
    builder_.CreateBr(extended);

    builder_.SetInsertPoint(extended);
    return finish_result(*result, status);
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
