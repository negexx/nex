#include "llvm/optimize.hpp"

#include "llvm/native.hpp"

#include <llvm/Analysis/CGSCCPassManager.h>
#include <llvm/Analysis/LoopAnalysisManager.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/PassManager.h>
#include <llvm/Passes/OptimizationLevel.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Target/TargetMachine.h>

namespace nex::native {

void optimize(llvm::Module& module, llvm::TargetMachine& machine, Profile profile) {
    // Each of these may use the ones above it until it is gone.
    llvm::LoopAnalysisManager loops;
    llvm::FunctionAnalysisManager functions;
    llvm::CGSCCAnalysisManager call_graph;
    llvm::ModuleAnalysisManager modules;
    llvm::PassBuilder builder(&machine);
    builder.registerModuleAnalyses(modules);
    builder.registerCGSCCAnalyses(call_graph);
    builder.registerFunctionAnalyses(functions);
    builder.registerLoopAnalyses(loops);
    builder.crossRegisterProxies(loops, functions, call_graph, modules);
    llvm::ModulePassManager passes =
        profile == Profile::release
            ? builder.buildPerModuleDefaultPipeline(llvm::OptimizationLevel::O2)
            : builder.buildO0DefaultPipeline(llvm::OptimizationLevel::O0);
    passes.run(module, modules);
}

}  // namespace nex::native
