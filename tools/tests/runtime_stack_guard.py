"""Check the real hosted stack guard on macOS and glibc Linux."""

from pathlib import Path
import platform
import subprocess
import sys
import tempfile


SOURCE = r'''
#define _XOPEN_SOURCE 700
#include "runtime/native/runtime.c"
#include <assert.h>
#include <ucontext.h>

/* Keep a real call even under -O3. Each recursion step must use a frame. */
static void (*volatile check)(void) = vr_stack_check;
__attribute__((noinline)) static int descend(unsigned n) {
    volatile unsigned char cells[2048];
    cells[n & 2047] = (unsigned char)n;
    check();
    int result = n ? descend(n - 1) : 0;
    return result + cells[n & 2047];
}

static int overflow;
static void exercise(void) {
    check();
    uintptr_t low = vr_stack_bounds.low, high = vr_stack_bounds.high;
    uintptr_t reserve = vr_stack_bounds.stop - low;
    uintptr_t here = (uintptr_t)&low;
    assert(low < here && here < high && here >= vr_stack_bounds.stop);
    uintptr_t cap = (high - low) * 3 / 4;
    assert(reserve == (cap < 272 * 1024 ? cap : 272 * 1024));
    assert(descend(10) == 55);
    if (overflow) {
        /* Avoid an unbounded descent on a host with an unlimited main stack. */
        if (high - low > 64 * 1024 * 1024) exit(77);
        descend(1000000);
        abort();
    }
}

static void *worker(void *unused) {
    exercise();
    return NULL;
}

static ucontext_t original, other;
static int switched;
static void alternate(void) {
    exercise();
    assert(vr_stack_bounds.high - vr_stack_bounds.low == 516 * 1024);
    switched = 1;
}

int main(int argc, char **argv) {
    assert(argc == 2);
    overflow = atoi(argv[1]);
    if (overflow == 1) exercise();
    check();
    const VrStackBounds main = vr_stack_bounds;
    void *stack = NULL;
    assert(posix_memalign(&stack, (size_t)sysconf(_SC_PAGESIZE), 1024 * 1024) == 0);
    int mode = overflow;
    /* Reuse the same upper address on newly created threads of different sizes. */
    for (int i = 0; i < 3; ++i) {
        size_t size = (1024 * 1024) >> i;
        pthread_attr_t attr;
        pthread_t thread;
        overflow = mode == 2 + i;
        assert(pthread_attr_init(&attr) == 0);
        assert(pthread_attr_setstack(&attr, (char *)stack + 1024 * 1024 - size, size) == 0);
        assert(pthread_create(&thread, &attr, worker, NULL) == 0);
        assert(pthread_join(thread, NULL) == 0);
        assert(pthread_attr_destroy(&attr) == 0);
    }
    overflow = mode == 5;
    assert(getcontext(&other) == 0);
    other.uc_stack.ss_sp = stack;
    other.uc_stack.ss_size = 1024 * 1024;
    other.uc_stack.ss_flags = 0;
    other.uc_link = &original;
    makecontext(&other, alternate, 0);
    assert(swapcontext(&original, &other) == 0 && switched);
    assert(descend(10) == 55);
#if defined(__APPLE__)
    assert(atomic_load(&vr_main_stack_stop) == main.stop);
    assert(atomic_load(&vr_main_stack_high) == main.high);
#else
    assert(vr_stack_bounds.low == main.low && vr_stack_bounds.high == main.high);
#endif
    free(stack);
    return 0;
}
'''


def run():
    if sys.platform != 'darwin' and not (sys.platform == 'linux' and platform.libc_ver()[0] == 'glibc'):
        print('Skipping stack checks that require pthread stack attributes and ucontext')
        return
    repo = Path(__file__).resolve().parents[2]
    libs = ['-pthread', '-ldl', '-lm'] if sys.platform == 'linux' else []
    with tempfile.TemporaryDirectory() as directory:
        exe = Path(directory) / 'guard'
        for flags in (['-O0'], ['-Og'], ['-O2'], ['-O3'], ['-O2', '-DTEYRA_DEV_MODULE=1']):
            subprocess.run(['clang', '-std=c11', '-Wno-deprecated-declarations', *flags, '-I', repo,
                            '-x', 'c', '-', *libs, '-o', exe], input=SOURCE, text=True, check=True)
            for mode in range(6):
                p = subprocess.run([exe, str(mode)], capture_output=True, text=True, timeout=20)
                if mode == 1 and p.returncode == 77:
                    print('Main stack exceeds 64 MiB, skipping deep recursion on this stack')
                    continue
                result = (70, 'Teyra runtime error: thread stack limit reached\n') if mode else (0, '')
                assert (p.returncode, p.stderr) == result and not p.stdout, (flags, mode, p)
            print(*flags, 'stack checks passed')


if __name__ == '__main__':
    run()
