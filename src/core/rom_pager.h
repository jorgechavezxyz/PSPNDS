#pragma once

#include <stddef.h>
#include <stdint.h>

// Bounded ROM window used by the PSP frontend. DeSmuME streams from disk when
// CommonSettings.loadToMemory is false; this pager keeps an LRU cache so large
// carts never occupy a full copy in RAM.
bool rom_pager_probe(const char *path, uint32_t *outSize);
size_t rom_pager_budget_bytes();
size_t rom_pager_cached_bytes();
uint32_t rom_pager_hits();
uint32_t rom_pager_misses();

void *rom_pager_open(const char *path);
void rom_pager_close(void *handle);
uint32_t rom_pager_size(void *handle);
int rom_pager_seek(void *handle, int offset, int whence);
int rom_pager_read(void *handle, void *buffer, uint32_t size);
