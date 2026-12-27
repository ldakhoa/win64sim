// SPDX-License-Identifier: GPL-3.0-or-later
// A small guest-side rasterizer. Pixels are little-endian BGRA. Only the
// selected plane is written. No graphics or font calls cross into the host.
#pragma once
#include "../../host/simfb/protocol.h"
#define DISPLAY ((volatile struct DisplayPage*)PAGE)
#define PANEL ((volatile word*)SFB_ADDRESS)
#define INK 0xff212425u
#define PAPER 0xffeeecdfu
#define LCD 0xff18342fu
#define LIT 0xffdaff88u
#define ORANGE (APP_VERSION == 1 ? 0xffff693au : 0xfff9ba44u)

static void span(int x, int y, int width, word color) {
    volatile word* p = PANEL + DISPLAY->slot * (SFB_PLANE / 4) + y * SFB_WIDTH + x;
    if ((x & 1) && width) { *p++ = color; --width; }
    volatile address* pairs = (volatile address*)p;
    const address pair = ((address)color << 32) | color;
    for (; width >= 8; width -= 8) {
        pairs[0] = pair;
        pairs[1] = pair;
        pairs[2] = pair;
        pairs[3] = pair;
        pairs += 4;
    }
    p = (volatile word*)pairs;
    while (width--) *p++ = color;
}

static void rect(int x, int y, int width, int height, int radius, word color) {
    for (int i = 0; i < height; ++i) {
        int edge = i < height - i ? i : height - i - 1;
        int inset = 0;
        if (edge < radius) {
            int v = radius - edge;
            while ((radius-inset)*(radius-inset) + v*v > radius*radius) ++inset;
        }
        span(x + inset, y + i, width - 2 * inset, color);
    }
}

// Five-bit scanlines for the lettering on the enclosure.
static const unsigned char glyphs[][7] = {
    {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{15,16,16,16,16,16,15},
    {30,17,17,17,17,17,30},{31,16,16,30,16,16,31},{31,16,16,30,16,16,16},
    {15,16,16,23,17,17,15},{17,17,17,31,17,17,17},{14,4,4,4,4,4,14},
    {7,2,2,2,2,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17},{17,25,25,21,19,19,17},{14,17,17,17,17,17,14},
    {30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},
    {15,16,16,14,1,1,30},{31,4,4,4,4,4,4},{17,17,17,17,17,17,14},
    {17,17,17,17,17,10,4},{17,17,17,21,21,27,17},{17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4},{31,1,2,4,8,16,31},
    {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},
    {30,1,1,14,1,1,30},{2,6,10,18,31,2,2},{31,16,16,30,1,1,30},
    {14,16,16,30,17,17,14},{31,1,2,4,8,8,8},{14,17,17,14,17,17,14},
    {14,17,17,15,1,1,14}
};

static void text(int x, int y, int size, int step, word color, const char* s) {
    for (; *s; ++s, x += step) {
        int c = *s;
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        if (c >= 'A' && c <= 'Z') c -= 'A';
        else if (c >= '0' && c <= '9') c = c - '0' + 26;
        else continue;
        for (int r = 0; r < 7; ++r)
            for (int col = 0; col < 5; ++col)
                if (glyphs[c][r] & (16u >> col)) rect(x+col*size, y+r*size, size, size, 0, color);
    }
}

#ifndef HOME_SCREEN
static void digit(int x, int y, word number, word active) {
    static const unsigned char masks[] = {63,6,91,79,102,109,125,7,127,111};
    static const unsigned char segments[][4] = {
        {6,0,32,8},{36,6,8,32},{36,42,8,32},{6,72,32,8},
        {0,42,8,32},{0,6,8,32},{6,36,32,8}
    };
    for (int i = 0; i < 7; ++i) {
        const unsigned char* p = segments[i];
        rect(x+p[0], y+p[1], p[2], p[3], 3,
             active && (masks[number] & (1u << i)) ? LIT : 0xff23443bu);
    }
}

#endif

static void label(volatile char* out, const char* value) {
    while (*value) *out++ = *value++;
    *out = 0;
}

static void element(word index, const char* role, const char* name, const char* id,
                    word x, word y, word w, word h, const char* value) {
    volatile struct Element* e = &DISPLAY->tree.items[index];
    label(e->role, role);
    label(e->label, name);
    label(e->id, id);
    label(e->value, value);
    e->x = x;
    e->y = y;
    e->width = w;
    e->height = h;
    e->enabled = 1;
    e->focused = 0;
}

static word hit(word index) {
    volatile struct Element* e = &DISPLAY->tree.items[index];
    return DISPLAY->x - e->x < e->width && DISPLAY->y - e->y < e->height;
}

#ifndef HOME_SCREEN
static void draw(word count, const char* title, word focused) {
    rect(0, 0, SFB_WIDTH, SFB_HEIGHT, 0, 0xff101817u);
    rect(8, 10, 304, 540, 30, 0xffa29f95u);
    rect(8, 6, 304, 537, 30, PAPER);
    for (int i = 0; i < 3; ++i) rect(30+i*10, 35, 7, 24, 3, i == 2 ? INK : ORANGE);
    text(70, 37, 3, 19, INK, "TALLY");
    text(238, 42, 2, 13, 0xff63655du, APP_VERSION == 1 ? "V01" : "V02");
    rect(26, 87, 268, 182, 20, 0xffc8c8bau);
    rect(26, 84, 268, 181, 20, INK);
    rect(33, 91, 254, 167, 14, LCD);
    text(52, 112, 2, 14, 0xff9ab79cu, "COUNT");
    for (int i = 0; i < 4; ++i) rect(221+8*i, 115, 5, 10, 1, LIT);
    rect(254, 118, 3, 4, 0, LIT);
    word number = count;
    char value[5];
    value[4] = 0;
    int pos = 4;
    for (int i = 3; i >= 0; --i) {
        const word unit = number % 10;
        const word visible = number || i == 3;
        digit(51 + 58*i, 151, unit, visible);
        if (visible) value[--pos] = (char)('0' + unit);
        number /= 10;
    }
    rect(26, 300, 164, 111, 23, 0xff7f4329u);
    rect(26, 294, 164, 109, 23, ORANGE);
    rect(79, 343, 58, 12, 4, INK);
    rect(102, 320, 12, 58, 4, INK);
    rect(202, 300, 92, 111, 22, 0xff858881u);
    rect(202, 294, 92, 109, 22, 0xffc9cdc4u);
    text(217, 343, 2, 13, INK, "RESET");
    if (title) {
        rect(26, 442, 212, 66, 13, focused ? ORANGE : 0xffa6aca2u);
        rect(29, 445, 206, 60, 11, focused ? LCD : 0xffdee1d7u);
        const word color = focused ? LIT : INK;
        text(41, 468, 2, 12, color, *title ? title : (focused ? "TYPE HERE" : "TAP TO NAME"));
        rect(247, 442, 47, 66, 13, INK);
        text(263, 464, 3, 18, PAPER, "X");
        element(3, "textfield", "Label", "title", 26, 442, 212, 66, title);
        DISPLAY->tree.items[3].focused = focused;
        element(4, "button", "Clear label", "clear", 247, 442, 47, 66, "");
    } else {
        rect(30, 448, 260, 2, 0, 0xffc8c9beu);
        text(31, 480, 2, 13, 0xff5c655eu, "WIN64SIM");
        for (int i = 0; i < 8; ++i) rect(204 + i*11, 474, 6, 26, 3, 0xffafb1a8u);
    }
    element(0, "statictext", "Count", "count", 33, 91, 254, 167, value + pos);
    element(1, "button", "Increment", "increment", 26, 294, 164, 117, "");
    element(2, "button", "Reset", "reset", 202, 294, 92, 117, "");
    DISPLAY->tree.count = title ? 5 : 3;
    DISPLAY->presented = DISPLAY->sequence;
}
#endif
