// SPDX-License-Identifier: GPL-3.0-or-later
#include "mach.h"

// Block on a fresh port while an independent message stays in our inbox.
int main(void) {
    word msg[12], receive = port(-26, 0, 0, 0, 0);
    return message(msg, 2, 0, 36, receive, 0) == 0x10004005 ? 0 : 90;
}
