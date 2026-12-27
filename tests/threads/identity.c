// SPDX-License-Identifier: GPL-3.0-or-later
#include "thread.h"

static thread_t original;
static int *error;
static key_t key;
static unsigned value = 83;

__attribute__((constructor))
static void setup(void) {
    original = pthread_self();
    error = __error();
    if (!original || !error || !pthread_main_np() ||
        slots()[0] != (address)original || slots()[1] != (address)error ||
        slots()[766] != 1 || pthread_key_create(&key, 0) || key != 256 ||
        pthread_getspecific(key) || pthread_setspecific(key, &value)) return;
    *error = 123;
}

int main(void) {
    CHECK(original == pthread_self() && pthread_main_np(), 151);
    CHECK(error == __error() && *error == 123, 152);
    CHECK(pthread_getspecific(key) == &value && slots()[key] == (address)&value, 153);
    CHECK(pthread_setspecific(1, &key) == 22 && !pthread_getspecific(1), 154);
    CHECK(pthread_setspecific(~0ul, &key) == 22 && pthread_key_delete(key + 1) == 22, 155);
    CHECK(!pthread_key_delete(key) && pthread_key_delete(key) == 22, 156);
    CHECK(!pthread_getspecific(key) && pthread_setspecific(key, &value) == 22, 157);
    key_t other[32];
    for (unsigned i = 0; i < 32; ++i) {
        CHECK(!pthread_key_create(&other[i], 0) && other[i] == 256 + i, 158);
        CHECK(!pthread_getspecific(other[i]) && !pthread_setspecific(other[i], &other[i]), 159);
    }
    key_t sentinel = 9;
    CHECK(pthread_key_create(&sentinel, 0) == 35 && sentinel == 9, 160);
    for (unsigned i = 0; i < 32; ++i) {
        CHECK(pthread_getspecific(other[i]) == &other[i], 161);
        CHECK(!pthread_key_delete(other[i]), 162);
    }
    CHECK(pthread_key_create(0, 0) == 22 && *error == 123, 163);
    const address top = (address)pthread_get_stackaddr_np(original);
    const address size = pthread_get_stacksize_np(original);
    CHECK(size && top > (address)&sentinel && (address)&sentinel >= top - size, 164);
    CHECK(!pthread_get_stackaddr_np(0) && !pthread_get_stacksize_np((void *)3), 165);
    unsigned char bytes[12];
    CHECK(_platform_memset(bytes, 0x161, sizeof bytes) == bytes, 166);
    CHECK(_platform_memmove(bytes, "abcdef", 6) == bytes, 167);
    CHECK(_platform_memmove(bytes + 2, bytes, 6) == bytes + 2, 168);
    CHECK(!_platform_memcmp(bytes, "ababcdefaaaa", 12), 169);
    CHECK(_platform_memmove(bytes, bytes + 2, 6) == bytes, 170);
    CHECK(!_platform_memcmp(bytes, "abcdef", 6) && _platform_memcmp(bytes, "z", 1) < 0, 171);
    CHECK(!_platform_memmove(0, 0, 0) && !_platform_memcmp(0, 0, 0), 172);
    CHECK(munmap(3, 1) == -1 && *error == 22 && *(__error()) == 22, 173);
    static const char out[] = "main=1 tsd=ok keys=32 platform=ok\n";
    CHECK(trap(4, 1, (address)out, sizeof out - 1, 0, 0, 0, 0, 0) == sizeof out - 1, 174);
    return 43;
}
