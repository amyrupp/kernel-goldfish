/* arch/x86/mach-vbox/pdev_pipe.c
**
** Copyright (C) 2012 Google, Inc.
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

#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/irq.h>
#include <linux/platform_device.h>

#include <asm/io.h>
#include <asm/mach-vbox/irqs.h>
#include <asm/mach-vbox/hardware.h>

static struct resource vbox_pdev_pipe_resources[] = {
	{
		.start  = VBOX_PIPE_BASE,
		.end    = VBOX_PIPE_BASE + VBOX_PIPE_SIZE - 1,
		.flags  = IORESOURCE_MEM,
	},
	{
		.start	= IRQ_VBOX_PIPE,
		.end	= IRQ_VBOX_PIPE,
		.flags	= IORESOURCE_IRQ,
	}
};

struct platform_device qemu_pipe = {
	.name = "qemu_pipe",
	.id = -1,
	.num_resources = ARRAY_SIZE(vbox_pdev_pipe_resources),
	.resource = vbox_pdev_pipe_resources
};

static int __init vbox_init(void)
{
	return platform_device_register(&qemu_pipe);
}

device_initcall(vbox_init);
