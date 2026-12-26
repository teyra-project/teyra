// Test bridge. A file, its optional artboard and its scene share the input bytes.
// A wrong release order aborts immediately. This host does no graphics work.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

static uint8_t const *input;
static int phase, imported, deleted, advances, draws;
static int factory, renderer, file, board, scene;

void *host_factory(void) { return &factory; }
void *host_renderer(void) { return &renderer; }

int host_complete(void) {
    return !input && !phase && imported == 4 && deleted == 3 && advances == 1 && draws == 1;
}

void *rive_file_import(const uint8_t *data, size_t n, void *owner) {
    assert(!phase && !input && data && n == 9 && data[0] == 'R' && owner == &factory);
    ++imported;
    if (data[8] == 1) return NULL;
    phase = 1;
    input = data;
    return &file;
}

void *rive_file_artboard_default(void *value) {
    assert(phase == 1 && value == &file);
    if (input[8] == 2) return NULL;
    phase = 2;
    return &board;
}

void *rive_artboard_scene_default(void *value) {
    assert(phase == 2 && value == &board);
    if (input[8] == 3) return NULL;
    phase = 3;
    return &scene;
}

int rive_file_artboard_count(void *value) {
    assert(phase == 3 && value == &file);
    return 2;
}

bool rive_scene_advance(void *value, float seconds) {
    assert(phase == 3 && value == &scene && seconds == 0.5f);
    ++advances;
    return true;
}

void rive_scene_draw(void *value, void *dst) {
    assert(phase == 3 && value == &scene && dst == &renderer);
    ++draws;
}

void rive_scene_delete(void *value) {
    assert(phase == 3 && value == &scene);
    phase = 2;
}

#ifndef BORROW_ARTBOARD
void rive_artboard_delete(void *value) {
    assert(phase == 2 && value == &board);
    phase = 1;
}
#endif

void rive_file_delete(void *value) {
#ifdef BORROW_ARTBOARD
    if (phase == 2) phase = 1;
#endif
    assert(phase == 1 && value == &file && input[0] == 'R' && input[8] > 1);
    ++deleted;
    phase = 0;
    input = NULL;
}
