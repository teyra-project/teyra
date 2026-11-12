#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

void vr_hash_seed(void *output);
enum { THREADS = 8, PER_THREAD = 1024 };
typedef struct { uint64_t first, second; } Key;
static Key keys[THREADS * PER_THREAD];

static void *fill(void *opaque) {
    Key *out = opaque;
    for (int i = 0; i < PER_THREAD; i++) vr_hash_seed(&out[i]);
    return NULL;
}

static int compare(const void *left, const void *right) {
    const Key *a = left, *b = right;
    if (a->first != b->first) return a->first < b->first ? -1 : 1;
    if (a->second != b->second) return a->second < b->second ? -1 : 1;
    return 0;
}

static int transfer(int fd, void *buffer, size_t length, int writing) {
    size_t offset = 0;
    while (offset < length) {
        unsigned char *part = (unsigned char *)buffer + offset;
        ssize_t count = writing ? write(fd, part, length - offset) : read(fd, part, length - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return 0;
        offset += (size_t)count;
    }
    return 1;
}

int main(void) {
    int pipefd[2]; Key before, parent, child;
    vr_hash_seed(&before);
    if (pipe(pipefd) != 0) return 1;
    pid_t pid = fork();
    if (pid < 0) return 2;
    if (!pid) {
        close(pipefd[0]); vr_hash_seed(&child);
        int written = transfer(pipefd[1], &child, sizeof child, 1);
        close(pipefd[1]); _exit(written ? 0 : 3);
    }
    close(pipefd[1]); vr_hash_seed(&parent);
    int got = transfer(pipefd[0], &child, sizeof child, 0); close(pipefd[0]);
    int status; pid_t waited;
    do { waited = waitpid(pid, &status, 0); } while (waited < 0 && errno == EINTR);
    if (waited != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0 ||
        !got || !compare(&before, &parent) || !compare(&parent, &child)) return 4;

    pthread_t threads[THREADS];
    for (int i = 0; i < THREADS; i++)
        if (pthread_create(&threads[i], NULL, fill, &keys[i * PER_THREAD])) return 5;
    for (int i = 0; i < THREADS; i++)
        if (pthread_join(threads[i], NULL)) return 6;
    qsort(keys, THREADS * PER_THREAD, sizeof(Key), compare);
    for (int i = 1; i < THREADS * PER_THREAD; i++)
        if (!compare(&keys[i - 1], &keys[i])) return 7;
    puts("fork and concurrent seed generation ok");
    return 0;
}
