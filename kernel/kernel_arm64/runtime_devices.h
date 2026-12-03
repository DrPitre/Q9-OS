/* Boot-time module callbacks and IOMan/ticker attachment. Included by runtime.c. */
/* Attachment checks share one validator instead of expanding at each call. */
static __attribute__((noinline)) int ticker_function(uintptr_t address, const Q9X_ModDirEntry *module)
{
    return q9a_module_code_address(module->module,module->info.size,address);
}

static Q9X_ModDirEntry *require_io_module(const char *name, unsigned int type)
{
    Q9X_ModDirEntry *m;
    if (Q9X_ModDirFind(&directory, name, (uint16_t)type, &m) != Q9_ERR_OK || !m->info.exec_offset) {
        q9a_puts("Q9 ARM64: required I/O module missing: "); q9a_puts(name); q9a_puts("\r\n"); q9a_kernel_fault();
    }
    publish_code((uint8_t *)(uintptr_t)m->module, m->info.size);
    if (Q9X_ModDirLinkEntry(&directory, m) != Q9_ERR_OK) q9a_kernel_fault();
    return m;
}
static int link_io_module(void *context, const char *name, unsigned int type, struct q9a_module_view *view)
{
    (void)context;
    Q9X_ModDirEntry *m;
    if (Q9X_ModDirFind(&directory, name, (uint16_t)type, &m) != Q9_ERR_OK) {
        q9a_puts("Q9 ARM64: required I/O module missing: "); q9a_puts(name); q9a_puts("\r\n"); return -221;
    }
    if (type != Q9X_MT_DESCRIPTOR) publish_code((uint8_t *)(uintptr_t)m->module, m->info.size);
    if (Q9X_ModDirLinkEntry(&directory, m) != Q9_ERR_OK) return -221;
    *view = (struct q9a_module_view){m->module, m->info.size, m->info.exec_offset, m->info.name_offset};
    return 0;
}
static void unlink_io_module(void *context, const struct q9a_module_view *view)
{
    (void)context;
    for (unsigned int i = 0; i < directory.capacity; i++) if (modules[i].module == view->image) {
        Q9X_ModDirUnlink(&directory, &modules[i]); return;
    }
}
#ifdef Q9A_BOARD_PI400
#include "drivers/low_memory.h"
static struct {
    void *allocation;
    size_t size;
    const uint8_t *module;
} native_driver_storage[Q9_PI_DRIVER_COUNT];
static void start_native_drivers(void)
{
    static const char *const names[]={"vidpi","usbhost","usbdev","sdpi","fatfm"};
    for(unsigned i=0;i<Q9_PI_DRIVER_COUNT;i++) {
        Q9X_ModDirEntry *m=require_io_module(names[i],i==Q9_PI_FATFM?Q9X_MT_FILEMAN:Q9X_MT_DRIVER);
        if(!q9a_driver_profile(m->module,&m->info)) q9a_kernel_fault();
        size_t size=(size_t)m->info.data_size+4095;
        void *allocation=0;
        if(i==Q9_PI_USB_HOST) {
            if(q9a_allocate_below(arena,&size,&allocation,UINT64_C(0x40000000))==Q9_ERR_OK)
                memset(allocation,0,size);
        } else allocation=system_allocate(size);
        uintptr_t base=((uintptr_t)allocation+4095)&~(uintptr_t)4095;
        if(!allocation || (i==Q9_PI_USB_HOST && base+m->info.data_size>UINT64_C(0x40000000)) ||
           !q9a_data_initialize(m->module,&m->info,(void *)base,m->info.data_size,(uintptr_t)m->module,base)) {
            if(allocation) system_release(allocation,size);
            q9a_puts("Q9 ARM64: cannot allocate driver state: ");q9a_puts(names[i]);q9a_puts("\r\n");q9a_kernel_fault();
        }
        native_driver_storage[i].allocation=allocation;
        native_driver_storage[i].size=size;
        native_driver_storage[i].module=m->module;
        struct q9a_driver_instance *d=q9_pi_driver_slot(i);
        *d=(struct q9a_driver_instance){(void *)base,(q9a_driver_entry)(uintptr_t)(m->module+m->info.exec_offset)};
        /* Linked for the device lifetime: callbacks and DMA outlive startup.
         * No hot-unload is exposed until each device has quiesced. */
        /* IOMan configures the file manager when its descriptor is attached. */
        if(i!=Q9_PI_FATFM && q9_pi_driver_start(i)) {
            q9a_puts("Q9 ARM64: native driver failed: ");q9a_puts(names[i]);q9a_puts("\r\n");q9a_kernel_fault();
        }
    }
}
#endif
static void start_ioman(void)
{
#ifdef Q9A_BOARD_PI400
    q9_pi_driver_state(driver_state);
#endif
    struct q9a_io_dependencies deps = {.switch_fiber=q9a_switch_fiber,.counter=counter,.allocate=system_allocate, .release=system_release, .link_module = link_io_module,
        .unlink_module = unlink_io_module, .driver_state = driver_state, .driver_size = sizeof(driver_state),
        .console_state = scf_state, .remote_state = remote_state, .remote_size = sizeof(remote_state),
        .transport_state = transport_state, .transport_size = sizeof(transport_state), .path_limit = init_config.paths};
#ifdef Q9A_BOARD_PI400
    deps.block=*q9_pi_driver_slot(Q9_PI_SD);
    deps.local_fileman=*q9_pi_driver_slot(Q9_PI_FATFM);
#endif
    Q9X_ModDirEntry *m = require_io_module(init_config.ioman, Q9X_MT_SYSTEM);
    q9a_io_init init = (q9a_io_init)(uintptr_t)(m->module + m->info.exec_offset);
    if (init(io_state, sizeof(io_state), &deps, &io) || io.abi != Q9A_IO_ABI ||
        !ticker_function((uintptr_t)io.fork, m) || !ticker_function((uintptr_t)io.exit, m) ||
        !ticker_function((uintptr_t)io.cancel, m) || !ticker_function((uintptr_t)io.dispatch, m) || !ticker_function((uintptr_t)io.poll,m) ||
        !ticker_function((uintptr_t)io.ready,m) || !ticker_function((uintptr_t)io.interrupt,m) || !ticker_function((uintptr_t)io.abandon,m)) {
        q9a_puts("Q9 ARM64: invalid console descriptor or attachment\r\n"); q9a_kernel_fault();
    }
}

static void start_ticker(void)
{
    Q9X_ModDirEntry *module;
    if (Q9X_ModDirFind(&directory, init_config.ticker, Q9X_MT_SYSTEM, &module) != Q9_ERR_OK) {
        q9a_puts("Q9 ARM64: required ticker "); q9a_puts(init_config.ticker); q9a_puts(" not found\r\n"); q9a_kernel_fault();
    }
    if (!module->info.exec_offset) q9a_kernel_fault();
    q9a_ticker_init init = (q9a_ticker_init)(uintptr_t)(module->module + module->info.exec_offset);
    publish_code((uint8_t *)(uintptr_t)module->module, module->info.size);
    if (init(init_config.ticks_per_second, &ticker) || ticker.abi != Q9A_TICKER_ABI || !ticker.period ||
        ticker.interrupt_id >= 1020 ||
        !ticker_function((uintptr_t)ticker.acknowledge, module) ||
        !ticker_function((uintptr_t)ticker.complete, module) ||
        !ticker_function((uintptr_t)ticker.arm, module) ||
        !ticker_function((uintptr_t)ticker.stop, module) ||
        Q9X_ModDirLinkEntry(&directory, module) != Q9_ERR_OK) q9a_kernel_fault();
    uint64_t now = counter();
    clock_ticks = (now - boot_counter) / (counter_frequency / 100);
    tick_deadline = now + ticker.period;
    ticker.arm(tick_deadline);
}

/* RTC supplies cold-start time; subsequent reads use the monotonic ticker. */
