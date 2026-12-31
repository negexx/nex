#include "ir/ir.hpp"
#include "llvm/function.hpp"

#include <llvm/ADT/SmallVector.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>
#include <llvm/Support/Alignment.h>

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace nex::native {

// ----- Places -----

std::expected<FunctionEmitter::Located, std::string>
FunctionEmitter::locate(const ir::Place& place) {
    Located at;
    if (const auto* slot = std::get_if<ir::SlotId>(&place.root)) {
        at = {.address = slots_[slot->index], .type = type_of(*slot)};
    } else {
        const ir::GlobalId global = std::get<ir::GlobalId>(place.root);
        at = {.address = program_->globals[global.index],
              .type = program_->module->globals[global.index].type};
        if (at.address == nullptr) {
            return std::unexpected(
                too_large_constant(program_->module->globals[global.index].name));
        }
    }
    for (const ir::Step& step : place.steps) {
        const auto address = take_step(at, step);
        if (!address) {
            return std::unexpected(address.error());
        }
        const auto type = ir::type_of_step(*program_->module, *from_, at.type, step);
        if (!type) {
            return std::unexpected(type.error());
        }
        at = {.address = *address, .type = *type};
    }
    return at;
}

std::expected<llvm::Value*, std::string> FunctionEmitter::take_step(const Located& from,
                                                                    const ir::Step& step) {
    const ir::Type& type = program_->module->types.get(from.type);
    switch (step.kind) {
        case ir::StepKind::deref:
            return load_pointer(from.address);
        case ir::StepKind::field:
            return offset_by(builder_, from.address,
                             program_->layouts.field_offset(type.structure, step.index));
        case ir::StepKind::payload:
            return offset_by(
                builder_, from.address,
                program_->layouts.payload_offset(type.enumeration, step.index, step.position));
        case ir::StepKind::element:
            return element_at(type.kind == ir::TypeKind::array ? from.address
                                                               : load_pointer(from.address),
                              type.element, load(step.subscript));
    }
    std::unreachable();
}

llvm::Value* FunctionEmitter::load_pointer(llvm::Value* address) {
    return builder_.CreateAlignedLoad(builder_.getPtrTy(), address, llvm::Align{kWordBytes});
}

llvm::Value* FunctionEmitter::load_length(llvm::Value* address) {
    return builder_.CreateAlignedLoad(
        builder_.getInt64Ty(), offset_by(builder_, address, kWordBytes), llvm::Align{kWordBytes});
}

llvm::Value* FunctionEmitter::element_at(llvm::Value* first, ir::TypeId element,
                                         llvm::Value* index) {
    const std::uint64_t stride = program_->layouts.of(element).size;
    return builder_.CreateGEP(builder_.getInt8Ty(), first,
                              builder_.CreateMul(index, builder_.getInt64(stride)));
}

// ----- Aggregates -----

llvm::Type* FunctionEmitter::tag_type(ir::EnumId of) {
    return builder_.getIntNTy(program_->layouts.tag_bytes(of) * 8);
}

void FunctionEmitter::store_tag(llvm::Value* address, ir::EnumId of, std::uint32_t case_index) {
    builder_.CreateAlignedStore(llvm::ConstantInt::get(tag_type(of), case_index), address,
                                llvm::Align{program_->layouts.tag_bytes(of)});
}

Done FunctionEmitter::lower(const ir::Aggregate& made) {
    const auto dst = locate(made.dst);
    if (!dst) {
        return std::unexpected(dst.error());
    }
    const auto built = temporary(dst->type);
    if (!built) {
        return std::unexpected(built.error());
    }
    const ir::Type type = program_->module->types.get(dst->type);
    if (type.kind == ir::TypeKind::array) {
        if (Done done = build_array(*built, made.parts); !done) {
            return done;
        }
        return copy_value(dst->address, *built, dst->type);
    }
    const std::uint32_t of_case = made.case_index.value_or(0);
    for (std::uint32_t at = 0; at < made.parts.size(); ++at) {
        const ir::SlotId part = made.parts[at].value;
        const std::uint64_t offset =
            made.case_index ? program_->layouts.payload_offset(type.enumeration, of_case, at)
                            : program_->layouts.field_offset(type.structure, at);
        if (Done done =
                copy_value(offset_by(builder_, *built, offset), slots_[part.index], type_of(part));
            !done) {
            return done;
        }
    }
    if (made.case_index) {
        store_tag(*built, type.enumeration, of_case);
    }
    return copy_value(dst->address, *built, dst->type);
}

// Each part is an element or, spread, an array of them, whose size is that of all it holds.
Done FunctionEmitter::build_array(llvm::Value* into, std::span<const ir::Operand> parts) {
    std::uint64_t offset = 0;
    for (const ir::Operand& part : parts) {
        const ir::TypeId type = type_of(part.value);
        if (Done done =
                copy_value(offset_by(builder_, into, offset), slots_[part.value.index], type);
            !done) {
            return done;
        }
        offset += program_->layouts.of(type).size;
    }
    return {};
}

Done FunctionEmitter::lower(const ir::SetCase& set) {
    return locate(set.dst).transform([&](const Located& at) {
        store_tag(at.address, program_->module->types.get(at.type).enumeration, set.case_index);
    });
}

// ----- References and views -----

Done FunctionEmitter::lower(const ir::Ref& ref) {
    return locate(ref.source).transform([&](const Located& at) { store(ref.dst, at.address); });
}

Done FunctionEmitter::lower(const ir::View& view) {
    const auto source = locate(view.source);
    if (!source) {
        return std::unexpected(source.error());
    }
    const ir::Type& type = program_->module->types.get(source->type);
    if (type.kind == ir::TypeKind::array) {
        store_to(slots_[view.dst.index], type_of(view.dst),
                 {source->address, builder_.getInt64(type.length)});
        return {};
    }
    // The first two words of a Vec are those of a view, without what comes after.
    if (type.kind == ir::TypeKind::vec) {
        store_to(slots_[view.dst.index], type_of(view.dst),
                 {load_pointer(source->address), load_length(source->address)});
        return {};
    }
    // A view of a view, and a str of a str, is that one again.
    return copy_value(slots_[view.dst.index], source->address, source->type);
}

Done FunctionEmitter::lower(const ir::Subview& cut) {
    llvm::Value* const base = slots_[cut.base.index];
    llvm::Value* const lower = load(cut.lower);
    llvm::Value* const upper = load(cut.upper);
    llvm::Value* first = load_pointer(base);
    const ir::Type& type = program_->module->types.get(type_of(cut.base));
    first = type.kind == ir::TypeKind::str ? builder_.CreateGEP(builder_.getInt8Ty(), first, lower)
                                           : element_at(first, type.element, lower);
    store_to(slots_[cut.dst.index], type_of(cut.dst), {first, builder_.CreateSub(upper, lower)});
    return {};
}

Done FunctionEmitter::lower(const ir::Len& len) {
    const auto source = locate(len.source);
    if (!source) {
        return std::unexpected(source.error());
    }
    const ir::Type& type = program_->module->types.get(source->type);
    if (type.kind == ir::TypeKind::string) {
        return not_lowered("the length of a String");
    }
    store(len.dst, type.kind == ir::TypeKind::array ? builder_.getInt64(type.length)
                                                    : load_length(source->address));
    return {};
}

// The Option of an element of a view: some with a copy of it, or none where the index is past the
// length.
Done FunctionEmitter::lower_get(const ir::CallBuiltin& call) {
    if (!call.dst) {
        return std::unexpected("get has no destination");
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
    const ir::SlotId view = call.arguments[0];
    const ir::TypeId element = program_->module->types.get(type_of(view)).element;
    llvm::Value* const index = load(call.arguments[1]);
    llvm::BasicBlock* const some = new_block("some");
    llvm::BasicBlock* const none = new_block("none");
    llvm::BasicBlock* const got = new_block("got");
    builder_.CreateCondBr(builder_.CreateICmpULT(index, load_length(slots_[view.index])), some,
                          none);

    builder_.SetInsertPoint(some);
    llvm::Value* const from = element_at(load_pointer(slots_[view.index]), element, index);
    const std::uint64_t offset = program_->layouts.payload_offset(option, ir::kOptionSome, 0);
    if (Done done = copy_value(offset_by(builder_, *built, offset), from, element); !done) {
        return done;
    }
    store_tag(*built, option, ir::kOptionSome);
    builder_.CreateBr(got);

    builder_.SetInsertPoint(none);
    store_tag(*built, option, ir::kOptionNone);
    builder_.CreateBr(got);

    builder_.SetInsertPoint(got);
    return copy_value(dst->address, *built, dst->type);
}

}  // namespace nex::native
