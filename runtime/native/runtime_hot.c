/* Desktop development patches. The compiler loads only its own linker
   output, from the owner's private run directory. An image can remain
   reachable through coroutine frames, closures and native callbacks. */
#include <dlfcn.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

enum { HOT_ABI = 1, HOT_MAX_IMAGES = 256, HOT_MAX_SLOTS = 65536 };

struct HotEdit { int32_t slot; void *target; };
struct HotPatch {
    int32_t abi;
    int32_t count;
    const char *build;
    const struct HotEdit *edits;
};

extern const int32_t __teyra_hot_slots;
extern const char __teyra_hot_build[];
static _Atomic(void **) hot_active;
static void *hot_images[HOT_MAX_IMAGES];
static void **hot_tables[HOT_MAX_IMAGES];
static unsigned hot_count;
static unsigned hot_seen;
static unsigned hot_pending;
static char hot_status[2080];
static const char *hot_dir;

void *vr_hot_target(int32_t slot, void *original) {
    void **table = atomic_load_explicit(&hot_active, memory_order_acquire);
    return table && table[slot] ? table[slot] : original;
}

static int hot_path(char *output, size_t size, const char *name, unsigned revision) {
    int written = revision ? snprintf(output, size, "%s/%s-%u", hot_dir, name, revision)
                           : snprintf(output, size, "%s/%s", hot_dir, name);
    return written > 0 && (size_t)written < size;
}

static int vr_hot_enabled(void) {
    return hot_dir != NULL;
}

static void vr_hot_start(void) {
    const char *directory = getenv("TEYRA_DEV_NATIVE");
    struct stat info;
    if (directory && *directory && strlen(directory) <= 1024 &&
        lstat(directory, &info) == 0 && S_ISDIR(info.st_mode) &&
        info.st_uid == geteuid() && !(info.st_mode & 077))
        hot_dir = directory;
}

static const char *hot_install(const char *path, int *rebuild) {
    *rebuild = 0;
    if (hot_count >= HOT_MAX_IMAGES) {
        *rebuild = 1;
        return "loaded image limit reached";
    }
    const int32_t slots = __teyra_hot_slots;
    if (slots <= 0 || slots > HOT_MAX_SLOTS) return "invalid native host table";
    int flags = RTLD_LOCAL | RTLD_NOW;
#ifdef RTLD_FIRST
    flags |= RTLD_FIRST;
#endif
    void *image = dlopen(path, flags);
    if (!image) {
        *rebuild = 1;
        const char *problem = dlerror();
        return problem ? problem : "could not load native patch";
    }
    const struct HotPatch *patch = dlsym(image, "__teyra_hot_patch");
    const char *problem = "invalid native patch identity";
    void **next = NULL;
    unsigned char *seen = NULL;
    if (!patch || patch->abi != HOT_ABI || patch->count <= 0 || patch->count > slots ||
        !patch->build || !patch->edits || strncmp(patch->build, __teyra_hot_build, 33) != 0)
        goto reject;
    problem = "could not allocate native dispatch table";
    next = calloc((size_t)slots, sizeof(*next));
    seen = calloc((size_t)slots, sizeof(*seen));
    if (!next || !seen) goto reject;
    void **previous = atomic_load_explicit(&hot_active, memory_order_acquire);
    if (previous) memcpy(next, previous, (size_t)slots * sizeof(*next));
    for (int32_t i = 0; i < patch->count; i++) {
        const struct HotEdit *edit = patch->edits + i;
        if (edit->slot < 0 || edit->slot >= slots || !edit->target || seen[edit->slot]) {
            problem = "invalid native patch slot";
            goto reject;
        }
        seen[edit->slot] = 1;
        next[edit->slot] = edit->target;
    }
    free(seen);
    hot_images[hot_count] = image;
    hot_tables[hot_count++] = next;
    atomic_store_explicit(&hot_active, next, memory_order_release);
    return NULL;

reject:
    free(seen);
    free(next);
    dlclose(image);
    return problem;
}

static void hot_acknowledge(void) {
    char receipt[1100], temporary[1100];
    if (!hot_path(receipt, sizeof receipt, "receipt", hot_pending) ||
        !hot_path(temporary, sizeof temporary, "writing", hot_pending)) return;
    FILE *file = fopen(temporary, "w");
    if (!file) return;
    int written = fputs(hot_status, file);
    if (fclose(file) == 0 && written >= 0 && rename(temporary, receipt) == 0) hot_pending = 0;
}

static void vr_hot_poll(void) {
    if (!hot_dir) return;
    if (hot_pending) {
        hot_acknowledge();
        return;
    }
    char path[1100];
    if (!hot_path(path, sizeof path, "request", 0)) return;
    FILE *file = fopen(path, "r");
    if (!file) return;
    unsigned revision = 0;
    int complete = fscanf(file, "%u", &revision);
    fclose(file);
    if (complete != 1 || !revision || revision <= hot_seen) return;
    unlink(path);
    if (!hot_path(path, sizeof path, "image", revision)) return;
    int rebuild;
    const char *problem = hot_install(path, &rebuild);
    if (problem) snprintf(hot_status, sizeof hot_status, "%s\n%.2048s\n", rebuild ? "rebuild" : "error", problem);
    else memcpy(hot_status, "ok\n", 4);
    hot_seen = hot_pending = revision;
    hot_acknowledge();
}
