// SPDX-License-Identifier: GPL-3.0-or-later
#include "darling/ports.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace darling;
namespace {
// Do not use assert here. These also run in the Release workflow.
#define CHECK(test) do { if (!(test)) { \
    std::fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #test); \
    std::exit(1); } } while (false)

Word send(Ports& p, Word task, Word dest, Word bits, Word local, Word id) {
    Word words[]{bits, 28, dest, local, 0, id, id + 1000};
    return p.send(task, {reinterpret_cast<const uint8_t*>(words), sizeof words});
}

Word at(const Output& out, Word index) {
    Word value;
    CHECK((index + 1) * sizeof value <= out.size);
    std::memcpy(&value, out.bytes.data() + sizeof value * index, sizeof value);
    return value;
}

void drained(const Ports& p, Word notifications) {
    const auto c = p.counts();
    CHECK(!c.tasks && !c.ports && !c.names && !c.queued);
    CHECK(c.notifications == notifications);
}

void lifetime() {
    Ports p(1);
    const Word task = p.self(0);
    Word name = 0, type = 0;
    CHECK(p.allocate(0, 0, 1, name) == 16);
    CHECK(p.allocate(0, task, 2, name) == 4);
    CHECK(p.allocate(0, task, 1, name) == 0);
    CHECK(p.deallocate(0, task, name) == 17);
    CHECK(p.insert(0, task, name, name, 20) == 0);
    CHECK(p.type(0, task, name, type) == 0 && type == 0x30000);
    CHECK(p.mod_refs(0, task, name, 0, 3) == 0);
    CHECK(p.mod_refs(0, task, name, 0, -5) == 18);
    CHECK(p.mod_refs(0, task, name, 0, 65535) == 19);
    CHECK(p.mod_refs(0, task, name, 0, -3) == 0);
    CHECK(p.mod_refs(0, task, name, 1, -1) == 0);
    CHECK(p.type(0, task, name, type) == 0 && type == 0x100000);
    CHECK(send(p, 0, name, 19, 0, 1) == 0x10000003);
    CHECK(p.deallocate(0, task, name) == 0);
    CHECK(p.type(0, task, name, type) == 15);
    for (Word i = 0; i < 2 * DSQ_SLOTS; ++i) {
        Word next = p.reply_port(0);
        CHECK(next != 0 && next != name);
        CHECK(p.mod_refs(0, task, next, 1, -1) == 0);
        name = next;
    }
    for (Word i = 1; i < DSQ_SLOTS; ++i) CHECK(p.reply_port(0) != 0);
    CHECK(p.reply_port(0) == 0);
    p.terminate(0);
    drained(p, 0);
}

void queue() {
    Ports p(2);
    Output out;
    CHECK(p.receive(1, peer, 2, 64, out) == 0x10004002);
    CHECK(p.receive(1, inbox, 2, 64, out) == receive_timeout);
    CHECK(p.send(0, {}) == invalid_data);
    CHECK(send(p, 0, peer, 0x80000013, 0, 0) == 0x10000010);
    CHECK(send(p, 0, peer, 0x1513, peer, 0) == 0x10000009);
    CHECK(send(p, 0, inbox, 19, 0, 0) == 0x10000003);
    for (Word i = 0; i < 5; ++i) CHECK(send(p, 0, peer, 19, 0, i) == 0);
    CHECK(send(p, 0, peer, 19, 0, 6) == send_timeout);
    CHECK(p.receive(1, inbox, 6, 24, out) == 0x10004004 && at(out, 1) == 28);
    CHECK(p.counts().queued == 5);
    for (Word i = 0; i < 5; ++i) {
        CHECK(p.receive(1, inbox, 0x1000002, 40, out) == 0);
        CHECK(out.size == 40 && at(out, 0) == 0x1100 && at(out, 3) == inbox);
        CHECK(at(out, 5) == i && at(out, 6) == i + 1000);
        CHECK(at(out, 7) == 0 && at(out, 8) == 12 && at(out, 9) == i);
    }
    CHECK(send(p, 1, inbox, 20, 0, 6) == 0);
    CHECK(p.receive(1, inbox, 2, 16, out) == 0x10004004 && !out.size);
    CHECK(p.receive(1, inbox, 2, 36, out) == receive_timeout);
    // The sender's exit cannot invalidate an already queued body.
    CHECK(send(p, 0, peer, 19, 0, 7) == 0);
    p.terminate(0);
    CHECK(p.receive(1, inbox, 2, 36, out) == 0 && at(out, 5) == 7);
    p.terminate(1);
    drained(p, 0);
}

void pressure(bool deliver, bool drop_port) {
    Ports p(2);
    const Word name = p.reply_port(0);
    // A rejected send cannot leave a reservation on the reply port.
    for (Word i = 0; i < 5; ++i) CHECK(send(p, 0, peer, 19, 0, i) == 0);
    CHECK(send(p, 0, peer, 0x1513, name, 41) == send_timeout);
    Output out;
    for (Word i = 0; i < 5; ++i) CHECK(p.receive(1, inbox, 2, 36, out) == 0);
    CHECK(send(p, 0, peer, 0x1513, name, 41) == 0);
    CHECK(p.receive(1, inbox, 2, 36, out) == 0);
    const Word once = at(out, 2);
    // Fill the entire server node pool across different ports, not just a
    // single port's five ordinary messages. Leave a reply outstanding.
    for (Word i = 0; i < DSQ_SNODES - 1; ++i)
        CHECK(send(p, 0, p.reply_port(0), 20, 0, i) == 0);
    const Word extra = p.reply_port(0);
    CHECK(send(p, 0, extra, 20, 0, 99) == send_timeout);
    if (drop_port) {
        CHECK(p.mod_refs(0, p.self(0), name, 1, -1) == 0);
        CHECK(send(p, 1, once, 18, 0, 42) == 0x10000003);
        CHECK(send(p, 0, extra, 20, 0, 99) == 0);
    } else if (deliver) {
        CHECK(send(p, 1, once, 18, 0, 42) == 0);
    }
    p.terminate(1);
    CHECK(p.counts().queued == DSQ_SNODES);
    if (!drop_port) {
        CHECK(p.receive(0, name, 2, 36, out) == 0);
        CHECK(at(out, 5) == (deliver ? 42u : 71u));
        CHECK(send(p, 0, extra, 20, 0, 99) == 0);
    }
    p.terminate(0);
    drained(p, !deliver && !drop_port);
}

void reply(bool receive, bool abandon) {
    Ports p(2);
    Word name = p.reply_port(0);
    CHECK(send(p, 0, peer, 0x1513, name, 41) == 0);
    Output out;
    if (receive) {
        CHECK(p.receive(1, inbox, 2, 36, out) == 0);
        CHECK(at(out, 0) == 0x1112 && at(out, 5) == 41);
        Word once = at(out, 2), type = 0;
        CHECK(p.type(1, p.self(1), once, type) == 0 && type == 0x40000);
        CHECK(send(p, 1, once, 19, 0, 42) == 0x10000003);
        if (!abandon) {
            CHECK(send(p, 1, once, 18, 0, 42) == 0);
            CHECK(send(p, 1, once, 18, 0, 43) == 0x10000003);
        }
    }
    p.terminate(1);
    p.terminate(1);
    CHECK(p.receive(0, name, 2, 36, out) == 0);
    CHECK(at(out, 0) == 0x1200 && at(out, 3) == name);
    CHECK(at(out, 5) == (abandon ? 71u : 42u));
    CHECK(p.receive(0, name, 2, 36, out) == receive_timeout);
    p.terminate(0);
    drained(p, abandon);
}
} // namespace

int main() {
    lifetime();
    queue();
    reply(true, false);
    reply(true, true);
    reply(false, true);
    pressure(true, false);
    pressure(false, false);
    pressure(false, true);
    std::puts("Mach rights, FIFO, sequence trailers, delivery and teardown passed");
}
