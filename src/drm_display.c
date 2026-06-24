// DRM/KMS + GBM + EGL — direkte Ausgabe ohne X11/SDL-Fenster (Rock 5B)
#include "display.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <glob.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <linux/input.h>
#include <linux/dma-buf.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <linux/fb.h>

#include <xf86drm.h>
#include <xf86drmMode.h>
#include <gbm.h>
#include <drm_fourcc.h>

#ifndef DRM_MODE_PAGE_FLIP
#define DRM_MODE_PAGE_FLIP 0x02
#endif
#ifndef DRM_MODE_PAGE_FLIP_EVENT
#define DRM_MODE_PAGE_FLIP_EVENT 0x01
#endif
#ifndef DRM_MODE_FB_MODIFIERS
#define DRM_MODE_FB_MODIFIERS 0x10
#endif
#ifndef DRM_MODE_ATOMIC_ALLOW_MODESET
#define DRM_MODE_ATOMIC_ALLOW_MODESET 0x01
#endif
#ifndef DRM_MODE_ATOMIC_NONBLOCK
#define DRM_MODE_ATOMIC_NONBLOCK 0x08
#endif
#ifndef DRM_CLIENT_CAP_UNIVERSAL_PLANES
#define DRM_CLIENT_CAP_UNIVERSAL_PLANES 2
#endif
#ifndef DRM_CLIENT_CAP_ATOMIC
#define DRM_CLIENT_CAP_ATOMIC 3
#endif
#ifndef DRM_PLANE_TYPE_PRIMARY
#define DRM_PLANE_TYPE_PRIMARY 1
#endif
#ifndef DRM_MODE_OBJECT_CRTC
#define DRM_MODE_OBJECT_CRTC 0xcccccccc
#endif
#ifndef DRM_MODE_OBJECT_CONNECTOR
#define DRM_MODE_OBJECT_CONNECTOR 0xccccccce
#endif
#ifndef DRM_MODE_OBJECT_PLANE
#define DRM_MODE_OBJECT_PLANE 0xeeeeeeee
#endif

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#ifndef EGL_PLATFORM_GBM_MESA
#define EGL_PLATFORM_GBM_MESA 0x31D7
#endif
#ifndef EGL_PLATFORM_GBM_KHR
#define EGL_PLATFORM_GBM_KHR 0x31D7
#endif
#ifndef GBM_BO_USE_LINEAR
#define GBM_BO_USE_LINEAR (1 << 5)
#endif

typedef struct DrmFb {
    int fd;
    uint32_t fb_id;
    uint32_t handle;
    bool imported;
} DrmFb;

typedef struct DrmObject {
    uint32_t id;
    uint32_t type;
    drmModeObjectProperties *props;
    drmModePropertyRes **props_info;
} DrmObject;

#define EVDEV_MAX 8

typedef struct DrmPriv {
    int fd;
    int render_fd;
    int tty_fd;
    int vt_num;
    drmModeRes *res;
    drmModeConnector *conn;
    drmModeCrtc *saved_crtc;
    uint32_t crtc_id;
    uint32_t conn_id;
    uint32_t plane_id;
    drmModeModeInfo mode;
    uint32_t mode_blob;

    DrmObject crtc_obj;
    DrmObject conn_obj;
    DrmObject plane_obj;
    bool atomic_ok;

    struct gbm_device *gbm;
    struct gbm_surface *surface;
    uint32_t gbm_format;

    EGLDisplay egl_dpy;
    EGLContext egl_ctx;
    EGLSurface egl_surf;

    int width;
    int height;

    struct gbm_bo *current_bo;
    bool first_present;
    bool blocking_present;  /* 2D: blocking atomic; 3D: nonblock + VBlank */
    uint32_t crtc_pipe;
    bool console_hidden;
    uint64_t plane_zpos;

    int wakeup_pipe[2];
    int evdev_fds[EVDEV_MAX];
    int evdev_count;
    bool tty_raw;
    struct termios tty_saved;
} DrmPriv;

static Sec3dDisplay *g_active_display;

static uint32_t find_crtc_index(drmModeRes *res, uint32_t crtc_id);

static const char *egl_err_str(void)
{
    switch (eglGetError()) {
    case EGL_SUCCESS:             return "EGL_SUCCESS";
    case EGL_NOT_INITIALIZED:     return "EGL_NOT_INITIALIZED";
    case EGL_BAD_ACCESS:          return "EGL_BAD_ACCESS";
    case EGL_BAD_ALLOC:           return "EGL_BAD_ALLOC";
    case EGL_BAD_ATTRIBUTE:       return "EGL_BAD_ATTRIBUTE";
    case EGL_BAD_CONFIG:          return "EGL_BAD_CONFIG";
    case EGL_BAD_CONTEXT:         return "EGL_BAD_CONTEXT";
    case EGL_BAD_CURRENT_SURFACE: return "EGL_BAD_CURRENT_SURFACE";
    case EGL_BAD_DISPLAY:         return "EGL_BAD_DISPLAY";
    case EGL_BAD_MATCH:           return "EGL_BAD_MATCH";
    case EGL_BAD_NATIVE_PIXMAP:   return "EGL_BAD_NATIVE_PIXMAP";
    case EGL_BAD_NATIVE_WINDOW:   return "EGL_BAD_NATIVE_WINDOW";
    case EGL_BAD_PARAMETER:       return "EGL_BAD_PARAMETER";
    case EGL_BAD_SURFACE:         return "EGL_BAD_SURFACE";
    default:                      return "EGL_UNKNOWN";
    }
}

static bool egl_has_ext(const char *exts, const char *want)
{
    if (!exts || !want) return false;
    size_t len = strlen(want);
    for (const char *p = exts; *p; p++) {
        if (strncmp(p, want, len) == 0 && (p[len] == '\0' || p[len] == ' '))
            return true;
    }
    return false;
}

static EGLDisplay egl_get_gbm_display(struct gbm_device *gbm)
{
    const char *exts = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);

    if (egl_has_ext(exts, "EGL_MESA_platform_gbm")) {
        PFNEGLGETPLATFORMDISPLAYEXTPROC fn =
            (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
        if (fn) {
            EGLDisplay dpy = fn(EGL_PLATFORM_GBM_MESA, gbm, NULL);
            if (dpy != EGL_NO_DISPLAY) return dpy;
        }
        PFNEGLGETPLATFORMDISPLAYPROC fn15 =
            (PFNEGLGETPLATFORMDISPLAYPROC)eglGetProcAddress("eglGetPlatformDisplay");
        if (fn15) {
            EGLDisplay dpy = fn15(EGL_PLATFORM_GBM_MESA, gbm, NULL);
            if (dpy != EGL_NO_DISPLAY) return dpy;
        }
    }
    if (egl_has_ext(exts, "EGL_KHR_platform_gbm")) {
        PFNEGLGETPLATFORMDISPLAYEXTPROC fn =
            (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
        if (fn) {
            EGLDisplay dpy = fn(EGL_PLATFORM_GBM_KHR, gbm, NULL);
            if (dpy != EGL_NO_DISPLAY) return dpy;
        }
    }
    return eglGetDisplay((EGLNativeDisplayType)gbm);
}

static bool egl_pick_config(EGLDisplay dpy, uint32_t gbm_fmt, EGLConfig *out)
{
    const EGLint att[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
        EGL_NONE
    };
    EGLConfig cfgs[64];
    EGLint n = 0;
    if (!eglChooseConfig(dpy, att, cfgs, 64, &n) || n < 1)
        return false;

    const uint32_t want[] = {
        gbm_fmt,
        gbm_fmt == GBM_FORMAT_XRGB8888 ? GBM_FORMAT_ARGB8888 : GBM_FORMAT_XRGB8888,
        0
    };

    for (int w = 0; want[w]; w++) {
        for (EGLint i = 0; i < n; i++) {
            EGLint vid = 0;
            if (!eglGetConfigAttrib(dpy, cfgs[i], EGL_NATIVE_VISUAL_ID, &vid))
                continue;
            if ((uint32_t)vid == want[w]) {
                *out = cfgs[i];
                return true;
            }
        }
    }
    *out = cfgs[0];
    return true;
}

static EGLSurface egl_create_gbm_surface(EGLDisplay dpy, EGLConfig cfg,
                                         struct gbm_surface *surf)
{
    PFNEGLCREATEPLATFORMWINDOWSURFACEEXTPROC fn =
        (PFNEGLCREATEPLATFORMWINDOWSURFACEEXTPROC)
        eglGetProcAddress("eglCreatePlatformWindowSurfaceEXT");
    if (fn) {
        EGLSurface s = fn(dpy, cfg, surf, NULL);
        if (s != EGL_NO_SURFACE) return s;
    }
    PFNEGLCREATEPLATFORMWINDOWSURFACEPROC fn15 =
        (PFNEGLCREATEPLATFORMWINDOWSURFACEPROC)
        eglGetProcAddress("eglCreatePlatformWindowSurface");
    if (fn15) {
        EGLSurface s = fn15(dpy, cfg, surf, NULL);
        if (s != EGL_NO_SURFACE) return s;
    }
    return eglCreateWindowSurface(dpy, cfg, (EGLNativeWindowType)surf, NULL);
}

static void page_flip_handler(int fd, unsigned int frame, unsigned int sec,
                              unsigned int usec, void *data)
{
    (void)fd; (void)frame; (void)sec; (void)usec; (void)data;
}

static void fb_destroy_callback(struct gbm_bo *bo, void *data)
{
    DrmFb *fb = data;
    (void)bo;
    if (fb) {
        if (fb->fb_id)
            drmModeRmFB(fb->fd, fb->fb_id);
        if (fb->imported && fb->handle)
            drmCloseBufferHandle(fb->fd, fb->handle);
        free(fb);
    }
}

static int open_gpu_render_fd(int display_fd)
{
    const char *paths[] = {
        "/dev/dri/renderD130",  /* panthor / Mali auf RK3588 */
        "/dev/dri/renderD129",
        "/dev/dri/renderD128",
        NULL
    };

    for (int i = 0; paths[i]; i++) {
        int fd = open(paths[i], O_RDWR | O_CLOEXEC);
        if (fd < 0)
            continue;

        drmVersion *ver = drmGetVersion(fd);
        if (!ver) {
            close(fd);
            continue;
        }

        bool gpu = (strcmp(ver->name, "panthor") == 0 ||
                    strcmp(ver->name, "panfrost") == 0 ||
                    (ver->desc && (strstr(ver->desc, "Mali") != NULL)));
        drmFreeVersion(ver);

        if (gpu) {
            fprintf(stderr, "[drm] GPU-Rendernode: %s\n", paths[i]);
            return fd;
        }
        close(fd);
    }

    char *rn = drmGetRenderDeviceNameFromFd(display_fd);
    if (rn) {
        int fd = open(rn, O_RDWR | O_CLOEXEC);
        if (fd >= 0) {
            fprintf(stderr, "[drm] Rendernode (Fallback): %s\n", rn);
            free(rn);
            return fd;
        }
        free(rn);
    }

    fprintf(stderr, "[drm] Warnung: kein GPU-Rendernode – GBM auf Display-FD\n");
    return -1;
}

static void dma_buf_sync_end(int fd)
{
    if (fd < 0) return;
    struct dma_buf_sync sync = {
        .flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_RW,
    };
    if (ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync) != 0)
        fprintf(stderr, "[drm] DMA_BUF_SYNC_END: %s\n", strerror(errno));
}

static void drm_obj_free(DrmObject *obj)
{
    if (!obj) return;
    if (obj->props) {
        for (int i = 0; i < obj->props->count_props; i++) {
            if (obj->props_info && obj->props_info[i])
                drmModeFreeProperty(obj->props_info[i]);
        }
        free(obj->props_info);
        drmModeFreeObjectProperties(obj->props);
    }
    memset(obj, 0, sizeof(*obj));
}

static bool drm_obj_create(int fd, DrmObject *obj, uint32_t id, uint32_t type)
{
    memset(obj, 0, sizeof(*obj));
    obj->id = id;
    obj->type = type;
    obj->props = drmModeObjectGetProperties(fd, id, type);
    if (!obj->props) return false;

    obj->props_info = calloc(obj->props->count_props, sizeof(*obj->props_info));
    if (!obj->props_info) {
        drm_obj_free(obj);
        return false;
    }
    for (int i = 0; i < obj->props->count_props; i++)
        obj->props_info[i] = drmModeGetProperty(fd, obj->props->props[i]);
    return true;
}

static int drm_obj_set_prop(drmModeAtomicReq *req, DrmObject *obj,
                            const char *name, uint64_t value)
{
    if (!obj || !obj->props || !obj->props_info) return -EINVAL;
    for (int i = 0; i < obj->props->count_props; i++) {
        if (!obj->props_info[i]) continue;
        if (strcasecmp(name, obj->props_info[i]->name) == 0) {
            if (obj->props_info[i]->flags & DRM_MODE_PROP_IMMUTABLE)
                return -EINVAL;
            return drmModeAtomicAddProperty(req, obj->id,
                                            obj->props_info[i]->prop_id, value);
        }
    }
    return -EINVAL;
}

static bool drm_atomic_init(DrmPriv *p)
{
    if (drmSetClientCap(p->fd, DRM_CLIENT_CAP_ATOMIC, 1) != 0) {
        fprintf(stderr, "[drm] Kein Atomic-KMS – Fallback Legacy SetCrtc\n");
        return false;
    }
    if (!p->plane_id) {
        fprintf(stderr, "[drm] Keine Primary-Plane – Atomic deaktiviert\n");
        return false;
    }

    if (!drm_obj_create(p->fd, &p->crtc_obj, p->crtc_id, DRM_MODE_OBJECT_CRTC)) {
        fprintf(stderr, "[drm] CRTC-Properties fehlgeschlagen\n");
        return false;
    }
    if (!drm_obj_create(p->fd, &p->conn_obj, p->conn_id, DRM_MODE_OBJECT_CONNECTOR)) {
        fprintf(stderr, "[drm] Connector-Properties fehlgeschlagen\n");
        return false;
    }
    if (!drm_obj_create(p->fd, &p->plane_obj, p->plane_id, DRM_MODE_OBJECT_PLANE)) {
        fprintf(stderr, "[drm] Plane-Properties fehlgeschlagen\n");
        return false;
    }

    if (drmModeCreatePropertyBlob(p->fd, &p->mode, sizeof(p->mode),
                                  &p->mode_blob) != 0) {
        fprintf(stderr, "[drm] MODE-Blob fehlgeschlagen\n");
        return false;
    }

    fprintf(stderr, "[drm] Atomic-KMS aktiv (Plane %u, ZPOS max=%llu)\n",
            p->plane_id, (unsigned long long)p->plane_zpos);
    p->atomic_ok = true;
    return true;
}

static uint64_t drm_plane_max_zpos(DrmPriv *p)
{
    uint64_t max_z = 0;
    drmModePlaneRes *pres = drmModeGetPlaneResources(p->fd);
    if (!pres) return 7;

    uint32_t crtc_idx = find_crtc_index(p->res, p->crtc_id);
    for (uint32_t i = 0; i < pres->count_planes; i++) {
        drmModePlane *pl = drmModeGetPlane(p->fd, pres->planes[i]);
        if (!pl) continue;
        if (!(pl->possible_crtcs & (1 << crtc_idx))) {
            drmModeFreePlane(pl);
            continue;
        }

        drmModeObjectProperties *props =
            drmModeObjectGetProperties(p->fd, pl->plane_id, DRM_MODE_OBJECT_PLANE);
        if (props) {
            for (uint32_t k = 0; k < props->count_props; k++) {
                drmModePropertyRes *pr = drmModeGetProperty(p->fd, props->props[k]);
                if (pr && strcasecmp(pr->name, "ZPOS") == 0) {
                    for (int v = 0; v < pr->count_values; v++) {
                        uint64_t z = (uint64_t)pr->values[v];
                        if (z > max_z) max_z = z;
                    }
                }
                drmModeFreeProperty(pr);
            }
            drmModeFreeObjectProperties(props);
        }
        drmModeFreePlane(pl);
    }
    drmModeFreePlaneResources(pres);
    return max_z > 0 ? max_z : 7;
}

static void drm_atomic_fini(DrmPriv *p)
{
    if (p->mode_blob)
        drmModeDestroyPropertyBlob(p->fd, p->mode_blob);
    drm_obj_free(&p->plane_obj);
    drm_obj_free(&p->conn_obj);
    drm_obj_free(&p->crtc_obj);
    p->atomic_ok = false;
    p->mode_blob = 0;
}

static bool drm_atomic_set_plane_props(drmModeAtomicReq *req, DrmPriv *p, uint32_t fb)
{
    if (!p->plane_id) return false;
    if (drm_obj_set_prop(req, &p->conn_obj, "CRTC_ID", p->crtc_id) < 0) return false;
    if (drm_obj_set_prop(req, &p->crtc_obj, "ACTIVE", 1) < 0) return false;
    if (drm_obj_set_prop(req, &p->crtc_obj, "MODE_ID", p->mode_blob) < 0) return false;
    if (drm_obj_set_prop(req, &p->plane_obj, "FB_ID", fb) < 0) return false;
    if (drm_obj_set_prop(req, &p->plane_obj, "CRTC_ID", p->crtc_id) < 0) return false;
    if (drm_obj_set_prop(req, &p->plane_obj, "SRC_X", 0) < 0) return false;
    if (drm_obj_set_prop(req, &p->plane_obj, "SRC_Y", 0) < 0) return false;
    if (drm_obj_set_prop(req, &p->plane_obj, "SRC_W", (uint64_t)p->width << 16) < 0)
        return false;
    if (drm_obj_set_prop(req, &p->plane_obj, "SRC_H", (uint64_t)p->height << 16) < 0)
        return false;
    if (drm_obj_set_prop(req, &p->plane_obj, "CRTC_X", 0) < 0) return false;
    if (drm_obj_set_prop(req, &p->plane_obj, "CRTC_Y", 0) < 0) return false;
    if (drm_obj_set_prop(req, &p->plane_obj, "CRTC_W", p->mode.hdisplay) < 0) return false;
    if (drm_obj_set_prop(req, &p->plane_obj, "CRTC_H", p->mode.vdisplay) < 0) return false;
    drm_obj_set_prop(req, &p->plane_obj, "ZPOS", p->plane_zpos);
    drm_obj_set_prop(req, &p->plane_obj, "alpha", 65535);
    return true;
}

static void drm_wait_vblank(DrmPriv *p)
{
    if (p->fd < 0)
        return;

    drmVBlank vbl = {0};
    vbl.request.type = DRM_VBLANK_RELATIVE | DRM_VBLANK_NEXTONMISS |
                       (p->crtc_pipe << DRM_VBLANK_HIGH_CRTC_SHIFT);
    vbl.request.sequence = 1;

    while (drmWaitVBlank(p->fd, &vbl) != 0 && errno == EINTR)
        ;
}

static int drm_flip_fb(DrmPriv *p, uint32_t fb, bool blocking)
{
    if (p->atomic_ok && p->plane_id) {
        drmModeAtomicReq *req = drmModeAtomicAlloc();
        if (!req)
            return -ENOMEM;

        int ret = -EINVAL;
        if (drm_obj_set_prop(req, &p->plane_obj, "FB_ID", fb) >= 0 &&
            drm_obj_set_prop(req, &p->plane_obj, "CRTC_ID", p->crtc_id) >= 0) {
            drm_obj_set_prop(req, &p->plane_obj, "ZPOS", p->plane_zpos);
            drm_obj_set_prop(req, &p->plane_obj, "alpha", 65535);
            unsigned int flags = blocking ? 0 : DRM_MODE_ATOMIC_NONBLOCK;
            ret = drmModeAtomicCommit(p->fd, req, flags, NULL);
        }
        drmModeAtomicFree(req);
        if (ret == 0)
            return 0;
        if (errno == EBUSY)
            return -EBUSY;
        fprintf(stderr, "[drm] AtomicFlip: %s\n", strerror(errno));
        return -1;
    }

    int ret = drmModePageFlip(p->fd, p->crtc_id, fb, 0, NULL);
    if (ret == 0)
        return 0;
    if (errno == EBUSY)
        return -EBUSY;
    fprintf(stderr, "[drm] PageFlip: %s\n", strerror(errno));
    return -1;
}

static int drm_atomic_flip(DrmPriv *p, uint32_t fb)
{
    return drm_flip_fb(p, fb, p->blocking_present);
}

static int drm_atomic_present(DrmPriv *p, uint32_t fb, bool modeset)
{
    if (modeset) {
        drmModeAtomicReq *req = drmModeAtomicAlloc();
        if (!req) return -ENOMEM;

        int ret = -EINVAL;
        if (drm_atomic_set_plane_props(req, p, fb)) {
            ret = drmModeAtomicCommit(p->fd, req, DRM_MODE_ATOMIC_ALLOW_MODESET, NULL);
            if (ret)
                fprintf(stderr, "[drm] AtomicCommit(modeset): %s\n", strerror(errno));
        }
        drmModeAtomicFree(req);
        return ret;
    }

    return drm_atomic_flip(p, fb);
}

static int drm_legacy_present(DrmPriv *p, uint32_t fb, bool modeset)
{
    if (modeset) {
        int ret = drmModeSetCrtc(p->fd, p->crtc_id, fb, 0, 0,
                                 &p->conn_id, 1, &p->mode);
        if (ret)
            fprintf(stderr, "[drm] drmModeSetCrtc: %s\n", strerror(errno));
        return ret;
    }

    int ret = drmModePageFlip(p->fd, p->crtc_id, fb, 0, NULL);
    if (ret == 0)
        return 0;
    ret = drmModeSetCrtc(p->fd, p->crtc_id, fb, 0, 0,
                         &p->conn_id, 1, &p->mode);
    if (ret)
        fprintf(stderr, "[drm] PageFlip+SetCrtc: %s\n", strerror(errno));
    return ret;
}

static uint32_t find_crtc_index(drmModeRes *res, uint32_t crtc_id)
{
    for (int i = 0; i < res->count_crtcs; i++) {
        if (res->crtcs[i] == crtc_id)
            return (uint32_t)i;
    }
    return 0;
}

static void probe_gbm_format(DrmPriv *p)
{
    if (!p->plane_id) return;

    drmModePlane *pl = drmModeGetPlane(p->fd, p->plane_id);
    if (!pl) return;

    bool have_argb = false, have_xrgb = false;
    for (uint32_t i = 0; i < pl->count_formats; i++) {
        if (pl->formats[i] == GBM_FORMAT_ARGB8888) have_argb = true;
        if (pl->formats[i] == GBM_FORMAT_XRGB8888) have_xrgb = true;
    }
    drmModeFreePlane(pl);

    if (have_argb) {
        p->gbm_format = GBM_FORMAT_ARGB8888;
        fprintf(stderr, "[drm] GBM-Format: ARGB8888 (Plane-kompatibel)\n");
    } else if (have_xrgb) {
        p->gbm_format = GBM_FORMAT_XRGB8888;
        fprintf(stderr, "[drm] GBM-Format: XRGB8888\n");
    }
}

static uint32_t find_primary_plane(int fd, drmModeRes *res, uint32_t crtc_id,
                                   uint32_t format)
{
    drmModePlaneRes *pres = drmModeGetPlaneResources(fd);
    if (!pres) return 0;

    uint32_t crtc_idx = find_crtc_index(res, crtc_id);
    uint32_t primary_id = 0;
    uint32_t fallback = 0;

    for (uint32_t i = 0; i < pres->count_planes; i++) {
        drmModePlane *pl = drmModeGetPlane(fd, pres->planes[i]);
        if (!pl) continue;
        if (!(pl->possible_crtcs & (1 << crtc_idx))) {
            drmModeFreePlane(pl);
            continue;
        }

        drmModeObjectProperties *props =
            drmModeObjectGetProperties(fd, pl->plane_id, DRM_MODE_OBJECT_PLANE);
        uint64_t plane_type = DRM_PLANE_TYPE_PRIMARY;
        if (props) {
            for (uint32_t k = 0; k < props->count_props; k++) {
                drmModePropertyRes *pr = drmModeGetProperty(fd, props->props[k]);
                if (pr && strcasecmp(pr->name, "type") == 0)
                    plane_type = props->prop_values[k];
                drmModeFreeProperty(pr);
            }
            drmModeFreeObjectProperties(props);
        }

        bool fmt_ok = false;
        for (uint32_t j = 0; j < pl->count_formats; j++) {
            if (pl->formats[j] == format) {
                fmt_ok = true;
                break;
            }
        }

        uint32_t pid = pl->plane_id;
        drmModeFreePlane(pl);

        if (plane_type == DRM_PLANE_TYPE_PRIMARY && fmt_ok) {
            drmModeFreePlaneResources(pres);
            return pid;
        }
        if (fmt_ok && !primary_id)
            primary_id = pid;
        if (!fallback)
            fallback = pid;
    }
    drmModeFreePlaneResources(pres);
    return primary_id ? primary_id : fallback;
}

static int drm_present_fb(DrmPriv *p, uint32_t fb, bool modeset)
{
    if (p->atomic_ok && p->plane_id)
        return drm_atomic_present(p, fb, modeset);
    return drm_legacy_present(p, fb, modeset);
}

static uint32_t fb_from_bo(DrmPriv *p, struct gbm_bo *bo)
{
    DrmFb *fb = gbm_bo_get_user_data(bo);
    if (fb) return fb->fb_id;

    fb = calloc(1, sizeof(*fb));
    if (!fb) return 0;
    fb->fd = p->fd;

    uint32_t w = gbm_bo_get_width(bo);
    uint32_t h = gbm_bo_get_height(bo);
    uint32_t stride = gbm_bo_get_stride(bo);
    uint32_t handles[4] = { 0, 0, 0, 0 };
    uint32_t strides[4] = { 0, 0, 0, 0 };
    uint32_t offsets[4] = { 0, 0, 0, 0 };
    uint64_t modifiers[4] = { 0, 0, 0, 0 };
    int gbm_fd = gbm_device_get_fd(p->gbm);
    int ret = -1;

    if (gbm_fd != p->fd) {
        int prime_fd = gbm_bo_get_fd(bo);
        if (prime_fd < 0) {
            fprintf(stderr, "[drm] gbm_bo_get_fd: %s\n", strerror(errno));
            free(fb);
            return 0;
        }
        if (drmPrimeFDToHandle(p->fd, prime_fd, &handles[0]) != 0) {
            fprintf(stderr, "[drm] drmPrimeFDToHandle: %s\n", strerror(errno));
            close(prime_fd);
            free(fb);
            return 0;
        }
        close(prime_fd);
        fb->imported = true;
        fb->handle = handles[0];
        strides[0] = stride;
        ret = drmModeAddFB2(p->fd, w, h, p->gbm_format,
                            handles, strides, offsets, &fb->fb_id, 0);
        if (ret)
            ret = drmModeAddFB(p->fd, w, h, 24, 32, stride, handles[0], &fb->fb_id);
    } else {
        uint64_t modifier = gbm_bo_get_modifier(bo);
        const int num_planes = gbm_bo_get_plane_count(bo);
        if (num_planes > 0) {
            for (int i = 0; i < num_planes && i < 4; i++) {
                handles[i] = gbm_bo_get_handle_for_plane(bo, i).u32;
                strides[i] = gbm_bo_get_stride_for_plane(bo, i);
                offsets[i] = gbm_bo_get_offset(bo, i);
                modifiers[i] = modifier;
            }
        } else {
            handles[0] = gbm_bo_get_handle(bo).u32;
            strides[0] = stride;
            modifiers[0] = modifier;
        }
        fb->handle = handles[0];

        uint32_t flags = 0;
        (void)modifier;
        ret = drmModeAddFB2WithModifiers(p->fd, w, h, p->gbm_format,
                                         handles, strides, offsets, modifiers,
                                         &fb->fb_id, flags);
        if (ret) {
            ret = drmModeAddFB2(p->fd, w, h, p->gbm_format,
                                handles, strides, offsets, &fb->fb_id, 0);
        }
        if (ret) {
            ret = drmModeAddFB(p->fd, w, h, 24, 32, strides[0], handles[0],
                               &fb->fb_id);
        }
    }

    if (ret) {
        fprintf(stderr, "[drm] AddFB fehlgeschlagen: %s\n", strerror(errno));
        if (fb->imported && fb->handle)
            drmCloseBufferHandle(p->fd, fb->handle);
        free(fb);
        return 0;
    }

    gbm_bo_set_user_data(bo, fb, fb_destroy_callback);
    return fb->fb_id;
}

static bool drm_vtcon_is_framebuffer(const char *name)
{
    /* Nur echtes DRM-fbdev, nicht „(S) dummy device“ */
    return name && strstr(name, "frame buffer") != NULL;
}

static void drm_fbdev_blank(bool blank)
{
    const char *paths[] = { "/dev/fb0", "/dev/fb1", NULL };
    int mode = blank ? FB_BLANK_POWERDOWN : FB_BLANK_UNBLANK;

    for (int i = 0; paths[i]; i++) {
        int fd = open(paths[i], O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        if (ioctl(fd, FBIOBLANK, mode) == 0)
            fprintf(stderr, "[drm] FBIOBLANK %s (%s)\n",
                    blank ? "aus" : "an", paths[i]);
        close(fd);
    }
}

static void drm_fbcon_set_bind(bool bind)
{
    const char *val = bind ? "1" : "0";
    for (int i = 0; i < 16; i++) {
        char name_path[64], bind_path[64], name[64];
        snprintf(name_path, sizeof(name_path), "/sys/class/vtconsole/vtcon%d/name", i);
        FILE *f = fopen(name_path, "r");
        if (!f)
            continue;
        if (!fgets(name, sizeof(name), f)) {
            fclose(f);
            continue;
        }
        fclose(f);
        if (!drm_vtcon_is_framebuffer(name))
            continue;
        snprintf(bind_path, sizeof(bind_path), "/sys/class/vtconsole/vtcon%d/bind", i);
        int fd = open(bind_path, O_WRONLY);
        if (fd < 0) {
            fprintf(stderr, "[drm] fbcon vtcon%d %s: open %s\n",
                    i, bind ? "bind" : "unbind", strerror(errno));
            continue;
        }
        if (write(fd, val, 1) == 1)
            fprintf(stderr, "[drm] fbcon vtcon%d %s (%s)\n", i, bind ? "bind" : "unbind", name);
        else
            fprintf(stderr, "[drm] fbcon vtcon%d %s fehlgeschlagen: %s\n",
                    i, bind ? "bind" : "unbind", strerror(errno));
        close(fd);
    }
}

static void drm_clear_vt(int fd)
{
    static const char seq[] = "\033[2J\033[3J\033[H\033[?25l";
    (void)write(fd, seq, sizeof(seq) - 1);
}

static int drm_resolve_vt_number(void)
{
    const char *env = getenv("SEC3D_VT");
    if (env && env[0]) {
        int v = atoi(env);
        if (v >= 1 && v <= 63) {
            fprintf(stderr, "[drm] VT aus SEC3D_VT=%d\n", v);
            return v;
        }
    }

    int fd0 = open("/dev/tty0", O_RDWR | O_CLOEXEC);
    if (fd0 >= 0) {
        struct vt_stat st;
        if (ioctl(fd0, VT_GETSTATE, &st) == 0 && st.v_active >= 1) {
            close(fd0);
            fprintf(stderr, "[drm] Aktive VT laut VT_GETSTATE: %d\n", (int)st.v_active);
            return (int)st.v_active;
        }
        close(fd0);
    }

    if (isatty(STDIN_FILENO)) {
        const char *tty = ttyname(STDIN_FILENO);
        if (tty && strncmp(tty, "/dev/tty", 8) == 0 && tty[8] >= '0') {
            int v = atoi(tty + 8);
            if (v >= 1 && v <= 63) {
                fprintf(stderr, "[drm] VT aus stdin: %s\n", tty);
                return v;
            }
        }
    }

    fprintf(stderr, "[drm] VT-Fallback: 1 (SEC3D_VT=N setzen wenn falsch)\n");
    return 1;
}

static int drm_open_vt_fd(int vt_num)
{
    char path[32];
    int fd;

    if (isatty(STDIN_FILENO)) {
        const char *tty = ttyname(STDIN_FILENO);
        if (tty && strncmp(tty, "/dev/tty", 8) == 0 && tty[8] >= '0') {
            int fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
            if (fd >= 0) {
                fprintf(stderr, "[drm] VT-Gerät: /dev/tty (%s)\n", tty);
                return fd;
            }
        }
    }

    snprintf(path, sizeof(path), "/dev/tty%d", vt_num);
    fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd >= 0) {
        fprintf(stderr, "[drm] VT-Gerät: %s\n", path);
        return fd;
    }
    fprintf(stderr, "[drm] Warnung: %s nicht öffnbar (%s)\n", path, strerror(errno));

    fd = open("/dev/tty0", O_RDWR | O_CLOEXEC);
    if (fd >= 0)
        fprintf(stderr, "[drm] VT-Gerät: /dev/tty0 (Fallback)\n");
    return fd;
}

static void drm_hide_console(DrmPriv *p)
{
    if (p->console_hidden) {
        drm_fbcon_set_bind(false);
        drm_fbdev_blank(true);
        return;
    }

    if (p->tty_fd >= 0) {
        drm_clear_vt(p->tty_fd);
        if (ioctl(p->tty_fd, KDSETMODE, KD_GRAPHICS) < 0)
            fprintf(stderr, "[drm] KD_GRAPHICS fehlgeschlagen (%s)\n", strerror(errno));
        else {
            int mode = KD_TEXT;
            if (ioctl(p->tty_fd, KDGETMODE, &mode) == 0)
                fprintf(stderr, "[drm] KD_GRAPHICS aktiv (VT %d, mode=%d)\n",
                        p->vt_num, mode);
        }
    }
    drm_fbcon_set_bind(false);
    drm_fbdev_blank(true);
    p->console_hidden = true;
}

static void drm_show_console(DrmPriv *p)
{
    drm_fbdev_blank(false);
    drm_fbcon_set_bind(true);
    if (p->tty_fd < 0) return;
    if (ioctl(p->tty_fd, KDSETMODE, KD_TEXT) < 0)
        fprintf(stderr, "[drm] Warnung: KD_TEXT fehlgeschlagen (%s)\n", strerror(errno));
    static const char show_curs[] = "\033[?25h";
    (void)write(p->tty_fd, show_curs, sizeof(show_curs) - 1);
}

static void drm_enter_graphics(DrmPriv *p)
{
    if (getenv("SEC3D_NO_VT")) {
        fprintf(stderr, "[drm] SEC3D_NO_VT=1 — kein KD_GRAPHICS/fbcon-Unbind\n");
        return;
    }

    p->vt_num = drm_resolve_vt_number();
    p->tty_fd = drm_open_vt_fd(p->vt_num);
    if (p->tty_fd < 0) {
        fprintf(stderr, "[drm] Warnung: kein VT-Gerät (%s)\n", strerror(errno));
        return;
    }

    const char *force = getenv("SEC3D_VT");
    if (force && force[0] && ioctl(p->tty_fd, VT_ACTIVATE, (unsigned long)p->vt_num) == 0)
        usleep(200000);

    {
        int fd0 = open("/dev/tty0", O_RDWR | O_CLOEXEC);
        if (fd0 >= 0) {
            if (ioctl(fd0, VT_ACTIVATE, (unsigned long)p->vt_num) == 0)
                fprintf(stderr, "[drm] VT %d in den Vordergrund\n", p->vt_num);
            close(fd0);
        }
    }

    if (tcgetattr(p->tty_fd, &p->tty_saved) == 0) {
        struct termios raw = p->tty_saved;
        cfmakeraw(&raw);
        raw.c_lflag &= ~(ICANON | ECHO | ISIG);
        raw.c_cc[VMIN]  = 0;
        raw.c_cc[VTIME] = 0;
        if (tcsetattr(p->tty_fd, TCSANOW, &raw) == 0) {
            p->tty_raw = true;
            fprintf(stderr, "[drm] /dev/tty%d raw — Tastatur lokal (VT3)\n", p->vt_num);
        }
    }
    (void)ioctl(p->tty_fd, TIOCSCTTY, 0);
    (void)tcsetpgrp(p->tty_fd, getpgrp());

    drm_hide_console(p);
}

static void drm_leave_graphics(DrmPriv *p)
{
    if (p->tty_fd < 0) return;
    if (p->tty_raw) {
        tcsetattr(p->tty_fd, TCSANOW, &p->tty_saved);
        p->tty_raw = false;
    }
    drm_show_console(p);
    close(p->tty_fd);
    p->tty_fd = -1;
    p->console_hidden = false;
    fprintf(stderr, "[drm] VT Grafikmodus beendet (KD_TEXT, VT %d)\n", p->vt_num);
}

/* VT/Konsole zurück — auch bei SIGINT/SIGTERM wenn kein sauberes drm_destroy läuft. */
void display_emergency_vt_restore(void)
{
    static const char show_curs[] = "\033[?25h";

    for (int vt = 1; vt <= 7; vt++) {
        char path[24];
        snprintf(path, sizeof(path), "/dev/tty%d", vt);
        int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
        if (fd < 0) continue;
        ioctl(fd, KDSETMODE, KD_TEXT);
        (void)write(fd, show_curs, sizeof(show_curs) - 1);
        close(fd);
    }

    int t0 = open("/dev/tty0", O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (t0 >= 0) {
        ioctl(t0, VT_ACTIVATE, 1);
        usleep(100000);
        ioctl(t0, KDSETMODE, KD_TEXT);
        close(t0);
    }

    drm_fbdev_blank(false);
    drm_fbcon_set_bind(true);
}

static AppKey map_linux_key(int code, bool shift)
{
    (void)shift;
    switch (code) {
    case KEY_Q:         return APP_KEY_QUIT;
    case KEY_ESC:       return APP_KEY_QUIT;
    case KEY_SPACE:     return APP_KEY_PAUSE;
    case KEY_LEFT:      return APP_KEY_SEEK_BACK;
    case KEY_RIGHT:     return APP_KEY_SEEK_FWD;
    case KEY_R:         return APP_KEY_RELOAD_SHADER;
    case KEY_F3:        return APP_KEY_F3;
    case KEY_F4:        return APP_KEY_F4;
    case KEY_F5:        return APP_KEY_F5;
    case KEY_F6:        return APP_KEY_F6;
    case KEY_F7:        return APP_KEY_F7;
    case KEY_F8:        return APP_KEY_F8;
    case KEY_LEFTBRACE: return APP_KEY_VIEW_PREV;
    case KEY_RIGHTBRACE:return APP_KEY_VIEW_NEXT;
    default:            return APP_KEY_NONE;
    }
}

static AppKey map_tty_char(unsigned char c)
{
    switch (c) {
    case 'q': case 'Q': case 0x03: case 0x1b: return APP_KEY_QUIT;
    case ' ': return APP_KEY_PAUSE;
    case 'r': case 'R': return APP_KEY_RELOAD_SHADER;
    default: return APP_KEY_NONE;
    }
}

static int evbit_is_set(const unsigned char *bits, int bit)
{
    if (bit < 0 || bit > EV_MAX)
        return 0;
    return (bits[bit / 8] >> (bit % 8)) & 1;
}

static int keybit_is_set(const unsigned char *keybit, int code)
{
    if (code < 0 || code > KEY_MAX)
        return 0;
    return (keybit[code / 8] >> (code % 8)) & 1;
}

static int evdev_name_reject(const char *name)
{
    if (!name || !name[0])
        return 0;
    char buf[128];
    size_t i = 0;
    for (const char *s = name; *s && i + 1 < sizeof(buf); s++)
        buf[i++] = (char)((*s >= 'A' && *s <= 'Z') ? (*s + 32) : *s);
    buf[i] = '\0';
    return strstr(buf, "hdmi") != NULL || strstr(buf, "gpio") != NULL;
}

static int evdev_looks_like_keyboard(int fd)
{
    unsigned char evbit[(EV_MAX + 7) / 8];
    memset(evbit, 0, sizeof(evbit));
    if (ioctl(fd, EVIOCGBIT(0, sizeof(evbit)), evbit) < 0)
        return 0;
    if (!evbit_is_set(evbit, EV_KEY))
        return 0;

    unsigned char keybit[(KEY_MAX + 7) / 8];
    memset(keybit, 0, sizeof(keybit));
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybit)), keybit) < 0)
        return 0;

    if (keybit_is_set(keybit, KEY_Q) || keybit_is_set(keybit, KEY_A) ||
        keybit_is_set(keybit, KEY_ENTER) || keybit_is_set(keybit, KEY_SPACE))
        return 1;
    return 0;
}

static void evdev_device_name(int fd, char *name, size_t nlen)
{
    name[0] = '\0';
    if (nlen < 2)
        return;
    if (ioctl(fd, EVIOCGNAME((int)(nlen - 1)), name) < 0)
        return;
    name[nlen - 1] = '\0';
    size_t len = strlen(name);
    while (len > 0 && (name[len - 1] == '\n' || name[len - 1] == '\r'))
        name[--len] = '\0';
}

static int evdev_name_is_keyboard(const char *name)
{
    if (!name || !name[0])
        return 0;
    char buf[128];
    size_t i = 0;
    for (const char *s = name; *s && i + 1 < sizeof(buf); s++)
        buf[i++] = (char)((*s >= 'A' && *s <= 'Z') ? (*s + 32) : *s);
    buf[i] = '\0';
    return strstr(buf, "keyboard") != NULL;
}

static void evdev_consider_path(const char *path, int debug, int *open_log,
                                 int *best_fd, char *best_path, size_t best_path_sz,
                                 char *best_name, size_t best_name_sz, int *best_score)
{
    int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        if (debug && *open_log < 3) {
            fprintf(stderr, "[drm] evdev open %s: %s\n", path, strerror(errno));
            (*open_log)++;
        }
        return;
    }
    if (!evdev_looks_like_keyboard(fd)) {
        close(fd);
        return;
    }

    char name[128];
    evdev_device_name(fd, name, sizeof(name));
    int score = evdev_name_is_keyboard(name) ? 100 : 0;

    if (score > *best_score) {
        if (*best_fd >= 0)
            close(*best_fd);
        *best_fd = fd;
        snprintf(best_path, best_path_sz, "%s", path);
        snprintf(best_name, best_name_sz, "%s", name[0] ? name : "?");
        *best_score = score;
    } else {
        close(fd);
    }
}

static void evdev_try_grab(int fd, const char *path)
{
    if (!getenv("SEC3D_EVDEV_GRAB"))
        return;
    if (ioctl(fd, EVIOCGRAB, (void *)1) == 0)
        fprintf(stderr, "[drm] evdev GRAB: %s\n", path);
    else
        fprintf(stderr, "[drm] evdev GRAB %s: %s\n", path, strerror(errno));
}

static int evdev_add(DrmPriv *p, int fd, const char *path)
{
    if (p->evdev_count >= EVDEV_MAX)
        return -1;
    for (int i = 0; i < p->evdev_count; i++) {
        if (p->evdev_fds[i] == fd) {
            close(fd);
            return 0;
        }
    }
    char name[128];
    evdev_device_name(fd, name, sizeof(name));
    if (evdev_name_reject(name))
        return -1;
    fprintf(stderr, "[drm] Tastatur[%d]: %s (%s)\n",
            p->evdev_count, path, name[0] ? name : "?");
    evdev_try_grab(fd, path);
    p->evdev_fds[p->evdev_count++] = fd;
    return 0;
}

static void evdev_close_all(DrmPriv *p)
{
    for (int i = 0; i < p->evdev_count; i++) {
        if (p->evdev_fds[i] >= 0)
            close(p->evdev_fds[i]);
        p->evdev_fds[i] = -1;
    }
    p->evdev_count = 0;
}

static int evdev_read_key(int fd, AppInputEvent *ev)
{
    struct input_event ie;
    while (read(fd, &ie, sizeof(ie)) == (ssize_t)sizeof(ie)) {
        if (ie.type != EV_KEY || ie.value != 1)
            continue;
        AppKey k = map_linux_key(ie.code, false);
        if (k == APP_KEY_NONE)
            continue;
        if (getenv("SEC3D_DEBUG"))
            fprintf(stderr, "[drm] evdev Taste code=%d → %d\n", ie.code, (int)k);
        ev->type = 1;
        ev->key = k;
        ev->shift = false;
        return 1;
    }
    return 0;
}

static AppKey map_tty_char(unsigned char c);

static int tty_read_keys(DrmPriv *p, AppInputEvent *ev)
{
    if (p->tty_fd < 0)
        return 0;
    unsigned char buf[64];
    ssize_t n = read(p->tty_fd, buf, sizeof(buf));
    if (n <= 0)
        return 0;
    for (ssize_t i = 0; i < n; i++) {
        AppKey k = map_tty_char(buf[i]);
        if (k == APP_KEY_NONE)
            continue;
        if (getenv("SEC3D_DEBUG"))
            fprintf(stderr, "[drm] tty Taste 0x%02x → %d\n", buf[i], (int)k);
        ev->type = 1;
        ev->key = k;
        ev->shift = false;
        return 1;
    }
    return 0;
}

static void open_evdev_keyboards(DrmPriv *p)
{
    p->evdev_count = 0;
    for (int i = 0; i < EVDEV_MAX; i++)
        p->evdev_fds[i] = -1;

    const char *override = getenv("SEC3D_EVDEV");
    if (override && override[0]) {
        int fd = open(override, O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd >= 0 && evdev_looks_like_keyboard(fd)) {
            evdev_add(p, fd, override);
            return;
        }
        if (fd >= 0)
            close(fd);
        fprintf(stderr, "[drm] SEC3D_EVDEV=%s nicht nutzbar\n", override);
    }

    glob_t g;
    if (glob("/dev/input/by-id/*-event-kbd", 0, NULL, &g) == 0) {
        for (size_t i = 0; i < g.gl_pathc; i++) {
            int fd = open(g.gl_pathv[i], O_RDWR | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0 || !evdev_looks_like_keyboard(fd)) {
                if (fd >= 0) close(fd);
                continue;
            }
            evdev_add(p, fd, g.gl_pathv[i]);
        }
        globfree(&g);
    }

    for (int i = 0; i < 64 && p->evdev_count < EVDEV_MAX; i++) {
        char path[64];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0 || !evdev_looks_like_keyboard(fd)) {
            if (fd >= 0) close(fd);
            continue;
        }
        evdev_add(p, fd, path);
    }

    if (p->evdev_count == 0)
        fprintf(stderr, "[drm] Warnung: keine evdev-Tastatur — nur /dev/tty\n");
}

static uint32_t pick_crtc_for_connector(int fd, drmModeRes *res, drmModeConnector *conn)
{
    if (conn->encoder_id) {
        drmModeEncoder *enc = drmModeGetEncoder(fd, conn->encoder_id);
        if (enc) {
            uint32_t id = enc->crtc_id;
            drmModeFreeEncoder(enc);
            if (id) return id;
        }
    }
    for (int i = 0; i < conn->count_encoders; i++) {
        drmModeEncoder *enc = drmModeGetEncoder(fd, conn->encoders[i]);
        if (!enc) continue;
        uint32_t id = enc->crtc_id;
        drmModeFreeEncoder(enc);
        if (id) return id;
    }
    if (res->count_crtcs > 0) return res->crtcs[0];
    return 0;
}

static const char *connector_type_name(int t)
{
    switch (t) {
    case DRM_MODE_CONNECTOR_HDMIA:       return "HDMI-A";
    case DRM_MODE_CONNECTOR_HDMIB:       return "HDMI-B";
    case DRM_MODE_CONNECTOR_DisplayPort: return "DisplayPort";
    case DRM_MODE_CONNECTOR_eDP:         return "eDP";
    case DRM_MODE_CONNECTOR_VIRTUAL:     return "Virtual";
    default:                             return "Unknown";
    }
}

static drmModeConnector *find_connector(int fd, drmModeRes *res, int want_index)
{
    int found = 0;
    for (int i = 0; i < res->count_connectors; i++) {
        drmModeConnector *c = drmModeGetConnector(fd, res->connectors[i]);
        if (!c) continue;
        if (c->connection == DRM_MODE_CONNECTED && c->count_modes > 0) {
            if (want_index < 0 || found == want_index)
                return c;
            found++;
        }
        drmModeFreeConnector(c);
    }
    return NULL;
}

static void pick_best_mode(drmModeConnector *conn, drmModeModeInfo *out)
{
    *out = conn->modes[0];
    for (int i = 0; i < conn->count_modes; i++) {
        const drmModeModeInfo *m = &conn->modes[i];
        fprintf(stderr, "[drm] Modus %d: %dx%d @ %d Hz%s\n",
                i, m->hdisplay, m->vdisplay, m->vrefresh,
                (i == 0) ? " (EDID-Default)" : "");
    }
    for (int i = 1; i < conn->count_modes; i++) {
        const drmModeModeInfo *m = &conn->modes[i];
        uint64_t best = (uint64_t)out->hdisplay * out->vdisplay;
        uint64_t cand = (uint64_t)m->hdisplay * m->vdisplay;
        if (cand > best ||
            (cand == best && m->vrefresh > out->vrefresh))
            *out = *m;
    }
    fprintf(stderr, "[drm] Gewählt: %dx%d @ %d Hz\n",
            out->hdisplay, out->vdisplay, out->vrefresh);
}

static void drm_atomic_clear_plane(DrmPriv *p)
{
    if (!p->atomic_ok || !p->plane_id) return;

    drmModeAtomicReq *req = drmModeAtomicAlloc();
    if (!req) return;

    drm_obj_set_prop(req, &p->plane_obj, "FB_ID", 0);
    drm_obj_set_prop(req, &p->plane_obj, "CRTC_ID", 0);
    if (drmModeAtomicCommit(p->fd, req, DRM_MODE_ATOMIC_ALLOW_MODESET, NULL) != 0)
        fprintf(stderr, "[drm] Atomic Plane-Clear: %s\n", strerror(errno));
    else
        fprintf(stderr, "[drm] Primary-Plane freigegeben (Atomic)\n");
    drmModeAtomicFree(req);
}

static void drm_prepare_shutdown(Sec3dDisplay *d)
{
    (void)d;
}

static void drm_destroy(Sec3dDisplay *d)
{
    if (!d || !d->priv) return;
    DrmPriv *p = d->priv;

    if (g_active_display == d) g_active_display = NULL;

    fprintf(stderr, "[drm] Shutdown…\n");

    if (p->current_bo) {
        gbm_surface_release_buffer(p->surface, p->current_bo);
        p->current_bo = NULL;
    }

    /* VT/Konsole zuerst — sonst hängt Q oft sichtbar auf schwarzem Bild */
    drm_leave_graphics(p);

    eglMakeCurrent(p->egl_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (p->egl_surf != EGL_NO_SURFACE) eglDestroySurface(p->egl_dpy, p->egl_surf);
    if (p->egl_ctx != EGL_NO_CONTEXT) eglDestroyContext(p->egl_dpy, p->egl_ctx);
    if (p->egl_dpy != EGL_NO_DISPLAY) eglTerminate(p->egl_dpy);

    if (p->atomic_ok) {
        drm_atomic_clear_plane(p);
    } else if (p->saved_crtc && getenv("SEC3D_DRM_RESTORE")) {
        fprintf(stderr, "[drm] Legacy CRTC-Restore…\n");
        drmModeSetCrtc(p->fd, p->saved_crtc->crtc_id, p->saved_crtc->buffer_id,
                       p->saved_crtc->x, p->saved_crtc->y,
                       &p->conn_id, 1, &p->saved_crtc->mode);
    } else if (p->saved_crtc) {
        fprintf(stderr, "[drm] CRTC-Restore übersprungen (SEC3D_DRM_RESTORE=1 zum Aktivieren)\n");
    }

    if (p->saved_crtc)
        drmModeFreeCrtc(p->saved_crtc);

    drm_atomic_fini(p);

    if (p->surface) gbm_surface_destroy(p->surface);
    if (p->gbm) gbm_device_destroy(p->gbm);
    if (p->conn) drmModeFreeConnector(p->conn);
    if (p->res) drmModeFreeResources(p->res);
    evdev_close_all(p);
    if (p->wakeup_pipe[0] >= 0) close(p->wakeup_pipe[0]);
    if (p->wakeup_pipe[1] >= 0) close(p->wakeup_pipe[1]);

    if (p->fd >= 0) {
        drmDropMaster(p->fd);
        close(p->fd);
        fprintf(stderr, "[drm] DRM-Master freigegeben\n");
    }
    if (p->render_fd >= 0 && p->render_fd != p->fd)
        close(p->render_fd);
    free(p);
    free(d);
    fprintf(stderr, "[drm] Shutdown abgeschlossen\n");
}

static void drm_get_size(Sec3dDisplay *d, int *w, int *h)
{
    DrmPriv *p = d->priv;
    if (w) *w = p->width;
    if (h) *h = p->height;
}

static void *drm_get_gl_proc(Sec3dDisplay *d, const char *name)
{
    (void)d;
    return (void *)eglGetProcAddress(name);
}

static void drm_drain_events(DrmPriv *p)
{
    if (p->fd < 0)
        return;

    drmEventContext evctx = {
        .version = DRM_EVENT_CONTEXT_VERSION,
        .page_flip_handler = page_flip_handler,
    };
    struct pollfd pf = { .fd = p->fd, .events = POLLIN };
    while (poll(&pf, 1, 0) > 0 && (pf.revents & POLLIN)) {
        drmHandleEvent(p->fd, &evctx);
        pf.revents = 0;
    }
}

static void drm_swap(Sec3dDisplay *d)
{
    DrmPriv *p = d->priv;

    drm_drain_events(p);

    if (p->current_bo) {
        if (!p->blocking_present)
            drm_wait_vblank(p);
        gbm_surface_release_buffer(p->surface, p->current_bo);
        p->current_bo = NULL;
    }

    if (!gbm_surface_has_free_buffers(p->surface)) {
        static unsigned buf_log;
        if (buf_log++ < 5)
            fprintf(stderr, "[drm] GBM: kein freier Buffer\n");
        return;
    }

    glFlush();

    if (!eglSwapBuffers(p->egl_dpy, p->egl_surf)) {
        fprintf(stderr, "[drm] eglSwapBuffers: %s\n", egl_err_str());
        return;
    }

    struct gbm_bo *bo = gbm_surface_lock_front_buffer(p->surface);
    if (!bo) {
        fprintf(stderr, "[drm] lock_front_buffer fehlgeschlagen\n");
        return;
    }

    uint32_t fb = fb_from_bo(p, bo);
    if (!fb) {
        gbm_surface_release_buffer(p->surface, bo);
        return;
    }

    if (gbm_device_get_fd(p->gbm) != p->fd) {
        int prime_fd = gbm_bo_get_fd(bo);
        if (prime_fd >= 0) {
            dma_buf_sync_end(prime_fd);
            close(prime_fd);
        }
    }

    if (p->first_present) {
        uint32_t bw = gbm_bo_get_width(bo);
        uint32_t bh = gbm_bo_get_height(bo);
        fprintf(stderr, "[drm] Erster Frame: FB %ux%u id=%u → Modus %dx%d (%s)\n",
                bw, bh, fb, p->mode.hdisplay, p->mode.vdisplay,
                (p->atomic_ok && p->plane_id) ? "atomic" : "legacy");
        if (bw != (uint32_t)p->width || bh != (uint32_t)p->height) {
            fprintf(stderr,
                    "[drm] Warnung: GBM-Buffer %ux%u != Modus %dx%d\n",
                    bw, bh, p->width, p->height);
        }
    } else {
        static bool logged_block;
        static bool logged_vblank;
        if (p->blocking_present) {
            if (!logged_block) {
                fprintf(stderr, "[drm] Present: blocking atomic (2D)\n");
                logged_block = true;
            }
        } else if (!logged_vblank) {
            fprintf(stderr, "[drm] Present: nonblock + VBlank (3D)\n");
            logged_vblank = true;
        }
    }

    int ret = drm_present_fb(p, fb, p->first_present);
    if (ret) {
        if (errno == EBUSY) {
            gbm_surface_release_buffer(p->surface, bo);
            return;
        }
        fprintf(stderr, "[drm] Present fehlgeschlagen: %s\n", strerror(errno));
        gbm_surface_release_buffer(p->surface, bo);
        return;
    }

    if (p->first_present) {
        p->first_present = false;
        drm_hide_console(p);
    }

    p->current_bo = bo;
}

static void drm_screen_mapping(Sec3dDisplay *d, PhysicalScreenMapping *out)
{
    (void)d;
    if (!out) return;
    out->offset_x = 0;
    out->offset_y = 0;
}

static void drm_signal_wakeup(Sec3dDisplay *d)
{
    DrmPriv *p = d->priv;
    char b = 1;
    if (p->wakeup_pipe[1] >= 0)
        (void)write(p->wakeup_pipe[1], &b, 1);
}

static int drm_wakeup_fd(Sec3dDisplay *d)
{
    return ((DrmPriv *)d->priv)->wakeup_pipe[0];
}

static int drm_poll_internal(DrmPriv *p, AppInputEvent *ev, int timeout_ms)
{
    if (timeout_ms < 0)
        timeout_ms = 0;

    drm_drain_events(p);

    if (tty_read_keys(p, ev))
        return 1;

    for (int i = 0; i < p->evdev_count; i++) {
        if (evdev_read_key(p->evdev_fds[i], ev))
            return 1;
    }

    struct pollfd fds[2 + EVDEV_MAX + 2];
    int nfds = 0;

    fds[nfds].fd = p->wakeup_pipe[0];
    fds[nfds].events = POLLIN;
    int evdev_base = ++nfds;

    for (int i = 0; i < p->evdev_count; i++) {
        fds[nfds].fd = p->evdev_fds[i];
        fds[nfds].events = POLLIN;
        nfds++;
    }

    int tty_idx = -1;
    if (p->tty_fd >= 0 && p->tty_raw) {
        tty_idx = nfds;
        fds[nfds].fd = p->tty_fd;
        fds[nfds].events = POLLIN;
        nfds++;
    }

    int drm_idx = nfds;
    fds[nfds].fd = p->fd;
    fds[nfds].events = POLLIN;
    nfds++;

    int pr = poll(fds, nfds, timeout_ms);
    if (pr <= 0)
        return 0;

    if (fds[0].revents & POLLIN) {
        char buf[16];
        (void)read(p->wakeup_pipe[0], buf, sizeof(buf));
        ev->type = 2;
        ev->key = APP_KEY_NONE;
        ev->shift = false;
        return 1;
    }

    for (int i = 0; i < p->evdev_count; i++) {
        if (!(fds[evdev_base + i].revents & POLLIN))
            continue;
        if (evdev_read_key(p->evdev_fds[i], ev))
            return 1;
    }

    if (tty_idx >= 0 && (fds[tty_idx].revents & POLLIN) && tty_read_keys(p, ev))
        return 1;

    if (fds[drm_idx].revents & POLLIN) {
        drmEventContext evctx = {
            .version = DRM_EVENT_CONTEXT_VERSION,
            .page_flip_handler = page_flip_handler,
        };
        drmHandleEvent(p->fd, &evctx);
    }

    for (int i = 0; i < p->evdev_count; i++) {
        if (evdev_read_key(p->evdev_fds[i], ev))
            return 1;
    }
    if (tty_read_keys(p, ev))
        return 1;
    return 0;
}

static int drm_poll_op(Sec3dDisplay *d, AppInputEvent *ev)
{
    if (!d || !d->priv || !ev)
        return 0;
    return drm_poll_internal(d->priv, ev, 0);
}

static void drm_drain_wakeup(DrmPriv *p)
{
    if (p->wakeup_pipe[0] < 0) return;
    char buf[64];
    while (read(p->wakeup_pipe[0], buf, sizeof(buf)) > 0) {}
}

static void drm_wait(Sec3dDisplay *d, int timeout_ms)
{
    DrmPriv *p = d->priv;
    AppInputEvent dummy = {0};
    if (timeout_ms < 0)
        timeout_ms = 0;
    (void)drm_poll_internal(p, &dummy, timeout_ms);
}

static const Sec3dDisplayOps drm_ops = {
    .destroy = drm_destroy,
    .get_size = drm_get_size,
    .get_gl_proc = drm_get_gl_proc,
    .swap = drm_swap,
    .screen_mapping = drm_screen_mapping,
    .poll = drm_poll_op,
    .signal_wakeup = drm_signal_wakeup,
    .wakeup_fd = drm_wakeup_fd,
};

Sec3dDisplay *display_drm_create(const char *device, int connector_index)
{
    const char *dev = device && device[0] ? device : "/dev/dri/card0";
    int fd = open(dev, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "[drm] open %s: %s\n", dev, strerror(errno));
        return NULL;
    }

    if (drmSetMaster(fd) != 0)
        fprintf(stderr, "[drm] drmSetMaster fehlgeschlagen (GUI beenden?)\n");

    drmModeRes *res = drmModeGetResources(fd);
    if (!res) {
        fprintf(stderr, "[drm] drmModeGetResources fehlgeschlagen\n");
        close(fd);
        return NULL;
    }

    drmModeConnector *conn = find_connector(fd, res, connector_index);
    if (!conn) {
        fprintf(stderr, "[drm] Kein angeschlossener Connector (Index %d)\n", connector_index);
        drmModeFreeResources(res);
        close(fd);
        return NULL;
    }

    uint32_t crtc_id = pick_crtc_for_connector(fd, res, conn);
    if (!crtc_id) {
        fprintf(stderr, "[drm] Kein CRTC gefunden\n");
        drmModeFreeConnector(conn);
        drmModeFreeResources(res);
        close(fd);
        return NULL;
    }

    drmModeCrtc *saved = drmModeGetCrtc(fd, crtc_id);

    DrmPriv *p = calloc(1, sizeof(*p));
    Sec3dDisplay *d = calloc(1, sizeof(*d));
    if (!p || !d) {
        free(p); free(d);
        drmModeFreeCrtc(saved);
        drmModeFreeConnector(conn);
        drmModeFreeResources(res);
        close(fd);
        return NULL;
    }

    p->fd = fd;
    p->render_fd = -1;
    p->tty_fd = -1;
    p->res = res;
    p->conn = conn;
    p->saved_crtc = saved;
    p->crtc_id = crtc_id;
    p->crtc_pipe = find_crtc_index(res, crtc_id);
    p->conn_id = conn->connector_id;
    fprintf(stderr, "[drm] CRTC %u pipe %u\n", p->crtc_id, p->crtc_pipe);
    pick_best_mode(conn, &p->mode);
    p->width = p->mode.hdisplay;
    p->height = p->mode.vdisplay;
    p->evdev_count = 0;
    p->wakeup_pipe[0] = p->wakeup_pipe[1] = -1;
    p->first_present = true;
    p->blocking_present = true;
    p->gbm_format = DRM_FORMAT_XRGB8888;

    if (drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) != 0)
        fprintf(stderr, "[drm] Warnung: UNIVERSAL_PLANES nicht verfügbar\n");

    p->plane_id = find_primary_plane(fd, res, crtc_id, p->gbm_format);
    if (p->plane_id)
        fprintf(stderr, "[drm] Primary-Plane: %u\n", p->plane_id);
    else
        fprintf(stderr, "[drm] Warnung: keine Primary-Plane gefunden\n");

    probe_gbm_format(p);

    p->plane_zpos = drm_plane_max_zpos(p);
    drm_atomic_init(p);

    drm_enter_graphics(p);

    if (pipe(p->wakeup_pipe) != 0) {
        fprintf(stderr, "[drm] pipe() fehlgeschlagen\n");
        drm_destroy((Sec3dDisplay *)d);
        return NULL;
    }

    p->render_fd = -1;
    int gbm_fd = fd;
    const char *gpu_env = getenv("SEC3D_DRM_GPU");
    p->render_fd = open_gpu_render_fd(fd);
    /* Mali braucht Rendernode für GLES — card0 allein → llvmpipe (Log!). */
    if ((!gpu_env || gpu_env[0] != '0') && p->render_fd >= 0)
        gbm_fd = p->render_fd;
    fprintf(stderr, "[drm] GBM auf %s (fd=%d)\n",
            gbm_fd == fd ? "Display/card0 wie mpv" : "GPU-Rendernode", gbm_fd);
    const uint32_t gbm_flags = GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING;

    p->gbm = gbm_create_device(gbm_fd);
    if (!p->gbm) {
        fprintf(stderr, "[drm] gbm_create_device fehlgeschlagen (fd=%d)\n", gbm_fd);
        drm_destroy((Sec3dDisplay *)d);
        return NULL;
    }

    p->surface = gbm_surface_create(p->gbm, p->width, p->height,
                                    p->gbm_format, gbm_flags);
    if (!p->surface) {
        fprintf(stderr, "[drm] gbm_surface_create %dx%d fehlgeschlagen\n",
                p->width, p->height);
        drm_destroy((Sec3dDisplay *)d);
        return NULL;
    }

    p->egl_dpy = egl_get_gbm_display(p->gbm);
    if (p->egl_dpy == EGL_NO_DISPLAY) {
        fprintf(stderr, "[drm] egl_get_gbm_display fehlgeschlagen\n");
        drm_destroy((Sec3dDisplay *)d);
        return NULL;
    }

    if (!eglInitialize(p->egl_dpy, NULL, NULL)) {
        fprintf(stderr, "[drm] eglInitialize fehlgeschlagen (%s)\n", egl_err_str());
        drm_destroy((Sec3dDisplay *)d);
        return NULL;
    }

    eglBindAPI(EGL_OPENGL_ES_API);

    EGLConfig cfg;
    if (!egl_pick_config(p->egl_dpy, p->gbm_format, &cfg)) {
        fprintf(stderr, "[drm] egl_pick_config fehlgeschlagen (%s)\n", egl_err_str());
        drm_destroy((Sec3dDisplay *)d);
        return NULL;
    }

    const EGLint ctx_att[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    p->egl_ctx = eglCreateContext(p->egl_dpy, cfg, EGL_NO_CONTEXT, ctx_att);
    if (p->egl_ctx == EGL_NO_CONTEXT) {
        fprintf(stderr, "[drm] eglCreateContext fehlgeschlagen (%s)\n", egl_err_str());
        drm_destroy((Sec3dDisplay *)d);
        return NULL;
    }

    p->egl_surf = egl_create_gbm_surface(p->egl_dpy, cfg, p->surface);
    if (p->egl_surf == EGL_NO_SURFACE) {
        fprintf(stderr, "[drm] eglCreateWindowSurface fehlgeschlagen (%s)\n", egl_err_str());
        drm_destroy((Sec3dDisplay *)d);
        return NULL;
    }

    if (!eglMakeCurrent(p->egl_dpy, p->egl_surf, p->egl_surf, p->egl_ctx)) {
        fprintf(stderr, "[drm] eglMakeCurrent fehlgeschlagen (%s)\n", egl_err_str());
        drm_destroy((Sec3dDisplay *)d);
        return NULL;
    }

    eglSwapInterval(p->egl_dpy, 0);
    open_evdev_keyboards(p);

    {
        int egl_w = 0, egl_h = 0;
        eglQuerySurface(p->egl_dpy, p->egl_surf, EGL_WIDTH, &egl_w);
        eglQuerySurface(p->egl_dpy, p->egl_surf, EGL_HEIGHT, &egl_h);
        if (egl_w > 0 && egl_h > 0 &&
            (egl_w != p->width || egl_h != p->height)) {
            fprintf(stderr,
                "[drm] Warnung: EGL-Oberfläche %dx%d != Modus %dx%d\n",
                egl_w, egl_h, p->width, p->height);
        }
    }

    d->ops = &drm_ops;
    d->priv = p;

    fprintf(stderr, "[drm] %s: %dx%d @ %d Hz (Connector %u %s, CRTC %u)\n",
            dev, p->width, p->height, p->mode.vrefresh,
            p->conn_id, connector_type_name(conn->connector_type), p->crtc_id);
    fprintf(stderr, "[drm] OpenGL %s | GLSL %s\n",
            (const char *)glGetString(GL_VERSION),
            (const char *)glGetString(GL_SHADING_LANGUAGE_VERSION));
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    if (renderer)
        fprintf(stderr, "[drm] Renderer: %s\n", renderer);

    g_active_display = d;
    return d;
}

void display_destroy(Sec3dDisplay *d)
{
    if (d && d->ops && d->ops->destroy) d->ops->destroy(d);
}

void display_get_size(Sec3dDisplay *d, int *w, int *h)
{
    if (d && d->ops && d->ops->get_size) d->ops->get_size(d, w, h);
}

void *display_get_gl_proc(Sec3dDisplay *d, const char *name)
{
    return d && d->ops && d->ops->get_gl_proc ? d->ops->get_gl_proc(d, name) : NULL;
}

void display_swap(Sec3dDisplay *d)
{
    if (d && d->ops && d->ops->swap) d->ops->swap(d);
}

void display_screen_mapping(Sec3dDisplay *d, PhysicalScreenMapping *out)
{
    if (d && d->ops && d->ops->screen_mapping) d->ops->screen_mapping(d, out);
}

int display_poll(Sec3dDisplay *d, AppInputEvent *ev, int timeout_ms)
{
    if (!ev) return 0;
    ev->type = 0;
    if (d && d->priv && d->ops == &drm_ops)
        return drm_poll_internal((DrmPriv *)d->priv, ev, timeout_ms);
    return 0;
}

void display_signal_wakeup(Sec3dDisplay *d)
{
    if (d && d->ops && d->ops->signal_wakeup) d->ops->signal_wakeup(d);
}

int display_wakeup_fd(Sec3dDisplay *d)
{
    return d && d->ops && d->ops->wakeup_fd ? d->ops->wakeup_fd(d) : -1;
}

void display_wait(Sec3dDisplay *d, int timeout_ms)
{
    if (d && d->priv)
        drm_wait(d, timeout_ms);
}

void display_set_blocking_present(Sec3dDisplay *d, bool blocking)
{
    if (!d || !d->priv || d->ops != &drm_ops)
        return;
    DrmPriv *p = (DrmPriv *)d->priv;
    if (p->blocking_present == blocking)
        return;
    p->blocking_present = blocking;
    fprintf(stderr, "[drm] Present-Modus: %s\n",
            blocking ? "blocking atomic (2D)" : "nonblock+VBlank (3D)");
}

void display_prepare_shutdown(Sec3dDisplay *d)
{
    if (d && d->ops == &drm_ops)
        drm_prepare_shutdown(d);
}

bool display_get_drm_mpv_params(Sec3dDisplay *d, Sec3dDrmMpvParams *out)
{
    if (!d || !out || !d->priv || d->ops != &drm_ops)
        return false;
    DrmPriv *p = d->priv;
    out->fd = p->fd;
    out->crtc_id = (int)p->crtc_id;
    out->connector_id = (int)p->conn_id;
    out->render_fd = (p->render_fd >= 0) ? p->render_fd : p->fd;
    return true;
}

bool display_get_drm_render_path(Sec3dDisplay *d, char *buf, size_t buf_size)
{
    if (!buf || buf_size == 0)
        return false;
    buf[0] = '\0';

    Sec3dDrmMpvParams mpv = {0};
    if (!display_get_drm_mpv_params(d, &mpv))
        return false;

    char *path = drmGetRenderDeviceNameFromFd(mpv.render_fd);
    if (!path)
        path = drmGetRenderDeviceNameFromFd(mpv.fd);
    if (!path)
        return false;

    snprintf(buf, buf_size, "%s", path);
    free(path);
    return true;
}

void display_global_set(Sec3dDisplay *d)
{
    g_active_display = d;
}

void display_global_signal_wakeup(void)
{
    if (g_active_display) display_signal_wakeup(g_active_display);
}
