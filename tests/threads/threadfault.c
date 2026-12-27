// SPDX-License-Identifier: GPL-3.0-or-later
#include "thread.h"

static void *bad(void *arg) {
    *(volatile address *)arg = 1;
    return arg;
}

int main(void) {
    thread_t thread = (void *)77;
    key_t key = 9;
    CHECK(pthread_create(&thread, 0, 0, 0) == 22 && thread == (void *)77, 211);
    CHECK(pthread_create(&thread, &key, bad, 0) == 45 && thread == (void *)77, 212);
    CHECK(pthread_key_create(&key, (void (*)(void *))&key) == 22 && key == 9, 213);
    CHECK(!pthread_create(&thread, 0, bad, (void *)3), 214);
    CHECK(pthread_join(thread, (void **)3) == 22, 215);
    pthread_join(thread, 0);
    return 216; // the failed worker must be reported by arm64host
}
