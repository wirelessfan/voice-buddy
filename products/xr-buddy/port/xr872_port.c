/* xr872_port.c — thin XR872 to sdk/common callback/context adapter. */
#include "xr872_port.h"

static int hook_ready(const vb_xr872_hook_t *hook)
{
    return hook != NULL && hook->ops != NULL;
}

static void wifi_event_bridge(void *ctx, vb_event_t ev, const void *data)
{
    vb_xr872_port_t *port = (vb_xr872_port_t *)ctx;
    if (port->wifi_event != NULL) {
        port->wifi_event(port->wifi_event_ctx, ev, data);
    }
}

static void audio_frame_bridge(void *ctx, const vb_audio_frame_t *frame)
{
    vb_xr872_port_t *port = (vb_xr872_port_t *)ctx;
    if (port->audio_frame != NULL) {
        port->audio_frame(port->audio_frame_ctx, frame);
    }
}

static void aec_event_bridge(void *ctx, vb_event_t ev, const void *data)
{
    vb_xr872_port_t *port = (vb_xr872_port_t *)ctx;
    if (port->aec_event != NULL) {
        port->aec_event(port->aec_event_ctx, ev, data);
    }
}

static void cloud_event_bridge(void *ctx, vb_event_t ev, const void *data)
{
    vb_xr872_port_t *port = (vb_xr872_port_t *)ctx;
    if (port->cloud_event != NULL) {
        port->cloud_event(port->cloud_event_ctx, ev, data);
    }
}

/* OSAL */
static const vb_osal_ops_t *xr_osal(vb_xr872_port_t *p)
{
    return (const vb_osal_ops_t *)p->hooks.osal.ops;
}
#define XR_OSAL_CALL(name, args) \
    do { if (!hook_ready(&p->hooks.osal) || xr_osal(p)->name == NULL) return VB_ERR_NOT_SUPPORTED; \
         return xr_osal(p)->name args; } while (0)
static int xr_task_create(void *c, void (*e)(void *), void *a, const char *n, uint32_t s, int pr) { vb_xr872_port_t *p=c; XR_OSAL_CALL(task_create,(p->hooks.osal.ctx,e,a,n,s,pr)); }
static void xr_task_delete(void *c, int id) { vb_xr872_port_t *p=c; if (hook_ready(&p->hooks.osal) && xr_osal(p)->task_delete) xr_osal(p)->task_delete(p->hooks.osal.ctx,id); }
static int xr_mutex_create(void *c) { vb_xr872_port_t *p=c; XR_OSAL_CALL(mutex_create,(p->hooks.osal.ctx)); }
static int xr_mutex_lock(void *c,int id,uint32_t t) { vb_xr872_port_t *p=c; XR_OSAL_CALL(mutex_lock,(p->hooks.osal.ctx,id,t)); }
static void xr_mutex_unlock(void *c,int id) { vb_xr872_port_t *p=c; if (hook_ready(&p->hooks.osal) && xr_osal(p)->mutex_unlock) xr_osal(p)->mutex_unlock(p->hooks.osal.ctx,id); }
static void xr_mutex_delete(void *c,int id) { vb_xr872_port_t *p=c; if (hook_ready(&p->hooks.osal) && xr_osal(p)->mutex_delete) xr_osal(p)->mutex_delete(p->hooks.osal.ctx,id); }
static int xr_sem_create(void *c,uint32_t m,uint32_t i) { vb_xr872_port_t *p=c; XR_OSAL_CALL(sem_create,(p->hooks.osal.ctx,m,i)); }
static int xr_sem_post(void *c,int id) { vb_xr872_port_t *p=c; XR_OSAL_CALL(sem_post,(p->hooks.osal.ctx,id)); }
static int xr_sem_wait(void *c,int id,uint32_t t) { vb_xr872_port_t *p=c; XR_OSAL_CALL(sem_wait,(p->hooks.osal.ctx,id,t)); }
static void xr_sem_delete(void *c,int id) { vb_xr872_port_t *p=c; if (hook_ready(&p->hooks.osal) && xr_osal(p)->sem_delete) xr_osal(p)->sem_delete(p->hooks.osal.ctx,id); }
static int xr_queue_create(void *c,uint32_t i,uint32_t d) { vb_xr872_port_t *p=c; XR_OSAL_CALL(queue_create,(p->hooks.osal.ctx,i,d)); }
static int xr_queue_send(void *c,int id,const void *v,uint32_t t) { vb_xr872_port_t *p=c; XR_OSAL_CALL(queue_send,(p->hooks.osal.ctx,id,v,t)); }
static int xr_queue_recv(void *c,int id,void *v,uint32_t t) { vb_xr872_port_t *p=c; XR_OSAL_CALL(queue_recv,(p->hooks.osal.ctx,id,v,t)); }
static void xr_queue_delete(void *c,int id) { vb_xr872_port_t *p=c; if (hook_ready(&p->hooks.osal) && xr_osal(p)->queue_delete) xr_osal(p)->queue_delete(p->hooks.osal.ctx,id); }
static int xr_timer_create(void *c,uint32_t per,void (*cb)(void *),void *a) { vb_xr872_port_t *p=c; XR_OSAL_CALL(timer_create,(p->hooks.osal.ctx,per,cb,a)); }
static int xr_timer_start(void *c,int id) { vb_xr872_port_t *p=c; XR_OSAL_CALL(timer_start,(p->hooks.osal.ctx,id)); }
static void xr_timer_stop(void *c,int id) { vb_xr872_port_t *p=c; if (hook_ready(&p->hooks.osal) && xr_osal(p)->timer_stop) xr_osal(p)->timer_stop(p->hooks.osal.ctx,id); }
static void xr_timer_delete(void *c,int id) { vb_xr872_port_t *p=c; if (hook_ready(&p->hooks.osal) && xr_osal(p)->timer_delete) xr_osal(p)->timer_delete(p->hooks.osal.ctx,id); }
static uint32_t xr_millis(void *c) { vb_xr872_port_t *p=c; if (!hook_ready(&p->hooks.osal) || xr_osal(p)->millis == NULL) return 0; return xr_osal(p)->millis(p->hooks.osal.ctx); }
static void xr_sleep(void *c,uint32_t ms) { vb_xr872_port_t *p=c; if (hook_ready(&p->hooks.osal) && xr_osal(p)->sleep_ms) xr_osal(p)->sleep_ms(p->hooks.osal.ctx,ms); }
static size_t xr_heap(void *c) { vb_xr872_port_t *p=c; if (!hook_ready(&p->hooks.osal) || xr_osal(p)->heap_free_bytes == NULL) return 0; return xr_osal(p)->heap_free_bytes(p->hooks.osal.ctx); }
static const vb_osal_ops_t g_xr_osal = {
    xr_task_create,xr_task_delete,xr_mutex_create,xr_mutex_lock,xr_mutex_unlock,xr_mutex_delete,
    xr_sem_create,xr_sem_post,xr_sem_wait,xr_sem_delete,xr_queue_create,xr_queue_send,xr_queue_recv,
    xr_queue_delete,xr_timer_create,xr_timer_start,xr_timer_stop,xr_timer_delete,xr_millis,xr_sleep,xr_heap
};

/* The remaining wrappers deliberately stay mechanical.  Vendor API and error translation
 * live in the hook tables, keeping XR872 headers out of sdk/common. */
static const vb_wifi_ops_t *wifi(vb_xr872_port_t *p){return (const vb_wifi_ops_t*)p->hooks.wifi.ops;}
static int xw_init(void*c,void(*cb)(void*,vb_event_t,const void*),void*ec){vb_xr872_port_t*p=c;if(!hook_ready(&p->hooks.wifi)||!wifi(p)->init)return VB_ERR_NOT_SUPPORTED;p->wifi_event=cb;p->wifi_event_ctx=ec;return wifi(p)->init(p->hooks.wifi.ctx,wifi_event_bridge,p);}
static int xw_scan(void*c){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.wifi)&&wifi(p)->scan?wifi(p)->scan(p->hooks.wifi.ctx):VB_ERR_NOT_SUPPORTED;}
static int xw_result(void*c,vb_wifi_scan_ap_t*o,uint8_t n,uint8_t*cnt){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.wifi)&&wifi(p)->get_scan_result?wifi(p)->get_scan_result(p->hooks.wifi.ctx,o,n,cnt):VB_ERR_NOT_SUPPORTED;}
static int xw_connect(void*c,const vb_wifi_cfg_t*cfg){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.wifi)&&wifi(p)->connect?wifi(p)->connect(p->hooks.wifi.ctx,cfg):VB_ERR_NOT_SUPPORTED;}
static int xw_disconnect(void*c){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.wifi)&&wifi(p)->disconnect?wifi(p)->disconnect(p->hooks.wifi.ctx):VB_ERR_NOT_SUPPORTED;}
static int xw_ap(void*c,const vb_wifi_ap_cfg_t*cfg){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.wifi)&&wifi(p)->start_ap?wifi(p)->start_ap(p->hooks.wifi.ctx,cfg):VB_ERR_NOT_SUPPORTED;}
static int xw_stop_ap(void*c){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.wifi)&&wifi(p)->stop_ap?wifi(p)->stop_ap(p->hooks.wifi.ctx):VB_ERR_NOT_SUPPORTED;}
static vb_wifi_state_t xw_state(void*c){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.wifi)&&wifi(p)->get_state?wifi(p)->get_state(p->hooks.wifi.ctx):VB_WIFI_IDLE;}
static const vb_wifi_ops_t g_xr_wifi={xw_init,xw_scan,xw_result,xw_connect,xw_disconnect,xw_ap,xw_stop_ap,xw_state};

static const vb_net_ops_t *net(vb_xr872_port_t*p){return (const vb_net_ops_t*)p->hooks.net.ops;}
static int xn_dns(void*c,const char*h,char*o,uint16_t n,uint32_t t){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.net)&&net(p)->dns_resolve?net(p)->dns_resolve(p->hooks.net.ctx,h,o,n,t):VB_ERR_NOT_SUPPORTED;}
static int xn_connect(void*c,const char*h,uint16_t port,uint32_t t,vb_net_conn_t**o){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.net)&&net(p)->tcp_connect?net(p)->tcp_connect(p->hooks.net.ctx,h,port,t,o):VB_ERR_NOT_SUPPORTED;}
static int xn_send(void*c,vb_net_conn_t*n,const void*d,uint16_t l){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.net)&&net(p)->tcp_send?net(p)->tcp_send(p->hooks.net.ctx,n,d,l):VB_ERR_NOT_SUPPORTED;}
static int xn_recv(void*c,vb_net_conn_t*n,void*d,uint16_t l,uint32_t t){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.net)&&net(p)->tcp_recv?net(p)->tcp_recv(p->hooks.net.ctx,n,d,l,t):VB_ERR_NOT_SUPPORTED;}
static void xn_close(void*c,vb_net_conn_t*n){vb_xr872_port_t*p=c;if(hook_ready(&p->hooks.net)&&net(p)->tcp_close)net(p)->tcp_close(p->hooks.net.ctx,n);}
static const vb_net_ops_t g_xr_net={xn_dns,xn_connect,xn_send,xn_recv,xn_close};

static const vb_audio_ops_t *audio(vb_xr872_port_t*p){return (const vb_audio_ops_t*)p->hooks.audio.ops;}
static int xa_init(void*c,const vb_audio_cfg_t*cfg,void(*cb)(void*,const vb_audio_frame_t*),void*ec){vb_xr872_port_t*p=c;if(!hook_ready(&p->hooks.audio)||!audio(p)->init)return VB_ERR_NOT_SUPPORTED;p->audio_frame=cb;p->audio_frame_ctx=ec;return audio(p)->init(p->hooks.audio.ctx,cfg,audio_frame_bridge,p);}
static int xa_start(void*c){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.audio)&&audio(p)->start?audio(p)->start(p->hooks.audio.ctx):VB_ERR_NOT_SUPPORTED;}
static void xa_stop(void*c){vb_xr872_port_t*p=c;if(hook_ready(&p->hooks.audio)&&audio(p)->stop)audio(p)->stop(p->hooks.audio.ctx);}
static int xa_play(void*c,const void*d,uint16_t n){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.audio)&&audio(p)->play_ref?audio(p)->play_ref(p->hooks.audio.ctx,d,n):VB_ERR_NOT_SUPPORTED;}
static const vb_audio_ops_t g_xr_audio={xa_init,xa_start,xa_stop,xa_play};

static const vb_aec_ops_t *aec(vb_xr872_port_t*p){return (const vb_aec_ops_t*)p->hooks.aec.ops;}
static int xe_init(void*c,uint16_t r,uint16_t n,void(*cb)(void*,vb_event_t,const void*),void*ec){vb_xr872_port_t*p=c;if(!hook_ready(&p->hooks.aec)||!aec(p)->init)return VB_ERR_NOT_SUPPORTED;p->aec_event=cb;p->aec_event_ctx=ec;return aec(p)->init(p->hooks.aec.ctx,r,n,aec_event_bridge,p);}
static int xe_process(void*c,const vb_audio_frame_t*m,const vb_audio_frame_t*r,vb_audio_frame_t*o){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.aec)&&aec(p)->process?aec(p)->process(p->hooks.aec.ctx,m,r,o):VB_ERR_NOT_SUPPORTED;}
static int xe_param(void*c,vb_aec_param_t pmt,int v){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.aec)&&aec(p)->set_param?aec(p)->set_param(p->hooks.aec.ctx,pmt,v):VB_ERR_NOT_SUPPORTED;}
static void xe_deinit(void*c){vb_xr872_port_t*p=c;if(hook_ready(&p->hooks.aec)&&aec(p)->deinit)aec(p)->deinit(p->hooks.aec.ctx);}
static const vb_aec_ops_t g_xr_aec={xe_init,xe_process,xe_param,xe_deinit};

static const vb_pm_ops_t *pm(vb_xr872_port_t*p){return (const vb_pm_ops_t*)p->hooks.pm.ops;}
static int xp_info(void*c,vb_pm_info_t*o){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.pm)&&pm(p)->get_info?pm(p)->get_info(p->hooks.pm.ctx,o):VB_ERR_NOT_SUPPORTED;}
static int xp_enter(void*c,vb_pm_mode_t m,uint32_t w,uint32_t t,uint32_t*o){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.pm)&&pm(p)->enter?pm(p)->enter(p->hooks.pm.ctx,m,w,t,o):VB_ERR_NOT_SUPPORTED;}
static const vb_pm_ops_t g_xr_pm={xp_info,xp_enter};
static const vb_ota_ops_t *ota(vb_xr872_port_t*p){return (const vb_ota_ops_t*)p->hooks.ota.ops;}
static int xo_begin(void*c,uint32_t n){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.ota)&&ota(p)->begin?ota(p)->begin(p->hooks.ota.ctx,n):VB_ERR_NOT_SUPPORTED;}
static int xo_write(void*c,const uint8_t*d,uint16_t n){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.ota)&&ota(p)->write?ota(p)->write(p->hooks.ota.ctx,d,n):VB_ERR_NOT_SUPPORTED;}
static int xo_verify(void*c){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.ota)&&ota(p)->verify_and_switch?ota(p)->verify_and_switch(p->hooks.ota.ctx):VB_ERR_NOT_SUPPORTED;}
static int xo_confirm(void*c){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.ota)&&ota(p)->confirm?ota(p)->confirm(p->hooks.ota.ctx):VB_ERR_NOT_SUPPORTED;}
static int xo_rollback(void*c){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.ota)&&ota(p)->rollback?ota(p)->rollback(p->hooks.ota.ctx):VB_ERR_NOT_SUPPORTED;}
static int xo_abort(void*c){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.ota)&&ota(p)->abort?ota(p)->abort(p->hooks.ota.ctx):VB_ERR_NOT_SUPPORTED;}
static int xo_info(void*c,vb_ota_info_t*o){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.ota)&&ota(p)->get_info?ota(p)->get_info(p->hooks.ota.ctx,o):VB_ERR_NOT_SUPPORTED;}
static const vb_ota_ops_t g_xr_ota={xo_begin,xo_write,xo_verify,xo_confirm,xo_rollback,xo_abort,xo_info};

static const vb_cloud_ops_t *cloud(vb_xr872_port_t*p){return (const vb_cloud_ops_t*)p->hooks.cloud.ops;}
static int xc_connect(void*c,const vb_cloud_cfg_t*cfg,void(*cb)(void*,vb_event_t,const void*),void*ec){vb_xr872_port_t*p=c;if(!hook_ready(&p->hooks.cloud)||!cloud(p)->connect)return VB_ERR_NOT_SUPPORTED;p->cloud_event=cb;p->cloud_event_ctx=ec;return cloud(p)->connect(p->hooks.cloud.ctx,cfg,cloud_event_bridge,p);}
static int xc_send(void*c,const char*j,uint16_t n){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.cloud)&&cloud(p)->send?cloud(p)->send(p->hooks.cloud.ctx,j,n):VB_ERR_NOT_SUPPORTED;}
static int xc_ping(void*c){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.cloud)&&cloud(p)->ping?cloud(p)->ping(p->hooks.cloud.ctx):VB_ERR_NOT_SUPPORTED;}
static void xc_disconnect(void*c){vb_xr872_port_t*p=c;if(hook_ready(&p->hooks.cloud)&&cloud(p)->disconnect)cloud(p)->disconnect(p->hooks.cloud.ctx);}
static int xc_upload_audio(void*c,const vb_cloud_audio_meta_t*m,const vb_cloud_audio_source_t*s,vb_cloud_audio_done_cb cb,void*ec){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.cloud)&&cloud(p)->upload_audio?cloud(p)->upload_audio(p->hooks.cloud.ctx,m,s,cb,ec):VB_ERR_NOT_SUPPORTED;}
static int xc_cancel_audio(void*c){vb_xr872_port_t*p=c;return hook_ready(&p->hooks.cloud)&&cloud(p)->cancel_audio?cloud(p)->cancel_audio(p->hooks.cloud.ctx):VB_ERR_NOT_SUPPORTED;}
static const vb_cloud_ops_t g_xr_cloud={xc_connect,xc_send,xc_ping,xc_disconnect,xc_upload_audio,xc_cancel_audio};

int vb_xr872_port_init(vb_xr872_port_t *p, const vb_xr872_hooks_t *hooks)
{
    if (p == NULL || hooks == NULL || !hook_ready(&hooks->osal)) return VB_ERR_INVALID_ARG;
    p->hooks = *hooks;
    p->platform_ops.osal = &g_xr_osal;
    p->platform_ops.wifi = hook_ready(&p->hooks.wifi) ? &g_xr_wifi : NULL;
    p->platform_ops.net = hook_ready(&p->hooks.net) ? &g_xr_net : NULL;
    p->platform_ops.audio = hook_ready(&p->hooks.audio) ? &g_xr_audio : NULL;
    p->platform_ops.aec = hook_ready(&p->hooks.aec) ? &g_xr_aec : NULL;
    p->platform_ops.pm = hook_ready(&p->hooks.pm) ? &g_xr_pm : NULL;
    p->platform_ops.ota = hook_ready(&p->hooks.ota) ? &g_xr_ota : NULL;
    p->platform_ops.cloud = hook_ready(&p->hooks.cloud) ? &g_xr_cloud : NULL;
    return VB_OK;
}

int vb_xr872_platform_register(vb_xr872_port_t *p)
{
    if (p == NULL || p->platform_ops.osal == NULL) return VB_ERR_INVALID_ARG;
    return vb_platform_register(&p->platform_ops, p);
}
