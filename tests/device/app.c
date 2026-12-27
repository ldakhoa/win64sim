// SPDX-License-Identifier: GPL-3.0-or-later
// Self-built .app. Registration, identity and the event loop run on ARM64.
#include "../guest/bootstrap.h"
#include "../runtime/kernel.h"
#include "display.h"

static int length(const volatile char* s) {
    for (int i = 0; i <= SFB_TEXT; ++i) {
        const char c = s[i];
        if (!c) return i;
        if (c != ' ' && !(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'z') &&
            !(c >= 'A' && c <= 'Z')) return -1;
    }
    return -1;
}

int main(void) {
    const word task = task_self_trap(), reply = port(-26, 0, 0, 0, 0);
    word bp, packet[72];
    CHECK(!get_bootstrap(task, reply, &bp) && bp, 51);
    word own = new_receive(task);
    CHECK(own && !port(-21, task, own, own, 20), 52);
    const word extended = PAGE[7];
    CHECK(!bootstrap_call(bp, reply, REGISTER, extended ? "org.win64sim.front" : CLIENT, &own), 53);
    // The same program can run alone or alongside the permanent Home task.
    PAGE[2] = APP_VERSION;
    PAGE[3] = PAGE[0] ^ 0xb007c0deu ^ APP_VERSION;
    word count = DISPLAY->document.count, focused = 0;
    char title[SFB_TEXT + 1];
    int used = length(DISPLAY->document.title);
    CHECK(count < 10000 && used >= 0 && extended <= 1, 57);
    for (int i = 0; i <= used; ++i) title[i] = DISPLAY->document.title[i];
    for (;;) {
        CHECK(DISPLAY->slot < SFB_SLOTS && DISPLAY->sequence, 55);
        DISPLAY->document.count = count;
        for (int i = 0; i <= SFB_TEXT; ++i) DISPLAY->document.title[i] = i < used ? title[i] : 0;
        draw(count, extended ? title : 0, focused);
        CHECK(message(packet, 2, 0, sizeof packet, own, 0) == 0x10004005, 54);
        if (PAGE[4] == 1) break;
        if (PAGE[4] == 4) {
            const int n = length(DISPLAY->text);
            CHECK(extended && focused && n > 0 && used + n <= SFB_TEXT, 58);
            for (int i = 0; i < n; ++i) title[used++] = DISPLAY->text[i];
            title[used] = 0;
            continue;
        }
        CHECK(PAGE[4] == 2 && DISPLAY->x < SFB_WIDTH && DISPLAY->y < SFB_HEIGHT, 56);
        if (hit(1)) count = (count + 1) % 10000;
        if (hit(2)) count = 0;
        focused = extended && hit(3);
        if (extended && hit(4)) {
            used = 0;
            title[0] = 0;
            focused = 1;
        }
    }
    PAGE[5] = PAGE[3] ^ 0xdead0000u;
    return 0;
}
