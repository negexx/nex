#include "ir/ir.hpp"
#include "ir/layout.hpp"
#include "llvm/function.hpp"
#include "llvm/lines.hpp"
#include "llvm/native.hpp"
#include "llvm/optimize.hpp"
#include "llvm/target.hpp"
#include "support/source_map.hpp"

#include <llvm/ADT/SmallVector.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/DiagnosticHandler.h>
#include <llvm/IR/DiagnosticInfo.h>
#include <llvm/IR/DiagnosticPrinter.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalValue.h>
#include <llvm/IR/IRBuilder.h>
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

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <vector>

namespace nex::native {
namespace {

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

// Keeps the errors for collect_errors.
class ErrorCollector final : public llvm::DiagnosticHandler {
public:
    explicit ErrorCollector(std::string& errors) : errors_{&errors} {}

    // False where LLVM is to print the diagnostic itself.
    bool handleDiagnostics(const llvm::DiagnosticInfo& info) override {
        if (info.getSeverity() != llvm::DS_Error) {
            return false;
        }
        llvm::raw_string_ostream out(*errors_);
        llvm::DiagnosticPrinterRawOStream printer(out);
        info.print(printer);
        out << '\n';
        return true;
    }

private:
    std::string* errors_;
};

// Builds the LLVM module of an IR module, with its exports for C, and with the C main where that is
// a program.
[[nodiscard]] Done build(Program& program, bool entry) {
    if (Done done = declare_functions(program); !done) {
        return done;
    }
    if (Done done = define_exports(program); !done) {
        return done;
    }
    define_globals(program);
    for (std::uint32_t at = 0; at < program.functions.size(); ++at) {
        if (Done done = FunctionEmitter(program, {at}).run(); !done) {
            return done;
        }
    }
    if (entry) {
        if (Done done = define_main(program); !done) {
            return done;
        }
    }
    return define_drops(program);
}

// ----- For the tests -----

// Reports each function to nex_rt_called of runtime/nex_rt.hpp when it is entered.
void trace_calls(const Program& program) {
    llvm::Module& out = *program.out;
    llvm::IRBuilder<> builder(out.getContext());
    const llvm::FunctionCallee called = out.getOrInsertFunction(
        "nex_rt_called", builder.getVoidTy(), builder.getPtrTy(), builder.getInt64Ty());
    for (const auto& [function, into] :
         std::views::zip(program.module->functions, program.functions)) {
        llvm::BasicBlock& entry = into->getEntryBlock();
        builder.SetInsertPoint(&entry, entry.getFirstNonPHIOrDbgOrAlloca());
        llvm::Value* const name =
            builder.CreateGlobalString(function.name, "name", 0, nullptr, false);
        builder.CreateCall(called, {name, builder.getInt64(function.name.size())});
    }
}

// Defines void symbol(void* result, void* const* arguments), which calls the function of the probe
// with the values that the arguments point to and stores what it returns. A value in memory is
// passed where it is, and a result in memory is written where it belongs.
[[nodiscard]] Done add_probe(const Program& program, const Probe& probe) {
    llvm::Module& out = *program.out;
    if (probe.function.index >= program.functions.size()) {
        return std::unexpected("the probe " + probe.symbol + " is of no function");
    }
    if (out.getNamedValue(probe.symbol) != nullptr) {
        return std::unexpected("the symbol " + probe.symbol + " of a probe is taken");
    }
    llvm::Function* const probed = program.functions[probe.function.index];
    llvm::IRBuilder<> builder(out.getContext());
    llvm::Function* const thunk = llvm::Function::Create(
        llvm::FunctionType::get(builder.getVoidTy(), {builder.getPtrTy(), builder.getPtrTy()},
                                false),
        llvm::GlobalValue::ExternalLinkage, probe.symbol, out);
    thunk->setUWTableKind(llvm::UWTableKind::Default);
    builder.SetInsertPoint(llvm::BasicBlock::Create(out.getContext(), "entry", thunk));
    const ir::Function& function = program.module->functions[probe.function.index];
    const ir::TypeTable& types = program.module->types;
    llvm::SmallVector<llvm::Value*> arguments;
    for (const auto [at, slot] : std::views::enumerate(function.parameters)) {
        const ir::TypeId type = function.slots[slot.index].type;
        const ir::TypeKind kind = types.get(type).kind;
        llvm::Value* const from = builder.CreateLoad(
            builder.getPtrTy(),
            offset_by(builder, thunk->getArg(1), static_cast<std::uint64_t>(at) * kWordBytes));
        const auto scalars = scalars_of(out.getContext(), kind);
        if (!scalars) {
            return std::unexpected(scalars.error());
        }
        if (is_in_memory(kind)) {
            arguments.push_back(from);
        }
        const Scalars loaded =
            load_scalars(builder, *scalars, from, program.layouts.of(type).align);
        arguments.append(loaded.begin(), loaded.end());
    }
    llvm::Value* const result = thunk->getArg(0);
    const bool writes = is_in_memory(types.get(function.result_type).kind);
    const Scalars given = call_function(builder, probed, arguments, writes ? result : nullptr);
    store_scalars(builder, given, result, program.layouts.of(function.result_type).align);
    builder.CreateRetVoid();
    return {};
}

[[nodiscard]] Done add_test_code(const Program& program, const Options& options) {
    if (options.trace_calls) {
        trace_calls(program);
    }
    for (const Probe& probe : options.probes) {
        if (Done done = add_probe(program, probe); !done) {
            return done;
        }
    }
    return {};
}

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

void collect_errors(llvm::LLVMContext& context, std::string& errors) {
    context.setDiagnosticHandler(std::make_unique<ErrorCollector>(errors));
}

std::expected<std::vector<std::byte>, std::string>
emit(const ir::Module& module, const SourceMap& sources, const Options& options) {
    install_fatal_handler();
    const auto machine = make_target_machine(options.profile);
    if (!machine) {
        return std::unexpected(machine.error());
    }
    // The optimizer drops the llvm.trap behind a call that does not return. This ends the block
    // with a ud2 all the same, so a trap whose runtime did return never runs on into other code.
    (*machine)->Options.TrapUnreachable = true;
    std::string errors;
    llvm::LLVMContext context;
    collect_errors(context, errors);
    llvm::Module out("nex", context);
    out.setTargetTriple((*machine)->getTargetTriple());
    out.setDataLayout((*machine)->createDataLayout());
    Program program{.module = &module,
                    .sources = &sources,
                    .path_prefix = options.path_prefix,
                    .out = &out,
                    .layouts = ir::Layouts{module},
                    .functions = {},
                    .globals = {},
                    .texts = {},
                    .cleanup = ir::CleanupMemo{module},
                    .drops = {},
                    .undefined_drops = {}};
    std::optional<LineTables> lines;
    if (options.profile == Profile::debug) {
        program.lines = &lines.emplace(out, sources, options.path_prefix);
    }
    if (const Done built = build(program, options.entry); !built) {
        return std::unexpected(built.error());
    }
    if (const Done added = add_test_code(program, options); !added) {
        return std::unexpected(added.error());
    }
    if (lines) {
        lines->finish();
    }
    if (const Done verified = verify(out); !verified) {
        return std::unexpected(verified.error());
    }
    optimize(out, **machine, options.profile);
    if (const Done verified = verify(out); !verified) {
        return std::unexpected("after LLVM's passes, " + verified.error());
    }
    if (!errors.empty()) {
        return std::unexpected("LLVM reports: " + errors);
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
    if (!errors.empty()) {
        return std::unexpected("LLVM reports: " + errors);
    }
    return bytes_of(code);
}

}  // namespace nex::native
