// The C main of a hosted program, which calls the entry of the module and turns what it gives into
// the status of the process.
#include "ir/ir.hpp"
#include "ir/layout.hpp"
#include "llvm/function.hpp"

#include <llvm/ADT/SmallVector.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constant.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalValue.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>
#include <llvm/Support/Alignment.h>
#include <llvm/Support/CodeGen.h>

#include <cstdint>
#include <expected>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace nex::native {
namespace {

// The name as it is declared, without its module. That of a built-in type with arguments, such as
// Option<a.E>, stays as it is.
[[nodiscard]] std::string_view declared_name(std::string_view name) {
    return name.contains('<') ? name : name.substr(name.rfind('.') + 1);
}

// The type of an error, with the names of its module as declared. An error holds no view, and one
// that holds a String is refused when its cleanup is built.
[[nodiscard]] std::string type_name(const ir::Module& module, ir::TypeId id) {
    std::string before;
    std::string after;
    bool in_vec = false;  // a built-in type with arguments keeps the modules of their names
    const auto shown = [&in_vec](std::string_view name) {
        return in_vec ? name : declared_name(name);
    };
    // An element type was made before the type that has it, so the loop ends.
    while (true) {
        const ir::Type& type = module.types.get(id);
        const auto named = [&](std::string_view name) {
            return std::format("{}{}{}", before, name, after);
        };
        switch (type.kind) {
            case ir::TypeKind::array:
                before += '[';
                after.insert(0, std::format("; {}]", type.length));
                id = type.element;
                continue;
            case ir::TypeKind::vec:
                in_vec = true;
                before += "Vec<";
                after.insert(0, ">");
                id = type.element;
                continue;
            case ir::TypeKind::allocator:
                return named("Allocator");
            case ir::TypeKind::structure:
                return named(shown(module.structs[type.structure.index].name));
            case ir::TypeKind::enumeration:
                return named(shown(module.enums[type.enumeration.index].name));
            case ir::TypeKind::boolean:
                return named("bool");
            case ir::TypeKind::file:
                return named("File");
            case ir::TypeKind::isize:
                return named("isize");
            case ir::TypeKind::usize:
                return named("usize");
            default:
                return named(std::format("{}{}", ir::is_signed(type.kind) ? 'i' : 'u',
                                         ir::bit_width(type.kind)));
        }
    }
}

// Builds that function.
class MainEmitter {
public:
    MainEmitter(Program& program, const ir::Function& entry, llvm::Function* called)
        : program_{&program}, entry_{&entry}, called_{called},
          into_{llvm::Function::Create(
              llvm::FunctionType::get(llvm::Type::getInt32Ty(program.out->getContext()), false),
              llvm::GlobalValue::ExternalLinkage, "main", *program.out)},
          builder_{program.out->getContext()} {
        into_->setUWTableKind(llvm::UWTableKind::Default);
    }

    [[nodiscard]] Done run() {
        builder_.SetInsertPoint(new_block("entry"));
        const ir::TypeKind kind = program_->module->types.get(entry_->result_type).kind;
        if (kind == ir::TypeKind::enumeration) {
            return call_with_error();
        }
        const Scalars given = call_function(builder_, called_, {}, nullptr);
        builder_.CreateRet(kind == ir::TypeKind::i32 ? given.front() : builder_.getInt32(0));
        return {};
    }

private:
    [[nodiscard]] llvm::BasicBlock* new_block(const char* name) {
        return llvm::BasicBlock::Create(builder_.getContext(), name, into_);
    }

    // Of an entry that gives a Result without a value.
    [[nodiscard]] Done call_with_error() {
        const ir::EnumId of = program_->module->types.get(entry_->result_type).enumeration;
        const ir::TypeLayout layout = program_->layouts.of(entry_->result_type);
        if (layout.too_large || layout.size > kMostObjectBytes) {
            return std::unexpected("the error of main is too large for the native backend");
        }
        llvm::AllocaInst* const result = builder_.CreateAlloca(
            llvm::ArrayType::get(builder_.getInt8Ty(), layout.size), nullptr, "result");
        result->setAlignment(llvm::Align{layout.align});
        std::ignore = call_function(builder_, called_, {}, result);

        llvm::Value* const tag = load_tag(result, of, layout.align);
        llvm::BasicBlock* const succeeded = new_block("succeeded");
        llvm::BasicBlock* const failed = new_block("failed");
        builder_.CreateCondBr(
            builder_.CreateICmpEQ(tag, llvm::ConstantInt::get(tag->getType(), ir::kResultOk)),
            succeeded, failed);
        builder_.SetInsertPoint(succeeded);
        builder_.CreateRet(builder_.getInt32(0));

        builder_.SetInsertPoint(failed);
        const std::vector<ir::TypeId>& error =
            program_->module->enums[of.index].cases[ir::kResultErr].payloads;
        Done done;
        if (error.empty()) {
            report(name_constant("void"));  // an error of void has no payload
        } else {
            done = take_error(offset_by(builder_, result,
                                        program_->layouts.payload_offset(of, ir::kResultErr, 0)),
                              error.front());
        }
        builder_.CreateRet(builder_.getInt32(1));
        return done;
    }

    // The name is read first, as nothing may read a value that is cleaned up.
    [[nodiscard]] Done take_error(llvm::Value* error, ir::TypeId type) {
        const ir::Type& made = program_->module->types.get(type);
        const Scalars name = made.kind == ir::TypeKind::enumeration
                                 ? case_name(error, type, made.enumeration)
                                 : name_constant(type_name(*program_->module, type));
        if (Done done = drop_value(*program_, builder_, error, type); !done) {
            return done;
        }
        report(name);
        return {};
    }

    // nex_rt_report_error of runtime/nex_rt.hpp.
    void report(const Scalars& name) {
        const llvm::FunctionCallee reported =
            program_->out->getOrInsertFunction("nex_rt_report_error", builder_.getVoidTy(),
                                               builder_.getPtrTy(), builder_.getInt64Ty());
        builder_.CreateCall(reported, name);
    }

    [[nodiscard]] llvm::Value* load_tag(llvm::Value* address, ir::EnumId of, std::uint32_t align) {
        return builder_.CreateAlignedLoad(builder_.getIntNTy(program_->layouts.tag_bytes(of) * 8),
                                          address, llvm::Align{align}, "tag");
    }

    // The scalars of a str.
    [[nodiscard]] Scalars name_constant(std::string_view name) {
        return {text_data(*program_, name), builder_.getInt64(name.size())};
    }

    // The name of the active case, from a table of the names of all cases.
    [[nodiscard]] Scalars case_name(llvm::Value* error, ir::TypeId type, ir::EnumId of) {
        const std::string enum_name = type_name(*program_->module, type);
        llvm::StructType* const row =
            llvm::StructType::get(builder_.getPtrTy(), builder_.getInt64Ty());
        llvm::SmallVector<llvm::Constant*> rows;
        for (const ir::Case& each : program_->module->enums[of.index].cases) {
            const std::string name = std::format("{}.{}", enum_name, each.name);
            rows.push_back(llvm::ConstantStruct::get(row, text_data(*program_, name),
                                                     builder_.getInt64(name.size())));
        }
        llvm::ArrayType* const table_type = llvm::ArrayType::get(row, rows.size());
        auto made = std::make_unique<llvm::GlobalVariable>(
            table_type, true, llvm::GlobalValue::PrivateLinkage,
            llvm::ConstantArray::get(table_type, rows), "error_names");
        made->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
        llvm::GlobalVariable* const table = made.release();  // the module owns it from here
        program_->out->insertGlobalVariable(table);
        llvm::Value* const tag = load_tag(error, of, program_->layouts.of(type).align);
        llvm::Value* const chosen =
            builder_.CreateGEP(row, table, builder_.CreateZExt(tag, builder_.getInt64Ty()), "name");
        return load_scalars(builder_, {builder_.getPtrTy(), builder_.getInt64Ty()}, chosen,
                            std::uint32_t{kWordBytes});
    }

    Program* program_;
    const ir::Function* entry_;
    llvm::Function* called_;
    llvm::Function* into_;
    llvm::IRBuilder<> builder_;
};

}  // namespace

Done define_main(Program& program) {
    if (!program.module->entry) {
        return std::unexpected("the module has no entry to start at");
    }
    for (llvm::Function* const function : program.functions) {
        function->setLinkage(llvm::GlobalValue::InternalLinkage);
    }
    const std::uint32_t entry = program.module->entry->index;
    return MainEmitter(program, program.module->functions[entry], program.functions[entry]).run();
}

}  // namespace nex::native
