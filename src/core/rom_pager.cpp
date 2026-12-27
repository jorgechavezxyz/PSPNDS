#include "rom_pager.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#ifdef PSP
#include "emu.h"
#include "hw_mark.h"
#endif

static const size_t kPageSize = 32 * 1024;
static const size_t kRomCacheBudget = 4 * 1024 * 1024;
static const size_t kMinPages = 4;
// Keep a runtime cushion after SoftRasterizer and the dynarec BSS.
static const size_t kHeapHeadroom = 2 * 1024 * 1024;

struct Page {
	uint32_t index;
	uint32_t stamp;
	uint8_t data[kPageSize];
	bool valid;
};

struct PagerFile {
	FILE *fp;
	uint32_t size;
	uint32_t pos;
	uint32_t stamp;
	Page *pages;
	size_t pageCount;
	uint32_t hits;
	uint32_t misses;
};

static uint32_t s_hits = 0;
static uint32_t s_misses = 0;
static size_t s_cached = 0;

bool rom_pager_probe(const char *path, uint32_t *outSize)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return false;
	}
	long size = ftell(f);
	fclose(f);
	if (size <= 0)
		return false;
	if (outSize)
		*outSize = (uint32_t)size;
	return true;
}

size_t rom_pager_budget_bytes()
{
	return kRomCacheBudget;
}

size_t rom_pager_cached_bytes()
{
	return s_cached;
}

uint32_t rom_pager_hits()
{
	return s_hits;
}

uint32_t rom_pager_misses()
{
	return s_misses;
}

void *rom_pager_open(const char *path)
{
#ifdef PSP
	pspnds_hw_mark("pager-open");
#endif
	FILE *fp = fopen(path, "rb");
	if (!fp) {
		printf("rom_pager_open: fopen failed for %s\n", path ? path : "(null)");
		return NULL;
	}
	if (fseek(fp, 0, SEEK_END) != 0) {
		fclose(fp);
		return NULL;
	}
	long size = ftell(fp);
	if (size <= 0) {
		fclose(fp);
		return NULL;
	}

	PagerFile *file = (PagerFile *)calloc(1, sizeof(PagerFile));
	if (!file) {
		fclose(fp);
		return NULL;
	}
	file->fp = fp;
	file->size = (uint32_t)size;

	size_t budget = kRomCacheBudget;
#ifdef PSP
	int freeMem = (int)pspnds_probe_free_ram();
	printf("rom_pager_open: free=%d sizeof(Page)=%u\n", freeMem, (unsigned)sizeof(Page));
	if (freeMem > 0) {
		size_t usable = (size_t)freeMem;
		// SoftRasterizer textures and fragment buffers allocate after the cart
		// is opened. Keep the runtime cushion even when free RAM is near 2 MB.
		if (usable > kHeapHeadroom)
			usable -= kHeapHeadroom;
		else
			usable = kMinPages * sizeof(Page);
		if (usable < budget)
			budget = usable;
	}
#endif
	size_t pageCount = budget / sizeof(Page);
	if (pageCount < kMinPages)
		pageCount = kMinPages;

	file->pages = (Page *)calloc(pageCount, sizeof(Page));
	while (!file->pages && pageCount > kMinPages) {
		pageCount /= 2;
		file->pages = (Page *)calloc(pageCount, sizeof(Page));
	}
	if (!file->pages) {
		printf("rom_pager_open: cache alloc failed (%u pages, budget=%u)\n",
			(unsigned)pageCount, (unsigned)budget);
		fclose(fp);
		free(file);
		return NULL;
	}
	file->pageCount = pageCount;
	s_cached = file->pageCount * sizeof(Page);
	printf("rom_pager_open: %s size=%u cache=%u pages=%u\n",
		path, file->size, (unsigned)s_cached, (unsigned)file->pageCount);
	fseek(fp, 0, SEEK_SET);
#ifdef PSP
	pspnds_hw_mark("pager-ready");
#endif
	return file;
}

void rom_pager_close(void *handle)
{
	PagerFile *file = (PagerFile *)handle;
	if (!file)
		return;
	if (file->fp)
		fclose(file->fp);
	free(file->pages);
	free(file);
	s_cached = 0;
}

uint32_t rom_pager_size(void *handle)
{
	PagerFile *file = (PagerFile *)handle;
	return file ? file->size : 0;
}

int rom_pager_seek(void *handle, int offset, int whence)
{
	PagerFile *file = (PagerFile *)handle;
	if (!file)
		return 0;
	int64_t pos = file->pos;
	if (whence == SEEK_SET)
		pos = offset;
	else if (whence == SEEK_CUR)
		pos += offset;
	else if (whence == SEEK_END)
		pos = (int64_t)file->size + offset;
	if (pos < 0)
		pos = 0;
	if (pos > (int64_t)file->size)
		pos = file->size;
	file->pos = (uint32_t)pos;
	return 1;
}

static Page *find_page(PagerFile *file, uint32_t pageIndex)
{
	Page *empty = NULL;
	Page *lru = NULL;
	for (size_t i = 0; i < file->pageCount; i++) {
		Page *page = &file->pages[i];
		if (page->valid && page->index == pageIndex)
			return page;
		if (!page->valid && !empty)
			empty = page;
		if (page->valid && (!lru || page->stamp < lru->stamp))
			lru = page;
	}
	return empty ? empty : lru;
}

static bool load_page(PagerFile *file, Page *page, uint32_t pageIndex)
{
	uint32_t offset = pageIndex * (uint32_t)kPageSize;
	if (offset >= file->size)
		return false;
	uint32_t toRead = (uint32_t)kPageSize;
	if (offset + toRead > file->size)
		toRead = file->size - offset;
	if (fseek(file->fp, (long)offset, SEEK_SET) != 0)
		return false;
	memset(page->data, 0xFF, kPageSize);
	if (fread(page->data, 1, toRead, file->fp) != toRead)
		return false;
	page->index = pageIndex;
	page->valid = true;
	page->stamp = ++file->stamp;
	file->misses++;
	s_misses++;
	return true;
}

int rom_pager_read(void *handle, void *buffer, uint32_t size)
{
	PagerFile *file = (PagerFile *)handle;
	if (!file || !buffer)
		return 0;
	uint8_t *out = (uint8_t *)buffer;
	uint32_t remaining = size;
	if (file->pos >= file->size)
		return 0;
	if (file->pos + remaining > file->size)
		remaining = file->size - file->pos;

	uint32_t copied = 0;
	while (remaining > 0) {
		uint32_t pageIndex = file->pos / (uint32_t)kPageSize;
		uint32_t pageOff = file->pos % (uint32_t)kPageSize;
		Page *page = find_page(file, pageIndex);
		if (!page)
			break;
		if (!page->valid || page->index != pageIndex) {
			if (!load_page(file, page, pageIndex))
				break;
		} else {
			page->stamp = ++file->stamp;
			file->hits++;
			s_hits++;
		}
		uint32_t chunk = (uint32_t)kPageSize - pageOff;
		if (chunk > remaining)
			chunk = remaining;
		memcpy(out + copied, page->data + pageOff, chunk);
		file->pos += chunk;
		copied += chunk;
		remaining -= chunk;
	}
	return (int)copied;
}
