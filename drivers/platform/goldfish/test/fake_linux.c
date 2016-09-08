#include "fake_linux.h"

#include <stdlib.h>

#define FALSE 0

unsigned long spin_lock_irqsave_impl(spinlock_t* lock,
                                     unsigned long* flags) {
  assert(FALSE);
  return 0;
}

void spin_unlock_irqrestore(spinlock_t* lock, unsigned long flags) {
  assert(FALSE);
}

/* device.h */
void* devm_kzalloc(struct device* dev,
                   size_t size,
                   gfp_t gfp) {
  return malloc(size);
}

void devm_kfree(struct device* dev,
                void* p) {
  free(p);
}

int test_bit(int nr, const volatile unsigned long * addr) {
  assert(FALSE);
  return 0;
}

void set_bit(int nr, volatile void* addr) {
  assert(FALSE);
}

void clear_bit(int nr, volatile void* addr) {
  assert(FALSE);
}

/* mutex.h */

void mutex_init(struct mutex* lock) {
  assert(FALSE);
}

void mutex_lock(struct mutex* lock) {
  assert(FALSE);
}

int mutex_lock_interruptible(struct mutex *lock) {
  assert(FALSE);
  return 0;
}

void mutex_unlock(struct mutex* lock) {
  assert(FALSE);
}

/* mm.h */
int get_user_pages_fast (unsigned long start,
                         int nr_pages,
                         int write,
                         struct page** pages) {
  *pages = (struct page*)start;
  return 0;
}

int set_page_dirty(struct page* page) {
  assert(FALSE);
  return 0;
}

void put_page(struct page* page) {
  assert(FALSE);
}

/* slab.h */
void* kzalloc(size_t size, gfp_t flags) {
  return malloc(size);
}

void kfree(const void * p) {
  free((void*)p);
}

#ifdef QQQ
/* platform.h */
int dev_err(const struct device* dev, const char* fmt, ...) {
#if VALIDATE_SIGNATURES
  return 0;
#else
  return 0;
#endif
}
#endif

/* platform_device.h */
struct resource* platform_get_resource(struct platform_device* platform_dev,
                                       unsigned int a, unsigned int b) {
  // Can this be called multiple times for a given platform_dev?  Cache these?
  struct resource* res = (struct resource*)malloc(sizeof(struct resource));
  char* res_mem = (char*)malloc(PAGE_SIZE);
  res->start = (resource_size_t)res_mem;
  res->end = res->start + PAGE_SIZE - 1;
  return res;
}

int platform_driver_register(struct platform_driver* platform_drv) {
  assert(FALSE);
  return 0;
}

void platform_driver_unregister(struct platform_driver* platform_drv) {
  assert(FALSE);
}

/* io.h */
typedef struct {
  resource_size_t start;
  unsigned long size;
  struct device* dev;
  irq_handler_t handler;
  int raised;
} io_mapping;
#define MAX_IO_MAPPINGS 10
static int next_io_mapping;
static io_mapping io_mappings[MAX_IO_MAPPINGS];

void* devm_ioremap(struct device* dev, resource_size_t offset,
                   unsigned long size) {
  assert(next_io_mapping < MAX_IO_MAPPINGS);
  io_mapping* mapping = &io_mappings[next_io_mapping];
  mapping->start = offset;
  mapping->size = size;
  mapping->dev = dev;
  mapping->handler = NULL;
  next_io_mapping++;
  return (void*)offset;
}

/* interrupt.h */
int devm_request_irq(struct device* dev, unsigned int irq,
                     irq_handler_t handler,
                     unsigned long irqflags, const char *devname,
                     void *dev_id) {
  int i;
  for (i = 0; i < MAX_IO_MAPPINGS; i++) {
    if (io_mappings[i].dev == dev) {
      io_mappings[i].handler = handler;
      return 0;
    }
  }
  return -EINVAL;
}

/* miscdevice.h */
int misc_register(struct miscdevice* misc) {
  /* Don't do anything */
  return 0;
}
int misc_deregister(struct miscdevice* misc) {
  /* Don't do anything */
  return 0;
}

void writel(u32 val, void* address) {

  assert(FALSE);
}

unsigned readl(void* address) {
  assert(FALSE);
  return 0;
}

int access_ok(int type, const void * addr,
                unsigned long size) {
 return 1;
}

void poll_wait(struct file* filp, wait_queue_head_t* wait_address,
               poll_table* p) {
  assert(FALSE);
}

void init_waitqueue_head(wait_queue_head_t* wq) {
  pthread_mutexattr_t mut_attr;
  pthread_condattr_t cond_attr;
  pthread_mutexattr_init(&mut_attr);
  pthread_mutex_init(&wq->wake_mut, &mut_attr);
  pthread_condattr_init(&cond_attr);
  pthread_cond_init(&wq->wake_cond, &cond_attr);
}

void wake_up_interruptible(wait_queue_head_t* wq) {
  pthread_cond_broadcast(&wq->wake_cond);
}

void spin_lock_init(spinlock_t* lock) {
  pthread_mutexattr_t mut_attr;
  pthread_mutexattr_init(&mut_attr);
  pthread_mutex_init(&lock->mut, &mut_attr);
}

resource_size_t resource_size(const struct resource *res) {
  return res->end - res->start + 1;
}
