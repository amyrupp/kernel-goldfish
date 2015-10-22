/* drivers/mtd/devices/goldfish_nand_cache.C
**
** Copyright (C) 2015 Google, Inc.
**
** This software is licensed under the terms of the GNU General Public
** License version 2, as published by the Free Software Foundation, and
** may be copied, distributed, and modified under those terms.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
*/

#include <asm/div64.h>
#include <asm/io.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/ioport.h>
#include <linux/vmalloc.h>
#include <linux/init.h>
#include <linux/mtd/mtd.h>
#include <linux/platform_device.h>

//===== good:
#include <linux/gfp.h>

#include "goldfish_nand_cache.h"

#define CACHE_CAPACITY              (128 * 1024)  // 128 KB.

// Use an adaptive two-level cache refresh policy.
// Fetch 128 KB if the miss is caused by a continuous read following
// what's already in the cache. Otherwise, fetch 4 KB.
#define CACHE_REFRESH_LEVEL_NUM     2
LengthType cache_refresh_sizes[CACHE_REFRESH_LEVEL_NUM] = {
	(4 * 1024),
	(128 * 1024)
};

// A cache serves read from kernel.
// It's invisible to the file system. It does not require any change to the
// Goldfish NAND device in the emulator, either. However it is possible for the
// emulator / virtual device to detect the existence of this cache through the
// pattern of read requests.
struct goldfish_nand_cache {
   DeviceType *device;
   DataType *data;
   IndexType start_addr;
   LengthType size;
   bool valid;

   // Support multiple-level cache refreshing policy.
   unsigned refresh_level;
};

// A list of caches.
typedef struct goldfish_nand_cache_list {
   struct goldfish_nand_cache_list *next;
   GoldfishNandCache cache;
} GoldfishNandCacheList;

// The list of caches in the system.
static GoldfishNandCacheList *cache_list = NULL;

// Return a pointer to data at address |from| of |length| if it is present
// in |cache|. Return NULL if it is not in the cache.
static inline DataType *GoldfishLookupInCache(
	GoldfishNandCache *cache, IndexType from, LengthType length) {
	if (cache != NULL &&
		cache->valid &&
		cache->start_addr <= from &&
		cache->start_addr + cache->size - 1 >= from + length - 1) {
		return cache->data + (from - cache->start_addr);
	} else {
		return NULL;
	}
}

bool goldfish_allocate_cache(DeviceType *device) {
	GoldfishNandCache *cache = goldfish_locate_nand_cache(device);
	GoldfishNandCacheList *list = NULL;
	DataType* buffer = NULL;

	if (cache == NULL) {
		list =  kmalloc(sizeof(GoldfishNandCacheList), GFP_KERNEL | GFP_DMA);
		buffer =  kmalloc(CACHE_CAPACITY, GFP_KERNEL | GFP_DMA);
		if(list == NULL || buffer == NULL) {
			printk("Cannot create a cache for Goldfish NAND device.\n");
			return false;
		}
		list->cache.device = device;
		list->cache.valid = false;
		list->cache.data = buffer;
		list->next = cache_list;
		cache_list = list;
		return true;
	}
	printk("goldfish_allocate_cache: cache already exists.\n");
	return false;
}

GoldfishNandCache* goldfish_locate_nand_cache(DeviceType *device)
{
	GoldfishNandCacheList *list = cache_list;
	while (list != NULL) {
		if (list->cache.device == device) {
			return &(list->cache);
		}
		list = list->next;
	}
	return NULL;
}

void goldfish_invalidate_cache(
	DeviceType *device, IndexType from, LengthType length)
{
	GoldfishNandCache *cache = goldfish_locate_nand_cache(device);
	if (cache != NULL &&
		cache->valid &&
		cache->start_addr <= from + length - 1 &&
		cache->start_addr + cache->size - 1 >= from) {
		cache->valid = false;
	}
}

LengthType goldfish_get_cache_refresh_size(GoldfishNandCache *cache)
{
	if (cache->refresh_level < CACHE_REFRESH_LEVEL_NUM) {
		return cache_refresh_sizes[cache->refresh_level];
	} else {
		printk("goldfish_get_cache_refresh_size: unexpected refresh level.\n");
		return 0;
	}
}

DataType* goldfish_get_cache_buffer(GoldfishNandCache *cache)
{
	if (cache != NULL) {
		return cache->data;
	}
	return NULL;
}


bool goldfish_update_refreshed_cache(GoldfishNandCache *cache, IndexType from,
									 LengthType length) {
	if (cache != NULL) {
		cache->start_addr = from;
		cache->size = length;
		cache->valid = true;
		return true;
	}
	return false;
}

bool goldfish_read_from_cache(GoldfishNandCache *cache, IndexType from,
							  LengthType length, LengthType *read_length,
							  DataType *buffer) {
	DataType *cached = GoldfishLookupInCache(cache, from, length);
	if (cached != NULL) {
		memcpy(buffer, cached, length);
		*read_length = length;
		return true;
	} else {
		// Be smart in refreshing cache.
		if (cache->valid && cache->start_addr + cache->size == from) {
			// Continuous read from what's already in the cache. Promote.
			if (cache->refresh_level < CACHE_REFRESH_LEVEL_NUM - 1) {
				cache->refresh_level++;
			}
		} else {
			// Not continuous read. Reset.
			cache->refresh_level = 0;
		}
		return false;
	}
}
