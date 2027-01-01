// Fast path for the line-oriented native module emitted by Teyra. LLVM still
// parses, lowers and verifies every function and global. Other inputs are
// handed back to the regular whole-module reader.
#pragma once

#include "llvm/ADT/StringMap.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Transforms/Utils/ModuleUtils.h"

namespace {
using Text = llvm::StringRef;
struct Definition {
    Text name, text;
    unsigned part;
    bool function, live;
    llvm::SmallVector<unsigned, 4> dependencies;
};

static Text symbolName(Text text) {
    return text.take_front(
        text.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-$"));
}

// A literal may contain text that looks like an address or a debug id.
// LLVM encodes an embedded quote as \22. Exclude quoted spans in one pass.
template <typename Visitor> static bool visitReferences(Text input, char marker, Visitor visit) {
    while (!input.empty()) {
        const auto quote = input.find('"');
        auto range = input.take_front(quote);
        for (;;) {
            const auto pos = range.find(marker);
            if (pos == Text::npos)
                break;
            range = range.drop_front(pos + 1);
            if (!visit(range))
                return false;
        }
        if (quote == Text::npos)
            return true;
        input = input.drop_front(quote + 1);
        const auto end = input.find('"');
        if (end == Text::npos)
            return false;
        input = input.drop_front(end + 1);
    }
    return true;
}

struct TextPlan {
    std::string shared, descriptors;
    std::size_t functions = 0;
    // Parse even unreferenced metadata. A worker with one less unit gets
    // the complete set, while the others load only their reachable closure.
    unsigned fullDebugPart = ~0U;
    std::vector<Definition> symbols;
    std::vector<std::pair<std::size_t, Text>> prototypes;
    llvm::StringMap<unsigned> names;
    std::vector<Text> debug;
    std::vector<unsigned> debugIndex;

    bool collect(Text input);
    bool assign(unsigned parts, Text target);
    unsigned file(Text header) const;
    std::string render(unsigned part) const;
};

bool TextPlan::collect(Text input) {
    if (!input.starts_with("; Teyra native LLVM module\n") || input.contains('\0'))
        return false;
    while (!input.empty()) {
        const auto n = input.find('\n');
        if (n == Text::npos)
            return false;
        auto line = input.take_front(n + 1);
        input = input.drop_front(n + 1);
        const bool function = line.starts_with("define ");
        if (function || line.starts_with("@")) {
            const auto at = line.find('@');
            if (at == Text::npos)
                return false;
            const auto name = symbolName(line.drop_front(at + 1));
            if (name.empty() || (name.front() >= '0' && name.front() <= '9') || name.starts_with("llvm.") ||
                !names.try_emplace(name, symbols.size()).second)
                return false;
            const auto tail = line.drop_front(at + 1 + name.size());
            if (function) {
                const auto end = input.find("\n}\n");
                if (end == Text::npos || !tail.starts_with("(") || !line.ends_with(" {\n") ||
                    line.contains("personality ") || line.contains("prefix ") || line.contains("prologue "))
                    return false;
                line = Text(line.data(), line.size() + end + 3);
                if (line.contains('"') || line.contains("blockaddress("))
                    return false;
                input = input.drop_front(end + 3);
            } else if (!tail.starts_with(" = private ") && !tail.starts_with(" = internal ") &&
                       !tail.starts_with(" = linkonce_odr ")) {
                return false;
            }
            if (!function &&
                (tail.contains("blockaddress(") || tail.contains(" alias ") || tail.contains(" ifunc ")))
                return false;
            if (function)
                ++functions;
            const bool root =
                function && !line.starts_with("define internal ") && !line.starts_with("define linkonce_odr ");
            symbols.push_back({name, line, 0, function, root, {}});
        } else if (line.starts_with("!llvm.dbg.cu = ") || line.starts_with("!llvm.module.flags = ")) {
            descriptors.append(line.data(), line.size());
        } else if (line.starts_with("!")) {
            auto number = line.drop_front();
            unsigned id;
            if (number.consumeInteger(10, id) || id >= (1U << 24) || !number.starts_with(" = "))
                return false;
            if (id >= debugIndex.size())
                debugIndex.resize(id + 1, 0);
            if (debugIndex[id])
                return false;
            debug.push_back(line);
            debugIndex[id] = debug.size();
        } else if (line.starts_with("declare ")) {
            ++functions;
            prototypes.emplace_back(symbols.size(), line);
        } else if (line.trim().empty() || line.starts_with(";") || line.starts_with("%") ||
                   line.starts_with("target ") || line.starts_with("source_filename = ")) {
            shared.append(line.data(), line.size());
        } else {
            return false;
        }
    }
    return !symbols.empty() && !debug.empty() && functions > 0;
}

unsigned TextPlan::file(Text header) const {
    const auto marker = header.find(" !dbg !");
    if (marker == Text::npos)
        return 0;
    auto tag = header.drop_front(marker + 7);
    unsigned id;
    if (tag.consumeInteger(10, id) || id >= debugIndex.size() || !debugIndex[id])
        return 0;
    auto line = debug[debugIndex[id] - 1];
    const auto file = line.rfind(", file: !");
    if (file == Text::npos)
        return 0;
    line = line.drop_front(file + 9);
    return line.consumeInteger(10, id) || id >= debugIndex.size() ? 0 : debugIndex[id];
}

// Only the balancing heuristic depends on this estimate. Use the target's
// own LLVM layout for named aggregates instead of assuming a fixed ABI.
static std::uint64_t estimatedCost(Text body, const llvm::StringMap<unsigned> &widths,
                                   std::uint64_t &instructions) {
    // Getters can omit the label on their first basic block.
    std::uint64_t cost = body.starts_with("  ") ? 8 : 0;
    while (!body.empty()) {
        const auto split = body.split('\n');
        auto line = split.first;
        body = split.second;
        if (line.empty() || line == "}" || line.starts_with("  call void @llvm.dbg."))
            continue;
        if (line.ends_with(":")) {
            cost += 8;
            continue;
        }
        ++instructions;
        ++cost;
        if (!line.starts_with("  "))
            continue;
        line = line.drop_front(2);
        if (line.starts_with("%"))
            line = line.split(" = ").second;
        if (!line.consume_front("load ") && !line.consume_front("store ") && !line.consume_front("alloca ") &&
            !line.consume_front("call ") && !line.consume_front("insertvalue ") && !line.consume_front("phi "))
            continue;
        if (line.consume_front("%")) {
            cost += widths.lookup(symbolName(line));
        } else if (line.consume_front("[")) {
            std::uint64_t size;
            if (!line.consumeInteger(10, size) && line.starts_with(" x i8]"))
                cost += std::min<std::uint64_t>(1024, size / 64);
        }
    }
    return cost;
}

static std::unique_ptr<llvm::Module> readTextPart(const TextPlan &plan, unsigned part, Text file, Text target,
                                                  llvm::LLVMContext &context) {
    auto piece = plan.render(part);
    if (piece.empty())
        return nullptr;
    llvm::SMDiagnostic error;
    auto module = llvm::parseIR(llvm::MemoryBufferRef(piece, file), error, context);
    if (!module || !canPlanPartitions(*module) || llvm::verifyModule(*module, nullptr))
        return nullptr;
    // Keep cross-shard targets visible to LLVM's global DCE. Only original
    // local or discardable definitions need pinning. The artificial root
    // cannot collide with input globals (reserved above) and must not escape.
    llvm::SmallVector<llvm::GlobalValue *, 64> pinned;
    for (const auto &symbol : plan.symbols) {
        if (symbol.part != part)
            continue;
        auto *value = module->getNamedValue(symbol.name);
        if (!value || value->isDeclaration() || llvm::isa<llvm::Function>(value) != symbol.function)
            return nullptr;
        if (symbol.live && !value->hasExternalLinkage())
            pinned.push_back(value);
    }
    if (!pinned.empty())
        llvm::appendToCompilerUsed(*module, pinned);
    if (!lowerCoroutines(*module, target) || !canPlanPartitions(*module))
        return nullptr;
    if (!pinned.empty()) {
        auto *used = module->getNamedGlobal("llvm.compiler.used");
        if (!used || !used->use_empty())
            return nullptr;
        used->eraseFromParent();
    }
    for (const auto &symbol : plan.symbols) {
        if (symbol.part != part || !symbol.live)
            continue;
        const auto *value = module->getNamedValue(symbol.name);
        if (!value || value->isDeclaration() || llvm::isa<llvm::Function>(value) != symbol.function)
            return nullptr;
    }

    return module;
}

bool TextPlan::assign(unsigned parts, Text target) {
    llvm::LLVMContext types;
    llvm::SMDiagnostic error;
    auto skeleton = llvm::parseIR(llvm::MemoryBufferRef(shared, "types"), error, types);
    auto probe = readModule(target, types);
    if (!skeleton || !probe)
        return false;
    llvm::StringMap<unsigned> widths;
    auto common = Text(shared);
    while (!common.empty()) {
        const auto split = common.split('\n');
        common = split.second;
        if (!split.first.starts_with("%"))
            continue;
        auto name = symbolName(split.first.drop_front());
        auto *type = llvm::StructType::getTypeByName(types, name);
        if (!type || !type->isSized())
            return false;
        auto bytes = probe->getDataLayout().getTypeAllocSize(type);
        if (bytes.isScalable())
            return false;
        widths.try_emplace(name, std::min<std::uint64_t>(1024, bytes.getFixedValue() / 64));
    }

    // Only LLVM eliminates unused bodies. Mark the transitively reachable
    // subset so definitions whose users lie on other workers survive O0.
    std::vector<unsigned> ready;
    for (unsigned i = 0; i < symbols.size(); ++i) {
        auto &def = symbols[i];
        if (def.live)
            ready.push_back(i);
        auto tail = def.text.drop_front(def.text.find('@') + 1 + def.name.size());
        if (!visitReferences(tail, '@', [&](Text ref) {
                auto name = symbolName(ref);
                if (name.empty())
                    return false;
                if (auto it = names.find(name); it != names.end())
                    def.dependencies.push_back(it->second);
                return true;
            }))
            return false;
    }
    if (ready.empty())
        return false;
    while (!ready.empty()) {
        auto index = ready.back();
        ready.pop_back();
        for (auto id : symbols[index].dependencies) {
            if (!symbols[id].live) {
                symbols[id].live = true;
                ready.push_back(id);
            }
        }
    }
    // Coroutine splitting expands one body into several functions. Get
    // these weights from LLVM for the small exceptional subset only.
    llvm::StringMap<std::uint64_t> coroutines;
    std::uint64_t coroutineBytes = 0, instructions = 0;
    for (auto &def : symbols) {
        if (def.live && def.function && def.text.contains("@llvm.coro.")) {
            def.part = parts;
            coroutineBytes += def.text.size();
        }
    }
    if (coroutineBytes) {
        if (coroutineBytes > (16U << 20))
            return false;
        llvm::LLVMContext context;
        auto lowered = readTextPart(*this, parts, "coroutines", target, context);
        if (!lowered)
            return false;
        for (const auto &fn : *lowered) {
            if (fn.isDeclaration())
                continue;
            Text source = fn.getName();
            if (!names.contains(source))
                source = source.rsplit('.').first;
            auto found = names.find(source);
            if (found == names.end() || symbols[found->second].part != parts)
                return false;
            coroutines[source] += compactCost(fn, true);
            instructions += fn.getInstructionCount();
        }
    }

    CompactGroups<Definition *, unsigned> groups(parts);
    for (auto &def : symbols) {
        if (!def.function || !def.live) {
            def.part = namePartition(def.name, parts);
            continue;
        }
        const auto split = def.text.split('\n');
        auto cost =
            def.part == parts ? coroutines.lookup(def.name) : estimatedCost(split.second, widths, instructions);
        if (!cost)
            return false;
        if (def.text.starts_with("define linkonce_odr ")) {
            def.part = namePartition(def.name, parts);
            groups.fixed(def.part, cost);
        } else {
            groups.add(&def, file(split.first), cost);
        }
    }
    // Large embedded literals can push very small programs past the text
    // size threshold. Keep the normal small-module grouping in that case.
    if (instructions / parts < 32 * 1024)
        return false;
    groups.balance(true, [](Definition *def, unsigned part) { def->part = part; });
    return true;
}

static bool declaration(const Definition &block, std::string &out) {
    auto line = block.text.take_front(block.text.find('\n'));
    if (block.function) {
        if (!line.consume_front("define ") || !line.consume_back(" {"))
            return false;
        line = line.take_front(line.find(" !dbg !"));
        line.consume_back(" presplitcoroutine");
        if (line.consume_front("internal "))
            out += "declare hidden ";
        else {
            line.consume_front("linkonce_odr ");
            out += "declare ";
        }
        out.append(line.data(), line.size());
        out += '\n';
        return true;
    }
    auto value = line.drop_front(block.name.size() + 1);
    if (!value.consume_front(" = "))
        return false;
    out += '@';
    out.append(block.name.data(), block.name.size());
    out += " = external ";
    if (value.consume_front("private ") || value.consume_front("internal "))
        out += "hidden ";
    else
        value.consume_front("linkonce_odr ");
    if (value.consume_front("unnamed_addr "))
        out += "unnamed_addr ";
    if (value.consume_front("global "))
        out += "global ";
    else if (value.consume_front("constant "))
        out += "constant ";
    else
        return false;
    size_t end;
    if (value.starts_with("{") || value.starts_with("[")) {
        size_t depth = 0;
        end = Text::npos;
        for (size_t i = 0; i < value.size(); i++) {
            if (value[i] == '{' || value[i] == '[')
                ++depth;
            else if (value[i] == '}' || value[i] == ']') {
                if (!depth)
                    return false;
                if (--depth == 0) {
                    end = i;
                    break;
                }
            }
        }
    } else
        end = value.find(' ');
    if (end == Text::npos)
        return false;
    auto type = value.take_front(end + 1).rtrim();
    out.append(type.data(), type.size());
    auto align = value.rfind(", align ");
    if (align != Text::npos)
        out += value.drop_front(align).str();
    out += '\n';
    return true;
}

// Compute the local closure of DWARF records, as well as external prototypes.
// Scan numbered references, never the contents of literal string payloads.
std::string TextPlan::render(unsigned shard) const {
    std::vector<bool> used(symbols.size()), needed(debug.size(), shard == fullDebugPart);
    llvm::SmallVector<unsigned, 64> pending;
    auto metadata = [&](Text part) {
        return visitReferences(part, '!', [&](Text ref) {
            if (ref.empty() || ref[0] < '0' || ref[0] > '9')
                return true;
            unsigned id;
            if (ref.consumeInteger(10, id) || id >= debugIndex.size() || !debugIndex[id])
                return false;
            const unsigned index = debugIndex[id] - 1;
            if (!needed[index]) {
                needed[index] = true;
                pending.push_back(index);
            }
            return true;
        });
    };
    if (!metadata(descriptors))
        return {};
    size_t bytes = shared.size() + descriptors.size();
    for (const auto &block : symbols) {
        if (block.part != shard)
            continue;
        bytes += block.text.size();
        for (auto dependency : block.dependencies)
            used[dependency] = true;
        if (block.function && !metadata(block.text))
            return {};
    }
    while (!pending.empty()) {
        auto id = pending.pop_back_val();
        bytes += debug[id].size();
        if (!metadata(debug[id]))
            return {};
    }
    std::string result;
    result.reserve(bytes + 2097152);
    result += shared;
    result += descriptors;
    for (size_t i = 0; i < needed.size(); i++)
        if (needed[i])
            result.append(debug[i].data(), debug[i].size());
    auto proto = prototypes.begin();
    for (size_t i = 0; i <= used.size(); i++) {
        while (proto != prototypes.end() && proto->first == i) {
            result.append(proto->second.data(), proto->second.size());
            ++proto;
        }
        if (i == used.size())
            break;
        const auto &b = symbols[i];
        if (b.part == shard)
            result.append(b.text.data(), b.text.size());
        else if (used[i] && !declaration(b, result))
            return {};
    }
    return result;
}

static bool writeTextPartition(const TextPlan &plan, unsigned part, Text file, Text prefix, Text target,
                               bool last) {
    llvm::LLVMContext context;
    auto module = readTextPart(plan, part, file, target, context);
    if (!module)
        return false;
    PartitionPlan owners;
    for (auto &fn : *module) {
        exposeLocal(fn);
        if (!fn.isDeclaration())
            owners[&fn] = part;
    }
    for (auto &global : module->globals()) {
        exposeLocal(global);
        if (!global.isDeclaration())
            owners[&global] = part;
    }
    context.setDiscardValueNames(true);
    llvm::ValueToValueMapTy values;
    auto slice = cloneCompactPartition(*module, values, owners, part);
    auto path = prefix.str() + std::to_string(part) + ".o";
    if (!writePartition(*slice, path, true, true))
        return false;
    if (last)
        _exit(0);
    return true;
}

static bool readTextPartitions(Text file, Text prefix, Text target, unsigned count) {
    // Small modules and memory-constrained hosts use the ordinary reader.
    // Nothing is indexed before every partition has passed verification.
    std::uint64_t bytes;
    if (count < 4 || llvm::sys::fs::file_size(file, bytes) || bytes < (64ULL << 20) ||
        bytes > physicalMemoryBytes() / 32 || pthread_is_threaded_np())
        return false;
    auto input = llvm::MemoryBuffer::getFile(file);
    TextPlan plan;
    if (!input || !plan.collect((*input)->getBuffer()) || !plan.assign(count, target))
        return false;
    const auto workers = partitionWorkers(count, plan.functions);
    if (workers < 4)
        return false;
    plan.fullDebugPart = workers - 1;
    return writePartitionLanes(workers, [&](unsigned first, unsigned step, bool child) {
        for (unsigned i = first; i < count; i += step) {
            if (!writeTextPartition(plan, i, file, prefix, target, child && i + step >= count))
                return false;
        }
        return true;
    });
}
} // namespace
