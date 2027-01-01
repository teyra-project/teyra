#include <algorithm>
#include <cstdint>
#include <memory>
#include <queue>
#include <string>
#include <vector>

#ifdef __APPLE__
#include <cerrno>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "llvm-c/Core.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/ModuleSummaryAnalysis.h"
#include "llvm/Analysis/ProfileSummaryInfo.h"
#include "llvm/Bitcode/BitcodeWriter.h"
#include "llvm/IR/DebugInfoMetadata.h"
#include "llvm/IR/DiagnosticPrinter.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/ModuleSummaryIndex.h"
#include "llvm/IR/Verifier.h"
#include "llvm/IRReader/IRReader.h"
#include "llvm/LTO/LTO.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MD5.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/ToolOutputFile.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/Transforms/IPO/StripDeadPrototypes.h"
#include "llvm/Transforms/Utils/AssignGUID.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/SplitModule.h"
#include "llvm/Transforms/Utils/ValueMapper.h"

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

#ifdef __APPLE__
using PartitionPlan = llvm::DenseMap<const llvm::GlobalValue *, unsigned>;

// Aliases, COMDAT and block addresses can tie definitions together. Use
// LLVM's general splitter for any input that can contain such a cluster.
static bool canPlanPartitions(const llvm::Module &module) {
    if (!module.alias_empty() || !module.ifunc_empty() || !module.getComdatSymbolTable().empty() ||
        !module.getModuleInlineAsm().empty())
        return false;
    for (const auto &function : module) {
        if (!function.hasName())
            return false;
        for (const auto &block : function)
            if (block.hasAddressTaken())
                return false;
    }
    return llvm::all_of(module.globals(), [](const auto &global) { return global.hasName(); });
}

static void exposeLocal(llvm::GlobalValue &symbol) {
    if (symbol.hasLocalLinkage()) {
        symbol.setLinkage(llvm::GlobalValue::ExternalLinkage);
        symbol.setVisibility(llvm::GlobalValue::HiddenVisibility);
    }
}

static unsigned namePartition(llvm::StringRef name, unsigned count) {
    // Match the name-based placement used by llvm::SplitModule.
    llvm::MD5 hash;
    hash.update(name);
    return (hash.final().low() & 0xffff) % count;
}

static PartitionPlan planPartitions(llvm::Module &module, unsigned count) {
    // Match LLVM's round-robin order for external functions. Other
    // definitions use the same stable symbol hash in every partition.
    using Load = std::pair<unsigned, unsigned>;
    auto heavier = [](const Load &left, const Load &right) {
        if (left.second || right.second)
            return left.second > right.second;
        return left.first > right.first;
    };
    std::priority_queue<Load, std::vector<Load>, decltype(heavier)> available(heavier);
    for (unsigned part = 0; part < count; ++part)
        available.emplace(part, 0);
    PartitionPlan owners;
    for (auto &function : module) {
        exposeLocal(function);
        if (function.isDeclaration())
            continue;
        if (function.hasExternalLinkage()) {
            const auto [part, load] = available.top();
            available.pop();
            available.emplace(part, load + 1);
            owners.insert({&function, part});
        } else {
            owners.insert({&function, namePartition(function.getName(), count)});
        }
    }
    for (auto &global : module.globals()) {
        exposeLocal(global);
        if (!global.isDeclaration())
            owners.insert({&global, namePartition(global.getName(), count)});
    }
    return owners;
}

static std::uint64_t compactCost(const llvm::Function &function, bool large) {
    auto cost = static_cast<std::uint64_t>(function.getInstructionCount()) +
                static_cast<std::uint64_t>(function.size()) * 8;
    if (!large)
        return cost;
    // A single aggregate operation can expand into many scalar operations
    // during promotion and dead-store elimination. Charge fixed transfers
    // in 64-byte units, with a ceiling for sparse aggregates.
    const auto &layout = function.getDataLayout();
    for (const auto &block : function) {
        for (const auto &inst : block) {
            auto *type = inst.getType();
            if (const auto *store = llvm::dyn_cast<llvm::StoreInst>(&inst))
                type = store->getValueOperand()->getType();
            else if (const auto *allocation = llvm::dyn_cast<llvm::AllocaInst>(&inst))
                type = allocation->getAllocatedType();
            if (!type->isAggregateType() || !type->isSized())
                continue;
            const auto bytes = layout.getTypeAllocSize(type);
            if (!bytes.isScalable())
                cost += std::min<std::uint64_t>(1024, bytes.getFixedValue() / 64);
        }
    }
    return cost;
}

// Text and in-memory modules use the same source grouping and balancing.
template <typename Handle, typename File>
class CompactGroups {
    struct Entry {
        Handle handle;
        std::uint64_t cost;
    };
    struct Group {
        std::vector<Entry> functions;
        std::uint64_t weight = 0;
    };
    llvm::DenseMap<File, unsigned> sourceGroups;
    std::vector<Group> groups;
    std::vector<std::uint64_t> weights;
    std::uint64_t total = 0;

public:
    explicit CompactGroups(unsigned count) : weights(count, 0) {}

    void fixed(unsigned part, std::uint64_t cost) {
        weights[part] += cost;
        total += cost;
    }

    void add(Handle fn, File file, std::uint64_t cost) {
        total += cost;
        if (!file) {
            groups.push_back(Group{{Entry{fn, cost}}, cost});
            return;
        }
        const auto group = sourceGroups.try_emplace(file, groups.size());
        if (group.second)
            groups.emplace_back();
        auto &entry = groups[group.first->second];
        entry.functions.push_back({fn, cost});
        entry.weight += cost;
    }

    void balance(bool large, llvm::function_ref<void(Handle, unsigned)> assign) {
        const auto count = weights.size();
        // Keep small source files together for local inlining. On large inputs
        // a few long specializations from one file can dominate the optimizer,
        // even when instruction counts are balanced. Give the planner several
        // independent groups per worker without fragmenting small builds.
        const auto sourceLimit = std::max<std::uint64_t>(1, total * 2 / count / 3);
        const auto cap = large ? total / count / 8 : sourceLimit;
        std::vector<Group> chunks;
        for (auto &group : groups) {
            if (group.weight <= cap || group.functions.size() == 1) {
                chunks.push_back(std::move(group));
                continue;
            }
            Group chunk;
            for (const auto &function : group.functions) {
                if (!chunk.functions.empty() && chunk.weight + function.cost > cap) {
                    chunks.push_back(std::move(chunk));
                    chunk = Group{};
                }
                chunk.functions.push_back(function);
                chunk.weight += function.cost;
            }
            if (!chunk.functions.empty())
                chunks.push_back(std::move(chunk));
        }
        std::stable_sort(chunks.begin(), chunks.end(), [](const auto &left, const auto &right) {
            return left.weight > right.weight;
        });
        for (const auto &group : chunks) {
            const auto part = std::min_element(weights.begin(), weights.end()) - weights.begin();
            for (const auto &function : group.functions)
                assign(function.handle, static_cast<unsigned>(part));
            weights[part] += group.weight;
        }
    }
};

static PartitionPlan planCompactBySource(llvm::Module &module, unsigned count) {
    auto owners = planPartitions(module, count);
    const bool large = module.getInstructionCount() / count >= 32 * 1024;
    CompactGroups<llvm::Function *, const llvm::DIFile *> groups(count);
    for (auto &function : module) {
        if (function.isDeclaration())
            continue;
        const auto cost = compactCost(function, large);
        if (!function.hasExternalLinkage()) {
            groups.fixed(owners.lookup(&function), cost);
            continue;
        }
        const auto *subprogram = function.getSubprogram();
        groups.add(&function, subprogram ? subprogram->getFile() : nullptr, cost);
    }
    groups.balance(large, [&](llvm::Function *fn, unsigned part) { owners[fn] = part; });
    return owners;
}

static std::uint64_t physicalMemoryBytes() {
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long pageSize = sysconf(_SC_PAGESIZE);
    if (pages <= 0 || pageSize <= 0)
        return 0;
    return static_cast<std::uint64_t>(pages) * pageSize;
}

static unsigned partitionWorkers(unsigned partitions, std::size_t functions) {
    if (functions < partitions * 16 || pthread_is_threaded_np())
        return 1;
    struct rusage usage;
    const long cores = sysconf(_SC_NPROCESSORS_ONLN);
    const auto memory = physicalMemoryBytes();
    if (cores < 2 || memory == 0 || getrusage(RUSAGE_SELF, &usage) != 0)
        return 1;

    // Cloning can dirty pages in the inherited LLVM context. Budget extra
    // workers against the full resident input, keeping RAM for the compiler
    // and the rest of the system.
    const auto workerBytes = std::max<std::uint64_t>(usage.ru_maxrss, 256 * 1024 * 1024);
    const auto extraBytes = memory / 4;
    return std::min<std::uint64_t>({partitions, 12, static_cast<std::uint64_t>(cores),
                                    1 + extraBytes / workerBytes});
}

static void *stopWithParent(void *descriptor) {
    const int pipe = *static_cast<int *>(descriptor);
    char byte;
    while (read(pipe, &byte, 1) < 0 && errno == EINTR) {}
    _exit(1);
}

static bool writePartitionLanes(unsigned workers, llvm::function_ref<bool(unsigned, unsigned, bool)> writeLane) {
    int watch[2];
    if (pipe(watch) != 0)
        return writeLane(0, 1, false);

    std::vector<pid_t> children;
    std::vector<unsigned> localLanes{0};
    children.reserve(workers - 1);
    localLanes.reserve(workers);
    for (unsigned lane = 1; lane < workers; ++lane) {
        const auto child = fork();
        if (child == 0) {
            // The compiler owns this helper as a single job. Losing the
            // parent's pipe also stops workers when the helper is killed.
            close(watch[1]);
            pthread_t watcher;
            if (pthread_create(&watcher, nullptr, stopWithParent, &watch[0]) != 0)
                _exit(1);
            const bool success = writeLane(lane, workers, true);
            llvm::errs().flush();
            _exit(success ? 0 : 1);
        }
        if (child < 0)
            localLanes.push_back(lane);
        else
            children.push_back(child);
    }
    close(watch[0]);

    bool success = true;
    for (const unsigned lane : localLanes)
        success = writeLane(lane, workers, false) && success;
    for (const auto child : children) {
        int status;
        pid_t reaped;
        do {
            reaped = waitpid(child, &status, 0);
        } while (reaped < 0 && errno == EINTR);
        if (reaped != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
            success = false;
    }
    close(watch[1]);
    return success;
}

static llvm::Function *makePartitionFunction(const llvm::Function &source, llvm::Module &partition) {
    auto *function = llvm::Function::Create(source.getFunctionType(), source.getLinkage(),
                                            source.getAddressSpace(), source.getName(), &partition);
    function->copyAttributesFrom(&source);
    return function;
}

static void copyMetadata(const llvm::GlobalObject &source, llvm::GlobalObject &destination,
                         llvm::ValueMapper &mapper) {
    llvm::SmallVector<std::pair<unsigned, llvm::MDNode *>, 2> attachments;
    source.getAllMetadata(attachments);
    for (auto [kind, node] : attachments)
        destination.addMetadata(kind, *mapper.mapMDNode(*node));
}

// Compact ThinLTO uses an explicit export set. Materialize outside function
// declarations only when the partition's definitions or metadata refer to them.
class PartitionDeclarations final : public llvm::ValueMaterializer {
public:
    explicit PartitionDeclarations(llvm::Module &partition) : partition(partition) {}

    llvm::Value *materialize(llvm::Value *source) override {
        const auto *original = llvm::dyn_cast<llvm::Function>(source);
        if (!original)
            return nullptr;
        auto *declaration = makePartitionFunction(*original, partition);
        if (!original->isDeclaration()) {
            declaration->setLinkage(llvm::GlobalValue::ExternalLinkage);
            declaration->setPersonalityFn(nullptr);
        }
        pending.emplace_back(original, declaration);
        return declaration;
    }

    void addMetadata(llvm::ValueMapper &mapper) {
        // Mapping an attachment may discover another declaration.
        for (std::size_t i = 0; i < pending.size(); ++i) {
            const auto [original, declaration] = pending[i];
            if (original->isDeclaration()) {
                copyMetadata(*original, *declaration, mapper);
            } else if (auto *guid = original->getMetadata("guid")) {
                declaration->setMetadata("guid", mapper.mapMDNode(*guid));
            }
        }
    }

private:
    llvm::Module &partition;
    std::vector<std::pair<const llvm::Function *, llvm::Function *>> pending;
};

static std::unique_ptr<llvm::Module>
cloneCompactPartition(const llvm::Module &source, llvm::ValueToValueMapTy &values,
                      const PartitionPlan &owners, unsigned number) {
    auto partition = std::make_unique<llvm::Module>(source.getModuleIdentifier(), source.getContext());
    partition->setSourceFileName(source.getSourceFileName());
    partition->setDataLayout(source.getDataLayout());
    partition->setTargetTriple(source.getTargetTriple());

    for (const auto &original : source.globals()) {
        auto *variable = new llvm::GlobalVariable(*partition, original.getValueType(), original.isConstant(),
            original.getLinkage(), nullptr, original.getName(), nullptr, original.getThreadLocalMode(),
            original.getAddressSpace());
        variable->copyAttributesFrom(&original);
        values[&original] = variable;
    }

    llvm::SmallVector<const llvm::Function *, 128> definitions;
    for (const auto &function : source) {
        const auto owner = owners.find(&function);
        if (owner == owners.end() || owner->second != number)
            continue;
        values[&function] = makePartitionFunction(function, *partition);
        definitions.push_back(&function);
    }

    PartitionDeclarations declarations(*partition);
    llvm::ValueMapper mapper(values, llvm::RF_None, nullptr, &declarations);
    for (const auto *original : definitions) {
        auto *function = llvm::cast<llvm::Function>(values.lookup(original));
        auto argument = function->arg_begin();
        for (const auto &parameter : original->args()) {
            argument->setName(parameter.getName());
            values[&parameter] = &*argument++;
        }
        llvm::SmallVector<llvm::ReturnInst *, 8> returns;
        llvm::CloneFunctionInto(function, original, values, llvm::CloneFunctionChangeType::ClonedModule,
                                returns, "", nullptr, nullptr, &declarations);
        if (original->hasPersonalityFn())
            function->setPersonalityFn(mapper.mapConstant(*original->getPersonalityFn()));
    }

    for (const auto &original : source.named_metadata()) {
        auto *named = partition->getOrInsertNamedMetadata(original.getName());
        for (auto *operand : original.operands())
            named->addOperand(mapper.mapMDNode(*operand));
    }

    for (const auto &original : source.globals()) {
        auto *variable = llvm::cast<llvm::GlobalVariable>(values.lookup(&original));
        copyMetadata(original, *variable, mapper);
        if (!original.isDeclaration()) {
            const auto owner = owners.find(&original);
            if (owner != owners.end() && owner->second == number)
                variable->setInitializer(mapper.mapConstant(*original.getInitializer()));
            else
                variable->setLinkage(llvm::GlobalValue::ExternalLinkage);
        }
    }

    declarations.addMetadata(mapper);
    // Preserve the source order of functions for reproducible bitcode.
    auto &order = partition->getFunctionList();
    for (const auto &original : source)
        if (auto *function = llvm::cast_if_present<llvm::Function>(values.lookup(&original)))
            order.splice(order.end(), order, function->getIterator());
    return partition;
}

static bool writeIndependentPartitions(llvm::Module &module, const PartitionPlan &owners,
                                       llvm::StringRef prefix, unsigned partitions,
                                       bool thin, bool compact, unsigned workers) {
    const bool materialize = compact && llvm::all_of(module, [](const llvm::Function &function) {
        return !function.hasPrefixData() && !function.hasPrologueData();
    });
    return writePartitionLanes(workers, [&](unsigned first, unsigned step, bool child) {
        for (unsigned number = first; number < partitions; number += step) {
            llvm::ValueToValueMapTy values;
            auto owns = [&](const llvm::GlobalValue *symbol) {
                const auto owner = owners.find(symbol);
                return owner != owners.end() && owner->second == number;
            };
            auto slice = materialize ? cloneCompactPartition(module, values, owners, number)
                                     : llvm::CloneModule(module, values, owns);
            const auto path = prefix.str() + std::to_string(number) + (thin ? ".o" : "");
            if (!writePartition(*slice, path, thin, compact))
                return false;
            // The output is closed and the worker has no further shards.
            if (child && number + step >= partitions) {
                llvm::errs().flush();
                _exit(0);
            }
        }
        return true;
    });
}

#include "llvm_parallel_read.h"
#endif

// Write a distributed ThinLTO index for each part of this one verified module.
// The final backend runs in Clang, where -fstack-usage measures each generated
// machine frame. The in-linker ThinLTO backend cannot emit separate reports.
static llvm::Error indexPartitions(llvm::StringRef prefix, unsigned parts) {
    llvm::lto::Config config;
    config.OptLevel = 3;
    config.DiagHandler = [](const llvm::DiagnosticInfo &info) {
        llvm::DiagnosticPrinterRawOStream printer(llvm::errs());
        info.print(printer);
        llvm::errs() << '\n';
    };
    std::vector<std::unique_ptr<llvm::MemoryBuffer>> buffers;
    llvm::StringSet<> definitions;
    auto backend = llvm::lto::createWriteIndexesThinBackend(
        llvm::hardware_concurrency(parts), "", "", "", false, nullptr, nullptr);
    llvm::lto::LTO link(std::move(config), std::move(backend));
    for (unsigned part = 0; part < parts; ++part) {
        auto path = prefix.str() + std::to_string(part) + ".o";
        auto buffer = llvm::MemoryBuffer::getFile(path);
        if (!buffer)
            return llvm::errorCodeToError(buffer.getError());
        buffers.push_back(std::move(*buffer));
        auto input = llvm::lto::InputFile::create(buffers.back()->getMemBufferRef());
        if (!input)
            return input.takeError();
        std::vector<llvm::lto::SymbolResolution> resolutions;
        resolutions.reserve((*input)->symbols().size());
        for (const auto &symbol : (*input)->symbols()) {
            auto &resolution = resolutions.emplace_back();
            if (symbol.isUndefined())
                continue;
            // Only locals exposed by the splitter are private to this link.
            // Preserve the complete external ABI for the runtime and FFI.
            resolution.VisibleToRegularObj = symbol.getVisibility() != llvm::GlobalValue::HiddenVisibility;
            resolution.Prevailing = definitions.insert(symbol.getName()).second;
            if (!resolution.Prevailing && !symbol.isWeak())
                return llvm::createStringError("duplicate definition in ThinLTO partitions");
            resolution.FinalDefinitionInLinkageUnit = resolution.Prevailing && !symbol.isWeak();
        }
        if (auto err = link.add(std::move(*input), resolutions))
            return err;
    }
    link.getMaxTasks();
    return link.run(nullptr);
}

static int finishPartitions(llvm::StringRef prefix, unsigned parts, bool checked) {
    if (checked) {
        if (auto err = indexPartitions(prefix, parts)) {
            llvm::logAllUnhandledErrors(std::move(err), llvm::errs(), "ThinLTO index: ");
            return 1;
        }
    }
    return 0;
}

// After inlining, several source-level entry checks can test one and the
// same machine frame. Keep the dominating check and every function entry.
// Only the final, measured, fixed-frame Apple Silicon codegen path is eligible.
static void coalesceFrameChecks(llvm::Module &module) {
    auto *guard = module.getFunction("vr_stack_check");
    if (!guard || !guard->isDeclaration() || !guard->getReturnType()->isVoidTy() ||
        guard->arg_size() != 0 || guard->isVarArg() || !module.getTargetTriple().isMacOSX() ||
        module.getTargetTriple().getArch() != llvm::Triple::aarch64)
        return;

    for (auto &function : module) {
        if (function.isDeclaration() || function.hasPersonalityFn() ||
            function.hasFnAttribute(llvm::Attribute::Naked))
            continue;
        llvm::CallInst *entry = nullptr;
        for (auto &inst : function.getEntryBlock()) {
            auto *call = llvm::dyn_cast<llvm::CallInst>(&inst);
            if (call && call->getCalledFunction() == guard && !call->hasOperandBundles()) {
                entry = call;
                break;
            }
        }
        if (!entry)
            continue;

        llvm::SmallVector<llvm::CallInst *, 8> redundant;
        bool fixed = true;
        for (auto &block : function) {
            for (auto &inst : block) {
                if (auto *alloca = llvm::dyn_cast<llvm::AllocaInst>(&inst)) {
                    if (!alloca->isStaticAlloca() || alloca->isUsedWithInAlloca() || alloca->isSwiftError())
                        fixed = false;
                }
                auto *call = llvm::dyn_cast<llvm::CallBase>(&inst);
                if (!call)
                    continue;
                auto *callee = call->getCalledFunction();
                if (call->isInlineAsm() || call->hasFnAttr(llvm::Attribute::ReturnsTwice) ||
                    !llvm::isa<llvm::CallInst>(call) ||
                    (callee && (callee->getName().starts_with("llvm.stack") ||
                                callee->getName().starts_with("llvm.coro."))))
                    fixed = false;
                if (callee == guard && call != entry && !call->hasOperandBundles() &&
                    llvm::isa<llvm::CallInst>(call))
                    redundant.push_back(llvm::cast<llvm::CallInst>(call));
            }
        }
        if (fixed)
            for (auto *check : redundant)
                check->eraseFromParent();
    }
}

static unsigned compactWorkerLimit() {
#ifdef __APPLE__
    // A wide compact link can keep more LLVM contexts and imports resident.
    if (physicalMemoryBytes() >= 64ULL * 1024 * 1024 * 1024)
        return 18;
#endif
    return 12;
}

int main(int argc, char **argv) {
    if (argc == 2 && llvm::StringRef(argv[1]) == "--compact-workers") {
        llvm::outs() << compactWorkerLimit() << '\n';
        return 0;
    }
    if (argc == 2 && llvm::StringRef(argv[1]) == "--version") {
        unsigned major, minor, patch;
        LLVMGetVersion(&major, &minor, &patch);
        llvm::outs() << "teyra-llvm-release/v4 " << major << '.' << minor << '.' << patch << '\n';
        return 0;
    }
    const llvm::StringRef mode(argc > 1 ? argv[1] : "");
    const bool checked = argc == 6 && (mode == "thin-checked" || mode == "thin-checked-compact");
    const bool compact = argc == 6 && (mode == "thin-compact" || mode == "thin-checked-compact");
    const bool thin = (argc == 6 && mode == "thin") || checked || compact;
    const bool measured = argc == 5 && mode == "weighted-checked";
    const bool weighted = measured || (argc == 5 && mode == "weighted");
    if (!thin && !weighted) {
        llvm::errs() << "usage: teyra-llvm-release thin <ir> <prefix> <parts> <target.bc>\n"
                     << "       teyra-llvm-release thin-compact <ir> <prefix> <parts> <target.bc>\n"
                     << "       teyra-llvm-release thin-checked[-compact] <ir> <prefix> <parts> <target.bc>\n"
                     << "       teyra-llvm-release weighted[-checked] <ir> <prefix> <parts>\n";
        return 2;
    }
    unsigned partitions = 0;
    if (llvm::StringRef(argv[4]).getAsInteger(10, partitions) || partitions == 0 || partitions > 64) {
        llvm::errs() << "invalid LLVM partition count\n";
        return 2;
    }

#ifdef __APPLE__
    if (compact && readTextPartitions(argv[2], argv[3], argv[5], partitions))
        llvm::sys::Process::Exit(finishPartitions(argv[3], partitions, checked), true);
#endif
    llvm::LLVMContext context;
    auto module = readModule(argv[2], context);
    if (!module || (thin && !lowerCoroutines(*module, argv[5])))
        return 1;
    if (measured)
        coalesceFrameChecks(*module);
    if (weighted)
        balanceFunctions(*module, partitions);

    const llvm::StringRef prefix(argv[3]);
#ifdef __APPLE__
    const auto workers = partitionWorkers(partitions, module->size());
    if (workers > 1 && canPlanPartitions(*module)) {
        // Compact mode has an explicit linker export list. Keep the original
        // partition layout when the linker discovers exports implicitly.
        const auto owners = compact ? planCompactBySource(*module, partitions) : planPartitions(*module, partitions);
        // ThinLTO needs global symbol names and DWARF metadata. Cloned SSA
        // values can use numeric slots, keeping temporary names out of bitcode.
        if (thin)
            context.setDiscardValueNames(true);
        if (!writeIndependentPartitions(*module, owners, prefix, partitions, thin, compact, workers))
            return 1;
        // Every partition has been verified and closed. Release the large
        // shared LLVM input with the process after all workers have exited.
        llvm::sys::Process::Exit(finishPartitions(prefix, partitions, checked), true);
    }
#endif

    bool success = true;
    unsigned number = 0;
    llvm::SplitModule(*module, partitions, [&](std::unique_ptr<llvm::Module> part) {
        if (success) {
            const auto path = prefix.str() + std::to_string(number++) + (thin ? ".o" : "");
            success = writePartition(*part, path, thin, compact);
        }
    }, false, true);
    return success && number == partitions ? finishPartitions(prefix, partitions, checked) : 1;
}
