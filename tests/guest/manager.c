// SPDX-License-Identifier: GPL-3.0-or-later
// A small ARM64 service manager. The host does not parse service names
// or answer any check-in, registration or lookup request.
#include "bootstrap.h"
#ifdef RUNTIME
#include "../runtime/kernel.h"
#define MANAGER_SELF() task_self_trap()
#else
#define MANAGER_SELF() port(-28, 0, 0, 0, 0)
#endif

#ifdef DEVICE
#define JOBS 2
#else
#define JOBS 1
#endif
#define SLOTS (JOBS + 4)
struct service {
    char name[128];
    word endpoint, owner;
};

static word valid_name(const char* name) {
    if (!name[0]) return 0;
    for (word i = 1; i < 128; ++i) if (!name[i]) return 1;
    return 0;
}

static void copy_name(char* dst, const char* src) {
    for (word i = 0; i < 128; ++i) {
        dst[i] = src[i];
        if (!src[i]) return;
    }
}

static word same_name(const char* a, const char* b) {
    for (word i = 0; i < 128; ++i) {
        if (a[i] != b[i]) return 0;
        if (!a[i]) return 1;
    }
    return 0;
}

static word find_name(const struct service* services, const char* name) {
    for (word i = 0; i < SLOTS; ++i)
        if (services[i].endpoint && same_name(services[i].name, name)) return i;
    return SLOTS;
}

static word send_status(word reply, word id, word status) {
    word m[9];
    header(m, 18, reply, 0, id + 100, 0);
    m[1] = 36;
    m[7] = 1;
    m[8] = status;
    return message(m, 1, m[1], 0, 0, 0);
}

static word send_port(word reply, word id, word name) {
    word m[16];
    header(m, 0x80000012, reply, 0, id + 100, 1);
    m[1] = id == CHECK_IN ? 64 : 40;
    descriptor(m + 7, name, id == CHECK_IN ? 16 : 19);
    m[10] = 0;
    m[11] = 1;
    m[12] = m[13] = m[14] = m[15] = 0;
    return message(m, 1, m[1], 0, 0, 0);
}

static word register_name(struct service* services, word task, word domain,
                          word pid, const char* name, word endpoint) {
    if (!endpoint || endpoint == ~0u) return 4;
    if (find_name(services, name) != SLOTS) return NAME_IN_USE;
    word free_slot = SLOTS;
    for (word i = JOBS; i < SLOTS; ++i) {
        if (services[i].endpoint == endpoint) return NAME_IN_USE;
        if (!services[i].endpoint && free_slot == SLOTS) free_slot = i;
    }
    if (free_slot == SLOTS) return BAD_COUNT;
    if (watch_port(task, endpoint, 72, domain)) return 4;
    copy_name(services[free_slot].name, name);
    services[free_slot].endpoint = endpoint;
    services[free_slot].owner = pid;
    return 0;
}

static word request(word* m, word task, word domain, struct service* services, word pid) {
    const word id = m[5], reply = m[2];
    const word reg = id == REGISTER;
    const word size = reg ? 184u : id == CHECK_IN ? 168u : 188u;
    if (id != CHECK_IN && id != LOOK_UP && !reg) return send_status(reply, id, (word)-303);
    const word start = reg ? 12u : 8u;
    const char* name = (const char*)(m + start);
    word status = 0;
    if (m[1] != size || m[0] != (reg ? 0x80001112u : 0x1112u) ||
        (reg && (m[6] != 1 || m[9] != (17 << 16))) ||
        m[start - 2] || m[start - 1] != 1 || !valid_name(name)) status = (word)-304;
    if (!status) {
        for (word i = start + 32; i < size/4; ++i)
            if (m[i]) status = 4; // no per-PID, instance or flag selectors
    }
    if (reg) {
        if (!status) status = register_name(services, task, domain, pid, name, m[7]);
        // Each successful copyin contributed a send reference.
        if (status && m[0] == 0x80001112u && m[1] >= 40 && m[6] == 1 &&
            m[9] == (17 << 16) && m[7] && m[7] != ~0u && port(-18, task, m[7], 0, 0)) return 1;
        return send_status(reply, id, status);
    }
    if (status) return send_status(reply, id, status);
    const word index = find_name(services, name);
    if (index == SLOTS) return send_status(reply, id, UNKNOWN_SERVICE);
    if (id == CHECK_IN) {
        // The audit PID selects exactly one declared job and generation.
        if (index >= JOBS || (pid != 3 + index && pid != 3 + index + JOBS))
            return send_status(reply, id, NOT_PRIVILEGED);
        if (services[index].owner) return send_status(reply, id, SERVICE_ACTIVE);
        if (send_port(reply, id, services[index].endpoint)) return 1;
        services[index].owner = pid;
        return 0;
    }
    return send_port(reply, id, services[index].endpoint);
}

int main(void) {
    word m[72], parent, type;
    const word task = MANAGER_SELF(), reply = port(-26, 0, 0, 0, 0);
    CHECK(!get_bootstrap(task, reply, &parent) && parent, 11);
    header(m, 0x1513, parent, reply, 708, 0);
    m[1] = 24;
    CHECK(!message(m, 3, 24, sizeof m, reply, 0), 12);
    CHECK(m[0] == 0x80001200 && m[1] == 40 && m[5] == 808 && m[6] == 1 && m[9] == (16 << 16), 13);
    const word domain = m[7];
    CHECK(!port(-76, task, domain, (address)&type, 0) && type == 0x20000, 14);
    CHECK(!port(-21, task, domain, domain, 20) && !port(-18, task, parent, 0, 0), 15);

    struct service services[SLOTS];
    for (word i = 0; i < SLOTS; ++i) services[i].endpoint = services[i].owner = 0;
    copy_name(services[0].name, ECHO);
#ifdef DEVICE
    copy_name(services[1].name, SCALE);
#endif
    for (word i = 0; i < JOBS; ++i) {
        const word job = new_receive(task);
        services[i].endpoint = job;
        CHECK(job && !port(-21, task, job, job, 20), 16);
        CHECK(!watch_port(task, job, 69, domain), 17);
    }
    CHECK(!set_bootstrap(task, reply, domain), 18);

    word client_gone = 0, returned = 0;
    for (;;) {
        word result = message(m, AUDIT | 2, 0, sizeof m, domain, 0);
#ifdef DEVICE
        // A supervisor with no live app can close this idle domain.
        if (result == 0x10004005 && PAGE[6] == 0x53544f50) {
            PAGE[6] = 0;
            break;
        }
#endif
        CHECK(!result, 19);
        const word sender = audit_pid(m);
        CHECK(sender != ~0u && m[3] == domain, 20);
        if (sender) {
            CHECK(m[2] && !request(m, task, domain, services, sender), 21);
        } else if (m[5] == 69) {
            // Return exactly the receive right for the exiting service.
            const word job = m[7];
            word index = 0;
            while (index < JOBS && services[index].endpoint != job) ++index;
            CHECK(index < JOBS, 31);
            CHECK(m[0] == 0x80001200 && m[1] == 40 && m[6] == 1 && job, 22);
            CHECK(m[9] == (16 << 16) && services[index].owner, 23);
            CHECK(!port(-76, task, job, (address)&type, 0) && type == 0x30000, 24);
            services[index].owner = 0;
            ++returned;
            CHECK(!watch_port(task, job, 69, domain), 25);
        } else if (m[5] == 72) {
            CHECK(m[0] == 0x1200 && m[1] == 36 && !m[6] && m[7] == 1, 26);
            word i = JOBS;
            while (i < SLOTS && services[i].endpoint != m[8]) ++i;
            CHECK(i < SLOTS && m[8], 27);
            if (services[i].owner == 2 && same_name(services[i].name, CLIENT)) client_gone = 1;
            CHECK(!port(-18, task, m[8], 0, 0) && !port(-18, task, m[8], 0, 0), 28);
            CHECK(port(-76, task, m[8], (address)&type, 0) == 15, 29);
            services[i].endpoint = 0;
        } else return 30;
        if (client_gone) {
            word i = 0;
            while (i < JOBS && !services[i].owner) ++i;
            if (i != JOBS) continue;
            while (i < SLOTS && !services[i].endpoint) ++i;
            if (i == SLOTS) break;
        }
    }
    PAGE[1] = returned;
    return 0;
}
