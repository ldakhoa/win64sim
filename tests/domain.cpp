// SPDX-License-Identifier: GPL-3.0-or-later
#include "darling/message.h"
#include "darling/simhost.h"
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

using namespace darling;
namespace {
#define CHECK(test) do { if (!(test)) { \
    std::fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #test); \
    std::exit(1); } } while (false)

template<size_t N> auto wire(const Word (&words)[N]) {
    return std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(words), sizeof words);
}

Word at(const Output& out, Word i) {
    CHECK((i + 1) * 4 <= out.size);
    return mach::get(out.bytes.data(), i * 4);
}

void drained(Ports& p, Word notices) {
    for (Word i = 0; i < max_tasks; ++i) p.terminate(i);
    const auto c = p.counts();
    CHECK(!c.tasks && !c.ports && !c.names && !c.queued && !c.reservations);
    CHECK(!c.mappings && !c.backings && c.notifications == notices);
}

Word send(Ports& p, Word id, Word destination, Word token) {
    const Word msg[]{19, 28, destination, 0, 0, 901, token};
    return p.send(id, wire(msg));
}

Word move(Ports& p, Word id, Word destination, Word receive) {
    const Word msg[]{0x80000013, 40, destination, 0, 0, 502, 1, receive, 0, 16 << 16};
    return p.send(id, wire(msg));
}

void transfer() {
    Ports p(2);
    const Word a = p.self(0), b = p.self(1), q = p.reply_port(0);
    CHECK(!p.insert(0, a, q, q, 20));
    CHECK(move(p, 0, q, q) == 0x1000000a);
    for (Word i = 0; i < 5; ++i) CHECK(!send(p, 0, peer, i));
    CHECK(move(p, 0, peer, q) == send_timeout);
    Word type;
    CHECK(!p.type(0, a, q, type) && type == 0x30000);
    Output out;
    for (Word i = 0; i < 5; ++i) CHECK(!p.receive(1, inbox, 2, 36, out));
    CHECK(!send(p, 0, q, 1)); // before transfer
    CHECK(!move(p, 0, peer, q));
    CHECK(!p.type(0, a, q, type) && type == 0x10000);
    CHECK(p.receive(0, q, 2, 36, out) == 0x10004002);
    CHECK(!send(p, 0, q, 2)); // while the receive right is in transit
    CHECK(p.receive(1, inbox, 6, 24, out) == 0x10004004 && at(out, 1) == 40);
    const Word local = p.reply_port(1); // force a distinct local name
    CHECK(!p.receive(1, inbox, 0x03000002, max_output, out));
    CHECK(at(out, 9) == (16 << 16) && at(out, 11) == 52 && at(out, 20) == 1);
    const Word imported = at(out, 7);
    CHECK(imported != q && imported != local && !p.type(1, b, imported, type) && type == 0x20000);
    CHECK(!send(p, 0, q, 3));
    p.terminate(0); // the DSQ region must outlive its creator
    for (Word i = 1; i <= 3; ++i) {
        CHECK(!p.receive(1, imported, 0x01000002, 40, out));
        CHECK(at(out, 6) == i && at(out, 9) == i - 1);
    }
    CHECK(!p.mod_refs(1, b, imported, 1, -1));
    drained(p, 0);
}

void backup(int mode) {
    Ports p(2);
    const Word a = p.self(0), q = p.reply_port(0), notify = p.reply_port(0);
    Word prior = ~0u, type = 0;
    CHECK(!p.insert(0, a, q, q, 20));
    CHECK(p.request_notification(0, a, q, 69, 1, notify, 21, prior) == 18);
    CHECK(!p.request_notification(0, a, q, 69, 0, notify, 21, prior) && !prior);
    CHECK(p.request_notification(0, a, q, 69, 0, notify, 21, prior) == 5);
    CHECK(!move(p, 0, peer, q));
    CHECK(!send(p, 0, q, 44));
    Output out;
    if (mode == 0) {
        CHECK(!p.receive(1, inbox, 2, 48, out));
        CHECK(!p.type(1, p.self(1), at(out, 7), type) && type == 0x20000);
    } else if (mode == 1) {
        CHECK(p.receive(1, inbox, 2, 24, out) == 0x10004004);
    }
    p.terminate(1); // an unread handoff also triggers the backup
    CHECK(p.counts().reservations == 0 && p.counts().queued == 2);
    CHECK(!send(p, 0, q, 45));
    CHECK(!p.receive(0, notify, 2, 48, out));
    CHECK(at(out, 0) == 0x80001200 && at(out, 5) == 69 && at(out, 6) == 1);
    CHECK(at(out, 7) == q && at(out, 9) == (16 << 16));
    CHECK(!p.type(0, a, q, type) && type == 0x30000);
    for (Word i = 44; i <= 45; ++i) CHECK(!p.receive(0, q, 2, 36, out) && at(out, 6) == i);
    CHECK(!p.mod_refs(0, a, q, 1, -1)); // one-shot backup consumed
    CHECK(send(p, 0, q, 46) == 0x10000003);
    drained(p, 1);
}

void watches() {
    Ports p(2);
    const Word a = p.self(0), notify = p.reply_port(0);
    Word prior = ~0u, type;
    CHECK(p.request_notification(0, 0, peer, 72, 0, notify, 21, prior) == 16);
    CHECK(p.request_notification(0, a, peer, 69, 0, notify, 21, prior) == 17);
    CHECK(p.request_notification(0, a, peer, 72, 0, peer, 21, prior) == 17);
    CHECK(p.request_notification(0, a, peer, 64, 0, notify, 21, prior) == 18);
    CHECK(!p.request_notification(0, a, peer, 72, 0, notify, 21, prior) && !prior);
    CHECK(!p.request_notification(0, a, peer, 72, 0, 0, 18, prior) && prior);
    CHECK(!p.type(0, a, prior, type) && type == 0x40000);
    CHECK(!p.request_notification(0, a, peer, 72, 0, prior, 18, prior) && !prior);
    CHECK(p.counts().reservations == 1);
    p.terminate(1);
    Output out;
    CHECK(!p.receive(0, notify, 2, 44, out));
    CHECK(at(out, 0) == 0x1200 && at(out, 5) == 72 && at(out, 7) == 1 && at(out, 8) == peer);
    CHECK(!p.type(0, a, peer, type) && type == 0x100000);
    CHECK(p.request_notification(0, a, peer, 72, 0, notify, 21, prior) == 4);
    CHECK(!p.request_notification(0, a, peer, 72, 1, notify, 21, prior));
    CHECK(!p.receive(0, notify, 2, 44, out) && at(out, 5) == 72);
    for (int i = 0; i < 3; ++i) CHECK(!p.deallocate(0, a, peer));
    CHECK(p.type(0, a, peer, type) == 15);
    drained(p, 2);
}

void deletion() {
    Ports p(2);
    Word task = p.self(0), prior;
    CHECK(!p.request_notification(0, task, peer, 72, 0, inbox, 21, prior));
    CHECK(!p.deallocate(0, task, peer));
    Output out;
    CHECK(!p.receive(0, inbox, 2, 44, out) && at(out, 5) == 65 && at(out, 8) == peer);
    drained(p, 1);
}

Word special(Ports& p, Word id, Word reply) {
    const Word msg[]{0x1513, 36, p.self(id), reply, 0, 3409, 0, 1, 4};
    Output out;
    CHECK(!p.send(id, wire(msg)));
    CHECK(!p.receive(id, reply, 2, 48, out));
    CHECK(at(out, 5) == 3509 && at(out, 9) == (17 << 16));
    return at(out, 7);
}

void restart() {
    Ports p(2);
    CHECK(!p.reactivate(1) && !p.reactivate(2) && !p.reactivate(max_tasks));
    const Word old = p.reply_port(1);
    CHECK(old && !move(p, 1, peer, old));
    p.terminate(1);
    CHECK(!p.reactivate(1)); // a live message still owns the receive right
    Output out;
    CHECK(!p.receive(0, inbox, 2, 48, out));
    CHECK(!p.reactivate(1)); // the other task now owns it
    CHECK(!p.mod_refs(0, p.self(0), at(out, 7), 1, -1));
    CHECK(p.reactivate(1) && !p.reactivate(1));
    const Word name = p.reply_port(1);
    CHECK(name && name != old);
    CHECK(send(p, 0, peer, 99) != 0); // no implicit peer alias after restart
    CHECK(p.receive(1, old, 2, 36, out) == 0x10004002);
    for (int i = 0; i < 100; ++i) {
        p.terminate(1);
        CHECK(p.reactivate(1) && p.reply_port(1));
    }
    drained(p, 0);
}

void handshake(bool wrong) {
    Ports p(max_tasks);
    SimHost host(p);
    CHECK(!host.ready(p) && !host.pump(p));
    const Word reply = p.reply_port(0), bootstrap = special(p, 0, reply);
    CHECK(bootstrap && !special(p, 1, p.reply_port(1)));
    Word req[]{0x1513, 24, bootstrap, reply, 0, wrong ? 707u : 708u};
    CHECK(!p.send(0, wire(req)));
    if (wrong) {
        bool rejected = false;
        try { host.pump(p); } catch (const std::runtime_error&) { rejected = true; }
        CHECK(rejected && !host.ready(p));
        drained(p, 0);
        return;
    }
    Output out;
    CHECK(host.pump(p) && !host.ready(p));
    CHECK(!p.receive(0, reply, 2, 48, out) && at(out, 5) == 808 && at(out, 9) == (16 << 16));
    const Word domain = at(out, 7), task = p.self(0);
    CHECK(!p.insert(0, task, domain, domain, 20));
    Word set[]{0x80001513, 52, task, reply, 0, 3410, 1, domain, 0, 19 << 16, 0, 1, 4};
    CHECK(!p.send(0, wire(set)) && host.ready(p));
    CHECK(!p.receive(0, reply, 2, 44, out) && at(out, 8) == 0);
    CHECK(p.inherit(1, 0, 0) && !p.inherit(1, 0, 0));
    CHECK(!send(p, 1, special(p, 1, p.reply_port(1)), 7));
    CHECK(!p.receive(0, domain, 2, 36, out) && at(out, 6) == 7);
    const Word job = p.reply_port(0);
    Word prior;
    CHECK(!p.insert(0, task, job, job, 20));
    CHECK(!p.request_notification(0, task, job, 69, 0, domain, 21, prior));
    const Word second = p.reply_port(0);
    CHECK(!p.insert(0, task, second, second, 20));
    CHECK(!p.request_notification(0, task, second, 69, 0, domain, 21, prior));
    const auto plan = p.managed(0);
    CHECK(plan.size() == 2 && plan[0] == job && plan[1] == second);
    CHECK(!p.demand(0));
    CHECK(!send(p, 0, job, 8) && p.demand(0));
    CHECK(p.demand(0, job) && !p.demand(0, second) && !p.demand(0, inbox));
    CHECK(!p.receive(0, job, 2, 36, out) && at(out, 6) == 8 && !p.demand(0));
    drained(p, 0);
}
} // namespace

int main() {
    transfer();
    for (int i = 0; i < 3; ++i) backup(i);
    watches();
    deletion();
    handshake(false);
    handshake(true);
    restart();
    std::puts("Mach receive handoff, inherited domain, demand and death notifications passed");
}
