// SPDX-License-Identifier: GPL-3.0-or-later
// Independent diagnostic home screen. All lookup, request, validation,
// drawing and accessibility work runs in the ARM64 process.
#include "../guest/bootstrap.h"
#include "../runtime/kernel.h"

// The foreground application and manager use the lower 8 KiB. Keep our
// suspended display state in the other half of the shared service page.
static inline volatile word* home_page(void) { return PAGE + 2048; }
#undef PAGE
#define PAGE (home_page())
#define HOME_SCREEN 1
#define APP_VERSION 1
#include "display.h"

static void draw_home(word proof) {
    char code[9];
    code[8] = 0;
    for (word i = 0; i < 8; ++i) {
        code[7-i] = "0123456789ABCDEF"[proof & 15];
        proof >>= 4;
    }
    rect(0, 0, SFB_WIDTH, SFB_HEIGHT, 0, 0xff101817u);
    rect(8, 10, 304, 540, 30, 0xff47655cu);
    rect(8, 6, 304, 537, 30, LCD);
    for (int i = 0; i < 3; ++i) rect(30+i*10, 35, 7, 24, 3, i == 2 ? PAPER : LIT);
    text(70, 39, 3, 19, PAPER, "WIN64SIM");
    rect(267, 40, 14, 14, 7, LIT);
    text(30, 102, 8, 48, PAPER, "HOME");
    text(31, 180, 2, 13, LIT, "ARM64 FIXTURE");
    rect(26, 229, 268, 178, 18, PAPER);
    for (int i = 0; i < 2; ++i) {
        int y = 248 + 43*i;
        rect(41, y, 25, 25, 6, LCD);
        rect(47, y+6, 13, 13, 6, LIT);
        text(80, y+6, 2, 13, INK, i ? "SCALE" : "ECHO");
        text(205, y+6, 2, 13, LCD, "READY");
    }
    rect(41, 334, 237, 2, 0, 0xffc8c9beu);
    text(42, 361, 2, 13, LCD, "REPLY");
    text(127, 357, 3, 19, INK, code);
    rect(26, 435, 268, 76, 18, 0xff84452cu);
    rect(26, 430, 268, 74, 18, ORANGE);
    text(91, 457, 3, 20, INK, "REFRESH");

    element(0, "statictext", "Echo", "echo", 41, 248, 237, 25, "Ready");
    element(1, "statictext", "Scale", "scale", 41, 291, 237, 25, "Ready");
    element(2, "statictext", "Service reply", "reply", 41, 351, 237, 36, code);
    element(3, "button", "Refresh", "refresh", 26, 430, 268, 81, "");
    DISPLAY->tree.count = 4;
    DISPLAY->presented = DISPLAY->sequence;
}

int main(void) {
    const word task = task_self_trap(), reply = port(-26, 0, 0, 0, 0);
    word bp, service[2], packet[72];
    CHECK(!get_bootstrap(task, reply, &bp) && bp, 61);
    word own = new_receive(task);
    CHECK(own && !port(-21, task, own, own, 20), 62);
    CHECK(!bootstrap_call(bp, reply, REGISTER, CLIENT, &own), 63);
    CHECK(!bootstrap_call(bp, reply, LOOK_UP, ECHO, &service[0]), 64);
    CHECK(!bootstrap_call(bp, reply, LOOK_UP, SCALE, &service[1]), 65);
    CHECK(service[0] && service[1] && service[0] != service[1], 66);
    for (;;) {
        const word op = PAGE[4] == 1 ? 929 : 920;
        // Apply hit testing to the guest's last published element.
        if (PAGE[4] == 2 && !hit(3)) PAGE[0] = PAGE[7];
        PAGE[7] = PAGE[0];
        word n = PAGE[0];
        for (word i = 0; i < 2; ++i) {
            header(packet, 0x1513, service[i], reply, op, n);
            CHECK(!message(packet, AUDIT | 3, 28, sizeof packet, reply, 0), 67);
            CHECK(packet[1] == 28 && packet[5] == op + 100 && audit_pid(packet) == i + 3, 68);
            CHECK(packet[6] == (i ? n * 3 : n + 13), 69);
            n = packet[6];
        }
        if (op == 929) break;
        CHECK(DISPLAY->slot < SFB_SLOTS && DISPLAY->sequence, 70);
        PAGE[3] = n;
        draw_home(n);
        CHECK(message(packet, 2, 0, sizeof packet, own, 0) == 0x10004005, 71);
        CHECK(PAGE[4] == 1 || PAGE[4] == 2 || PAGE[4] == 3, 72);
    }
    PAGE[5] = PAGE[3] ^ 0xdead0000u;
    return 0;
}
