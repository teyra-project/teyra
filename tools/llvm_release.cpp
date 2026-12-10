#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "llvm-c/Core.h"
#include "llvm/Analysis/ModuleSummaryAnalysis.h"
#include "llvm/Analysis/ProfileSummaryInfo.h"
#include "llvm/Bitcode/BitcodeWriter.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/ModuleSummaryIndex.h"
#include "llvm/IR/Verifier.h"
#include "llvm/IRReader/IRReader.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/ToolOutputFile.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/Transforms/IPO/StripDeadPrototypes.h"
#include "llvm/Transforms/Utils/AssignGUID.h"
#include "llvm/Transforms/Utils/SplitModule.h"

static std::unique_ptr<llvm::Module> readModule(llvm::StringRef path, llvm::LLVMContext &context) {
    llvm::SMDiagnostic diagnostic;
    auto module = llvm::parseIRFile(path, diagnostic, context);
    if (!module)
        diagnostic.print("teyra-llvm-release", llvm::errs());
    return module;
}

static bool lowerCoroutines(llvm::Module &module, llvm::StringRef probePath) {
    llvm::LLVMContext probeContext;
    auto probe = readModule(probePath, probeContext);
    if (!probe)
        return false;

    const auto &triple = probe->getTargetTriple();
    const auto *function = probe->getFunction("__teyra_release_target");
    if (!function || !triple.isMacOSX() || triple.getArch() != llvm::Triple::aarch64 ||
        (!module.getTargetTriple().str().empty() && module.getTargetTriple() != triple) ||
        (!module.getDataLayoutStr().empty() && module.getDataLayout() != probe->getDataLayout())) {
        llvm::errs() << "LLVM input does not match the Clang target probe\n";
        return false;
    }
    if (llvm::InitializeNativeTarget()) {
        llvm::errs() << "native LLVM target unavailable\n";
        return false;
    }
    std::string error;
    const auto *target = llvm::TargetRegistry::lookupTarget(triple, error);
    if (!target) {
        llvm::errs() << error << '\n';
        return false;
    }
    const auto cpu = function->getFnAttribute("target-cpu").getValueAsString();
    const auto features = function->getFnAttribute("target-features").getValueAsString();
    auto machine = std::unique_ptr<llvm::TargetMachine>(
        target->createTargetMachine(triple, cpu, features, llvm::TargetOptions(), llvm::Reloc::PIC_));
    if (!machine || machine->createDataLayout() != probe->getDataLayout()) {
        llvm::errs() << "companion LLVM does not match the Clang target layout\n";
        return false;
    }
    module.setTargetTriple(triple);
    module.setDataLayout(probe->getDataLayout());

    llvm::LoopAnalysisManager loops;
    llvm::FunctionAnalysisManager functions;
    llvm::CGSCCAnalysisManager callGraph;
    llvm::ModuleAnalysisManager modules;
    llvm::PassBuilder builder(machine.get());
    builder.registerLoopAnalyses(loops);
    builder.registerFunctionAnalyses(functions);
    builder.registerCGSCCAnalyses(callGraph);
    builder.registerModuleAnalyses(modules);
    builder.crossRegisterProxies(loops, functions, callGraph, modules);
    auto pipeline = builder.buildO0DefaultPipeline(llvm::OptimizationLevel::O0);
    pipeline.run(module, modules);
    return true;
}

struct WeightedFunction {
    llvm::Function *function;
    std::uint64_t cost;
};

static void balanceFunctions(llvm::Module &module, std::size_t partitions) {
    std::vector<WeightedFunction> functions;
    for (auto &function : module) {
        if (function.isDeclaration())
            continue;
        // Blocks and instructions both contribute to instruction selection.
        const auto cost = static_cast<std::uint64_t>(function.getInstructionCount()) +
                          static_cast<std::uint64_t>(function.size()) * 8;
        functions.push_back({&function, cost});
    }
    std::stable_sort(functions.begin(), functions.end(),
        [](const WeightedFunction &first, const WeightedFunction &second) {
            return first.cost > second.cost;
        });

    // Give round-robin a heavy-to-light order, reversing every other group
    // so the same partitions do not always receive the heaviest functions.
    for (std::size_t first = partitions; first < functions.size(); first += partitions * 2) {
        const auto last = std::min(first + partitions, functions.size());
        std::reverse(functions.begin() + first, functions.begin() + last);
    }
    auto &order = module.getFunctionList();
    for (const auto &entry : functions)
        order.splice(order.end(), order, entry.function->getIterator());
}

static bool writePartition(llvm::Module &module, llvm::StringRef path, bool thin, bool compact) {
    if (compact && module.getModuleInlineAsm().empty()) {
        // SplitModule copies declarations into every partition. Keep only the
        // declarations ThinLTO can resolve against an actual use in this part.
        llvm::ModuleAnalysisManager analyses;
        llvm::StripDeadPrototypesPass().run(module, analyses);
    }
    if (llvm::verifyModule(module, &llvm::errs()))
        return false;
    std::error_code error;
    llvm::ToolOutputFile file(path, error, llvm::sys::fs::OF_None);
    if (error) {
        llvm::errs() << path << ": " << error.message() << '\n';
        return false;
    }
    if (thin) {
        module.setModuleIdentifier(path);
        llvm::AssignGUIDPass::runOnModule(module);
        llvm::ProfileSummaryInfo profile(module);
        const auto index = llvm::buildModuleSummaryIndex(module, nullptr, &profile);
        llvm::WriteBitcodeToFile(module, file.os(), false, &index, true);
    } else {
        llvm::WriteBitcodeToFile(module, file.os());
    }
    file.os().close();
    if (file.os().has_error()) {
        llvm::errs() << path << ": could not write LLVM bitcode\n";
        file.os().clear_error();
        return false;
    }
    file.keep();
    return true;
}

int main(int argc, char **argv) {
    if (argc == 2 && llvm::StringRef(argv[1]) == "--version") {
        unsigned major, minor, patch;
        LLVMGetVersion(&major, &minor, &patch);
        llvm::outs() << "teyra-llvm-release/v2 " << major << '.' << minor << '.' << patch << '\n';
        return 0;
    }
    const llvm::StringRef mode(argc > 1 ? argv[1] : "");
    const bool compact = argc == 6 && mode == "thin-compact";
    const bool thin = (argc == 6 && mode == "thin") || compact;
    const bool weighted = argc == 5 && mode == "weighted";
    if (!thin && !weighted) {
        llvm::errs() << "usage: teyra-llvm-release thin <ir> <prefix> <parts> <target.bc>\n"
                     << "       teyra-llvm-release thin-compact <ir> <prefix> <parts> <target.bc>\n"
                     << "       teyra-llvm-release weighted <ir> <prefix> <parts>\n";
        return 2;
    }
    unsigned partitions = 0;
    if (llvm::StringRef(argv[4]).getAsInteger(10, partitions) || partitions == 0 || partitions > 64) {
        llvm::errs() << "invalid LLVM partition count\n";
        return 2;
    }

    llvm::LLVMContext context;
    auto module = readModule(argv[2], context);
    if (!module || (thin && !lowerCoroutines(*module, argv[5])))
        return 1;
    if (weighted)
        balanceFunctions(*module, partitions);

    bool success = true;
    unsigned number = 0;
    const llvm::StringRef prefix(argv[3]);
    llvm::SplitModule(*module, partitions, [&](std::unique_ptr<llvm::Module> part) {
        if (success) {
            const auto path = prefix.str() + std::to_string(number++) + (thin ? ".o" : "");
            success = writePartition(*part, path, thin, compact);
        }
    }, false, true);
    return success && number == partitions ? 0 : 1;
}
