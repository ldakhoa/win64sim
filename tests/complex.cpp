// SPDX-License-Identifier: GPL-3.0-or-later
#include "darling/message.h"
#include "darling/ports.h"
#include <cstdio>
#include <cstdlib>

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

void drained(Ports& p, Word notifications = 0) {
    p.terminate(0);
    p.terminate(1);
    const auto c = p.counts();
    CHECK(!c.tasks && !c.names && !c.ports && !c.queued && !c.mappings && !c.backings);
    CHECK(c.notifications == notifications);
}

void rollback() {
    Ports p(2);
    const Word task = p.self(0), other = p.self(1), a = p.reply_port(0);
    Word type;
    CHECK(!p.insert(0, task, a, a, 20));
    Word msg[]{0x80000013, 52, peer, 0, 0, 5, 2, a, 0, 17 << 16, a, 0, 17 << 16};
    CHECK(p.send(0, wire(msg)) == 0x1000000a); // two moves with only one uref
    msg[12] = 16 << 16;
    CHECK(p.send(0, wire(msg)) == 0x1000000f); // MOVE_RECEIVE must travel alone
    msg[12] = 21 << 16;
    msg[10] = 0xdead;
    CHECK(p.send(0, wire(msg)) == 0x1000000a);
    msg[10] = a;
    CHECK(!p.counts().queued);
    Word plain[]{19, 24, peer, 0, 0, 6};
    for (int i = 0; i < 5; ++i) CHECK(!p.send(0, wire(plain)));
    for (Word i = 0; i < DSQ_SNODES + 3; ++i) CHECK(p.send(0, wire(msg)) == send_timeout);
    CHECK(!p.type(0, task, a, type) && type == 0x30000);
    Output out;
    for (int i = 0; i < 5; ++i) CHECK(!p.receive(1, inbox, 2, 32, out));
    CHECK(!p.send(0, wire(msg)));
    CHECK(!p.type(0, task, a, type) && type == 0x20000);
    CHECK(p.receive(1, inbox, 6, 40, out) == 0x10004004 && at(out, 1) == 52);
    CHECK(p.counts().queued == 1);
    CHECK(!p.receive(1, inbox, 2, 60, out));
    CHECK(at(out, 0) == 0x80001100 && at(out, 9) == (17 << 16) && at(out, 12) == (18 << 16));
    const Word sent = at(out, 7), once = at(out, 10);
    CHECK(sent != once && !p.type(1, other, sent, type) && type == 0x10000);
    CHECK(!p.type(1, other, once, type) && type == 0x40000);
    // Copy a normal right twice, transfer the existing send-once right,
    // and verify that the normal names merge with the original receiver.
    Word back[]{0x80000013, 64, peer, 0, 0, 7, 3, sent, 0, 19 << 16, sent, 0, 19 << 16,
                once, 0, 18 << 16};
    CHECK(!p.send(1, wire(back)));
    CHECK(p.type(1, other, once, type) == 15);
    CHECK(!p.receive(0, inbox, 2, 72, out) && at(out, 7) == a && at(out, 10) == a);
    const Word moved = at(out, 13);
    CHECK(moved != a && !p.mod_refs(0, task, a, 0, -2));
    CHECK(!p.type(0, task, a, type) && type == 0x20000);
    CHECK(!p.deallocate(0, task, moved));
    CHECK(!p.receive(0, a, 2, 32, out) && at(out, 5) == 71);
    drained(p, 1);
}

void discard() {
    for (int mode = 0; mode < 3; ++mode) {
        Ports p(2);
        const Word a = p.reply_port(0);
        Word msg[]{0x80001513, 40, peer, a, 0, 10, 1, a, 0, 21 << 16};
        CHECK(!p.send(0, wire(msg)));
        Output out;
        if (!mode) p.terminate(1);
        else if (mode == 1) CHECK(p.receive(1, inbox, 2, 24, out) == 0x10004004);
        else {
            CHECK(!p.receive(1, inbox, 2, 48, out));
            CHECK(at(out, 2) != at(out, 7));
            p.terminate(1);
        }
        for (int i = 0; i < 2; ++i)
            CHECK(!p.receive(0, a, 2, 32, out) && at(out, 5) == 71);
        CHECK(p.receive(0, a, 2, 32, out) == receive_timeout);
        drained(p, 2);
    }
}

void descriptors() {
    Ports p(2);
    Word msg[]{0x80000013, 56, peer, 0, 0, 42, 2,
               0x4000, 5, 0x01000100, 3, inbox, 0, 20 << 16};
    uint8_t blob[]{11, 22, 33};
    CHECK(p.send(0, wire(msg)) == mach::invalid_memory);
    CHECK(p.send(0, wire(msg).first(40), blob) == mach::invalid_header);
    CHECK(p.send(0, wire(msg).first(52), blob) == mach::invalid_header);
    msg[6] = UINT32_MAX;
    CHECK(p.send(0, wire(msg), blob) == mach::invalid_header);
    msg[6] = 2;
    msg[9] = 0x02000000;
    CHECK(p.send(0, wire(msg), blob) == mach::invalid_type);
    msg[9] = 0x01000101;
    CHECK(p.send(0, wire(msg), blob) == mach::invalid_type);
    msg[9] = 0x01000000;
    msg[10] = max_ool + 1;
    CHECK(p.send(0, wire(msg), blob) == mach::invalid_memory);
    msg[10] = 3;
    msg[7] = msg[8] = UINT32_MAX;
    CHECK(p.send(0, wire(msg), blob) == mach::invalid_memory);
    msg[8] = 5;
    CHECK(!p.send(0, wire(msg), blob));
    blob[1] = 0;
    p.terminate(0);
    Changes grant;
    Output out;
    CHECK(p.receive(1, inbox, 6, 40, out, &grant) == 0x10004004 && !grant.count);
    CHECK(!p.receive(1, inbox, 2, 64, out, &grant));
    CHECK(grant.count == 1 && grant.stores[0]->bytes[1] == 22 && grant.stores[0]->bytes[3] == 0);
    CHECK(mach::get<uint64_t>(out.bytes.data(), 28) == grant.wire.add[0].address);
    CHECK(at(out, 9) == 0x01000000 && at(out, 10) == 3);
    CHECK(at(out, 11) == UINT32_MAX); // carried port died while queued
    grant = {};
    drained(p);
}

void capacity() {
    Ports p(2);
    const Word task = p.self(1);
    uint64_t address = 0;
    Changes changes;
    CHECK(p.vm_allocate(1, 0, 1, 1, address, changes) == 16);
    for (Word i = 0; i < kMaxRegions; ++i) {
        CHECK(!p.vm_allocate(1, task, 1, 1, address, changes));
        CHECK(changes.count == 1);
        changes = {};
    }
    CHECK(p.vm_allocate(1, task, 1, 1, address, changes) == 3 && !changes.count);
    const Word once = p.reply_port(0);
    Word msg[]{0x80000013, 56, peer, 0, 0, 9, 2, once, 0, 21 << 16,
               128, 5, 0x01000100, 1};
    const uint8_t data[]{32};
    CHECK(!p.send(0, wire(msg), data));
    const auto before = p.counts();
    Output out;
    CHECK(p.receive(1, inbox, 2, 64, out, &changes) == 0x1000400c);
    CHECK(!out.size && !changes.count);
    CHECK(p.counts().names == before.names && p.counts().mappings == before.mappings);
    CHECK(!p.receive(0, once, 2, 32, out) && at(out, 5) == 71);
    CHECK(!p.vm_deallocate(1, task, address, 1, changes));
    CHECK(changes.wire.remove == address && p.counts().backings == kMaxRegions - 1);
    changes = {};
    CHECK(!p.vm_allocate(1, task, 1, 1, address, changes));
    changes = {};
    drained(p, 1);
}

void bootstrap() {
    Ports p(2, true);
    const Word task = p.self(1), reply = p.reply_port(1);
    Word type;
    CHECK(p.type(1, task, peer, type) == 15);
    Word msg[]{0x1513, 36, task, reply, 0, 3409, 0, 1, 4};
    Output out;
    auto call = [&](Word id, Word status) {
        msg[5] = id;
        CHECK(!p.send(1, wire(msg)));
        CHECK(!p.receive(1, reply, 2, 48, out));
        CHECK(at(out, 5) == id + 100);
        if (status) CHECK(at(out, 0) == 0x1200 && at(out, 1) == 36 && at(out, 8) == status);
        else CHECK(at(out, 0) == 0x80001200 && at(out, 1) == 40 && at(out, 6) == 1);
    };
    call(99999, Word(-303));
    call(4811, Word(-304));
    msg[7] = 0;
    call(3409, Word(-304));
    msg[7] = 1;
    msg[8] = 3;
    call(3409, 4);
    msg[8] = 4;
    call(3409, 0);
    const Word name = at(out, 7);
    CHECK(name && name != peer && !p.type(1, task, name, type) && type == 0x10000);
    call(3409, 0);
    CHECK(name == at(out, 7) && !p.mod_refs(1, task, name, 0, -2));
    p.terminate(0);
    call(3409, 0);
    CHECK(at(out, 7) == UINT32_MAX);
    drained(p);
}

void subentry() {
    AddressSpace space;
    Entry object, child, slice;
    CHECK(!space.make_entry(0, kMaxRegionSize, 0x20003, nullptr, object));
    CHECK(!space.make_entry(kPageSize + 4, kPageSize, 0x100001, &object, child));
    CHECK(child.offset == kPageSize && child.length == 2 * kPageSize && child.data_offset == 4);
    CHECK(!space.make_entry(kPageSize, 8, 0x100003, &child, slice));
    CHECK(slice.offset == 2 * kPageSize && slice.data_offset == 4 && slice.protection == 1);
    CHECK(space.make_entry(UINT64_MAX, 8, 3, &child, slice) == 4);
    Changes changes;
    uint64_t mapped = 0;
    CHECK(space.map(slice, 8, 0, 1, false, 3, 3, mapped, changes) == 2);
    CHECK(space.map(slice, 8, UINT64_MAX, 1, false, 1, 1, mapped, changes) == 4);
    CHECK(!space.map(slice, 8, 0, 0x100001, false, 1, 1, mapped, changes));
    CHECK(mapped == kVmBase + 4 && changes.wire.add[0].offset == 2 * kPageSize);
    CHECK(changes.wire.add[0].protection == 1 && changes.stores[0] == object.backing);
    object = child = slice = {};
    changes = {};
    CHECK(space.live() == 1 && !space.deallocate(mapped, 8, changes) && !space.live());
}
} // namespace

int main() {
    rollback();
    discard();
    descriptors();
    capacity();
    bootstrap();
    subentry();
    std::puts("Complex message copyin/out, rights lifetime, task MIG and memory limits passed");
}
