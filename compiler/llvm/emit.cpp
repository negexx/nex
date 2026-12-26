#include "ir/ir.hpp"
#include "llvm/native.hpp"
#include "llvm/target.hpp"
#include "runtime/nex_rt.hpp"
#include "support/source_map.hpp"

#include <llvm/ADT/APInt.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/IR/Attributes.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constant.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalValue.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Support/CodeGen.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <format>
#include <limits>
#include <memory>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::native {
namespace {

using Done = std::expected<void, std::string>;

// The exit status of a fault inside the compiler (EX_SOFTWARE).
constexpr int kInternalFault = 70;

void on_fatal_error(void* /*data*/, const char* reason, bool /*crash_report*/) {
    // Nothing here may allocate or fail: LLVM is in an unknown state.
    static_cast<void>(std::fputs("nex: fatal error in LLVM: ", stderr));
    static_cast<void>(std::fputs(reason, stderr));
    static_cast<void>(std::fputs("\n", stderr));
    std::_Exit(kInternalFault);
}

// LLVM holds one handler for the process. The first caller sets it.
void install_fatal_handler() {
    [[maybe_unused]] static const bool installed = [] {
        llvm::install_fatal_error_handler(on_fatal_error);
        return true;
    }();
}

// The words of the IR printer, in the order of the variants.
constexpr std::array<std::string_view, std::variant_size_v<ir::InstructionData>> kInstructionNames{
    "const",        "copy",        "move",           "unary",        "binary",    "compare",
    "convert",      "ref",         "view",           "subview",      "len",       "check_index",
    "check_range",  "check_bound", "check_boundary", "check_assert", "aggregate", "call",
    "call_builtin", "set_case",    "drop",           "fail_test"};
constexpr std::array<std::string_view, std::variant_size_v<ir::Terminator>> kTerminatorNames{
    "no terminator", "jump", "branch", "case_test", "return", "unreachable"};

[[nodiscard]] constexpr std::string_view name_at(std::span<const std::string_view> names,
                                                 std::size_t index) noexcept {
    return names[index];
}

constexpr bool is_identifier_byte(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

[[nodiscard]] constexpr std::uint32_t saturated(std::uint64_t number) noexcept {
    return static_cast<std::uint32_t>(
        std::min<std::uint64_t>(number, std::numeric_limits<std::uint32_t>::max()));
}

// Builds the LLVM module of an IR module. So far it knows functions of one signed integer type or
// more, with additions and returns.
class Emitter {
public:
    Emitter(const ir::Module& module, const SourceMap& sources, const Options& options,
            llvm::Module& out)
        : module_{&module}, sources_{&sources}, options_{&options}, out_{&out},
          builder_{out.getContext()} {}

    [[nodiscard]] Done run() {
        for (const ir::Function& function : module_->functions) {
            if (const Done done = add_function(function); !done) {
                return std::unexpected(std::format("{}: {}", function.name, done.error()));
            }
        }
        return {};
    }

private:
    [[nodiscard]] static std::unexpected<std::string> not_lowered(std::string_view what) {
        return std::unexpected(std::format("the native backend does not lower {} yet", what));
    }

    [[nodiscard]] static std::expected<std::string, std::string> symbol_of(std::string_view name) {
        std::string symbol = "nex$";
        for (const char c : name) {
            if (c != '.' && !is_identifier_byte(c)) {
                return not_lowered("this function name");
            }
            symbol.push_back(c == '.' ? '$' : c);
        }
        return symbol;
    }

    [[nodiscard]] std::expected<llvm::Type*, std::string> type_of(ir::TypeId id) {
        const ir::TypeKind kind = module_->types.get(id).kind;
        if (!ir::is_signed(kind)) {
            return not_lowered("a type that is not a signed integer");
        }
        return builder_.getIntNTy(ir::bit_width(kind));
    }

    [[nodiscard]] Done add_function(const ir::Function& function) {
        const auto symbol = symbol_of(function.name);
        if (!symbol) {
            return std::unexpected(symbol.error());
        }
        if (function.blocks.empty() || !function.result) {
            return not_lowered("a function without a body or a result");
        }
        std::vector<llvm::Type*> slot_types;
        slot_types.reserve(function.slots.size());
        for (const ir::Slot& slot : function.slots) {
            const auto type = type_of(slot.type);
            if (!type) {
                return std::unexpected(type.error());
            }
            slot_types.push_back(*type);
        }
        llvm::SmallVector<llvm::Type*> parameters;
        for (const ir::SlotId parameter : function.parameters) {
            parameters.push_back(slot_types[parameter.index]);
        }
        llvm::Type* const result = slot_types[function.result->index];
        function_ = llvm::Function::Create(llvm::FunctionType::get(result, parameters, false),
                                           llvm::GlobalValue::ExternalLinkage, *symbol, *out_);

        // Every slot is in memory, and LLVM's passes promote what they can.
        builder_.SetInsertPoint(add_block("entry"));
        slots_.clear();
        for (llvm::Type* const type : slot_types) {
            slots_.push_back(builder_.CreateAlloca(type));
        }
        for (const auto [at, parameter] : std::views::enumerate(function.parameters)) {
            builder_.CreateStore(function_->getArg(static_cast<unsigned>(at)),
                                 slots_[parameter.index]);
        }
        std::vector<llvm::BasicBlock*> blocks;
        blocks.reserve(function.blocks.size());
        for (std::size_t at = 0; at < function.blocks.size(); ++at) {
            blocks.push_back(add_block("block"));
        }
        builder_.CreateBr(blocks.front());
        for (const auto& [from, into] : std::views::zip(function.blocks, blocks)) {
            builder_.SetInsertPoint(into);
            if (Done done = add_block_body(from, *function.result); !done) {
                return done;
            }
        }
        return {};
    }

    [[nodiscard]] llvm::BasicBlock* add_block(const char* name) {
        return llvm::BasicBlock::Create(out_->getContext(), name, function_);
    }

    [[nodiscard]] Done add_block_body(const ir::Block& block, ir::SlotId result) {
        for (const ir::Instruction& instruction : block.instructions) {
            const auto* const binary = std::get_if<ir::Binary>(&instruction.data);
            if (binary == nullptr) {
                return not_lowered(name_at(kInstructionNames, instruction.data.index()));
            }
            if (binary->op != ir::BinaryOp::add) {
                return not_lowered(ir::to_string(binary->op));
            }
            if (Done done = add_checked_addition(*binary, instruction.span); !done) {
                return done;
            }
        }
        if (!std::holds_alternative<ir::Return>(block.terminator)) {
            return not_lowered(name_at(kTerminatorNames, block.terminator.index()));
        }
        builder_.CreateRet(load(result));
        return {};
    }

    [[nodiscard]] llvm::Value* load(ir::SlotId slot) {
        llvm::AllocaInst* const from = slots_[slot.index];
        return builder_.CreateLoad(from->getAllocatedType(), from);
    }

    // The addition itself has no nsw: an overflow is a trap, never undefined behaviour.
    [[nodiscard]] Done add_checked_addition(const ir::Binary& binary, const Span& span) {
        const auto site = add_site(span);
        if (!site) {
            return std::unexpected(site.error());
        }
        llvm::Value* const pair = builder_.CreateBinaryIntrinsic(
            llvm::Intrinsic::sadd_with_overflow, load(binary.lhs), load(binary.rhs));
        llvm::BasicBlock* const trap = add_block("trap");
        llvm::BasicBlock* const next = add_block("next");
        builder_.CreateCondBr(builder_.CreateExtractValue(pair, 1), trap, next);
        builder_.SetInsertPoint(trap);
        builder_.CreateCall(trap_function(),
                            {builder_.getInt8(std::to_underlying(RtTrap::overflow)), *site});
        builder_.CreateUnreachable();
        builder_.SetInsertPoint(next);
        builder_.CreateStore(builder_.CreateExtractValue(pair, 0), slots_[binary.dst.index]);
        return {};
    }

    // nex_rt_trap of runtime/nex_rt.hpp.
    [[nodiscard]] llvm::Function* trap_function() {
        constexpr const char* kName = "nex_rt_trap";
        if (llvm::Function* const declared = out_->getFunction(kName); declared != nullptr) {
            return declared;
        }
        llvm::Function* const trap = llvm::Function::Create(
            llvm::FunctionType::get(builder_.getVoidTy(),
                                    {builder_.getInt8Ty(), builder_.getPtrTy()}, false),
            llvm::GlobalValue::ExternalLinkage, kName, *out_);
        trap->setDoesNotReturn();
        trap->addFnAttr(llvm::Attribute::Cold);
        // C compilers disagree on who extends a narrow argument, so the caller does.
        trap->addParamAttr(0, llvm::Attribute::ZExt);
        return trap;
    }

    // An RtSite, as read-only data.
    [[nodiscard]] std::expected<llvm::Constant*, std::string> add_site(const Span& span) {
        const auto path = sources_->path(span.file);
        const auto begin = sources_->locate(span.file, span.begin);
        const auto end = sources_->locate(span.file, span.end);
        if (!path || !begin || !end) {
            return std::unexpected("an instruction that can trap has no valid source range");
        }
        std::string_view shown = *path;
        if (shown.starts_with(options_->path_prefix)) {
            shown.remove_prefix(options_->path_prefix.size());
        }
        const auto number = [this](std::uint64_t value) -> llvm::Constant* {
            return builder_.getInt32(saturated(value));
        };
        const std::array<llvm::Constant*, 6> members{
            builder_.CreateGlobalString(shown, "path", 0, nullptr, false),
            builder_.getInt64(shown.size()),
            number(begin->line),
            number(begin->column),
            number(end->line),
            number(end->column)};
        llvm::Constant* const value = llvm::ConstantStruct::getAnon(members);
        auto site = std::make_unique<llvm::GlobalVariable>(
            value->getType(), true, llvm::GlobalValue::PrivateLinkage, value, "site");
        site->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
        llvm::GlobalVariable* const placed = site.release();  // the module owns it from here
        out_->insertGlobalVariable(placed);
        return placed;
    }

    const ir::Module* module_;
    const SourceMap* sources_;
    const Options* options_;
    llvm::Module* out_;
    llvm::IRBuilder<> builder_;
    llvm::Function* function_ = nullptr;    // the one being built
    std::vector<llvm::AllocaInst*> slots_;  // of that function
};

[[nodiscard]] Done verify(const llvm::Module& module) {
    std::string problems;
    llvm::raw_string_ostream out(problems);
    if (llvm::verifyModule(module, &out)) {
        return std::unexpected("the LLVM IR does not verify: " + problems);
    }
    return {};
}

[[nodiscard]] std::vector<std::byte> bytes_of(std::span<const char> text) {
    return std::ranges::to<std::vector>(std::as_bytes(text));
}

}  // namespace

std::expected<std::vector<std::byte>, std::string>
emit(const ir::Module& module, const SourceMap& sources, const Options& options) {
    install_fatal_handler();
    if (options.entry || options.trace_calls || !options.probes.empty()) {
        return std::unexpected("the native backend has no entry point, probes or call trace yet");
    }
    const auto machine = make_target_machine(options.profile);
    if (!machine) {
        return std::unexpected(machine.error());
    }
    llvm::LLVMContext context;
    llvm::Module out("nex", context);
    out.setTargetTriple((*machine)->getTargetTriple());
    out.setDataLayout((*machine)->createDataLayout());
    if (const Done built = Emitter(module, sources, options, out).run(); !built) {
        return std::unexpected(built.error());
    }
    if (const Done verified = verify(out); !verified) {
        return std::unexpected(verified.error());
    }

    llvm::SmallVector<char, 0> code;
    llvm::raw_svector_ostream stream(code);
    if (options.form == Form::llvm_ir) {
        out.print(stream, nullptr);
        return bytes_of(code);
    }
    const llvm::CodeGenFileType type = options.form == Form::assembly
                                           ? llvm::CodeGenFileType::AssemblyFile
                                           : llvm::CodeGenFileType::ObjectFile;
    llvm::legacy::PassManager passes;
    if ((*machine)->addPassesToEmitFile(passes, stream, nullptr, type)) {
        return std::unexpected("LLVM cannot write this form for the target");
    }
    passes.run(out);
    return bytes_of(code);
}

}  // namespace nex::native
