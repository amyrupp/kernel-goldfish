/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2018 Google, Inc.
 *
 * This software is licensed under the terms of the GNU General Public
 * License version 2, as published by the Free Software Foundation, and
 * may be copied, distributed, and modified under those terms.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 */

#ifndef UAPI_GOLDFISH_ADDRESS_SPACE_H
#define UAPI_GOLDFISH_ADDRESS_SPACE_H

#include <linux/types.h>

#define GOLDFSIH_ADDRESS_SPACE_IOCTL_MAGIC		'A'
#define GOLDFSIH_ADDRESS_SPACE_IOCTL_OP(OP, T)		_IOWR(GOLDFSIH_ADDRESS_SPACE_IOCTL_MAGIC, OP, T)
#define GOLDFSIH_ADDRESS_SPACE_IOCTL_ALLOCATE_BLOCK	GOLDFSIH_ADDRESS_SPACE_IOCTL_OP(0, __u64)
#define GOLDFSIH_ADDRESS_SPACE_IOCTL_DEALLOCATE_BLOCK	GOLDFSIH_ADDRESS_SPACE_IOCTL_OP(1, __u64)

#endif /* UAPI_GOLDFISH_ADDRESS_SPACE_H */
