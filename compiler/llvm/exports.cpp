// The functions that C calls (ADR 0035). Each checks what C gives, calls the Nex function and turns
// its Result into a status. Nothing here has a flag or attribute by which LLVM may assume more of
// an argument than C has promised.
#include "ir/c_signature.hpp"
#include "ir/ir.hpp"
#include "ir/layout.hpp"
#include "llvm/function.hpp"
#include "llvm/lines.hpp"

#include <llvm/ADT/STLExtras.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalValue.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>
#include <llvm/Support/Alignment.h>
#include <llvm/Support/CodeGen.h>

#include <cstdint>
#include <expected>
#include <format>
#include <iterator>
#include <limits>
#include <tuple>

namespace nex::native {
namespace {

[[nodiscard]] llvm::Type* integer_type(llvm::LLVMContext& context, ir::TypeKind kind) {
    return llvm::Type::getIntNTy(context, ir::bit_width(kind));
}

[[nodiscard]] llvm::FunctionType* type_of(llvm::LLVMContext& context,
                                          const ir::CSignature& signature) {
    llvm::SmallVector<llvm::Type*> parameters;
    for (const ir::CParameter& parameter : signature.parameters) {
        const bool points = parameter.kind == ir::CParameterKind::view_data ||
                            parameter.kind == ir::CParameterKind::out;
        parameters.push_back(points ? llvm::PointerType::getUnqual(context)
                                    : integer_type(context, parameter.type));
    }
    llvm::Type* const result = signature.result == ir::TypeKind::void_type
                                   ? llvm::Type::getVoidTy(context)
                                   : integer_type(context, signature.result);
    return llvm::FunctionType::get(result, parameters, false);
}

// Builds the function of one export.
class ExportEmitter {
public:
    ExportEmitter(Program& program, const ir::Export& exported, const ir::CSignature& signature)
        : program_{&program}, signature_{&signature},
          from_{&program.module->functions[exported.function.index]},
          called_{program.functions[exported.function.index]},
          into_{llvm::Function::Create(type_of(program.out->getContext(), signature),
                                       llvm::GlobalValue::ExternalLinkage, signature.name,
                                       *program.out)},
          builder_{program.out->getContext()} {
        into_->setUWTableKind(llvm::UWTableKind::Default);
    }

    [[nodiscard]] Done run() {
        // LLVM gives a name that is taken a number.
        if (into_->getName() != signature_->name) {
            return std::unexpected(std::format("the symbol {} is taken", signature_->name));
        }
        for (const auto& [parameter, argument] :
             llvm::zip_equal(signature_->parameters, into_->args())) {
            argument.setName(parameter.name);
        }
        if (program_->lines != nullptr) {
            // The adapter has the line of the Nex function, so that a debugger steps through it.
            builder_.SetCurrentDebugLocation(program_->lines->at(
                program_->lines->describe(*into_, signature_->name, from_->span), from_->span));
        }
        builder_.SetInsertPoint(new_block("entry"));
        if (signature_->statuses) {
            call_with_status(*signature_->statuses);
            return {};
        }
        const Scalars given = call_function(builder_, called_, arguments(), nullptr);
        if (given.empty()) {
            builder_.CreateRetVoid();
        } else {
            builder_.CreateRet(given.front());
        }
        return {};
    }

private:
    [[nodiscard]] llvm::BasicBlock* new_block(const char* name) {
        return llvm::BasicBlock::Create(builder_.getContext(), name, into_);
    }

    [[nodiscard]] llvm::Value* status(std::int32_t code) {
        return llvm::ConstantInt::getSigned(builder_.getInt32Ty(), code);
    }

    // What the Nex function takes: all but `out`, as a view is two scalars there too.
    [[nodiscard]] llvm::SmallVector<llvm::Value*> arguments() {
        llvm::SmallVector<llvm::Value*> all;
        for (const auto& [parameter, argument] :
             llvm::zip_equal(signature_->parameters, into_->args())) {
            if (parameter.kind != ir::CParameterKind::out) {
                all.push_back(&argument);
            }
        }
        return all;
    }

    // The argument for `out`, or null where the function gives no value.
    [[nodiscard]] llvm::Value* out() const {
        const auto& parameters = signature_->parameters;
        const bool there = !parameters.empty() && parameters.back().kind == ir::CParameterKind::out;
        return there ? std::prev(into_->arg_end()) : nullptr;
    }

    // Whether an argument is one that the Nex function must not see. All of them are tested at
    // once, as no test reads memory.
    [[nodiscard]] llvm::Value* invalid() {
        llvm::Value* any = builder_.getFalse();
        if (llvm::Value* const pointer = out(); pointer != nullptr) {
            any = builder_.CreateIsNull(pointer);
        }
        llvm::Value* data = nullptr;  // of the view whose length comes next
        for (const auto& [parameter, argument] :
             llvm::zip_equal(signature_->parameters, into_->args())) {
            if (parameter.kind == ir::CParameterKind::view_data) {
                data = &argument;
            } else if (parameter.kind == ir::CParameterKind::view_length) {
                llvm::Value* const is_null = builder_.CreateIsNull(data);
                llvm::Value* const missing =
                    builder_.CreateAnd(is_null, builder_.CreateIsNotNull(&argument));
                llvm::Value* const too_long = builder_.CreateICmpUGT(
                    &argument, builder_.getInt64(std::numeric_limits<std::int64_t>::max()));
                any = builder_.CreateOr(builder_.CreateOr(any, missing), too_long);
            }
        }
        return any;
    }

    [[nodiscard]] llvm::Value* load_tag(llvm::Value* address, ir::EnumId of, std::uint32_t align) {
        return builder_.CreateAlignedLoad(builder_.getIntNTy(program_->layouts.tag_bytes(of) * 8),
                                          address, llvm::Align{align}, "tag");
    }

    // Of a function that gives a Result of an integer or void and of an enum without payloads.
    void call_with_status(const ir::CStatuses& statuses) {
        const ir::EnumId of = program_->module->types.get(from_->result_type).enumeration;
        const ir::TypeLayout layout = program_->layouts.of(from_->result_type);
        llvm::AllocaInst* const result = builder_.CreateAlloca(
            llvm::ArrayType::get(builder_.getInt8Ty(), layout.size), nullptr, "result");
        result->setAlignment(llvm::Align{layout.align});

        llvm::BasicBlock* const refused = new_block("refused");
        llvm::BasicBlock* const accepted = new_block("accepted");
        llvm::BasicBlock* const succeeded = new_block("succeeded");
        llvm::BasicBlock* const failed = new_block("failed");
        builder_.CreateCondBr(invalid(), refused, accepted);

        builder_.SetInsertPoint(refused);
        builder_.CreateRet(status(statuses.invalid_argument));

        builder_.SetInsertPoint(accepted);
        std::ignore = call_function(builder_, called_, arguments(), result);
        llvm::Value* const tag = load_tag(result, of, layout.align);
        builder_.CreateCondBr(
            builder_.CreateICmpEQ(tag, llvm::ConstantInt::get(tag->getType(), ir::kResultOk)),
            succeeded, failed);

        builder_.SetInsertPoint(succeeded);
        if (llvm::Value* const pointer = out(); pointer != nullptr) {
            copy_payload(result, of, pointer);
        }
        builder_.CreateRet(status(ir::kStatusSuccess));

        builder_.SetInsertPoint(failed);
        const ir::TypeId error =
            program_->module->enums[of.index].cases[ir::kResultErr].payloads.front();
        llvm::Value* const index = load_tag(payload(result, of, ir::kResultErr), statuses.error,
                                            program_->layouts.of(error).align);
        // The statuses of the errors follow that of a success, in the order of the cases.
        builder_.CreateRet(builder_.CreateAdd(builder_.CreateZExt(index, builder_.getInt32Ty()),
                                              status(ir::kStatusSuccess + 1)));
    }

    // The one payload of a case of the Result.
    [[nodiscard]] llvm::Value* payload(llvm::Value* result, ir::EnumId of, std::uint32_t of_case) {
        return offset_by(builder_, result, program_->layouts.payload_offset(of, of_case, 0));
    }

    void copy_payload(llvm::Value* result, ir::EnumId of, llvm::Value* to) {
        const ir::TypeId type =
            program_->module->enums[of.index].cases[ir::kResultOk].payloads.front();
        const std::uint32_t align = program_->layouts.of(type).align;
        llvm::Type* const held =
            integer_type(builder_.getContext(), signature_->parameters.back().type);
        store_scalars(builder_,
                      load_scalars(builder_, held, payload(result, of, ir::kResultOk), align), to,
                      align);
    }

    Program* program_;
    const ir::CSignature* signature_;
    const ir::Function* from_;
    llvm::Function* called_;
    llvm::Function* into_;
    llvm::IRBuilder<> builder_;
};

}  // namespace

Done define_exports(Program& program) {
    for (const ir::Export& exported : program.module->exports) {
        const auto signature = ir::c_signature(*program.module, exported);
        if (!signature) {
            return std::unexpected(
                std::format("the export {}: {}", exported.name, signature.error()));
        }
        if (Done done = ExportEmitter(program, exported, *signature).run(); !done) {
            return done;
        }
    }
    return {};
}

}  // namespace nex::native
