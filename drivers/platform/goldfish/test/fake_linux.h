#ifndef _FAKE_LINUX_H_
#define _FAKE_LINUX_H_ 1

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <assert.h>

#include <pthread.h>

/* We must prevent some subsequent include files from being included,
   and offer substitute declarations */

/* General defns: define away attributes. */
#define __iomem
#define __user
#define unlikely(x) x

#define WARN_ON(x)

#include <stdlib.h>

/* linux/types.h */
/* We assume 64-bit, for now. */
typedef int64_t ssize_t;
typedef uint64_t resource_size_t;
typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int gfp_t;
#ifdef QQQ
typedef uint64_t loff_t;
#endif

/* errno.h */
#define EAGAIN 1
#define ENOMEM 2
#define EIO 3
#define EINVAL 4
#define EFAULT 5
#define ERESTARTSYS 6

/* page.h */
#define __pa(x) ((u64)x)

#define PAGE_SIZE 4096
#define PAGE_MASK (PAGE_SIZE - 1)

enum {
  VERIFY_WRITE = 0,
  VERIFY_READ = 1
};
extern int access_ok(int type, const void * addr,
                     unsigned long size);

/* device.h */
struct device {
  int val;
};

#define GFP_KERNEL 0

extern void* devm_kzalloc(struct device* dev, size_t size, gfp_t gfp);
extern void devm_kfree(struct device* dev, void* p);

#define dev_err(device, fmt, ...) printf(fmt, ##__VA_ARGS__)

/* srcu.h */
struct srcu_struct {
int val;
};

/* io.h */
extern void writel(unsigned int val, void* address);
extern unsigned readl(void* address);

extern void *devm_ioremap(struct device *dev, resource_size_t offset,
                          unsigned long size);

/* wait.h */
typedef struct {
  pthread_mutex_t wake_mut;
  pthread_cond_t wake_cond;
} wait_queue_head_t;

/* mm.h */

/* mm_types.h */
struct page {
  int val;
};

/* spinlock_types.h */

typedef struct spinlock {
  pthread_mutex_t mut;
} spinlock_t;

typedef spinlock_t raw_spinlock_t;

/* lockdep.h */
struct lock_class_key {
  int val;
};

/* spinlock.h */
extern void spin_lock_init(spinlock_t* lock);
extern unsigned long spin_lock_irqsave_impl(spinlock_t* lock,
                                            unsigned long* flags);
/* This must be a macro to take the address of the flags argument. */
#define spin_lock_irqsave(lock,flags) \
  spin_lock_irqsave_impl(lock, &flags)

extern void spin_unlock_irqrestore(spinlock_t* lock, unsigned long flags);



/* mm.h */
extern int get_user_pages_fast (unsigned long start,
                                int nr_pages,
                                int write,
                                struct page** pages);

extern int set_page_dirty(struct page* page);

extern void put_page(struct page* page);


/* bitops */

extern void set_bit(int nr, volatile void* addr);
extern void clear_bit(int nr, volatile void* addr);
extern int test_bit(int nr, const volatile unsigned long * addr);


/* mutex.h */
struct mutex {
  pthread_mutex_t pmut;
};

extern void mutex_init(struct mutex* lock);
extern void mutex_lock(struct mutex* lock);
extern int mutex_lock_interruptible(struct mutex* lock);
extern void mutex_unlock(struct mutex* lock);

/* device.h */
struct device_driver {
        const char              *name;
        struct module           *owner;
#if 0
        const char              *mod_name;      /* used for built-in modules */

        bool suppress_bind_attrs;       /* disables bind/unbind via sysfs */
        enum probe_type probe_type;
#endif
        const struct of_device_id       *of_match_table;
        const struct acpi_device_id     *acpi_match_table;
#if 0
        int (*probe) (struct device *dev);
        int (*remove) (struct device *dev);
        void (*shutdown) (struct device *dev);
        int (*suspend) (struct device *dev, pm_message_t state);
        int (*resume) (struct device *dev);
        const struct attribute_group **groups;

        const struct dev_pm_ops *pm;

        struct driver_private *p;
#endif
};

/* platform_device.h */
struct platform_device {
  struct device dev;
};

struct platform_driver {
       int (*probe)(struct platform_device *);
       int (*remove)(struct platform_device *);
#if 0
       void (*shutdown)(struct platform_device *);
       int (*suspend)(struct platform_device *, pm_message_t state);
       int (*resume)(struct platform_device *);
#endif
       struct device_driver driver;
#if 0
       const struct platform_device_id *id_table;
       bool prevent_deferred_probe;
#endif
};

/* ioport.h */
struct resource {
  resource_size_t start;
  resource_size_t end;
};

enum {
  IORESOURCE_MEM = 0x200,
  IORESOURCE_IRQ = 0x400
};
extern resource_size_t resource_size(const struct resource *res);

extern struct resource *platform_get_resource(struct platform_device* dev,
                                              unsigned int a, unsigned int b);

/* interrupt.h */
#include <linux/irqreturn.h>
typedef irqreturn_t (*irq_handler_t)(int, void *);

/* fs.h */
enum {
  O_NONBLOCK = (1 << 0)
};
struct file {
  void* private_data;
  unsigned long f_flags;
};

struct inode {
  int val;
};

struct poll_table_struct;  /* forward declaration. */

struct file_operations {
         struct module *owner;
         ssize_t (*read) (struct file *, char __user *, size_t, loff_t *);
         ssize_t (*write) (struct file *, const char __user *, size_t, loff_t *);
         unsigned int (*poll) (struct file *, struct poll_table_struct *);
         int (*open) (struct inode *, struct file *);
         int (*release) (struct inode *, struct file *);
};

enum {
  IRQF_SHARED = 0x80
};
extern int devm_request_irq(struct device* dev, unsigned int irq,
                            irq_handler_t handler,
                            unsigned long irqflags, const char *devname,
                            void *dev_id);

/* slab.h */
extern void* kzalloc(size_t size, gfp_t flags);
extern void kfree(const void* p);

/* wait.h */
extern void init_waitqueue_head(wait_queue_head_t* q);

extern void wake_up_interruptible(wait_queue_head_t* q);

/* We have to use macros for these , because the condition is an
 * expression that must be evaluated multiple times. */
#define __wait_event_interruptible(wq, condition, ret)                  \
do {                                                                    \
pthread_mutex_lock(&wq.wake_mut); \
        for (;;) {                                                      \
                if (condition)                                          \
                        break;                                          \
                pthread_cond_wait(&wq.wake_cond, &wq.wake_mut); \
        }                                                               \
pthread_mutex_unlock(&wq.wake_mut); \
} while (0)

#define wait_event_interruptible(wq, condition)                         \
({                                                                      \
        int __ret = 0;                                                  \
        if (!(condition))                                               \
          __wait_event_interruptible(wq, condition, ret);           \
        __ret;                                                          \
})



/* printk */
#define pr_info_ratelimited(fmt, ...) printf(fmt, ##__VA_ARGS__)

/* In our system, struct page*'s are never dereferenced.  The are
   used, e.g., in page_to_phys, as offsets from the base of the page
   table, to yield a page frame number (pfn), which can then
   translated into physical addresses.  We just use virtual addresses,
   with no page table. */
#define page_to_phys(page) ((long unsigned int)page)

/* poll.h */

typedef struct poll_table_struct {
  int val;
} poll_table;

enum {
  POLLIN = (1 << 0),
  POLLOUT = (1 << 1),
  POLLRDNORM = (1 << 2),
  POLLWRNORM = (1 << 3),
  POLLHUP = (1 << 4),
  POLLERR = (1 << 5)
};

extern void poll_wait(struct file* filp, wait_queue_head_t* wait_address,
                      poll_table* p);

/* export.h */
#define THIS_MODULE 0

/* module.h */
#define MODULE_DEVICE_TABLE(type, name)
#define MODULE_AUTHOR(author)
#define MODULE_LICENSE(kind)
#define module_platform_driver(driver)

/* mod_devicetable.h */
struct of_device_id {
#if 0
        char    name[32];
        char    type[32];
#endif
        char    compatible[128];
#if 0
        const void *data;
#endif
};

/* miscdevice.h */
enum {
  MISC_DYNAMIC_MINOR = 255
};

struct miscdevice  {
        int minor;
        const char *name;
        const struct file_operations *fops;
#if 0
        struct list_head list;
        struct device *parent;
        struct device *this_device;
        const char *nodename;
        mode_t mode;
#endif
};

extern int misc_register(struct miscdevice *misc);
extern int misc_deregister(struct miscdevice *misc);

/* acpi.h */

#define ACPI_ID_LEN     9

struct acpi_device_id {
  u8 id[ACPI_ID_LEN];
  int driver_data;
};

/* for now. */
#define ACPI_PTR(ptr) 0

#endif  /* _FAKE_LINUX_H_ 1 */
