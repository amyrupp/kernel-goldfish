/* drivers/mtd/devices/goldfish_nand_cache.h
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

#ifndef GOLDFISH_NAND_CACHE_H
#define GOLDFISH_NAND_CACHE_H

struct goldfish_nand_cache;

// The following type aliases are defined for readability.
typedef struct goldfish_nand_cache GoldfishNandCache;
typedef struct mtd_info DeviceType;
typedef loff_t IndexType;
typedef size_t LengthType;
typedef u_char DataType;

// Allocate a software cache in driver's non-pageable memory for the given
// Goldfish device. Return true on success.
// This function is not thread-protected. The caller is responsible to make
// sure no more than one thread is allocating/deallocating cache at a time.
bool goldfish_allocate_cache(DeviceType *device);

// Release the cache allocated by goldfish_allocate_cache() for the given
// Goldfish device.
// This function is not thread-protected. The caller is responsible to make
// sure no more than one thread is allocating/deallocating cache at a time.
void goldfish_deallocate_cache(DeviceType *device);

// Return the cache allocated by goldfish_allocate_cache() for the given
// Goldfish device. Return NULL if the cache doesn't exist.
struct goldfish_nand_cache *goldfish_locate_nand_cache(DeviceType *device);

// Invalidate the cache for the given |device| if needed when the data at
// address |from| of |length| bytes becomes dirty.
void goldfish_invalidate_cache(DeviceType *device, IndexType from,
							   LengthType length);

// Return the number of bytes that the given |cache| should fetch in next
// refresh.
LengthType goldfish_get_cache_refresh_size(GoldfishNandCache *cache);

// Return the pointer to the data buffer of the given |cache|.
DataType *goldfish_get_cache_buffer(GoldfishNandCache *cache);

// Update state of the given |cache| that it holds a valid copy of data at
// address |from| of |length| bytes.
bool goldfish_update_refreshed_cache(GoldfishNandCache *cache, IndexType from,
									 LengthType length);

// Read data at address |from| of |length| bytes from the given |cache|.
// Return true on success, and if success, update |buffer| with the data from
// the cache and set |read_length| to the number of bytes that have been read.
bool goldfish_read_from_cache(GoldfishNandCache *cache, IndexType from,
							  LengthType length, LengthType *read_length,
							  DataType *buffer);

#endif  // GOLDFISH_NAND_CACHE_H
