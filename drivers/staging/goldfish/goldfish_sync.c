/*
 * Copyright (C) 2016 Google, Inc.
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

#include <linux/fdtable.h>
#include <linux/file.h>
#include <linux/init.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/platform_device.h>

#include <linux/interrupt.h>
#include <linux/spinlock.h>
#include <linux/types.h>

#include <linux/io.h>
#include <linux/mm.h>
#include <linux/acpi.h>

#include "sw_sync.h"
#include "sync.h"

#define ERR(...) do { \
    printk(KERN_ERR __VA_ARGS__); \
} while(0)

#define DEBUG

#ifdef DEBUG

// #define DPRINT(...) do { \
// printk(KERN_ERR __VA_ARGS__); \
// printk(KERN_ERR "\n");\
// } while(0)
    
#define DPRINT(...) do { \
} while(0)

#define DTRACE() DPRINT("%s: enter", __FUNCTION__)

#else
#define DPRINT(...)
#define DTRACE()
#endif

// The Goldfish sync driver is designed to provide a interface
// between the underlying host's sync device and the kernel's
// sw_sync.
// The purpose of the device/driver is to enable lightweight
// creation and signaling of timelines and fences
// in order to synchronize the guest with host-side graphics events.

// Each time the interrupt trips, the driver
// may perform a sw_sync operation.

// The operations are:

// Ready signal
#define CMD_SYNC_READY            0

// Create a new timeline. writes timeline handle
#define CMD_CREATE_SYNC_TIMELINE  1

// Create a fence object. reads timeline handle and time argument,
// writes handle representing the fence's fd.
#define CMD_CREATE_SYNC_FENCE     2

// Increments timeline. reads timeline handle and time argument
#define CMD_SYNC_TIMELINE_INC     3

// Destroys a timeline. reads timeline handle
#define CMD_DESTROY_SYNC_TIMELINE 4

// Starts a wait on the host with
// the given glsync object and sync thread handle.
#define CMD_TRIGGER_HOST_WAIT     5

// The register layout is:

#define SYNC_REG_COMMAND                         0x00 // which operation to run
#define SYNC_REG_HANDLE                          0x04 // Stores pointer to goldfish_timeline_obj
#define SYNC_REG_HANDLE_HIGH                     0x08 // 64-bit part
#define SYNC_REG_TIME_ARG                        0x0c // how much to increment timeline
#define SYNC_REG_HOSTCMD_HANDLE                  0x10 // handle to host-side command to signal
#define SYNC_REG_HOSTCMD_HANDLE_HIGH             0x14 // 64-bit part

// Guest->host registers
//
#define SYNC_REG_COMMAND_OUT                     0x18 // which operation to run
#define SYNC_REG_HANDLE_OUT                      0x1c // Stores pointer to goldfish_timeline_obj
#define SYNC_REG_HANDLE_HIGH_OUT                 0x20 // 64-bit part
#define SYNC_REG_TIME_ARG_OUT                    0x24 // how much to increment timeline
#define SYNC_REG_HOSTCMD_HANDLE_OUT              0x28 // handle to host-side command to signal
#define SYNC_REG_HOSTCMD_HANDLE_HIGH_OUT         0x2c // 64-bit part

#define SYNC_REG_HOST_COMMAND                    0x30
#define SYNC_REG_GLSYNC_HANDLE                   0x34 // Stores pointer to host sync object
#define SYNC_REG_GLSYNC_HANDLE_HIGH              0x38 // 64-bit part
#define SYNC_REG_THREAD_HANDLE                   0x3c // Stores pointer to host sync thread object
#define SYNC_REG_THREAD_HANDLE_HIGH              0x40 // 64-bit part
#define SYNC_REG_GUEST_TIMELINE_HANDLE           0x44 // Stores pointer to guest timeline handle for host
#define SYNC_REG_GUEST_TIMELINE_HANDLE_HIGH      0x48 // 64-bit part

#ifdef CONFIG_64BIT
typedef uint64_t goldfish_sync_handle_t;
#else
typedef uint32_t goldfish_sync_handle_t;
#endif

struct goldfish_sync_hostcmd {
    uint32_t cmd;
    goldfish_sync_handle_t handle;
    uint32_t time_arg;
    uint64_t hostcmd_handle;
};

#define GOLDFISH_SYNC_MAX_CMDS 256

struct goldfish_sync_state {
	char __iomem *reg_base;
	int irq;
	spinlock_t lock;

	struct mutex mutex_lock;
    uint32_t to_do_end;
    uint32_t to_do_start;
    struct goldfish_sync_hostcmd to_do[GOLDFISH_SYNC_MAX_CMDS];

    goldfish_sync_handle_t curr_glsync_rw;
    goldfish_sync_handle_t curr_syncthread_rw;
    struct work_struct work_item;
};

static struct goldfish_sync_state global_sync_state[1];

struct goldfish_sync_timeline_obj {
    struct sw_sync_timeline* sw_sync_tl;
    uint32_t current_time;
};

uint64_t gensym_ctr = 0;
static void gensym(char* dst) {
    sprintf(dst, "goldfish_sync:gensym:%llu", gensym_ctr);
    gensym_ctr++;
}

static struct goldfish_sync_timeline_obj*
goldfish_sync_timeline_create(void) {

    char timeline_name[256];
    struct sw_sync_timeline* res_sync_tl = NULL;
    struct goldfish_sync_timeline_obj* res;

    DTRACE();

    gensym(timeline_name);

    res_sync_tl = sw_sync_timeline_create(timeline_name);

    if (!res_sync_tl) {
        ERR("Failed to create sw_sync timeline.");
        return NULL;
    }

    res = kzalloc(sizeof(struct goldfish_sync_timeline_obj), GFP_KERNEL);
    res->sw_sync_tl = res_sync_tl;
    res->current_time = 0;

    DPRINT("new timeline_obj=0x%p", res);
    return res;
}

static int
goldfish_sync_fence_create(struct sw_sync_timeline* tl, uint32_t val) {

    int fd;
    char fence_name[256];
    struct sync_pt* syncpt = NULL;
    struct sync_fence* res = NULL;

    DTRACE();

    syncpt = sw_sync_pt_create(tl, val);

    if (!syncpt) {
        ERR("could not create sync point! "
            "sync_timeline=0x%p val=%d",
               tl, val);
        return -1;
    }

    gensym(fence_name);

    res = sync_fence_create(fence_name, syncpt);

    if (!res) {
        ERR("could not create sync fence! "
            "sync_timeline=0x%p val=%d sync_pt=0x%p",
               tl, val, syncpt);
        return -1;
    }

    fd = get_unused_fd_flags(O_CLOEXEC);
    DPRINT("installing sync fence into fd %d", fd);
    sync_fence_install(res, fd);

    return fd;
}

static void
goldfish_sync_timeline_inc(struct goldfish_sync_timeline_obj* obj, uint32_t inc) {
    DTRACE();
    DPRINT("timeline_obj=0x%p", obj);
    sw_sync_timeline_inc(obj->sw_sync_tl, inc);
    DPRINT("incremented timeline. increment max_time");
    obj->current_time += inc;
    DPRINT("done");
}

static void
goldfish_sync_timeline_destroy(struct goldfish_sync_timeline_obj* obj) {
    DTRACE();
    sync_timeline_destroy(&obj->sw_sync_tl->obj);
    kfree(obj);
}

void test_kernel_sync(void) {
    struct goldfish_sync_timeline_obj* test_timeline;
    int test_fence_fd;

    DTRACE();

    DPRINT("test sw_sync");

    test_timeline = goldfish_sync_timeline_create();
    DPRINT("sw_sync_timeline_create -> 0x%p", test_timeline);

    test_fence_fd = goldfish_sync_fence_create(test_timeline->sw_sync_tl, 1);
    DPRINT("sync_fence_create -> %d", test_fence_fd);

    DPRINT("incrementing test timeline");
    goldfish_sync_timeline_inc(test_timeline, 1);

    DPRINT("test waiting (should NOT hang)");
    sync_fence_wait(
            sync_fence_fdget(test_fence_fd), -1);

    DPRINT("test waiting (afterward)");
}

// Goldfish sync queue operations///////////////////////////////////////////////

static void goldfish_sync_cmd_queue(struct goldfish_sync_state* sync_state,
                                    uint32_t cmd,
                                    uint64_t handle,
                                    uint32_t time_arg,
                                    uint64_t hostcmd_handle) {
    uint32_t index_to_add;
    struct goldfish_sync_hostcmd* to_add;

    DTRACE();

    index_to_add = sync_state->to_do_end;
    to_add = &sync_state->to_do[index_to_add];

    to_add->cmd = cmd;
    to_add->handle = handle;
    to_add->time_arg = time_arg;
    to_add->hostcmd_handle = hostcmd_handle;

    sync_state->to_do_end += 1;
}

static inline void goldfish_sync_clear_upto(struct goldfish_sync_state* sync_state, uint32_t upto) {

    DTRACE();

    sync_state->to_do_start = upto;

    if (sync_state->to_do_start == sync_state->to_do_end) {
        sync_state->to_do_start = 0;
        sync_state->to_do_end = 0;
    }
}

static void goldfish_sync_clear_queue(struct goldfish_sync_state* sync_state) {

    DTRACE();

    sync_state->to_do_start = 0;
    sync_state->to_do_end = 0;
}

static uint32_t goldfish_sync_dequeue(struct goldfish_sync_state* sync_state) {

    uint32_t res;

    DTRACE();

    res = sync_state->to_do_start;

    sync_state->to_do_start += 1;

    return res;
}
        
// End Goldfish sync queue operations///////////////////////////////////////////

static void goldfish_sync_cmd(struct goldfish_sync_state* sync_state,
                              uint32_t cmd,
                              uint64_t handle,
                              uint32_t time_arg,
                              uint64_t hostcmd_handle) {
    unsigned long irq_flags;

    DTRACE();

    spin_lock_irqsave(&sync_state->lock, irq_flags);

    writel(cmd, sync_state->reg_base + SYNC_REG_COMMAND_OUT);
    writel((uint32_t)handle, sync_state->reg_base + SYNC_REG_HANDLE_OUT);
    writel((uint32_t)(handle >> 32),
            sync_state->reg_base + SYNC_REG_HANDLE_HIGH_OUT);
    writel(time_arg, sync_state->reg_base + SYNC_REG_TIME_ARG_OUT);

    writel((uint32_t)hostcmd_handle, sync_state->reg_base + SYNC_REG_HOSTCMD_HANDLE_OUT);
    writel((uint32_t)(hostcmd_handle >> 32),
            sync_state->reg_base + SYNC_REG_HOSTCMD_HANDLE_HIGH_OUT);

    spin_unlock_irqrestore(&sync_state->lock, irq_flags);
}

static inline void goldfish_sync_host_cmd(struct goldfish_sync_state* sync_state,
        uint32_t cmd,
        uint64_t glsync_handle,
        uint64_t thread_handle,
        uint64_t timeline_handle) {


    DTRACE();

    writel(cmd, sync_state->reg_base + SYNC_REG_HOST_COMMAND);

    writel((uint32_t)glsync_handle, sync_state->reg_base + SYNC_REG_GLSYNC_HANDLE);
    writel((uint32_t)(glsync_handle >> 32),
           sync_state->reg_base + SYNC_REG_GLSYNC_HANDLE_HIGH);

    writel((uint32_t)thread_handle, sync_state->reg_base + SYNC_REG_THREAD_HANDLE);
    writel((uint32_t)(thread_handle >> 32),
           sync_state->reg_base + SYNC_REG_THREAD_HANDLE_HIGH);

    writel((uint32_t)timeline_handle, sync_state->reg_base + SYNC_REG_GUEST_TIMELINE_HANDLE);
    writel((uint32_t)(timeline_handle >> 32),
           sync_state->reg_base + SYNC_REG_GUEST_TIMELINE_HANDLE_HIGH);

}

static irqreturn_t goldfish_sync_interrupt(int irq, void* dev_id) {

    unsigned long irq_flags;
    struct goldfish_sync_state* sync_state;

    uint32_t command_r = -1;
    uint32_t nextcmd = -1;

    uint32_t handle_lo = -1;
    uint64_t handle_hi = -1;
    uint64_t handle_rw = -1;

    uint32_t time_r = -1;

    uint32_t hostcmd_handle_lo = -1;
    uint64_t hostcmd_handle_hi = -1;
    uint64_t hostcmd_handle_rw = -1;

    uint32_t index_to_add;
    struct goldfish_sync_hostcmd* to_add;

    DTRACE();

    sync_state = dev_id;


    int count = 0;

    spin_lock_irqsave(&sync_state->lock, irq_flags);
    for(;;)
    {

    nextcmd = (uint32_t)readl(sync_state->reg_base + SYNC_REG_COMMAND);
    if (!nextcmd) {
    break;
    }
    command_r = nextcmd;

    handle_lo = (uint32_t)readl(sync_state->reg_base + SYNC_REG_HANDLE);
    handle_hi = readl(sync_state->reg_base + SYNC_REG_HANDLE_HIGH);
    time_r = (uint32_t)readl(sync_state->reg_base + SYNC_REG_TIME_ARG);
    hostcmd_handle_lo = (uint32_t)readl(sync_state->reg_base + SYNC_REG_HOSTCMD_HANDLE);
    hostcmd_handle_hi = readl(sync_state->reg_base + SYNC_REG_HOSTCMD_HANDLE_HIGH);

    handle_hi = handle_hi << 32;
    handle_rw = (uint64_t)(handle_hi | handle_lo);
    hostcmd_handle_hi = hostcmd_handle_hi << 32;
    hostcmd_handle_rw = (uint64_t)(hostcmd_handle_hi | hostcmd_handle_lo);

    index_to_add = sync_state->to_do_end;
    to_add = &sync_state->to_do[index_to_add];

    to_add->cmd = command_r;
    to_add->handle = (goldfish_sync_handle_t)handle_rw;
    to_add->time_arg = time_r;
    to_add->hostcmd_handle = hostcmd_handle_rw;

    sync_state->to_do_end += 1;


    // goldfish_sync_cmd_queue(
    //         sync_state,
    //         command_r,
    //         (goldfish_sync_handle_t)handle_rw,
    //         time_r,
    //         hostcmd_handle_rw);

    count++;
    }
    spin_unlock_irqrestore(&sync_state->lock, irq_flags);
    schedule_work(&sync_state->work_item);



    DPRINT("COUNT %d "
           "command_r=%u "
           "handle_rw=0x%llx "
           "time_r=%u "
           "hostcmd_handle_rw=0x%llx"
           "atindex=%u",
           count,
           command_r, handle_rw, time_r, hostcmd_handle_rw,
           sync_state->to_do_end - 1);

    // mutex_lock(&sync_state->mutex_lock);


    // mutex_unlock(&sync_state->mutex_lock);


    return (count == 0) ? IRQ_NONE : IRQ_HANDLED;
}

static void goldfish_sync_work_item_fn(struct work_struct* input) {

    struct goldfish_sync_state* sync_state;
    int sync_fence_fd;

    struct goldfish_sync_timeline_obj* timeline;
    uint64_t timeline_ptr;
    uint32_t timeline_lo;
    uint32_t timeline_hi;

    uint64_t hostcmd_handle;

    uint32_t cmd;
    uint64_t handle;
    uint32_t time_arg;

    uint32_t todo_index;
    struct goldfish_sync_hostcmd* todo;
    uint32_t todo_start;
    uint32_t todo_end;

    unsigned long irq_flags;

    sync_state = container_of(input, struct goldfish_sync_state, work_item);

    mutex_lock(&sync_state->mutex_lock);


    struct goldfish_sync_hostcmd curr_buff[GOLDFISH_SYNC_MAX_CMDS];
    uint32_t curr_buff_end = 0;
    uint32_t i = 0;

    spin_lock_irqsave(&sync_state->lock, irq_flags); {

        todo_index = sync_state->to_do_start;
        todo_end = sync_state->to_do_end;
        curr_buff_end = sync_state->to_do_end - sync_state->to_do_start;

        DPRINT("num sync todos: %u [%u %u]", sync_state->to_do_end - sync_state->to_do_start,
                sync_state->to_do_start, sync_state->to_do_end);

        for(i = 0; i < curr_buff_end; i++) {
            curr_buff[i] = sync_state->to_do[i + sync_state->to_do_start];
        }

        goldfish_sync_clear_upto(sync_state, todo_end);
    } spin_unlock_irqrestore(&sync_state->lock, irq_flags);

    // while (sync_state->to_do_end != sync_state->to_do_start) {
    //     todo_index = goldfish_sync_dequeue(sync_state);
   
    for (i = 0; i < curr_buff_end; i++) {
    DPRINT("todo index: %u", i);

        todo = &curr_buff[i];

        cmd = todo->cmd;

        handle = (uint64_t)todo->handle;
        time_arg = todo->time_arg;
        hostcmd_handle = (uint64_t)todo->hostcmd_handle;

        DTRACE();

#ifdef CONFIG_64BIT
        timeline = (struct goldfish_sync_timeline_obj*)handle;
#else
        timeline = (struct goldfish_sync_timeline_obj*)(uint32_t)handle;
#endif

        switch (cmd) {
            case CMD_SYNC_READY:
                break;
            case CMD_CREATE_SYNC_TIMELINE:
                DPRINT("exec CMD_CREATE_SYNC_TIMELINE: "
                        "handle=0x%llx time_arg=%d",
                        handle, time_arg);
                timeline = goldfish_sync_timeline_create();
#ifdef CONFIG_64BIT
                timeline_ptr = (uint64_t)timeline;
#else
                timeline_ptr = (uint64_t)(uint32_t)timeline;
#endif
                timeline_lo = (uint32_t)timeline_ptr;
                timeline_hi = (uint32_t)(timeline_ptr >> 32);
                goldfish_sync_cmd(sync_state, CMD_CREATE_SYNC_TIMELINE,
                        timeline_ptr, 0, hostcmd_handle);
                DPRINT("sync timeline created: %p lo 0x%lx hi 0x%lx",
                        timeline,
                        (unsigned long)timeline_lo,
                        (unsigned long)timeline_hi);
                break;
            case CMD_CREATE_SYNC_FENCE:
                DPRINT("exec CMD_CREATE_SYNC_FENCE: "
                        "handle=0x%llx time_arg=%d",
                        handle, time_arg);
                sync_fence_fd = goldfish_sync_fence_create(timeline->sw_sync_tl, time_arg);
                goldfish_sync_cmd(sync_state, CMD_CREATE_SYNC_FENCE, sync_fence_fd, 0, hostcmd_handle);
                break;
            case CMD_SYNC_TIMELINE_INC:
                DPRINT("exec CMD_SYNC_TIMELINE_INC: "
                        "handle=0x%llx time_arg=%d",
                        handle, time_arg);
                goldfish_sync_timeline_inc(timeline, time_arg);
                // DPRINT("after inc timeline, write back");
                // goldfish_sync_cmd(sync_state, CMD_SYNC_TIMELINE_INC, 0, 0, hostcmd_handle);
                // DPRINT("done with inc timeline, write back");
                break;
            case CMD_DESTROY_SYNC_TIMELINE:
                DPRINT("exec CMD_DESTROY_SYNC_TIMELINE: "
                        "handle=0x%llx time_arg=%d",
                        handle, time_arg);
                goldfish_sync_timeline_destroy(timeline);
                goldfish_sync_cmd(sync_state, CMD_DESTROY_SYNC_TIMELINE, 0, 0, hostcmd_handle);
                break;
        }
        DPRINT("Done executing sync command");
    }



    mutex_unlock(&sync_state->mutex_lock);
}

// Guest-side interface: file operations////////////////////////////////////////

// Goldfish sync control block.
//
// The purpose of this control block is to issue fence fd's to the
// guest userspace and to issue wait requests to the host that are
// associated with a particular OpenGL sync object.
//
// It has to interface with the host using the following info:
// - handle that corresponds to a RcSync object on thehost.
// - handle that corresponds to the sync thread running in the host
// that is supposed to do the actual waiting.

struct goldfish_sync_cb {
    struct goldfish_sync_timeline_obj* timeline;
    uint64_t host_glsync_handle_in;
    uint64_t host_syncthread_handle_in;
    int fence_fd_out;
};

static int goldfish_sync_open(struct inode* inode, struct file* file) {

    struct goldfish_sync_cb* cb;

    DTRACE();

    cb = kzalloc(sizeof(struct goldfish_sync_cb), GFP_KERNEL);

    if (cb == NULL) {
        ERR("Creation of goldfish sync control block failed!");
        return -ENOMEM;
    }

    cb->timeline = NULL;

    // cb->timeline.sw_sync_tl = NULL;
    // cb->timeline.current_time = 0;

    cb->host_glsync_handle_in = 0;
    cb->host_syncthread_handle_in = 0;
    cb->fence_fd_out = -1;

    file->private_data = cb;

    DPRINT("successfully opened a goldfish sync cb");

    return 0;
}

static int goldfish_sync_release(struct inode* inode, struct file* file) {

    struct goldfish_sync_cb* cb;

    DTRACE();

    cb = file->private_data;

    if (cb->timeline) {
        goldfish_sync_timeline_destroy(cb->timeline);
    }

    kfree(cb);

    return 0;
}

#include <linux/types.h>

// Make it conflict with ioctls that are not likely to be used
// in the emulator.
//
// '@'	00-0F	linux/radeonfb.h	conflict!
// '@'	00-0F	drivers/video/aty/aty128fb.c	conflict!
#define GOLDFISH_SYNC_IOC_MAGIC	'@'

#define GOLDFISH_SYNC_IOC_QUEUE_WORK	_IOWR(GOLDFISH_SYNC_IOC_MAGIC, 0, struct goldfish_sync_cb)

static long goldfish_sync_ioctl(struct file *file, unsigned int cmd, unsigned long arg) {
    struct goldfish_sync_cb* cb;
    int fd_out;
    int err;
    struct goldfish_sync_cb cb_inout;
    unsigned long irq_flags;

    DTRACE();

    cb = file->private_data;
    fd_out = -1;

    // oops TODO:
    // the timeline handle needs to get fatter to accomodate
    // both the sw_sync timeline handle PLUS
    // uint32_t describing current time.
    // The host + kernel needs to be updating current time when that happens.
    switch (cmd) {
    case GOLDFISH_SYNC_IOC_QUEUE_WORK:
        DPRINT("exec GOLDFISH_SYNC_IOC_QUEUE_WORK");

        mutex_lock(&global_sync_state->mutex_lock);

        if (copy_from_user(&cb_inout, (void __user *)arg, sizeof(cb_inout))) {
            ERR("Failed to copy memory for cb_inout from user.");
            return -EFAULT;
        }

        if (!cb->timeline) {
            DPRINT("no timeline yet, create one.");
            cb->timeline = goldfish_sync_timeline_create();
            DPRINT("timeline: 0x%p", &cb->timeline);
        }
        
        fd_out = goldfish_sync_fence_create(cb->timeline->sw_sync_tl,
                                            cb->timeline->current_time + 1);
        DPRINT("Created fence with fd %d and current time %u (timeline: 0x%p)",
               fd_out, cb->timeline->current_time + 1, cb->timeline);

        cb_inout.fence_fd_out = fd_out;

        if (copy_to_user((void __user *)arg, &cb_inout, sizeof(cb_inout))) {
            DPRINT("Error, could not copy to user!!!");
            // TODO: also put the fence object back
            err = -EFAULT;
            put_unused_fd(fd_out);
            return err;
        }

        // TODO: trigger host wait
        // TODO: need to change this to associate without the timeline part.
        // make the control block sseparate from the struct that is passed in here
        // or it's confusign

        // global_sync_state->curr_cmd = CMD_TRIGGER_HOST_WAIT;

        // note: needs to be cb->timeline, so that when we advance timeline on the host,
        // this particular timeline is updated (the one that has the point that this
        // fence is stuck on)
        // global_sync_state->curr_handle_rw = (goldfish_sync_handle_t)(&cb->timeline);
        // global_sync_state->curr_time_arg = 0;
        // global_sync_state->curr_glsync_rw = cb_inout.host_glsync_handle_in;
        // global_sync_state->curr_syncthread_rw = cb_inout.host_syncthread_handle_in;
        // schedule_work(&global_sync_state->work_item);

        if (cb_inout.host_syncthread_handle_in == 0) {
            DPRINT("Error: zero host syncthread handle!!!");
        }

        spin_lock_irqsave(&global_sync_state->lock, irq_flags);
        goldfish_sync_host_cmd(global_sync_state,
                CMD_TRIGGER_HOST_WAIT,
                cb_inout.host_glsync_handle_in,
                cb_inout.host_syncthread_handle_in,
                (goldfish_sync_handle_t)(cb->timeline));
        spin_unlock_irqrestore(&global_sync_state->lock, irq_flags);

        mutex_unlock(&global_sync_state->mutex_lock);

        return 0;
    default:
        return -ENOTTY;
    }
}

static const struct file_operations goldfish_sync_fops = {
	.owner = THIS_MODULE,
	.open = goldfish_sync_open,
	.release = goldfish_sync_release,
	.unlocked_ioctl = goldfish_sync_ioctl,
	.compat_ioctl = goldfish_sync_ioctl,
};

static struct miscdevice goldfish_sync_device = {
    .name = "goldfish_sync",
    .fops = &goldfish_sync_fops,
};

int goldfish_sync_probe(struct platform_device *pdev)
{

    struct resource* ioresource;
    struct goldfish_sync_state* sync_state = global_sync_state;
    int status;

    DTRACE();

    sync_state->to_do_end = 0;
    sync_state->to_do_start = 0;

    spin_lock_init(&sync_state->lock);
	mutex_init(&sync_state->mutex_lock);
    platform_set_drvdata(pdev, sync_state);

    ioresource = platform_get_resource(pdev, IORESOURCE_MEM, 0);
    if (ioresource == NULL) {
        ERR("platform_get_resource failed");
        return -ENODEV;
    }

    sync_state->reg_base = NULL;
    sync_state->reg_base = ioremap(ioresource->start, PAGE_SIZE);
    if (sync_state->reg_base == NULL) {
        ERR("Could not ioremap");
        return -ENOMEM;
    }

    sync_state->irq = platform_get_irq(pdev, 0);
    if (sync_state->irq < 0) {
        ERR("Could not platform_get_irq");
        return -ENODEV;
    }

	status = request_irq(sync_state->irq, goldfish_sync_interrupt,
                         IRQF_SHARED, pdev->name, sync_state);
    if (status) {
        ERR("request_irq failed");
        return -ENODEV;
    }

    INIT_WORK(&sync_state->work_item,
              goldfish_sync_work_item_fn);

    misc_register(&goldfish_sync_device);

    DPRINT("Successfully initialized goldfish sync");

    goldfish_sync_cmd(sync_state, CMD_SYNC_READY, 0x29a0000039a00000, 123, 0);

    DPRINT("Wrote something");
    return 0;
}

static int goldfish_sync_remove(struct platform_device *pdev)
{
    struct goldfish_sync_state* sync_state = global_sync_state;

    DTRACE();

    free_irq(sync_state->irq, sync_state);
    iounmap(sync_state->reg_base);
    kfree(sync_state);

    misc_deregister(&goldfish_sync_device);

    return 0;
}

static const struct of_device_id goldfish_sync_of_match[] = {
	{ .compatible = "generic,goldfish-sync", },
	{},
};
MODULE_DEVICE_TABLE(of, goldfish_sync_of_match);

static const struct acpi_device_id goldfish_sync_acpi_match[] = {
	{ "GFSH0006", 0 },
	{ },
};

MODULE_DEVICE_TABLE(acpi, goldfish_sync_acpi_match);

static struct platform_driver goldfish_sync = {
	.probe = goldfish_sync_probe,
	.remove = goldfish_sync_remove,
	.driver = {
		.name = "goldfish_sync",
		.of_match_table = goldfish_sync_of_match,
		.acpi_match_table = ACPI_PTR(goldfish_sync_acpi_match),
	}
};

module_platform_driver(goldfish_sync);

MODULE_AUTHOR("Google, Inc.");
MODULE_DESCRIPTION("Android QEMU Sync Driver");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.0");
