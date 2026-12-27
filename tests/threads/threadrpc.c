// SPDX-License-Identifier: GPL-3.0-or-later
#include "thread.h"

static void *receive(void *arg) {
    word target = *(word *)arg, msg[12];
    if (port(-28, 0, 0, 0, 0) != 0x203 ||
        message(msg, 2, 0, 36, target, 0) || msg[5] != 210 || msg[6] != PAGE[0]) return 0;
    PAGE[2] = msg[6] + 1;
    return arg;
}

static void *check_again(void *arg) {
    return port(-28, 0, 0, 0, 0) == 0x203 ? arg : 0;
}

int main(void) {
    word task = port(-28, 0, 0, 0, 0), name = 0, msg[12];
    CHECK(task && !port(-16, task, 1, (address)&name, 0), 201);
    CHECK(!port(-21, task, name, name, 20), 202);
    thread_t thread;
    CHECK(!pthread_create(&thread, 0, receive, &name), 203);
    // The test interrupts this receive only after observing both waiters.
    CHECK(message(msg, 2, 0, 36, INBOX, 0) == 0x10004005, 204);
    PAGE[1] = 1;
    if (PAGE[0] == 0) return 0; // shutdown with the other channel still waiting
    CHECK(task == port(-28, 0, 0, 0, 0), 205);
    header(msg, 19, name, 0, 210, PAGE[0]);
    CHECK(!message(msg, 1, 28, 0, 0, 0), 206);
    void *answer = 0;
    CHECK(!pthread_join(thread, &answer) && answer == &name, 207);
    CHECK(!pthread_create(&thread, 0, check_again, &task), 208);
    CHECK(!pthread_join(thread, &answer) && answer == &task, 209);
    PAGE[3] = PAGE[2] + 1;
    return 0;
}
