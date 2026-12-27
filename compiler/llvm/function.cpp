#include "llvm/function.hpp"

#include "ir/ir.hpp"
#include "llvm/symbols.hpp"

#include <llvm/ADT/SmallVector.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalValue.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>
#include <llvm/Support/CodeGen.h>

#include <array>
#include <cstddef>
#include <expected>
#include <format>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace nex::native {
namespace {

// The words of the IR printer, in the order of the variants.
constexpr std::array<std::string_view, std::variant_size_v<ir::InstructionData>> kInstructionNames{
    "const",        "copy",        "move",           "unary",        "binary",    "compare",
    "convert",      "ref",         "view",           "subview",      "len",       "check_index",
    "check_range",  "check_bound", "check_boundary", "check_assert", "aggregate", "call",
    "call_builtin", "set_case",    "drop",           "fail_test"};

[[nodiscard]] constexpr std::string_view name_at(std::span<const std::string_view> names,
                                                 std::size_t index) noexcept {
    return names[index];
}

// The LLVM type of a value in memory and in a call. Only a result can be void.
[[nodiscard]] std::expected<llvm::Type*, std::string> type_of(llvm::LLVMContext& context,
                                                              ir::TypeKind kind) {
    using enum ir::TypeKind;
    if (ir::is_integer(kind)) {
        return llvm::Type::getIntNTy(context, ir::bit_width(kind));
    }
    switch (kind) {
        case boolean:
            return llvm::Type::getInt8Ty(context);
        case array:
            return not_lowered("an array");
        case view:
            return not_lowered("a View");
        case view_mut:
            return not_lowered("a ViewMut");
        case str:
            return not_lowered("a str");
        case reference:
            return not_lowered("a reference");
        case structure:
            return not_lowered("a struct");
        case enumeration:
            return not_lowered("an enum");
        case buffer:
            return not_lowered("a Buffer");
        case ir::TypeKind::string:
            return not_lowered("a String");
        case file:
            return not_lowered("a File");
        default:
            return not_lowered("a slot of void");
    }
}

[[nodiscard]] std::expected<llvm::FunctionType*, std::string>
signature_of(const ir::Module& module, const ir::Function& function, llvm::LLVMContext& context) {
    const auto type = [&](ir::TypeId id) { return type_of(context, module.types.get(id).kind); };
    llvm::SmallVector<llvm::Type*> parameters;
    for (const ir::SlotId slot : function.parameters) {
        const auto parameter = type(function.slots[slot.index].type);
        if (!parameter) {
            return std::unexpected(parameter.error());
        }
        parameters.push_back(*parameter);
    }
    llvm::Type* result = llvm::Type::getVoidTy(context);
    if (function.result) {
        const auto given = type(function.result_type);
        if (!given) {
            return std::unexpected(given.error());
        }
        result = *given;
    }
    return llvm::FunctionType::get(result, parameters, false);
}

[[nodiscard]] std::unexpected<std::string> fault_in(const ir::Function& function,
                                                    std::string_view why) {
    return std::unexpected(std::format("{}: {}", function.name, why));
}

}  // namespace

std::unexpected<std::string> not_lowered(std::string_view what) {
    return std::unexpected(std::format("the native backend does not lower {} yet", what));
}

Done declare_functions(Program& program) {
    const std::vector<ir::Function>& functions = program.module->functions;
    const std::vector<std::string> symbols = symbols_of(functions);
    for (const auto& [function, symbol] : std::views::zip(functions, symbols)) {
        if (function.blocks.empty()) {
            return fault_in(function, not_lowered("a function without a body").error());
        }
        const auto type = signature_of(*program.module, function, program.out->getContext());
        if (!type) {
            return fault_in(function, type.error());
        }
        llvm::Function* const declared =
            llvm::Function::Create(*type, llvm::GlobalValue::ExternalLinkage, symbol, *program.out);
        // Windows unwinds a call stack by these tables, also for a debugger.
        declared->setUWTableKind(llvm::UWTableKind::Default);
        program.functions.push_back(declared);
    }
    return {};
}

FunctionEmitter::FunctionEmitter(const Program& program, ir::FunctionId id)
    : program_{&program}, from_{&program.module->functions[id.index]},
      into_{program.functions[id.index]}, builder_{program.out->getContext()} {}

Done FunctionEmitter::run() {
    if (const Done done = add_entry(); !done) {
        return fault_in(*from_, done.error());
    }
    for (const auto& [block, into] : std::views::zip(from_->blocks, blocks_)) {
        builder_.SetInsertPoint(into);
        if (const Done done = lower(block); !done) {
            return fault_in(*from_, done.error());
        }
    }
    return {};
}

// The slots are made in a block of their own, as the first block of the IR can be jumped to.
Done FunctionEmitter::add_entry() {
    builder_.SetInsertPoint(new_block("entry"));
    slots_.reserve(from_->slots.size());
    for (const ir::Slot& slot : from_->slots) {
        const auto type =
            type_of(builder_.getContext(), program_->module->types.get(slot.type).kind);
        if (!type) {
            return std::unexpected(type.error());
        }
        slots_.push_back(builder_.CreateAlloca(*type, nullptr, slot.name));
    }
    for (const auto [at, parameter] : std::views::enumerate(from_->parameters)) {
        store(parameter, into_->getArg(static_cast<unsigned>(at)));
    }
    blocks_.reserve(from_->blocks.size());
    for (std::size_t at = 0; at < from_->blocks.size(); ++at) {
        blocks_.push_back(new_block("block"));
    }
    builder_.CreateBr(blocks_.front());
    return {};
}

llvm::BasicBlock* FunctionEmitter::new_block(const char* name) {
    return llvm::BasicBlock::Create(builder_.getContext(), name, into_);
}

// ----- Slots -----

ir::TypeKind FunctionEmitter::kind_of(ir::SlotId slot) const {
    return program_->module->types.get(from_->slots[slot.index].type).kind;
}

std::expected<ir::SlotId, std::string> FunctionEmitter::slot_of(const ir::Place& place) {
    const auto* const slot = std::get_if<ir::SlotId>(&place.root);
    if (slot == nullptr) {
        return not_lowered("a global");
    }
    if (!place.steps.empty()) {
        return not_lowered("a part of a value");
    }
    return *slot;
}

llvm::Value* FunctionEmitter::load(ir::SlotId slot) {
    llvm::AllocaInst* const from = slots_[slot.index];
    return builder_.CreateLoad(from->getAllocatedType(), from, from->getName());
}

llvm::Value* FunctionEmitter::load_bool(ir::SlotId slot) {
    return builder_.CreateTrunc(load(slot), builder_.getInt1Ty());
}

void FunctionEmitter::store(ir::SlotId slot, llvm::Value* value) {
    builder_.CreateStore(value, slots_[slot.index]);
}

void FunctionEmitter::store_bool(ir::SlotId slot, llvm::Value* value) {
    store(slot, builder_.CreateZExt(value, builder_.getInt8Ty()));
}

// ----- Blocks -----

Done FunctionEmitter::lower(const ir::Block& block) {
    for (const ir::Instruction& instruction : block.instructions) {
        if (Done done = lower(instruction); !done) {
            return done;
        }
    }
    return finish(block.terminator);
}

Done FunctionEmitter::lower(const ir::Instruction& instruction) {
    span_ = instruction.span;
    site_ = nullptr;
    return std::visit(
        [&](const auto& data) -> Done {
            if constexpr (requires { this->lower(data); }) {
                return lower(data);
            } else {
                return not_lowered(name_at(kInstructionNames, instruction.data.index()));
            }
        },
        instruction.data);
}

Done FunctionEmitter::finish(const ir::Terminator& terminator) {
    if (const auto* jump = std::get_if<ir::Jump>(&terminator)) {
        builder_.CreateBr(blocks_[jump->target.index]);
    } else if (const auto* branch = std::get_if<ir::Branch>(&terminator)) {
        builder_.CreateCondBr(load_bool(branch->condition), blocks_[branch->on_true.index],
                              blocks_[branch->on_false.index]);
    } else if (std::holds_alternative<ir::Return>(terminator)) {
        if (from_->result) {
            builder_.CreateRet(load(*from_->result));
        } else {
            builder_.CreateRetVoid();
        }
    } else if (std::holds_alternative<ir::Unreachable>(terminator)) {
        stop();
    } else {
        return not_lowered("case_test");
    }
    return {};
}

// ----- Copies and calls -----

Done FunctionEmitter::lower(const ir::Copy& copy) {
    const auto dst = slot_of(copy.dst);
    const auto source = slot_of(copy.source);
    if (!dst || !source) {
        return std::unexpected(dst ? source.error() : dst.error());
    }
    store(*dst, load(*source));
    return {};
}

// What the source holds afterwards is never read: the checker saw to that.
Done FunctionEmitter::lower(const ir::Move& move) {
    return lower(ir::Copy{.dst = move.dst, .source = move.source});
}

Done FunctionEmitter::lower(const ir::Call& call) {
    llvm::SmallVector<llvm::Value*> arguments;
    for (const ir::SlotId argument : call.arguments) {
        arguments.push_back(load(argument));
    }
    llvm::Value* const result =
        builder_.CreateCall(program_->functions[call.callee.index], arguments);
    if (!call.dst) {
        return {};
    }
    const auto dst = slot_of(*call.dst);
    if (!dst) {
        return std::unexpected(dst.error());
    }
    store(*dst, result);
    return {};
}

Done FunctionEmitter::lower(const ir::CallBuiltin& call) {
    return not_lowered(ir::to_string(call.builtin));
}

}  // namespace nex::native
