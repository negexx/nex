#include "ir/ir.hpp"
#include "llvm/function.hpp"
#include "runtime/nex_rt.hpp"

#include <llvm-c/Core.h>
#include <llvm-c/Types.h>
#include <llvm/ADT/ArrayRef.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalValue.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Value.h>
#include <llvm/Support/Alignment.h>
#include <llvm/Support/CodeGen.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <vector>

namespace nex::native {
namespace {

// The function that cleans up a value of the type, which is not a File, at the address it takes.
// The first use of one declares it, and define_drops gives it its body.
[[nodiscard]] llvm::Function* drop_function(Program& program, ir::TypeId type) {
    llvm::Function*& known = program.drops[type];
    if (known == nullptr) {
        llvm::LLVMContext& context = program.out->getContext();
        known = llvm::Function::Create(
            llvm::FunctionType::get(llvm::Type::getVoidTy(context),
                                    {llvm::PointerType::getUnqual(context)}, false),
            llvm::GlobalValue::InternalLinkage, std::format("drop${}", type.index), *program.out);
        known->setUWTableKind(llvm::UWTableKind::Default);
        program.undefined_drops.push_back(type);
    }
    return known;
}

// Builds the body of one of those functions.
class DropEmitter {
public:
    DropEmitter(Program& program, ir::TypeId type)
        : program_{&program}, type_{type}, into_{drop_function(program, type)},
          builder_{program.out->getContext()} {}

    [[nodiscard]] Done run() {
        builder_.SetInsertPoint(new_block("entry"));
        Done done = drop_parts();
        builder_.CreateRetVoid();
        return done;
    }

private:
    [[nodiscard]] llvm::BasicBlock* new_block(const char* name) {
        return llvm::BasicBlock::Create(builder_.getContext(), name, into_);
    }

    [[nodiscard]] Done drop_part(std::uint64_t offset, ir::TypeId type) {
        return drop_value(*program_, builder_, offset_by(builder_, into_->getArg(0), offset), type);
    }

    [[nodiscard]] Done drop_parts() {
        const ir::Type& type = program_->module->types.get(type_);
        switch (type.kind) {
            case ir::TypeKind::structure:
                return drop_struct(type.structure);
            case ir::TypeKind::enumeration:
                return drop_active_case(type.enumeration);
            case ir::TypeKind::array:
                return drop_elements(*program_, builder_, into_->getArg(0),
                                     builder_.getInt64(type.length), type.element);
            case ir::TypeKind::vec:
                return drop_vec(type.element);
            default:
                return std::unexpected("a value to clean up has no parts");
        }
    }

    // The drop block, which works on the struct where it is, and then the fields.
    [[nodiscard]] Done drop_struct(ir::StructId id) {
        const ir::Struct& of = program_->module->structs[id.index];
        if (of.drop) {
            builder_.CreateCall(program_->functions[of.drop->index], {into_->getArg(0)});
        }
        const std::vector<ir::Field>& fields = of.fields;
        for (auto at = static_cast<std::uint32_t>(fields.size()); at > 0; --at) {
            if (Done done =
                    drop_part(program_->layouts.field_offset(id, at - 1), fields[at - 1].type);
                !done) {
                return done;
            }
        }
        return {};
    }

    // Only a case that owns something has a block of its own.
    [[nodiscard]] Done drop_active_case(ir::EnumId id) {
        const std::vector<ir::Case>& cases = program_->module->enums[id.index].cases;
        llvm::IntegerType* const tag_type = builder_.getIntNTy(program_->layouts.tag_bytes(id) * 8);
        llvm::Value* const tag = builder_.CreateAlignedLoad(
            tag_type, into_->getArg(0), llvm::Align{program_->layouts.of(type_).align}, "tag");
        llvm::BasicBlock* const done_block = new_block("done");
        llvm::SwitchInst* const choice = builder_.CreateSwitch(tag, done_block);
        for (std::uint32_t at = 0; at < cases.size(); ++at) {
            const std::vector<ir::TypeId>& payloads = cases[at].payloads;
            if (std::ranges::none_of(
                    payloads, [this](ir::TypeId type) { return program_->cleanup.needs(type); })) {
                continue;
            }
            llvm::BasicBlock* const chosen = new_block("case");
            choice->addCase(llvm::ConstantInt::get(tag_type, at), chosen);
            builder_.SetInsertPoint(chosen);
            if (Done done = drop_payloads(id, at, payloads); !done) {
                return done;
            }
            builder_.CreateBr(done_block);
        }
        builder_.SetInsertPoint(done_block);
        return {};
    }

    [[nodiscard]] Done drop_payloads(ir::EnumId id, std::uint32_t of_case,
                                     const std::vector<ir::TypeId>& payloads) {
        for (auto at = static_cast<std::uint32_t>(payloads.size()); at > 0; --at) {
            if (Done done = drop_part(program_->layouts.payload_offset(id, of_case, at - 1),
                                      payloads[at - 1]);
                !done) {
                return done;
            }
        }
        return {};
    }

    // The elements that there are, and then the block, through the provider of the Vec.
    [[nodiscard]] Done drop_vec(ir::TypeId element) {
        llvm::Value* const vec = into_->getArg(0);
        const llvm::Align align{kWordBytes};
        llvm::Value* const data = builder_.CreateAlignedLoad(builder_.getPtrTy(), vec, align);
        llvm::Value* const length = builder_.CreateAlignedLoad(
            builder_.getInt64Ty(), offset_by(builder_, vec, offsetof(RtVec, length)), align);
        Done done = drop_elements(*program_, builder_, data, length, element);
        const ir::TypeLayout layout = program_->layouts.of(element);
        const llvm::FunctionCallee release = program_->out->getOrInsertFunction(
            "nex_rt_vec_release", builder_.getVoidTy(), builder_.getPtrTy(), builder_.getInt64Ty(),
            builder_.getInt64Ty());
        builder_.CreateCall(release,
                            {vec, builder_.getInt64(layout.size), builder_.getInt64(layout.align)});
        return done;
    }

    Program* program_;
    ir::TypeId type_;
    llvm::Function* into_;
    llvm::IRBuilder<> builder_;
};

// PHINode::addIncoming, through the C API: where clang-tidy's analyzer inlines the C++ call, it
// reports the operands that LLVM keeps before a PHI as out of bounds, inside LLVM's own header.
// NOLINTNEXTLINE(misc-const-correctness): LLVM changes all three through their C handles
void add_incoming(llvm::PHINode* phi, llvm::Value* value, llvm::BasicBlock* from) {
    LLVMValueRef incoming = llvm::wrap(value);
    LLVMBasicBlockRef block = llvm::wrap(from);
    LLVMAddIncoming(llvm::wrap(phi), &incoming, &block, 1);
}

}  // namespace

Done drop_elements(Program& program, llvm::IRBuilder<>& builder, llvm::Value* first,
                   llvm::Value* count, ir::TypeId element) {
    if (!program.cleanup.needs(element)) {
        return {};
    }
    llvm::BasicBlock* const before = builder.GetInsertBlock();
    const auto new_block = [&](const char* name) {
        return llvm::BasicBlock::Create(builder.getContext(), name, before->getParent());
    };
    llvm::BasicBlock* const check = new_block("check");
    llvm::BasicBlock* const next = new_block("element");
    llvm::BasicBlock* const done_block = new_block("done");
    builder.CreateBr(check);

    builder.SetInsertPoint(check);
    llvm::PHINode* const left = builder.CreatePHI(builder.getInt64Ty(), 2, "left");
    add_incoming(left, count, before);
    builder.CreateCondBr(builder.CreateICmpEQ(left, builder.getInt64(0)), done_block, next);

    builder.SetInsertPoint(next);
    llvm::Value* const index = builder.CreateSub(left, builder.getInt64(1), "index");
    const std::uint64_t stride = program.layouts.of(element).size;
    llvm::Value* const address = builder.CreateGEP(
        builder.getInt8Ty(), first, builder.CreateMul(index, builder.getInt64(stride)));
    Done done = drop_value(program, builder, address, element);
    add_incoming(left, index, builder.GetInsertBlock());
    builder.CreateBr(check);

    builder.SetInsertPoint(done_block);
    return done;
}

Done drop_value(Program& program, llvm::IRBuilder<>& builder, llvm::Value* address,
                ir::TypeId type) {
    if (!program.cleanup.needs(type)) {
        return {};
    }
    const ir::TypeKind kind = program.module->types.get(type).kind;
    if (kind == ir::TypeKind::string) {
        return not_lowered("the cleanup of a String");
    }
    if (kind != ir::TypeKind::file) {
        builder.CreateCall(drop_function(program, type), {address});
        return {};
    }
    const llvm::FunctionCallee drop = program.out->getOrInsertFunction(
        "nex_rt_file_drop", builder.getVoidTy(), builder.getPtrTy());
    builder.CreateCall(drop, {builder.CreateAlignedLoad(builder.getPtrTy(), address,
                                                        llvm::Align{kWordBytes}, "file")});
    return {};
}

Done define_drops(Program& program) {
    while (!program.undefined_drops.empty()) {
        const ir::TypeId type = program.undefined_drops.back();
        program.undefined_drops.pop_back();
        if (Done done = DropEmitter(program, type).run(); !done) {
            return done;
        }
    }
    return {};
}

Done FunctionEmitter::lower(const ir::Drop& drop) {
    return locate(drop.place).and_then([&](const Located& at) {
        return drop_value(*program_, builder_, at.address, at.type);
    });
}

}  // namespace nex::native
