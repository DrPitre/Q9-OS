/* Descriptor/module validation and lazy backend attachment. Included by ioman.c. */
/* Keep the repeated callback checks in one copy within this module. */
static __attribute__((noinline)) int callable(const struct q9a_module_view *v, uintptr_t address)
{
    return q9a_module_code_address(v->image,v->size,address);
}
static int same_device(const char *device, const char *path)
{
    unsigned int i=0;
    while (device[i] && device[i]==path[i]) i++;
    return i && !device[i] && (!path[i] || path[i]=='/');
}
/* A local file manager consumes the same owned path jobs as the remote
 * backend. Its gate restores x28 around every call into private module data. */
static void local_submit(void *ctx,struct q9a_rfm_job *job)
{
    if(q9a_driver_call(ctx,Q9D_FILE_JOB,(uintptr_t)job,sizeof(*job))) {
        job->result=-244;job->done=1;
    }
}
static void local_cancel(void *ctx,struct q9a_rfm_job *job) { (void)ctx;(void)job; }
static void local_poll(void *ctx) { (void)ctx; }
static int local_interrupt(void *ctx,uint32_t id) { (void)ctx;(void)id;return 0; }
static int attach_device(struct state *s, const char *pathname)
{
    struct q9a_io_dependencies *deps = &s->deps;
    if (!pathname || pathname[0] != '/' || !deps->link_module || !deps->unlink_module) return -225;
    if ((s->attached && same_device(s->device_name,pathname)) ||
        (s->remote_attached && same_device(s->remote_name,pathname))) return 0;
    char name[33]; name[0]='/'; unsigned int i;
    for (i=1;i<sizeof(name)-1 && pathname[i] && pathname[i]!='/';i++) {
        char c=pathname[i]; if(c>='A'&&c<='Z') c+='a'-'A';
        if ((c<'a'||c>'z') && (i==1||c<'0'||c>'9')) return -215;
        name[i]=c;
    }
    if(i==1 || (pathname[i] && pathname[i]!='/')) return -215;
    name[i]=0;
    struct q9a_module_view descriptor={0},manager={0},driver={0};
    if(deps->link_module(deps->module_context,name+1,15,&descriptor)) return -221;
    if(!q9a_desc_range(descriptor.entry,72,descriptor.name)) goto invalid;
    unsigned int kind=q9a_read16(descriptor.image+descriptor.entry+12);
    if(kind==0) {
        struct q9a_descriptor config;
        if(s->attached || !q9a_descriptor_parse(&descriptor,&config) || config.device.mode!=3) goto invalid;
        if(deps->link_module(deps->module_context,config.manager,13,&manager) ||
            deps->link_module(deps->module_context,config.driver,14,&driver)) goto invalid;
        if(!callable(&manager,(uintptr_t)manager.image+manager.entry) || !callable(&driver,(uintptr_t)driver.image+driver.entry)) goto invalid;
        if(!deps->driver_state) { deps->driver_size=Q9A_CHAR_STATE_SIZE;deps->driver_state=deps->allocate(deps->driver_size); }
        if(!deps->console_state) deps->console_state=deps->allocate(Q9A_SCF_STATE_SIZE);
        if(!deps->driver_state || !deps->console_state) goto invalid;
        q9a_char_init init_driver=(q9a_char_init)(uintptr_t)(driver.image+driver.entry);
        struct q9a_device_environment environment={&descriptor,s,native_acquire,native_quiesce,
            deps->services,deps->boot_context};
        struct q9a_char_ops chars={0};
        if(init_driver(deps->driver_state,deps->driver_size,&config.device,&chars,&environment) || chars.abi!=Q9A_IO_ABI ||
            chars.state!=deps->driver_state || !callable(&driver,(uintptr_t)chars.read) || !callable(&driver,(uintptr_t)chars.write) ||
            (chars.control && !callable(&driver,(uintptr_t)chars.control))) goto invalid;
        q9a_scf_init init_manager=(q9a_scf_init)(uintptr_t)(manager.image+manager.entry);
        if(init_manager(deps->console_state,Q9A_SCF_STATE_SIZE,&chars,&config.path,&config.unit,&deps->console) ||
            deps->console.abi!=Q9A_IO_ABI || !callable(&manager,(uintptr_t)deps->console.open) ||
            !callable(&manager,(uintptr_t)deps->console.read) || !callable(&manager,(uintptr_t)deps->console.write) ||
            !callable(&manager,(uintptr_t)deps->console.close) || !callable(&manager,(uintptr_t)deps->console.getstat) ||
            !callable(&manager,(uintptr_t)deps->console.cancel) || !callable(&manager,(uintptr_t)deps->console.setstat)) goto invalid;
        for(i=0;name[i];i++) s->device_name[i]=name[i]; s->device_name[i]=0;
        s->chars=chars;
        s->device_mode=config.device.mode;
        if(q9ioman_register_backend(&s->manager,s->device_name,&s->term_backend,s)) goto invalid;
        s->attached=1;
    } else if(kind==1) {
        struct q9a_block_descriptor config;
        if(s->remote_attached || !q9a_block_descriptor_parse(&descriptor,&config)) goto invalid;
        if(deps->link_module(deps->module_context,config.manager,13,&manager) ||
           deps->link_module(deps->module_context,config.driver,14,&driver)) goto invalid;
        if(native_module(s,config.driver,14,0,1,&s->block) ||
           native_module(s,config.manager,13,0,0,&s->local_fileman)) goto invalid;
        struct q9a_fatfm_config fat={.abi=Q9A_FATFM_ABI,.partition=config.partition,
            .mode=config.mode,.block=s->block};
        memcpy(fat.device,name,i+1);
        if(q9a_driver_call(&s->local_fileman,Q9D_START,(uintptr_t)&fat,sizeof(fat))) goto invalid;
        s->remote=(struct q9a_rfm_ops){.abi=Q9A_RFM_ABI,.submit=local_submit,
            .cancel=local_cancel,.poll=local_poll,.interrupt=local_interrupt};
        deps->remote_state=&s->local_fileman;
        memcpy(s->remote_name,name,i+1);
        if(q9ioman_register_backend(&s->manager,s->remote_name,&s->remote_backend,s)) goto invalid;
        s->remote_mode=config.mode;s->remote_attached=1;
    } else if(kind==0x8000) {
        if(!deps->switch_fiber || !deps->counter) goto invalid;
        struct q9a_remote_descriptor config;
        if(s->remote_attached || !q9a_remote_descriptor_parse(&descriptor,&config)) goto invalid;
        if(deps->link_module(deps->module_context,config.manager,13,&manager) ||
            deps->link_module(deps->module_context,config.driver,14,&driver)) goto invalid;
        if(!callable(&manager,(uintptr_t)manager.image+manager.entry) || !callable(&driver,(uintptr_t)driver.image+driver.entry)) goto invalid;
        if(!deps->remote_state) { deps->remote_size=Q9A_RFM_STATE_SIZE;deps->remote_state=deps->allocate(deps->remote_size); }
        if(!deps->transport_state) { deps->transport_size=Q9A_DWIO_STATE_SIZE;deps->transport_state=deps->allocate(deps->transport_size); }
        if(!deps->remote_state || !deps->transport_state) goto invalid;
        q9a_dwio_init init_driver=(q9a_dwio_init)(uintptr_t)(driver.image+driver.entry);
        struct q9a_dwio_ops transport;
        if(init_driver(deps->transport_state,deps->transport_size,&config.device,&transport) || transport.abi!=Q9A_DWIO_ABI ||
            transport.state!=deps->transport_state || !callable(&driver,(uintptr_t)transport.begin) ||
            !callable(&driver,(uintptr_t)transport.read) || !callable(&driver,(uintptr_t)transport.write) ||
            !callable(&driver,(uintptr_t)transport.abort) || !callable(&driver,(uintptr_t)transport.writev)) goto invalid;
        struct q9a_rfm_config rfm_config={0};
        rfm_config.switch_fiber=deps->switch_fiber;rfm_config.counter=deps->counter;
        for(i=0;name[i];i++) rfm_config.device[i]=name[i];
        for(i=0;config.root[i];i++) rfm_config.root[i]=config.root[i];
        q9a_rfm_init init_manager=(q9a_rfm_init)(uintptr_t)(manager.image+manager.entry);
        if(init_manager(deps->remote_state,deps->remote_size,&transport,&rfm_config,&s->remote) || s->remote.abi!=Q9A_RFM_ABI ||
            !callable(&manager,(uintptr_t)s->remote.descriptor) || !callable(&manager,(uintptr_t)s->remote.mkdir) || !callable(&manager,(uintptr_t)s->remote.setstat) ||
            !callable(&manager,(uintptr_t)s->remote.open) || !callable(&manager,(uintptr_t)s->remote.read) ||
            !callable(&manager,(uintptr_t)s->remote.remove) || !callable(&manager,(uintptr_t)s->remote.write) || !callable(&manager,(uintptr_t)s->remote.readln) || !callable(&manager,(uintptr_t)s->remote.seek) ||
            !callable(&manager,(uintptr_t)s->remote.status) || !callable(&manager,(uintptr_t)s->remote.info) || !callable(&manager,(uintptr_t)s->remote.close) || !callable(&manager,(uintptr_t)s->remote.submit) ||
            !callable(&manager,(uintptr_t)s->remote.cancel) || !callable(&manager,(uintptr_t)s->remote.poll) ||
            !callable(&manager,(uintptr_t)s->remote.interrupt)) goto invalid;
        for(i=0;name[i];i++) s->remote_name[i]=name[i]; s->remote_name[i]=0;
        if(q9ioman_register_backend(&s->manager,s->remote_name,&s->remote_backend,s)) goto invalid;
        s->remote_mode=config.device.mode; s->remote_attached=1;
    } else goto invalid;
    return 0;
invalid:
    if(driver.image) deps->unlink_module(deps->module_context,&driver);
    if(manager.image) deps->unlink_module(deps->module_context,&manager);
    deps->unlink_module(deps->module_context,&descriptor); return -205;
}
