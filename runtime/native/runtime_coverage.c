/* Native Veyra coverage counters.
 *
 * The compiler emits a fixed registration table and one call to
 * __veyra_cov_hit(id) at the start of every instrumented basic block. This
 * file owns the bounded counter storage and the clean-exit dump. It is linked
 * only when the generated program contains coverage calls, so ordinary
 * binaries keep the previous runtime bytes and memory footprint.
 *
 * Dump selection:
 *   VEYRA_COVERAGE_FILE  exact output path (atomic replace);
 *   VEYRA_COVERAGE_DIR   directory selected by the test runner, which writes
 *                        one cov-<pid>.json file per test child.
 * With neither variable set the counters stay in memory and nothing is written.
 */
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <process.h>
#define vr_cov_pid _getpid
#else
#include <unistd.h>
#define vr_cov_pid getpid
#endif

enum {
    VR_COV_MAX_FUNCTIONS = 65536,
    VR_COV_MAX_BLOCKS = 262144,
    VR_COV_MAX_BRANCHES = 524288,
    VR_COV_MAX_TEXT = 16777216
};

typedef struct {
    const char *file;
    size_t file_len;
    const char *name;
    size_t name_len;
    int32_t line;
    int32_t column;
} VCovFunction;

typedef struct {
    _Atomic uint64_t hits;
    int32_t function;
    int32_t line;
    int32_t column;
} VCovBlock;

typedef struct {
    int32_t target_block;
    int32_t function;
    int32_t line;
    int32_t column;
} VCovBranch;

static VCovFunction cov_functions[VR_COV_MAX_FUNCTIONS];
static VCovBlock cov_blocks[VR_COV_MAX_BLOCKS];
static VCovBranch cov_branches[VR_COV_MAX_BRANCHES];
static int32_t cov_function_count;
static int32_t cov_block_count;
static int32_t cov_branch_count;
static int cov_atexit_registered;
static int cov_flushed;

static void cov_fail(const char *message) {
    fprintf(stderr, "Veyra coverage error: %s\n", message);
    fflush(NULL);
    exit(72);
}

static void cov_json_string(FILE *out, const char *text, size_t length) {
    fputc('"', out);
    for (size_t i = 0; i < length; i++) {
        unsigned char byte = (unsigned char)text[i];
        if (byte == '"' || byte == '\\') {
            fputc('\\', out);
            fputc((char)byte, out);
        } else if (byte == 8) {
            fputs("\\b", out);
        } else if (byte == 12) {
            fputs("\\f", out);
        } else if (byte == 10) {
            fputs("\\n", out);
        } else if (byte == 13) {
            fputs("\\r", out);
        } else if (byte == 9) {
            fputs("\\t", out);
        } else if (byte < 32) {
            fprintf(out, "\\u%04x", (unsigned)byte);
        } else {
            fputc((char)byte, out);
        }
    }
    fputc('"', out);
}

static int cov_target(char *buffer, size_t capacity) {
    const char *file = getenv("VEYRA_COVERAGE_FILE");
    if (file && *file) {
        if (strlen(file) >= capacity) { return 0; }
        strcpy(buffer, file);
        return 1;
    }
    const char *directory = getenv("VEYRA_COVERAGE_DIR");
    if (!directory || !*directory) { return 0; }
    int written = snprintf(buffer, capacity, "%s/cov-%ld.json", directory, (long)vr_cov_pid());
    return written > 0 && (size_t)written < capacity;
}

static int cov_write_dump(const char *target) {
    size_t length = strlen(target);
    if (length > VR_COV_MAX_TEXT - 64) { return 0; }
    char *temporary = (char *)malloc(length + 64);
    if (!temporary) { return 0; }
#ifdef _WIN32
    snprintf(temporary, length + 64, "%s.tmp-%ld", target, (long)vr_cov_pid());
#else
    snprintf(temporary, length + 64, "%s.tmp-%ld", target, (long)vr_cov_pid());
#endif
    FILE *out = fopen(temporary, "wb");
    if (!out) { free(temporary); return 0; }
    fputs("{\"schema_version\":1,\"tool\":\"veyra-coverage\",\"pid\":", out);
    fprintf(out, "%ld", (long)vr_cov_pid());
    fputs(",\"blocks\":[", out);
    for (int32_t index = 0; index < cov_block_count; index++) {
        const VCovBlock *block = &cov_blocks[index];
        const VCovFunction *function = &cov_functions[block->function];
        if (index) { fputc(',', out); }
        fprintf(out, "{\"id\":%d,\"file\":", (int)index);
        cov_json_string(out, function->file, function->file_len);
        fputs(",\"function\":", out);
        cov_json_string(out, function->name, function->name_len);
        fprintf(out, ",\"line\":%d,\"column\":%d,\"hits\":%llu}",
            (int)block->line, (int)block->column,
            (unsigned long long)atomic_load_explicit(&block->hits, memory_order_relaxed));
    }
    fputs("],\"branches\":[", out);
    for (int32_t index = 0; index < cov_branch_count; index++) {
        const VCovBranch *branch = &cov_branches[index];
        const VCovFunction *function = &cov_functions[branch->function];
        uint64_t target_hits = branch->target_block >= 0 && branch->target_block < cov_block_count
            ? atomic_load_explicit(&cov_blocks[branch->target_block].hits, memory_order_relaxed) : 0;
        if (index) { fputc(',', out); }
        fprintf(out, "{\"id\":%d,\"file\":", (int)index);
        cov_json_string(out, function->file, function->file_len);
        fputs(",\"function\":", out);
        cov_json_string(out, function->name, function->name_len);
        fprintf(out, ",\"line\":%d,\"column\":%d,\"target_block\":%d,\"taken\":%s}",
            (int)branch->line, (int)branch->column, (int)branch->target_block,
            target_hits ? "true" : "false");
    }
    fputs("]}\n", out);
    int failed = ferror(out) != 0;
    if (fclose(out) != 0) { failed = 1; }
    if (!failed) {
#ifdef _WIN32
        remove(target);
#endif
        if (rename(temporary, target) != 0) { failed = 1; }
    }
    if (failed) { remove(temporary); }
    free(temporary);
    return failed ? 0 : 1;
}

static void cov_atexit(void) {
    if (cov_flushed) { return; }
    char target[4096];
    if (!cov_target(target, sizeof(target))) { cov_flushed = 1; return; }
    cov_flushed = 1;
    if (!cov_write_dump(target)) {
        fprintf(stderr, "Veyra coverage error: cannot write the coverage dump\n");
        fflush(NULL);
        _Exit(72);
    }
}

static void cov_prepare_exit(void) {
    if (cov_atexit_registered) { return; }
    cov_atexit_registered = 1;
    char target[4096];
    if (!cov_target(target, sizeof(target))) { return; }
    if (atexit(cov_atexit) != 0) { cov_fail("cannot register the coverage exit handler"); }
}

void __veyra_cov_register_function(int32_t id, const char *file, int64_t file_len,
    const char *name, int64_t name_len, int32_t line, int32_t column) {
    if (id != cov_function_count || id < 0 || id >= VR_COV_MAX_FUNCTIONS ||
        file_len < 0 || name_len < 0 || !file || !name) {
        cov_fail("invalid coverage function registration");
    }
    if ((size_t)file_len > VR_COV_MAX_TEXT || (size_t)name_len > VR_COV_MAX_TEXT) {
        cov_fail("coverage function metadata exceeds its byte limit");
    }
    VCovFunction *function = &cov_functions[cov_function_count++];
    function->file = file; function->file_len = (size_t)file_len;
    function->name = name; function->name_len = (size_t)name_len;
    function->line = line; function->column = column;
    cov_prepare_exit();
}

void __veyra_cov_register_block(int32_t id, int32_t function, int32_t line, int32_t column) {
    if (id != cov_block_count || id < 0 || id >= VR_COV_MAX_BLOCKS ||
        function < 0 || function >= cov_function_count || line < 0 || column < 0) {
        cov_fail("invalid coverage block registration");
    }
    VCovBlock *block = &cov_blocks[cov_block_count++];
    atomic_init(&block->hits, 0);
    block->function = function; block->line = line; block->column = column;
}

void __veyra_cov_register_branch(int32_t id, int32_t target_block, int32_t function, int32_t line, int32_t column) {
    if (id != cov_branch_count || id < 0 || id >= VR_COV_MAX_BRANCHES ||
        target_block < 0 || target_block >= cov_block_count ||
        function < 0 || function >= cov_function_count || line < 0 || column < 0) {
        cov_fail("invalid coverage branch registration");
    }
    VCovBranch *branch = &cov_branches[cov_branch_count++];
    branch->target_block = target_block; branch->function = function;
    branch->line = line; branch->column = column;
}

void __veyra_cov_hit(int32_t id) {
    if (id < 0 || id >= cov_block_count) { cov_fail("coverage block id is not registered"); }
    atomic_fetch_add_explicit(&cov_blocks[id].hits, 1, memory_order_relaxed);
}

void __veyra_cov_flush(void) {
    if (cov_flushed) { return; }
    if (cov_block_count == 0) { cov_flushed = 1; return; }
    char target[4096];
    if (!cov_target(target, sizeof(target))) { cov_flushed = 1; return; }
    cov_flushed = 1;
    if (!cov_write_dump(target)) { cov_fail("cannot write the coverage dump"); }
}
