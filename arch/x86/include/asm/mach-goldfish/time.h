/* arch/x86/include/asm/mach-goldfish/irqs.h
**
** Copyright (C) 2007 Google, Inc.
** Copyright (C) 2012 Intel, Corp.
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

#ifndef __ARCH_X86_ASM_MACH_TIME_H
#define __ARCH_X86_ASM_MACH_TIME_H

#include <asm/mc146818rtc.h>

static inline void save_time_delta(struct timespec *delta, struct timespec *rtc)
{
	set_normalized_timespec(delta, xtime.tv_sec - rtc->tv_sec,
                            xtime.tv_nsec - rtc->tv_nsec);
}

#endif
