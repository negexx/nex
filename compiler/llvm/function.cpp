#include "llvm/function.hpp"

#include "ir/ir.hpp"
#include "ir/layout.hpp"
#include "llvm/lines.hpp"
#include "llvm/symbols.hpp"

#include <llvm-c/Core.h>
#include <llvm/ADT/ArrayRef.h>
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

#include <array>
#include <cstddef>
#include <cstdint>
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

// The LLVM type of a function: a pointer to the result where that is in memory, and then the
// scalars of each parameter, or the address of one in memory.
[[nodiscard]] std::expected<llvm::FunctionType*, std::string>
signature_of(const ir::Module& module, const ir::Function& function, llvm::LLVMContext& context) {
    llvm::Type* const pointer = llvm::PointerType::getUnqual(context);
    llvm::SmallVector<llvm::Type*> parameters;
    const ir::TypeKind given = module.types.get(function.result_type).kind;
    const auto results = scalars_of(context, given);
    if (!results) {
        return std::unexpected(results.error());
    }
    if (is_in_memory(given)) {
        parameters.push_back(pointer);
    }
    for (const ir::SlotId slot : function.parameters) {
        const ir::TypeKind kind = module.types.get(function.slots[slot.index].type).kind;
        const auto scalars = scalars_of(context, kind);
        if (!scalars) {
            return std::unexpected(scalars.error());
        }
        if (is_in_memory(kind)) {
            parameters.push_back(pointer);
        }
        parameters.append(scalars->begin(), scalars->end());
    }
    llvm::Type* result = llvm::Type::getVoidTy(context);
    if (results->size() == 1) {
        result = results->front();
    } else if (!results->empty()) {
        result = llvm::StructType::get(context, *results);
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

// ----- Values -----

std::expected<llvm::SmallVector<llvm::Type*, 2>, std::string> scalars_of(llvm::LLVMContext& context,
                                                                         ir::TypeKind kind) {
    using enum ir::TypeKind;
    using Types = llvm::SmallVector<llvm::Type*, 2>;
    if (ir::is_integer(kind)) {
        return Types{llvm::Type::getIntNTy(context, ir::bit_width(kind))};
    }
    switch (kind) {
        case boolean:
            return Types{llvm::Type::getInt8Ty(context)};
        case reference:
        case file:
            return Types{llvm::PointerType::getUnqual(context)};
        case view:
        case view_mut:
        case str:
            return Types{llvm::PointerType::getUnqual(context), llvm::Type::getInt64Ty(context)};
        case vec:
            return not_lowered("a Vec");
        case ir::TypeKind::string:
            return not_lowered("a String");
        case ir::TypeKind::allocator:
            return not_lowered("an Allocator");
        default:
            return Types{};  // void, and what is in memory
    }
}

llvm::Value* offset_by(llvm::IRBuilder<>& builder, llvm::Value* address, std::uint64_t bytes) {
    return bytes == 0 ? address
                      : builder.CreateGEP(builder.getInt8Ty(), address, builder.getInt64(bytes));
}

Scalars load_scalars(llvm::IRBuilder<>& builder, llvm::ArrayRef<llvm::Type*> types,
                     llvm::Value* address, std::uint32_t align) {
    Scalars scalars;
    for (const auto [at, type] : std::views::enumerate(types)) {
        llvm::Value* const from =
            offset_by(builder, address, static_cast<std::uint64_t>(at) * kWordBytes);
        scalars.push_back(
            builder.CreateAlignedLoad(type, from, llvm::Align{align}, address->getName()));
    }
    return scalars;
}

void store_scalars(llvm::IRBuilder<>& builder, llvm::ArrayRef<llvm::Value*> scalars,
                   llvm::Value* address, std::uint32_t align) {
    for (const auto [at, scalar] : std::views::enumerate(scalars)) {
        builder.CreateAlignedStore(
            scalar, offset_by(builder, address, static_cast<std::uint64_t>(at) * kWordBytes),
            llvm::Align{align});
    }
}

Scalars call_function(llvm::IRBuilder<>& builder, llvm::Function* callee,
                      llvm::ArrayRef<llvm::Value*> arguments, llvm::Value* result) {
    llvm::SmallVector<llvm::Value*> all;
    if (result != nullptr) {
        all.push_back(result);
    }
    all.append(arguments.begin(), arguments.end());
    llvm::Value* const given = builder.CreateCall(callee, all);
    if (given->getType()->isVoidTy()) {
        return {};
    }
    if (!given->getType()->isStructTy()) {
        return {given};
    }
    return {extract(builder, given, 0), extract(builder, given, 1)};
}

// This goes through LLVM's C interface, as clang-tidy takes the way that the inline C++ one finds
// the operand of its instruction for an access out of bounds.
llvm::Value* extract(const llvm::IRBuilder<>& builder, const llvm::Value* pair, unsigned index) {
    return llvm::unwrap(LLVMBuildExtractValue(llvm::wrap(&builder), llvm::wrap(pair), index, ""));
}

// ----- Functions -----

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

FunctionEmitter::FunctionEmitter(Program& program, ir::FunctionId id)
    : program_{&program}, from_{&program.module->functions[id.index]},
      into_{program.functions[id.index]}, builder_{program.out->getContext()} {}

Done FunctionEmitter::run() {
    if (const Done done = add_entry(); !done) {
        return fault_in(*from_, done.error());
    }
    if (program_->lines != nullptr) {
        scope_ = program_->lines->describe(*into_, from_->name, from_->span);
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
        const auto made = allocate(slot.type, slot.name);
        if (!made) {
            return std::unexpected(made.error());
        }
        slots_.push_back(*made);
    }
    if (Done done = take_parameters(); !done) {
        return done;
    }
    blocks_.reserve(from_->blocks.size());
    for (std::size_t at = 0; at < from_->blocks.size(); ++at) {
        blocks_.push_back(new_block("block"));
    }
    builder_.CreateBr(blocks_.front());
    return {};
}

// What is in memory is the caller's, so it is copied.
Done FunctionEmitter::take_parameters() {
    unsigned next = is_in_memory(kind_of(from_->result_type)) ? 1 : 0;
    for (const ir::SlotId parameter : from_->parameters) {
        llvm::Value* const slot = slots_[parameter.index];
        const ir::TypeId type = type_of(parameter);
        if (is_in_memory(kind_of(type))) {
            if (Done done = copy_value(slot, into_->getArg(next), type); !done) {
                return done;
            }
            ++next;
            continue;
        }
        const auto types = scalars_of(builder_.getContext(), kind_of(type));
        if (!types) {
            return std::unexpected(types.error());
        }
        Scalars scalars;
        for (std::size_t at = 0; at < types->size(); ++at) {
            scalars.push_back(into_->getArg(next));
            ++next;
        }
        store_to(slot, type, scalars);
    }
    return {};
}

llvm::BasicBlock* FunctionEmitter::new_block(const char* name) {
    return llvm::BasicBlock::Create(builder_.getContext(), name, into_);
}

void FunctionEmitter::locate_code(Span span) {
    if (scope_ != nullptr) {
        builder_.SetCurrentDebugLocation(program_->lines->at(scope_, span));
    }
}

// ----- Slots -----

ir::TypeKind FunctionEmitter::kind_of(ir::TypeId type) const {
    return program_->module->types.get(type).kind;
}

ir::TypeId FunctionEmitter::type_of(ir::SlotId slot) const { return from_->slots[slot.index].type; }

ir::TypeKind FunctionEmitter::kind_of(ir::SlotId slot) const { return kind_of(type_of(slot)); }

// One scalar has its own type. Any other value is bytes, of the size and alignment of its layout.
std::expected<llvm::AllocaInst*, std::string> FunctionEmitter::allocate(ir::TypeId type,
                                                                        const std::string& name) {
    const auto scalars = scalars_of(builder_.getContext(), kind_of(type));
    if (!scalars) {
        return std::unexpected(scalars.error());
    }
    const ir::TypeLayout layout = program_->layouts.of(type);
    if (layout.too_large || layout.size > kMostObjectBytes) {
        return std::unexpected("a value is too large for the native backend");
    }
    llvm::Type* const held = scalars->size() == 1
                                 ? scalars->front()
                                 : llvm::ArrayType::get(builder_.getInt8Ty(), layout.size);
    llvm::AllocaInst* const made = builder_.CreateAlloca(held, nullptr, name);
    made->setAlignment(llvm::Align{layout.align});
    return made;
}

std::expected<llvm::Value*, std::string> FunctionEmitter::temporary(ir::TypeId type) {
    if (const auto found = temporaries_.find(type); found != temporaries_.end()) {
        return found->second;
    }
    const llvm::IRBuilder<>::InsertPointGuard back(builder_);
    llvm::BasicBlock& entry = into_->getEntryBlock();
    builder_.SetInsertPoint(&entry, entry.begin());
    const auto made = allocate(type, "made");
    if (!made) {
        return std::unexpected(made.error());
    }
    temporaries_.emplace(type, *made);
    return *made;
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

std::expected<Scalars, std::string> FunctionEmitter::load_from(llvm::Value* address,
                                                               ir::TypeId type) {
    return scalars_of(builder_.getContext(), kind_of(type)).transform([&](const auto& types) {
        return load_scalars(builder_, types, address, program_->layouts.of(type).align);
    });
}

void FunctionEmitter::store_to(llvm::Value* address, ir::TypeId type,
                               llvm::ArrayRef<llvm::Value*> scalars) {
    store_scalars(builder_, scalars, address, program_->layouts.of(type).align);
}

// Two payloads of one enum may overlap, so this is no memcpy.
Done FunctionEmitter::copy_value(llvm::Value* to, llvm::Value* from, ir::TypeId type) {
    if (is_in_memory(kind_of(type))) {
        const ir::TypeLayout layout = program_->layouts.of(type);
        if (layout.size != 0) {
            const llvm::Align align{layout.align};
            builder_.CreateMemMove(to, align, from, align, layout.size);
        }
        return {};
    }
    return load_from(from, type).transform([&](const Scalars& scalars) {
        store_to(to, type, scalars);
    });
}

// ----- Blocks -----

Done FunctionEmitter::lower(const ir::Block& block) {
    for (const ir::Instruction& instruction : block.instructions) {
        if (Done done = lower(instruction); !done) {
            return done;
        }
    }
    locate_code(block.terminator_span);
    return finish(block.terminator);
}

Done FunctionEmitter::lower(const ir::Instruction& instruction) {
    span_ = instruction.span;
    site_ = nullptr;
    locate_code(instruction.span);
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
        return give_back();
    } else if (std::holds_alternative<ir::Unreachable>(terminator)) {
        stop();
    } else if (const auto* test = std::get_if<ir::CaseTest>(&terminator)) {
        return finish(*test);
    } else {
        return std::unexpected("a block has no terminator");
    }
    return {};
}

Done FunctionEmitter::finish(const ir::CaseTest& test) {
    return locate(test.place).transform([&](const Located& at) {
        const ir::EnumId of = program_->module->types.get(at.type).enumeration;
        llvm::Type* const type = tag_type(of);
        llvm::Value* const tag = builder_.CreateAlignedLoad(
            type, at.address, llvm::Align{program_->layouts.of(at.type).align}, "tag");
        builder_.CreateCondBr(
            builder_.CreateICmpEQ(tag, llvm::ConstantInt::get(type, test.case_index)),
            blocks_[test.on_match.index], blocks_[test.on_other.index]);
    });
}

// Returns, with the value of the result slot.
Done FunctionEmitter::give_back() {
    if (!from_->result) {
        builder_.CreateRetVoid();
        return {};
    }
    const ir::TypeId type = from_->result_type;
    llvm::Value* const slot = slots_[from_->result->index];
    if (is_in_memory(kind_of(type))) {
        Done done = copy_value(into_->getArg(0), slot, type);
        builder_.CreateRetVoid();
        return done;
    }
    const auto scalars = load_from(slot, type);
    if (!scalars) {
        return std::unexpected(scalars.error());
    }
    if (scalars->size() == 1) {
        builder_.CreateRet(scalars->front());
        return {};
    }
    builder_.CreateAggregateRet(*scalars);
    return {};
}

// ----- Copies and calls -----

Done FunctionEmitter::lower(const ir::Copy& copy) {
    const auto dst = locate(copy.dst);
    const auto source = locate(copy.source);
    if (!dst || !source) {
        return std::unexpected(dst ? source.error() : dst.error());
    }
    return copy_value(dst->address, source->address, dst->type);
}

// What the source holds afterwards is never read: the checker saw to that.
Done FunctionEmitter::lower(const ir::Move& move) {
    return lower(ir::Copy{.dst = move.dst, .source = move.source});
}

Done FunctionEmitter::lower(const ir::Call& call) {
    Located dst;
    llvm::Value* result = nullptr;  // where the callee writes a result in memory
    if (call.dst) {
        const auto found = locate(*call.dst);
        if (!found) {
            return std::unexpected(found.error());
        }
        dst = *found;
        if (is_in_memory(kind_of(dst.type))) {
            const auto made = temporary(dst.type);
            if (!made) {
                return std::unexpected(made.error());
            }
            result = *made;
        }
    }
    llvm::SmallVector<llvm::Value*> arguments;
    for (const ir::SlotId argument : call.arguments) {
        llvm::Value* const slot = slots_[argument.index];
        if (is_in_memory(kind_of(argument))) {
            arguments.push_back(slot);
            continue;
        }
        const auto scalars = load_from(slot, type_of(argument));
        if (!scalars) {
            return std::unexpected(scalars.error());
        }
        arguments.append(scalars->begin(), scalars->end());
    }
    const Scalars given =
        call_function(builder_, program_->functions[call.callee.index], arguments, result);
    if (result != nullptr) {
        return copy_value(dst.address, result, dst.type);
    }
    if (call.dst) {
        store_to(dst.address, dst.type, given);
    }
    return {};
}

}  // namespace nex::native
