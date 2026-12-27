// SPDX-License-Identifier: GPL-3.0-or-later
#include "task.h"

namespace darling {
namespace {
using namespace mach;
constexpr Word invalid_name = 15, invalid_task = 16, invalid_right = 17;
constexpr Word invalid_dest = 0x10000003, invalid_reply = 0x10000009;
constexpr Word send_invalid_right = 0x1000000a, receive_invalid_name = 0x10004002;
constexpr Word too_large = 0x10004004, header_error = 0x1000400b, body_error = 0x1000400c;
} // namespace

Ports::Ports(Word count, bool bootstrap) : tasks(std::make_unique<Task[]>(max_tasks)) {
    if (!count || count > max_tasks) throw std::invalid_argument("invalid task count");
    for (Word i = 0; i < count; ++i) {
        auto& t = tasks[i];
        t.group = this;
        t.live = true;
        dsq_region_init(&t.view);
        require(t.open(inbox));
    }
    if (bootstrap) {
        // Like an inherited TASK_BOOTSTRAP_PORT, the reference stays in the
        // task until it is requested. Neither task gets the test peer alias.
        for (Word i = 0; i < count; ++i) tasks[i].bootstrap = tasks[0].names.at(inbox).port;
    } else if (count == 2) {
        for (Word i = 0; i < count; ++i) {
            auto port = tasks[1-i].names.at(inbox).port;
            tasks[i].names.emplace(peer, Task::Right{port, false, 1, false});
        }
    }
}

Ports::~Ports() = default;

void Ports::terminate(Word id) {
    auto& t = tasks[id];
    if (!t.live) return;
    t.live = false;
    t.self_refs = 0;
    // Queue storage can outlive its creating process. Return backed
    // receives first, then tear down the rest of this namespace.
    for (auto& [_, r] : t.names) {
        if (r.receive && Task::deliverable(r.port->backup.lock())) {
            Task::detach_receive(r, {});
            Task::release_receive(r.port, notifications);
        }
    }
    for (auto& [name, r] : t.names) {
        if (r.receive) {
            Task::detach_receive(r, {});
            Task::release_receive(r.port, notifications);
        }
        if (auto n = r.watch.lock()) Task::notify_name(n, port_deleted, name, notifications);
        if (r.once) Task::unused(r.port, notifications);
    }
    t.names.clear();
    t.bootstrap.reset();
    t.space.clear();
}

bool Ports::reactivate(Word id) {
    if (id >= max_tasks) return false;
    auto& t = tasks[id];
    // A backed receive right elsewhere can still use this task's DSQ.
    // Reuse the task only after all its old storage has been released.
    // Preserve slot epochs and the monotonically allocated port names.
    if (t.group != this || t.live || t.slots.any() || t.committed || !t.names.empty() ||
        t.bootstrap || t.self_refs || t.space.mapped() || t.space.live()) return false;
    if (!t.open(inbox)) return false;
    t.live = true;
    return true;
}

Counts Ports::counts() const {
    Counts totals{};
    totals.notifications = notifications;
    for (Word i = 0; i < max_tasks; ++i) {
        auto& t = tasks[i];
        totals.tasks += t.live;
        totals.ports += t.slots.count();
        totals.mappings += t.space.mapped();
        totals.backings += t.space.live();
        totals.names += t.names.size() + (t.self_refs != 0);
        Word queued = 0;
        for (const auto& token : t.tokens) queued += token.has_value();
        require(queued <= t.committed);
        totals.queued += queued;
        totals.reservations += t.committed - queued;
    }
    return totals;
}

bool Ports::inherit(Word child, Word parent, Word name) {
    auto& source = tasks[parent];
    auto& target = tasks[child];
    if (!source.live || !target.live || target.bootstrap) return false;
    auto port = source.bootstrap;
    if (name) {
        const auto* right = source.lookup(name);
        if (!right || !right->sends) return false;
        port = right->port;
    }
    if (!Task::deliverable(port) || !port->owner) return false;
    target.bootstrap = port;
    return true;
}

bool Ports::serves(Word id, Word from, Word name) const {
    const auto* r = tasks[from].lookup(name);
    return r && r->sends && r->port->alive && r->port->receiver == &tasks[id] &&
           tasks[id].bootstrap == r->port;
}

std::vector<Word> Ports::managed(Word id) const {
    std::vector<Word> names;
    const auto& t = tasks[id];
    if (t.live && t.bootstrap) {
        // The manager creates backed rights in launch-plan order before
        // publishing its domain. Capture the names once, before handoff.
        for (const auto& [name, right] : t.names)
            if (right.receive && right.port->backup.lock() == t.bootstrap)
                names.push_back(name);
    }
    return names;
}

bool Ports::demand(Word id, Word name) const {
    const auto& t = tasks[id];
    if (!t.live || !t.bootstrap) return false;
    // Check readiness without taking the first request. Only a receive
    // right backed by this manager's domain port represents a managed job.
    for (const auto& [key, r] : t.names) {
        const auto& p = *r.port;
        if ((name && name != key) || !r.receive || p.backup.lock() != t.bootstrap) continue;
        uint64_t deq;
        Word index;
        const auto state = dsq_head(&p.owner->view, p.slot, p.epoch, &deq, &index);
        if (state == DSQ_OK) return true;
        require(state == DSQ_EMPTY);
    }
    return false;
}

Word Ports::self(Word id) {
    auto& t = tasks[id];
    if (!t.live) return 0;
    if (t.self_refs < 65535) ++t.self_refs;
    return Task::self_name;
}

Word Ports::reply_port(Word id) {
    auto& t = tasks[id];
    if (!t.live || !t.open(t.next)) return 0;
    const Word name = t.next;
    t.next += 0x100;
    return name;
}

Word Ports::allocate(Word id, Word target, int right, Word& name) {
    if (!tasks[id].target(target)) return invalid_task;
    if (right != 1) return 4;
    name = reply_port(id);
    return name ? 0 : 3;
}

Word Ports::type(Word id, Word target, Word name, Word& result) const {
    auto& t = tasks[id];
    if (!t.target(target)) return invalid_task;
    if (name == Task::self_name) result = Task::send_type;
    else if (auto* r = t.lookup(name)) result = r->type();
    else return invalid_name;
    return 0;
}

Word Ports::insert(Word id, Word target, Word name, Word poly, int disposition) {
    auto& t = tasks[id];
    if (!t.target(target)) return invalid_task;
    if (name != poly || disposition != make_send) return 4;
    auto* r = t.lookup(name);
    if (!r) return invalid_name;
    if (!r->receive) return invalid_right;
    if (r->sends == 65535) return 19;
    ++r->sends;
    t.update(*r);
    return 0;
}

Word Ports::deallocate(Word id, Word target, Word name) {
    auto& t = tasks[id];
    if (!t.target(target)) return invalid_task;
    if (name == Task::self_name) {
        --t.self_refs;
        return 0;
    }
    auto* r = t.lookup(name);
    if (!r) return invalid_name;
    if (r->once) Task::unused(r->port, notifications);
    else if (r->sends) --r->sends;
    else return invalid_right;
    if (r->receive) t.update(*r);
    else if (!r->sends) t.erase_name(name);
    return 0;
}

Word Ports::mod_refs(Word id, Word target, Word name, int right, int delta) {
    auto& t = tasks[id];
    if (!t.target(target)) return invalid_task;
    auto* r = t.lookup(name);
    if (!r) return invalid_name;
    if (right == 0 && r->sends && r->port->alive) {
        const int64_t refs = int64_t(r->sends) + delta;
        if (refs > 65535) return 19;
        if (refs < 0) return 18;
        r->sends = static_cast<Word>(refs);
        if (r->receive) t.update(*r);
        else if (!refs) t.erase_name(name);
        return 0;
    }
    if (right != 1 || !r->receive) return invalid_right;
    if (!delta) return 0;
    if (delta != -1) return 18;
    Task::detach_receive(*r, {});
    Task::release_receive(r->port, notifications);
    if (!r->sends) t.erase_name(name);
    return 0;
}

Word Ports::vm_allocate(Word id, Word target, uint64_t size, Word flags, uint64_t& address,
                        Changes& changes) {
    auto& t = tasks[id];
    if (!t.target(target)) return invalid_task;
    return t.space.allocate(size, flags, address, changes);
}

Word Ports::vm_deallocate(Word id, Word target, uint64_t address, uint64_t size, Changes& changes) {
    auto& t = tasks[id];
    if (!t.target(target)) return invalid_task;
    return t.space.deallocate(address, size, changes);
}

Word Ports::send(Word id, std::span<const uint8_t> bytes, std::span<const uint8_t> ool,
                 Changes* changes) {
    if (bytes.size() < DSQ_MSG_MIN || bytes.size() > DSQ_MSG_MAX || bytes.size() % 4) return invalid_data;
    auto& t = tasks[id];
    const auto h = get<Header>(bytes.data(), 0);
    const Word dest = h.bits & 0xff, local = (h.bits >> 8) & 0xff;
    if (h.voucher || (h.bits & 0x7fff0000)) return invalid_header;
    Descriptors desc;
    if (const Word error = decode(bytes, desc)) return error;
    if (desc.ool_length != ool.size()) return invalid_memory;
    Task::Envelope msg{};
    msg.sender = id + 1;
    if (local || h.local) {
        auto* reply = t.lookup(h.local);
        if (local != make_once || !reply || !reply->receive) return invalid_reply;
        msg.reply = reply->port;
    }
    if (t.target(h.remote) && dest == copy_send) {
        if (!msg.reply) return invalid_reply;
        return t.dispatch_mig(bytes, desc, msg.reply, changes);
    }
    const auto* r = t.lookup(h.remote);
    if (!r || !r->port->alive || !r->port->owner) return invalid_dest;
    if (!((dest == copy_send && r->sends) || (dest == make_send && r->receive) ||
          (dest == move_once && r->once))) return invalid_dest;

    // Stage every reference before reserving any queue slots. A full queue,
    // duplicate move or malformed later descriptor must leave the sender's
    // name table unchanged, including when Session retries a blocked send.
    Word moved_receive = 0;
    std::map<Word, Word> moves;
    std::vector<Task::Ref> reservations;
    if (dest == move_once) ++moves[h.remote];
    if (msg.reply) reservations.push_back(msg.reply);
    for (Word i = 0; i < desc.count; ++i) {
        const auto& d = desc.ports[i];
        if (d.disposition == move_receive) {
            // The simhost and bootstrap MIG protocols both carry one
            // receive right in a single descriptor.
            if (desc.count != 1 || desc.ool_at) return invalid_type;
            auto* right = t.lookup(d.name);
            if (!right || !right->receive || Task::circular(right->port, r->port))
                return send_invalid_right;
            moved_receive = d.name;
            msg.carried.push_back({d.at, right->port, false, true});
            continue;
        }
        const bool once = d.disposition == make_once || d.disposition == move_once;
        if (d.disposition < move_send || d.disposition > make_once) return invalid_type;
        auto* right = t.lookup(d.name);
        if (d.name) {
            if (!right || !right->port->alive) return send_invalid_right;
            switch (d.disposition) {
            case move_send:
                if (++moves[d.name] > right->sends) return send_invalid_right;
                break;
            case copy_send:
                if (!right->sends) return send_invalid_right;
                break;
            case move_once:
                if (!right->once || ++moves[d.name] != 1) return send_invalid_right;
                break;
            case make_send:
            case make_once:
                if (!right->receive) return send_invalid_right;
                if (once) reservations.push_back(right->port);
                break;
            }
        }
        msg.carried.push_back({d.at, right ? right->port : nullptr, once});
    }
    msg.complex_body = (h.bits & complex) != 0;
    msg.ool_at = desc.ool_at;
    if (!ool.empty()) msg.ool.assign(ool.begin(), ool.end());
    msg.message.flags = DSQ_NODE_INLINE | (dest == make_send ? DSQ_NODE_MADE_SEND : 0);
    msg.message.size = static_cast<uint16_t>(bytes.size());
    std::memcpy(msg.message.msg, bytes.data(), bytes.size());
    msg.send_once = dest == move_once;

    size_t held = 0;
    while (held < reservations.size() && reservations[held]->owner->reserve(*reservations[held])) ++held;
    const Word result = held == reservations.size()
        ? r->port->owner->publish(*r->port, std::move(msg)) : send_timeout;
    if (result) {
        while (held) {
            auto& p = *reservations[--held];
            p.owner->cancel(p);
        }
        return result;
    }
    if (moved_receive) {
        auto& right = t.names.at(moved_receive);
        Task::detach_receive(right, r->port);
        if (!right.sends) t.erase_name(moved_receive);
    }
    for (const auto& [name, n] : moves) {
        auto& right = t.names.at(name);
        if (!right.once) right.sends -= n;
        if (right.receive) t.update(right);
        else if (!right.sends) t.erase_name(name);
    }
    return 0;
}

// Preflight namespace capacity and user references before any copyout.
// Send rights coalesce with a receiver's existing name. Each send-once
// right instead consumes a fresh name, even for the same port.
Word Ports::Task::admit(const Envelope& msg) const {
    size_t needed = names.size() + (msg.reply && msg.reply->alive);
    if (needed > DSQ_NAMES) return header_error;
    std::map<Port*, Word> sends;
    for (const auto& d : msg.carried) {
        if (!d.port || !d.port->alive) continue;
        if (d.once) ++needed;
        else sends[d.port.get()] += !d.receive;
    }
    for (auto [port, refs] : sends) {
        ++needed;
        for (const auto& [_, r] : names) {
            if (r.once || r.port.get() != port) continue;
            if (refs > 65535 - r.sends) return body_error;
            --needed;
            break;
        }
    }
    return needed > DSQ_NAMES ? body_error : 0;
}

Word Ports::Task::import_right(const Ref& port, bool once, bool receive) {
    if (!port) return 0;
    if (!port->alive) return UINT32_MAX;
    if (receive) {
        require(!port->receiver && !once);
        port->transit.reset();
        port->receiver = this;
    }
    if (!once) {
        for (auto& [name, r] : names) {
            if (r.once || r.port != port) continue;
            if (receive) {
                r.receive = true;
                port->name = name;
            } else {
                ++r.sends;
            }
            if (r.receive) update(r);
            return name;
        }
    }
    const Word name = next;
    next += 0x100;
    const auto [it, inserted] = names.emplace(name, Right{port, receive, (once || receive) ? 0u : 1u, once});
    require(inserted);
    if (receive) {
        port->name = name;
        update(it->second);
    }
    return name;
}

Word Ports::receive(Word id, Word name, Word option, Word capacity, Output& out, Changes* changes) {
    auto& t = tasks[id];
    out.size = 0;
    dsq_name_entry_t entry{};
    if (!dsq_name_lookup(&t.view, name, &entry) || !(entry.rights & DSQ_RIGHT_RECEIVE))
        return receive_invalid_name;
    const auto* receive = t.lookup(name);
    require(receive && receive->receive && receive->port->receiver == &t);
    auto& queue = *receive->port->owner;
    uint64_t deq;
    Word index;
    const auto status = dsq_head(&queue.view, entry.slot, entry.epoch, &deq, &index);
    if (status == DSQ_EMPTY) return receive_timeout;
    require(status == DSQ_OK);
    auto* node = dsq_node(&queue.view, index);
    require(node && node->aux < queue.tokens.size());
    const bool large = node->size + dsq_trailer_size(option) > capacity;
    if (large && (option & 4)) {
        if (capacity >= 8) {
            Word words[]{0, node->size};
            std::memcpy(out.bytes.data(), words, sizeof words);
            out.size = sizeof words;
        }
        return too_large;
    }
    Word seqno;
    require(dsq_take(&queue.view, entry.slot, deq, node->flags & DSQ_NODE_MADE_SEND, &seqno));
    auto msg = queue.take(index);
    Word error = large ? too_large : t.admit(msg);
    uint64_t address = 0;
    if (!error && !msg.ool.empty() && (!changes || t.space.copyout(msg.ool, address, *changes)))
        error = body_error;
    if (error) {
        Task::discard(msg, notifications);
        return error;
    }

    const Word security[2]{}, audit[8]{0, 0, 0, 0, 0, msg.sender, 0, 0};
    auto* bytes = out.bytes.data();
    out.size = dsq_build_received(&msg.message, name, option, seqno, 0, security, audit, bytes);
    Word bits = (msg.send_once ? move_once : move_send) << 8;
    if (msg.complex_body) bits |= complex;
    if (msg.reply) {
        bits |= move_once;
        put(bytes, 8, t.import_right(msg.reply, true));
    }
    put(bytes, 0, bits);
    for (const auto& d : msg.carried) {
        put(bytes, d.at, t.import_right(d.port, d.once, d.receive));
        const Word disposition = d.receive ? move_receive : (d.once ? move_once : move_send);
        put(bytes, d.at + 8, disposition << 16);
    }
    if (msg.ool_at) {
        put(bytes, msg.ool_at, address);
        // As ipc_kmsg_copyout_ool_descriptor does, preserve the sender's
        // copy mode. Only a virtual copy sets the receiver's deallocate bit.
        const Word mode = get(bytes, msg.ool_at + 8);
        put(bytes, msg.ool_at + 8, mode | ((mode >> 8) & 1));
    }
    return 0;
}
} // namespace darling
