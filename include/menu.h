/* What source/overlay.c needs from source/menu.c. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define MENU_MAX_W 512
#define MENU_MAX_H 688
#define MENU_LEVELS 3 /* 720p, 900p, 1080p: each drawn at its own size, never rescaled */
#define MENU_BM_MAX (1024 + MENU_MAX_W * MENU_MAX_H)
#define MENU_SCRATCH (MENU_BM_MAX + MENU_MAX_W * MENU_MAX_H * 4)

bool menu_visible(void);
/* Writes 1024 bytes of palette then w*h indices; `scratch` holds MENU_SCRATCH bytes kept between calls. */
void menu_render(uint8_t *bitmap, uint8_t *scratch, int swap_rb, int level, int *w, int *h);
