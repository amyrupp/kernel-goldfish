#include <assert.h>
#include <string.h>
#include <stdint.h>
#include <glib.h>
#include <map>
#include <set>

#include "fake_qemu.h"

extern "C" {
#include "qom/object.h"

typedef uintptr_t target_phys_addr_t;

void cpu_physical_memory_rw(target_phys_addr_t addr, uint8_t* buf,
                            int len, int is_write) {
  assert(false);
}

void* cpu_physical_memory_map(target_phys_addr_t addr,
                              target_phys_addr_t* plen,
                              int is_write) {
  assert(false);
}

void cpu_physical_memory_unmap(void* buffer, target_phys_addr_t len,
                               int is_write, target_phys_addr_t access_len)
{
  assert(false);
}

/* checked calloc, only returns NULL if size is 0 */
void*  android_alloc0( size_t  size ) {
  assert(false);
  return NULL;
}

void qemu_log_mask(int mask, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    assert(false);
}

typedef void (*qemu_irq_handler)(void *opaque, int n, int level);

struct IRQState {
    qemu_irq_handler handler;
    void *opaque;
    int n;
};

typedef struct IRQState *qemu_irq;

void qemu_set_irq(qemu_irq irq, int level) {
  assert(false);
}

typedef struct Stream {
  int tbd;
} Stream;

typedef struct QEMUFile {
  int tbd;
} QEMUFile;
Stream* stream_from_qemufile(QEMUFile* file) {
  assert(false);
  return NULL;
}

void stream_put_be16(Stream* stream, uint16_t v) {
  assert(false);
}
void stream_put_be32(Stream* stream, uint32_t v) {
  assert(false);
}
void stream_put_be64(Stream* stream, uint64_t v) {
  assert(false);
}
void stream_put_byte(Stream* stream, int v) {
  assert(false);
}
void stream_free(Stream* stream) {
  assert(false);
}
uint8_t stream_get_byte(Stream* stream) {
  assert(false);
  return 0;
}
uint16_t stream_get_be16(Stream* stream) {
  assert(false);
  return 0;
}
uint32_t stream_get_be32(Stream* stream) {
  assert(false);
  return 0;
}
uint64_t stream_get_be64(Stream* stream) {
  assert(false);
  return 0;
}

Object* object_dynamic_cast_assert(Object* obj, const char* typenm,
                                   const char* file, int line,
                                   const char* func) {
  assert(false);
  return NULL;
}

ObjectClass* object_class_dynamic_cast_assert(ObjectClass* klass,
                                              const char* typenm,
                                              const char* file, int line,
                                              const char* func) {
  assert(false);
  return NULL;
}

struct TypeImpl
{
    const char *name;

    size_t class_size;

    size_t instance_size;

    void (*class_init)(ObjectClass *klass, void *data);
    void (*class_base_init)(ObjectClass *klass, void *data);
    void (*class_finalize)(ObjectClass *klass, void *data);

    void *class_data;

#if 0
    void (*instance_init)(Object *obj);
    void (*instance_post_init)(Object *obj);
    void (*instance_finalize)(Object *obj);
#endif
    bool abstract;

    const char *parent;
    TypeImpl *parent_type;

    ObjectClass *klass;
#if 0
    int num_interfaces;
    InterfaceImpl interfaces[MAX_INTERFACES];
#endif
};

static std::map<std::string, TypeImpl*>* type_table = nullptr;

static std::map<std::string, TypeImpl*>* get_type_table() {
  if (type_table == nullptr) {
    type_table = new std::map<std::string, TypeImpl*>();
  }
  return type_table;
}

static void do_class_inits() {
  for (const auto& pair : *get_type_table()) {
    TypeImpl* ti = pair.second;
    ti->class_init(ti->klass, ti->class_data);
  }
}

static void type_table_add(TypeImpl* ti)
{
  (*get_type_table())[std::string(ti->name)] = ti;
}

static TypeImpl* type_table_lookup(const char *name)
{
  return (*get_type_table())[std::string(name)];
}

Type type_register_static(const TypeInfo *info) {
  // Copied from object.c, then modified.
  TypeImpl* ti = new TypeImpl();
#if 0
  int i;
#endif

  assert(info->name != NULL);

  if (type_table_lookup(info->name) != NULL) {
      fprintf(stderr, "Registering `%s' which already exists\n", info->name);
      abort();
  }

  ti->name = strdup(info->name);
  ti->parent = strdup(info->parent);

  ti->class_size = info->class_size;
  ti->instance_size = info->instance_size;

  ti->class_init = info->class_init;
  ti->class_base_init = info->class_base_init;
  ti->class_finalize = info->class_finalize;
  ti->class_data = info->class_data;

#if 0
  ti->instance_init = info->instance_init;
  ti->instance_post_init = info->instance_post_init;
  ti->instance_finalize = info->instance_finalize;
#endif

  ti->abstract = info->abstract;

#if 0
  for (i = 0; info->interfaces && info->interfaces[i].type; i++) {
      ti->interfaces[i].typename = strdup(info->interfaces[i].type);
  }
  ti->num_interfaces = i;
#endif

  type_table_add(ti);

  return ti;
}

void error_report(const char *fmt, ...)  {
  assert(false);
}

typedef enum {
    MODULE_INIT_BLOCK,
    MODULE_INIT_MACHINE,
    MODULE_INIT_QAPI,
    MODULE_INIT_QOM,
    MODULE_INIT_MAX
} module_init_type;

typedef void (*void_void_fn)(void);

static std::set<void_void_fn>* module_inits_to_call = nullptr;
static bool module_inits_called = false;
static std::set<void_void_fn>* get_module_inits_to_call() {
  if (module_inits_to_call == nullptr) {
    module_inits_to_call = new std::set<void_void_fn>();
  }
  return module_inits_to_call;
}

void register_module_init(void_void_fn module_init_fn, module_init_type type) {
  assert(!module_inits_called);
  get_module_inits_to_call()->insert(module_init_fn);
}

static void do_qemu_module_inits() {
  if (!module_inits_called) {
    for (auto module_init : *get_module_inits_to_call()) {
      module_init();
    }
    module_inits_called = true;
  }
}

void do_qemu_inits() {
  do_class_inits();
  do_qemu_module_inits();
}

struct MemoryRegion {
    /* All fields are private - violators will be prosecuted */
};
typedef struct MemoryRegion MemoryRegion;

struct MemoryRegionOps {
    uint64_t (*read)(void *opaque,
                     target_phys_addr_t addr,
                     unsigned size);
    void (*write)(void *opaque,
                  target_phys_addr_t addr,
                  uint64_t data,
                  unsigned size);

#if 0
    enum device_endian endianness;

    MemoryRegionGuestConstraints valid;
    MemoryRegionInternalConstraints impl;

    const MemoryRegionPortio *old_portio;
    const MemoryRegionMmio old_mmio;
#endif
};

typedef struct MemoryRegionOps MemoryRegionOps;

void memory_region_init_io (MemoryRegion* mr,
                            const MemoryRegionOps* ops,
                            void* opaque,
                            const char* name,
                            uint64_t size) {
  assert(false);
}

typedef struct {
#if 0
    DeviceInfo qdev;
    sysbus_initfn init;
#endif
} SysBusDeviceInfo;

struct SysBusDevice {
#if 0
    DeviceState qdev;
    int num_irq;
    qemu_irq irqs[QDEV_MAX_IRQ];
    qemu_irq *irqp[QDEV_MAX_IRQ];
    int num_mmio;
    struct {
        target_phys_addr_t addr;
        target_phys_addr_t size;
        mmio_mapfunc cb;
        int iofunc;
    } mmio[QDEV_MAX_MMIO];
#endif
};
typedef struct SysBusDevice SysBusDevice;

void sysbus_init_mmio(SysBusDevice* dev, target_phys_addr_t size, int iofunc) {
  assert(false);
}

void sysbus_init_irq(SysBusDevice *dev, qemu_irq *p) {
  assert(false);
}

typedef struct DeviceState {} DeviceState;
typedef struct SaveStateHandler {} SaveStateHandler;
typedef struct LoadStateHandler {} LoadStateHandler;
typedef struct PostLoadHandler {} PostLoadHandler;
int register_savevm_with_post_load(DeviceState* dev,
                                   const char* idstr,
                                   int instance_id,
                                   int version_id,
                                   SaveStateHandler* save_state,
                                   LoadStateHandler* load_state,
                                   PostLoadHandler* post_load,
                                   void *opaque) {
  assert(false);
  return 0;
}

}  // extern "C"

#include "android/base/async/Looper.h"
#include "android/base/async/ThreadLooper.h"

namespace android {
namespace base {

Looper* ThreadLooper::get() {
  assert(0);
  return NULL;
}

}  // namespace base
}  // namespace android
