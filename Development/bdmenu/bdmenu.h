/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Runs a Blu-ray's Java menu with libbluray and keeps the picture it draws.
 * The video clips may be absent: a list with their sizes stands in for them. */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { BDMENU_WIDTH = 1920, BDMENU_HEIGHT = 1080 };

typedef struct {
    const char *disc;       /* folder that holds BDMV */
    const char *clips;      /* "00001.m2ts 1234567" per line; NULL reads the real clips */
    const char *java_home;  /* holds lib/server/libjvm */
    const char *jar;        /* libbluray-j2se jar; its awt jar lies beside it */
    const char *data;       /* writable folder for what the disc saves */
    void (*log)(const char *line);
} bdmenu_config;

/* Opens the disc and starts its First Play title. 0 on success. */
int bdmenu_open(const bdmenu_config *config);
/* One turn of the player: reads, and handles what the disc asked for. 0 while it runs. */
int bdmenu_step(void);
void bdmenu_key(unsigned key);
void bdmenu_close(void);

/* Copies the current picture as RGBA. Returns how many pictures the menu has published. */
unsigned bdmenu_picture(uint32_t *rgba);
unsigned bdmenu_pictures(void);
int bdmenu_menu_visible(void);
/* What is playing: the playlist number, or -1, and its position in milliseconds. */
int bdmenu_playlist(unsigned *milliseconds);

#ifdef __cplusplus
}
#endif
