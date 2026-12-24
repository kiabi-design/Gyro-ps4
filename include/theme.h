/* The two colour themes, shared by the app and the in-game menu. Chosen with [menu] Theme. */
#pragma once
#include <stdint.h>

typedef struct {
    uint32_t bg1, bg2, panel, edge, cap, accent, accent_edge, sel, value, muted, status;
} Theme;

#define NTHEMES 2
#define WARN_COLOR 0xFFF2AC48u
static const Theme themes[NTHEMES] = {
    /* 0: Cyber Teal */
    { 0xFF0A141D, 0xFF0D2B36, 0xFF12232E, 0xFF2A4D5A, 0xFF1E3845, 0xFF22B5CD, 0xFF6FDCEB, 0xFF155F72, 0xFF62D9EA, 0xFF97B0BA, 0xFF45DCC8 },
    /* 1: Crimson / Ruby */
    { 0xFF170C10, 0xFF341319, 0xFF25141A, 0xFF5A2C35, 0xFF3D2229, 0xFFDC3447, 0xFFFF7480, 0xFF76202D, 0xFFFF8590, 0xFFBA9CA0, 0xFFF2AC48 },
};
#define ALPHA(c, a) (((uint32_t)(c) & 0x00FFFFFFu) | ((uint32_t)(a) << 24))
