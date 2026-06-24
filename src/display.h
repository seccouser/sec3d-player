#pragma once
// Display-Backend: SDL (Desktop) oder DRM/KMS (Rock 5B)
#include <stdbool.h>
#include <stdint.h>

#include "screen_map.h"

typedef struct Sec3dDrmMpvParams {
    int fd;
    int crtc_id;
    int connector_id;
    int render_fd;
} Sec3dDrmMpvParams;

typedef enum AppKey {
    APP_KEY_NONE = 0,
    APP_KEY_QUIT,
    APP_KEY_PAUSE,
    APP_KEY_SEEK_BACK,
    APP_KEY_SEEK_FWD,
    APP_KEY_RELOAD_SHADER,
    APP_KEY_F3,
    APP_KEY_F4,
    APP_KEY_F5,
    APP_KEY_F6,
    APP_KEY_F7,
    APP_KEY_F8,
    APP_KEY_VIEW_PREV,
    APP_KEY_VIEW_NEXT,
} AppKey;

typedef struct AppInputEvent {
    int type;       // 1=key, 2=mpv_wakeup, 0=none
    AppKey key;
    bool shift;
} AppInputEvent;

typedef struct Sec3dDisplay Sec3dDisplay;

typedef struct Sec3dDisplayOps {
    void (*destroy)(Sec3dDisplay *d);
    void (*get_size)(Sec3dDisplay *d, int *w, int *h);
    void *(*get_gl_proc)(Sec3dDisplay *d, const char *name);
    void (*swap)(Sec3dDisplay *d);
    void (*screen_mapping)(Sec3dDisplay *d, PhysicalScreenMapping *out);
    int  (*poll)(Sec3dDisplay *d, AppInputEvent *ev);
    void (*signal_wakeup)(Sec3dDisplay *d);
    int  (*wakeup_fd)(Sec3dDisplay *d);
} Sec3dDisplayOps;

struct Sec3dDisplay {
    const Sec3dDisplayOps *ops;
    void *priv;
};

Sec3dDisplay *display_drm_create(const char *device, int connector_index);
void display_destroy(Sec3dDisplay *d);
void display_get_size(Sec3dDisplay *d, int *w, int *h);
void *display_get_gl_proc(Sec3dDisplay *d, const char *name);
void display_swap(Sec3dDisplay *d);
void display_screen_mapping(Sec3dDisplay *d, PhysicalScreenMapping *out);
int  display_poll(Sec3dDisplay *d, AppInputEvent *ev, int timeout_ms);
void display_signal_wakeup(Sec3dDisplay *d);
int  display_wakeup_fd(Sec3dDisplay *d);
void display_wait(Sec3dDisplay *d, int timeout_ms);
void display_set_blocking_present(Sec3dDisplay *d, bool blocking);
void display_prepare_shutdown(Sec3dDisplay *d);

/* Notfall-VT/Konsole zurück (async-signal-safe genug für SIGINT/SIGTERM). */
void display_emergency_vt_restore(void);

void display_global_signal_wakeup(void);
void display_global_set(Sec3dDisplay *d);
bool display_get_drm_mpv_params(Sec3dDisplay *d, Sec3dDrmMpvParams *out);
bool display_get_drm_render_path(Sec3dDisplay *d, char *buf, size_t buf_size);
