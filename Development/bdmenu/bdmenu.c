/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "bdmenu.h"
#include "file/filesystem.h"
#include "libbluray/bluray.h"
#include "libbluray/decoders/overlay.h"
#include "libbluray/keys.h"
#include "libbluray/player_settings.h"
#include "util/log_control.h"

#include <dirent.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

typedef struct { char name[16]; int64_t size; } clip;

static bdmenu_config cfg;
static clip clips[1024];
static unsigned clip_count;
static BLURAY *bd;
static BD_ARGB_BUFFER planes;
static uint32_t *front;                 /* last published picture, ARGB */
static unsigned published;
static int menu_visible, playlist = -1, still, holding;
static int64_t base_wall, base_pts;     /* where playback started, to read at normal speed */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static int64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void say(const char *format, ...) {
    char line[1024];
    int n = snprintf(line, sizeof(line), "%8.3f ", now_ms() / 1000.0);
    va_list args;
    va_start(args, format);
    vsnprintf(line + n, sizeof(line) - (size_t)n, format, args);
    va_end(args);
    if (cfg.log) cfg.log(line);
}

static void library_log(const char *line) {
    if (cfg.log) cfg.log(line);
}

/* ---- the disc's files ---- */

/* Discs come as folders here, so libbluray's reader of disc images is left out. */
void *bdpriv_udf_image_open(const char *path, void *h, int (*read_blocks)(void *, void *, int, int)) {
    (void)path; (void)h; (void)read_blocks;
    return NULL;
}
const char *bdpriv_udf_volume_id(void *udf) { (void)udf; return NULL; }
void bdpriv_udf_image_close(void *udf) { (void)udf; }
struct bd_file_s *bdpriv_udf_file_open(void *udf, const char *name) { (void)udf; (void)name; return NULL; }
struct bd_dir_s *bdpriv_udf_dir_open(void *udf, const char *name) { (void)udf; (void)name; return NULL; }

typedef struct { FILE *real; int64_t size, at; } handle;

static void f_close(BD_FILE_H *f) {
    handle *h = f->internal;
    if (h->real) fclose(h->real);
    free(h);
    free(f);
}

static int64_t f_seek(BD_FILE_H *f, int64_t offset, int32_t origin) {
    handle *h = f->internal;
    if (h->real) return fseeko(h->real, offset, origin) ? -1 : ftello(h->real);
    int64_t at = origin == SEEK_SET ? offset : origin == SEEK_CUR ? h->at + offset : h->size + offset;
    if (at < 0) return -1;
    return h->at = at;
}

static int64_t f_tell(BD_FILE_H *f) {
    handle *h = f->internal;
    return h->real ? ftello(h->real) : h->at;
}

static int f_eof(BD_FILE_H *f) {
    handle *h = f->internal;
    return h->real ? feof(h->real) : h->at >= h->size;
}

static int64_t f_read(BD_FILE_H *f, uint8_t *buffer, int64_t size) {
    handle *h = f->internal;
    if (h->real) return (int64_t)fread(buffer, 1, (size_t)size, h->real);
    /* A clip that was not copied: empty transport packets, 192 bytes each. */
    static const uint8_t head[8] = {0, 0, 0, 0, 0x47, 0x1f, 0xff, 0x10};
    if (size > h->size - h->at) size = h->size > h->at ? h->size - h->at : 0;
    for (int64_t i = 0; i < size; ++i) {
        unsigned in_packet = (unsigned)((h->at + i) % 192);
        buffer[i] = in_packet < 8 ? head[in_packet] : 0xff;
    }
    h->at += size;
    return size;
}

static int64_t f_write(BD_FILE_H *f, const uint8_t *buffer, int64_t size) {
    (void)f; (void)buffer; (void)size;
    return -1;
}

static int full_path(char *out, size_t size, const char *relative) {
    int n = snprintf(out, size, "%s/%s", cfg.disc, relative);
    return n > 0 && (size_t)n < size;
}

static const clip *find_clip(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *name = slash ? slash + 1 : path;
    for (unsigned i = 0; i < clip_count; ++i)
        if (!strcasecmp(clips[i].name, name)) return &clips[i];
    return NULL;
}

static BD_FILE_H *open_file(void *unused, const char *relative) {
    (void)unused;
    char path[1024];
    if (!full_path(path, sizeof(path), relative)) return NULL;
    handle *h = calloc(1, sizeof(*h));
    BD_FILE_H *f = calloc(1, sizeof(*f));
    if (!h || !f) { free(h); free(f); return NULL; }
    h->real = fopen(path, "rb");
    if (!h->real) {
        const clip *c = find_clip(relative);
        if (!c) { free(h); free(f); return NULL; }
        h->size = c->size;
    }
    f->internal = h;
    f->close = f_close; f->seek = f_seek; f->tell = f_tell;
    f->eof = f_eof; f->read = f_read; f->write = f_write;
    return f;
}

typedef struct { DIR *real; unsigned clip; } listing;

static void d_close(BD_DIR_H *d) {
    listing *l = d->internal;
    if (l->real) closedir(l->real);
    free(l);
    free(d);
}

static int d_read(BD_DIR_H *d, BD_DIRENT *entry) {
    listing *l = d->internal;
    if (l->real) {
        struct dirent *e;
        do e = readdir(l->real); while (e && (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")));
        if (!e) return 1;
        snprintf(entry->d_name, sizeof(entry->d_name), "%s", e->d_name);
        return 0;
    }
    if (l->clip >= clip_count) return 1;
    snprintf(entry->d_name, sizeof(entry->d_name), "%s", clips[l->clip++].name);
    return 0;
}

static BD_DIR_H *open_dir(void *unused, const char *relative) {
    (void)unused;
    char path[1024];
    if (!full_path(path, sizeof(path), relative)) return NULL;
    DIR *real = opendir(path);
    if (!real && !(clip_count && strstr(relative, "STREAM"))) return NULL;
    listing *l = calloc(1, sizeof(*l));
    BD_DIR_H *d = calloc(1, sizeof(*d));
    if (!l || !d) { if (real) closedir(real); free(l); free(d); return NULL; }
    l->real = real;
    d->internal = l;
    d->close = d_close;
    d->read = d_read;
    return d;
}

static void read_clip_list(const char *path) {
    FILE *f = path ? fopen(path, "r") : NULL;
    if (!f) return;
    long long size;
    while (clip_count < sizeof(clips) / sizeof(clips[0]) &&
           fscanf(f, "%15s %lld", clips[clip_count].name, &size) == 2)
        clips[clip_count++].size = size;
    fclose(f);
}

/* ---- the picture ---- */

static void overlay(void *unused, const BD_ARGB_OVERLAY *o) {
    (void)unused;
    if (!o) return;
    if (o->cmd == BD_ARGB_OVERLAY_INIT) {
        say("menu plane %u opened, %ux%u", o->plane, o->w, o->h);
    } else if (o->cmd == BD_ARGB_OVERLAY_CLOSE) {
        say("menu plane %u closed", o->plane);
        if (o->plane < 3 && planes.buf[o->plane])
            memset(planes.buf[o->plane], 0, sizeof(uint32_t) * BDMENU_WIDTH * BDMENU_HEIGHT);
        pthread_mutex_lock(&lock);
        memset(front, 0, sizeof(uint32_t) * BDMENU_WIDTH * BDMENU_HEIGHT);
        published++;
        pthread_mutex_unlock(&lock);
    } else if (o->cmd == BD_ARGB_OVERLAY_FLUSH) {
        pthread_mutex_lock(&lock);
        memcpy(front, planes.buf[BD_OVERLAY_IG], sizeof(uint32_t) * BDMENU_WIDTH * BDMENU_HEIGHT);
        published++;
        pthread_mutex_unlock(&lock);
    }
}

unsigned bdmenu_picture(uint32_t *rgba) {
    pthread_mutex_lock(&lock);
    for (size_t i = 0; front && i < (size_t)BDMENU_WIDTH * BDMENU_HEIGHT; ++i) {
        uint32_t p = front[i], a = p >> 24, back = 0x30;
        uint32_t r = ((p >> 16 & 255) * a + back * (255 - a)) / 255;
        uint32_t g = ((p >> 8 & 255) * a + back * (255 - a)) / 255;
        uint32_t b = ((p & 255) * a + back * (255 - a)) / 255;
        rgba[i] = 0xff000000u | b << 16 | g << 8 | r;
    }
    unsigned n = published;
    pthread_mutex_unlock(&lock);
    return n;
}

unsigned bdmenu_pictures(void) {
    pthread_mutex_lock(&lock);
    unsigned n = published;
    pthread_mutex_unlock(&lock);
    return n;
}

int bdmenu_menu_visible(void) { return menu_visible; }

int bdmenu_playlist(unsigned *milliseconds) {
    if (milliseconds) *milliseconds = bd ? (unsigned)(bd_tell_time(bd) / 90) : 0;
    return playlist;
}

/* ---- playing ---- */

static void restart_clock(void) {
    base_wall = now_ms();
    base_pts = (int64_t)(bd_tell_time(bd) / 90);
    holding = 0;
}

static int handle_event(const BD_EVENT *e) {
    switch (e->event) {
    case BD_EVENT_NONE:
    case BD_EVENT_IDLE:
        return 0;
    case BD_EVENT_ERROR:
    case BD_EVENT_ENCRYPTED:
        say("event %s %u", bd_event_name(e->event), e->param);
        return -1;
    case BD_EVENT_MENU:
        menu_visible = (int)e->param;
        break;
    case BD_EVENT_PLAYLIST:
        playlist = (int)e->param;
        restart_clock();
        break;
    case BD_EVENT_PLAYLIST_STOP:
        playlist = -1;
        break;
    case BD_EVENT_SEEK:
    case BD_EVENT_DISCONTINUITY:
    case BD_EVENT_PLAYITEM:
        restart_clock();
        break;
    case BD_EVENT_STILL:
        still = (int)e->param;
        restart_clock();
        break;
    case BD_EVENT_STILL_TIME:
        /* 0 holds the last frame until the menu moves on; the library repeats it on every read. */
        if (!e->param) {
            if (holding) return 0;
            holding = 1;
            break;
        }
        say("event STILL_TIME %u", e->param);
        usleep(e->param * 1000000u);
        bd_read_skip_still(bd);
        restart_clock();
        return 0;
    default:
        break;
    }
    say("event %s %u", bd_event_name(e->event), e->param);
    return 0;
}

int bdmenu_step(void) {
    static uint8_t data[6144 * 16];
    BD_EVENT e;
    if (!bd) return -1;
    if (playlist >= 0 && !still) {
        /* Stay no more than half a second ahead of the clock, as a player would. */
        int64_t ahead = (int64_t)(bd_tell_time(bd) / 90) - base_pts - (now_ms() - base_wall);
        if (ahead > 500) {
            usleep(20000);
            while (bd_get_event(bd, &e)) if (handle_event(&e)) return -1;
            return 0;
        }
    }
    memset(&e, 0, sizeof(e));
    int n = bd_read_ext(bd, data, sizeof(data), &e);
    int result = handle_event(&e);
    if (result) return result;
    if (n < 0) { say("reading failed"); return -1; }
    if (n == 0) usleep(20000);
    return 0;
}

void bdmenu_key(unsigned key) {
    if (!bd) return;
    int r = bd_user_input(bd, -1, key | BD_VK_KEY_PRESSED);
    bd_user_input(bd, -1, key | BD_VK_KEY_TYPED);
    bd_user_input(bd, -1, key | BD_VK_KEY_RELEASED);
    say("key %u sent, answer %d", key, r);
}

int bdmenu_open(const bdmenu_config *config) {
    char path[512];
    cfg = *config;
    read_clip_list(cfg.clips);
    const size_t bytes = sizeof(uint32_t) * BDMENU_WIDTH * BDMENU_HEIGHT;
    front = calloc(1, bytes);
    for (int i = 0; i < 3; ++i) planes.buf[i] = calloc(1, bytes);
    if (!front || !planes.buf[0] || !planes.buf[1] || !planes.buf[2]) return -10;
    planes.width = BDMENU_WIDTH;
    planes.height = BDMENU_HEIGHT;

    setenv("LIBBLURAY_CP", cfg.jar, 1);
    bd_set_debug_handler(library_log);
    bd_set_debug_mask(DBG_BDJ | DBG_CRIT);
    bd = bd_init();
    if (!bd) return -11;
    bd_set_player_setting_str(bd, BLURAY_PLAYER_JAVA_HOME, cfg.java_home);
    snprintf(path, sizeof(path), "%s/saved/", cfg.data);
    bd_set_player_setting_str(bd, BLURAY_PLAYER_PERSISTENT_ROOT, path);
    snprintf(path, sizeof(path), "%s/cache/", cfg.data);
    bd_set_player_setting_str(bd, BLURAY_PLAYER_CACHE_ROOT, path);
    if (!bd_open_files(bd, NULL, open_dir, open_file)) return -12;

    const BLURAY_DISC_INFO *info = bd_get_disc_info(bd);
    say("disc: Java titles %u, Java found %u, Java usable %u, menu supported %u", info->num_bdj_titles,
        info->libjvm_detected, info->bdj_handled, !info->no_menu_support);
    if (!info->bdj_handled) return -13;
    bd_set_player_setting(bd, BLURAY_PLAYER_SETTING_REGION_CODE, 2);
    bd_set_player_setting_str(bd, BLURAY_PLAYER_SETTING_MENU_LANG, "spa");
    bd_set_player_setting_str(bd, BLURAY_PLAYER_SETTING_AUDIO_LANG, "spa");
    bd_set_player_setting_str(bd, BLURAY_PLAYER_SETTING_COUNTRY_CODE, "ES");
    bd_get_event(bd, NULL);
    bd_register_argb_overlay_proc(bd, NULL, overlay, &planes);
    restart_clock();
    say("starting the disc");
    if (!bd_play(bd)) return -14;
    say("the disc has started");
    return 0;
}

void bdmenu_close(void) {
    if (!bd) return;
    say("closing the disc");
    bd_close(bd);
    bd = NULL;
    say("disc closed");
}
