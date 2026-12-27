// SPDX-License-Identifier: GPL-3.0-or-later
// The BGRA planes follow the public SFBR v3 layout. DisplayPage is the
// separate, private fixture input and accessibility exchange at PAGE.
#pragma once
#define SFB_WIDTH 320u
#define SFB_HEIGHT 560u
#define SFB_STRIDE (4u * SFB_WIDTH)
#define SFB_PLANE ((SFB_STRIDE * SFB_HEIGHT + 4095u) & ~4095u)
#define SFB_SLOTS 3u
#define SFB_HEADER 4096u
#define SFB_SIZE (SFB_HEADER + SFB_SLOTS * SFB_PLANE)
#define SFB_ADDRESS 0x410000000ULL
#define SFB_AX_MAX 6u

struct Element {
    char role[16], label[48], value[48], id[32];
    unsigned x, y, width, height, enabled, focused;
};
struct Tree {
    unsigned count;
    struct Element items[SFB_AX_MAX];
};
#define SFB_TEXT 15
struct CounterDocument {
    unsigned count;
    char title[SFB_TEXT + 1];
};
struct DisplayPage {
    unsigned supervisor[8];
    unsigned slot, sequence, presented;
    unsigned x, y;
    struct Tree tree;
    struct CounterDocument document;
    char text[SFB_TEXT + 1];
};
