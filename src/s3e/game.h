#ifndef VEC_GAME_H
#define VEC_GAME_H

/* Calling into and reading the game's own code and objects.
 *
 * Addresses are link-time addresses in Vector 1.2.0 (docs/RE_NOTES.md);
 * G() relocates them by the load delta, which vec_game_init sets before
 * the entry point runs. Only the game's main thread uses these.
 */
#include <stdint.h>

struct vec_s3e_module;

extern uintptr_t vec_game_delta;   /* load address - link address */
#define G(link) ((void *)((uintptr_t)(link) + vec_game_delta))
#define VT(obj, off) (*(void **)(*(uint8_t **)(obj) + (off)))

void vec_game_init(const struct vec_s3e_module *mod);

#endif
