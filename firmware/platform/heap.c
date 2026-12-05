/*
 * heap.c: first fit allocator with free and coalescing (pure code, host
 * tested).
 *
 * The region is one chain of blocks, each starting with an 8 byte header:
 *   word 0: block size in bytes, header included, multiple of 8; bit 0 =
 *           used
 *   word 1: size of the previous block (0 for the first one)
 * Payloads are 8 byte aligned. Allocation walks the chain from the start
 * and takes the first free block that fits, splitting off the rest when it
 * can hold a minimal block. Free merges the block with a free neighbour on
 * either side, so two free blocks are never adjacent. free() only accepts
 * a pointer that is the payload of a used block on the chain; anything
 * else (double free, stray pointer) is counted in bad_frees and ignored.
 *
 * Not ISR safe on its own: platform.c wraps it in a critical section.
 */
#include "platform.h"

#define USED      1U
#define MIN_BLOCK (HEAP_HDR + HEAP_ALIGN)

static uint32_t *hdr(struct heap *h, uint32_t off)
{
	return (uint32_t *)(void *)(h->base + off);
}

static uint32_t bsize(struct heap *h, uint32_t off)
{
	return hdr(h, off)[0] & ~USED;
}

static uint32_t bused(struct heap *h, uint32_t off)
{
	return hdr(h, off)[0] & USED;
}

void heap_init(struct heap *h, void *base, uint32_t size)
{
	__UINTPTR_TYPE__ b = (__UINTPTR_TYPE__)base;
	uint32_t skip = (uint32_t)((HEAP_ALIGN - (b & (HEAP_ALIGN - 1))) & (HEAP_ALIGN - 1));

	h->base = (uint8_t *)base + skip;
	h->size = size > skip ? (size - skip) & ~(uint32_t)(HEAP_ALIGN - 1) : 0;
	h->used = h->peak = h->fails = h->bad_frees = 0;
	if (h->size < MIN_BLOCK) {
		h->size = 0;
		return;
	}
	hdr(h, 0)[0] = h->size;
	hdr(h, 0)[1] = 0;
}

void *heap_alloc(struct heap *h, uint32_t n)
{
	uint32_t need, off, sz;

	if (n == 0)
		return 0;
	if (n > h->size) {
		h->fails++;
		return 0;
	}
	need = ((n + HEAP_ALIGN - 1) & ~(uint32_t)(HEAP_ALIGN - 1)) + HEAP_HDR;
	for (off = 0; off < h->size; off += sz) {
		sz = bsize(h, off);
		if (sz < MIN_BLOCK)
			break;		/* corrupted chain: stop, never loop */
		if (bused(h, off) || sz < need)
			continue;
		if (sz - need >= MIN_BLOCK) {
			/* split: the rest becomes a free block */
			hdr(h, off + need)[0] = sz - need;
			hdr(h, off + need)[1] = need;
			if (off + sz < h->size)
				hdr(h, off + sz)[1] = sz - need;
			sz = need;
		}
		hdr(h, off)[0] = sz | USED;
		h->used += sz;
		if (h->used > h->peak)
			h->peak = h->used;
		return h->base + off + HEAP_HDR;
	}
	h->fails++;
	return 0;
}

void heap_free(struct heap *h, void *p)
{
	uint32_t off, sz, prev, nsz;
	uint8_t *q = p;

	if (!p)
		return;
	if (q < h->base + HEAP_HDR || q >= h->base + h->size) {
		h->bad_frees++;
		return;
	}
	for (off = 0; off < h->size; off += sz) {
		sz = bsize(h, off);
		if (sz < MIN_BLOCK) {
			off = h->size;	/* corrupted chain */
			break;
		}
		if (h->base + off + HEAP_HDR == q)
			break;
	}
	if (off >= h->size || !bused(h, off)) {
		h->bad_frees++;
		return;
	}
	sz = bsize(h, off);
	h->used -= sz;
	/* merge with the next block */
	if (off + sz < h->size && !bused(h, off + sz)) {
		nsz = bsize(h, off + sz);
		sz += nsz;
	}
	/* merge with the previous block */
	prev = hdr(h, off)[1];
	if (prev && !bused(h, off - prev)) {
		off -= prev;
		sz += prev;
	}
	hdr(h, off)[0] = sz;
	if (off + sz < h->size)
		hdr(h, off + sz)[1] = sz;
}

void heap_get_stats(struct heap *h, struct heap_stats *st)
{
	uint32_t off, sz;

	st->total = h->size;
	st->used = st->free = st->largest = 0;
	st->used_blocks = st->free_blocks = 0;
	for (off = 0; off < h->size; off += sz) {
		sz = bsize(h, off);
		if (sz < MIN_BLOCK)
			break;		/* corrupted chain; heap_check reports it */
		if (bused(h, off)) {
			st->used += sz;
			st->used_blocks++;
		} else {
			st->free += sz;
			st->free_blocks++;
			if (sz - HEAP_HDR > st->largest)
				st->largest = sz - HEAP_HDR;
		}
	}
	st->peak = h->peak;
	st->fails = h->fails;
	st->bad_frees = h->bad_frees;
}

int heap_check(struct heap *h)
{
	uint32_t off, sz, prev = 0, prev_free = 0, used = 0;

	for (off = 0; off < h->size; off += sz) {
		sz = bsize(h, off);
		if (sz < MIN_BLOCK || (sz & (HEAP_ALIGN - 1)))
			return -1;	/* bad size */
		if (off + sz > h->size)
			return -2;	/* runs past the end */
		if (hdr(h, off)[1] != prev)
			return -3;	/* back link broken */
		if (!bused(h, off) && prev_free)
			return -4;	/* two free blocks side by side */
		if (bused(h, off))
			used += sz;
		prev_free = !bused(h, off);
		prev = sz;
	}
	if (off != h->size)
		return -5;
	if (used != h->used)
		return -6;
	return 0;
}
