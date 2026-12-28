/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Runs the menu on a computer: host DISC CLIPS JAVA_HOME JAR DATA SECONDS [second:key ...]
 * Saves a picture each time a new one has been still for a moment. */
#include "bdmenu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void log_line(const char *line) {
    size_t n = strlen(line);
    fputs(line, stderr);
    if (!n || line[n - 1] != '\n') fputc('\n', stderr);
}

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + t.tv_nsec / 1e9;
}

static void save(const char *folder, int number) {
    static uint32_t rgba[BDMENU_WIDTH * BDMENU_HEIGHT];
    char path[512];
    bdmenu_picture(rgba);
    snprintf(path, sizeof(path), "%s/menu-%02d.ppm", folder, number);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6 %d %d 255\n", BDMENU_WIDTH, BDMENU_HEIGHT);
    for (size_t i = 0; i < sizeof(rgba) / sizeof(rgba[0]); ++i) fwrite(&rgba[i], 1, 3, f);
    fclose(f);
}

int main(int argc, char **argv) {
    if (argc < 7) return 2;
    bdmenu_config config = {argv[1], argv[2][0] ? argv[2] : NULL, argv[3], argv[4], argv[5], log_line};
    double began = now(), seconds = atof(argv[6]), changed = 0;
    int result = bdmenu_open(&config), next = 7, saved = 0;
    fprintf(stderr, "open: %d after %.2f s\n", result, now() - began);
    if (result) return 1;
    unsigned seen = 0;
    began = now();
    while (now() - began < seconds && !bdmenu_step()) {
        double at = now() - began;
        unsigned pictures = bdmenu_pictures();
        if (next < argc && at >= atof(argv[next])) {
            const char *colon = strchr(argv[next++], ':');
            if (colon) bdmenu_key((unsigned)atoi(colon + 1));
        }
        if (pictures != seen) { seen = pictures; changed = at; }
        else if (changed && at - changed > 0.7 && saved < 60) {
            save(argv[5], ++saved);
            unsigned ms;
            int list = bdmenu_playlist(&ms);
            fprintf(stderr, "== picture %d at %.1f s: %u drawn, playlist %d at %u ms\n", saved, at, pictures, list, ms);
            changed = 0;
        }
    }
    bdmenu_close();
    return 0;
}
