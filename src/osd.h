#pragma once
// ---------------------------------------------------------------------------
// osd.h – Eigene On-Screen-Display (Steuerleiste, Fortschritt, Dateiname)
// ---------------------------------------------------------------------------
#include <stdbool.h>
#include "player.h"

typedef struct Osd Osd;

typedef void (*OsdFullscreenFn)(void *userdata, bool enable);

Osd *osd_create(void);
void osd_destroy(Osd *o);

void osd_set_media_title(Osd *o, const char *path_or_title);
void osd_set_fullscreen_cb(Osd *o, OsdFullscreenFn fn, void *userdata);
void osd_set_fullscreen_state(Osd *o, bool is_fullscreen);
void osd_set_can_fullscreen(Osd *o, bool can_toggle);

// Maus in drawable Pixeln (HiDPI-korrigiert)
void osd_on_mouse_move(Osd *o, Player *p, int x, int y, int width, int height);
bool osd_on_mouse_down(Osd *o, Player *p, int x, int y, int width, int height,
                        bool left_button);
void osd_on_mouse_up(Osd *o);
void osd_on_wheel(Osd *o, Player *p, int y_delta);

void osd_update(Osd *o, Player *p, float dt_seconds);
void osd_draw(Osd *o, Player *p, int width, int height);
