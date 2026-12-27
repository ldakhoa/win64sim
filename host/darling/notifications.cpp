// SPDX-License-Identifier: GPL-3.0-or-later
// Mach receive-right movement and the notification subset used by simhost
// and the bootstrap manager. See the pinned XNU mach/notify.h.
#include "task.h"

namespace darling {
bool Ports::Task::circular(const Ref& port, Ref destination) {
    // A receive right cannot travel through its own queue, including
    // transit through another as-yet undelivered receive right.
    while (destination) {
        if (destination == port) return true;
        destination = destination->transit.lock();
    }
    return false;
}

void Ports::Task::detach_receive(Right& r, const Ref& destination) {
    auto& p = *r.port;
    require(r.receive && p.receiver);
    dsq_name_remove(&p.receiver->view, p.name);
    r.receive = false;
    p.receiver = nullptr;
    p.name = 0;
    p.transit = destination;
    // Sequence numbers belong to the receive right in its new space.
    p.owner->s.slots[p.slot].seqno_base = 0u - DSQ_D_COUNT(p.owner->q.slots[p.slot].deq);
}

void Ports::Task::release_receive(const Ref& port, Word& notifications) {
    require(port && !port->receiver && port->alive);
    port->transit.reset();
    auto backup = port->backup.lock();
    port->backup.reset();
    if (!deliverable(backup) || circular(port, backup)) {
        if (backup && backup->alive) backup->owner->cancel(*backup);
        port->owner->close(*port, notifications);
        return;
    }

    // XNU returns the receive right to the backup in a complex notification.
    // Existing send names, pending messages and reserved slots survive.
    Envelope msg{};
    msg.send_once = true;
    msg.complex_body = true;
    msg.message.flags = DSQ_NODE_INLINE;
    msg.message.size = 40;
    mach::put(msg.message.msg, 0, mach::Header{mach::complex | mach::move_once, 40,
                                              0, 0, 0, port_destroyed});
    mach::put(msg.message.msg, 24, 1u);
    msg.carried.push_back({28, port, false, true});
    port->transit = backup;
    require(backup->owner->publish(*backup, std::move(msg)) == 0);
    ++notifications;
}

void Ports::Task::notify_name(const Ref& notify, Word kind, Word name, Word& notifications) {
    if (!deliverable(notify)) {
        if (notify && notify->alive) notify->owner->cancel(*notify);
        return;
    }
    Envelope msg{};
    msg.send_once = true;
    msg.message.flags = DSQ_NODE_INLINE;
    msg.message.size = 36;
    mach::put(msg.message.msg, 0, mach::Header{mach::move_once, 36, 0, 0, 0, kind});
    mach::put(msg.message.msg, 28, 1u); // little-endian NDR
    mach::put(msg.message.msg, 32, name);
    require(notify->owner->publish(*notify, std::move(msg)) == 0);
    ++notifications;
}

void Ports::Task::erase_name(Word name) {
    auto& right = names.at(name);
    if (auto n = right.watch.lock()) notify_name(n, port_deleted, name, group->notifications);
    names.erase(name);
}

void Ports::Task::dead(Port& port, Word& notifications) {
    // Each observer gets its own name. A dead-name notification carries
    // one additional user reference, just like an immediate request.
    for (Word i = 0; i < max_tasks; ++i) {
        auto& task = group->tasks[i];
        if (!task.live) continue;
        for (auto& [name, r] : task.names) {
            if (r.port.get() != &port || !r.sends) continue;
            auto notify = r.watch.lock();
            r.watch.reset();
            if (!notify) continue;
            if (deliverable(notify) && r.sends < 65535) ++r.sends;
            notify_name(notify, dead_name, name, notifications);
        }
    }
}

Word Ports::request_notification(Word id, Word target, Word name, Word kind, Word sync,
                                 Word notify, Word disposition, Word& previous) {
    auto& t = tasks[id];
    if (!t.target(target)) return 16;
    auto* r = t.lookup(name);
    if (!r) return 15;
    if (kind != port_destroyed && kind != dead_name) return 18;
    if (r->once || !r->port->owner) return 17;
    auto& request = kind == port_destroyed ? r->port->backup : r->watch;
    auto prior = request.lock();
    if (kind == port_destroyed) {
        if (sync) return 18;
        if (!r->receive) return 17;
        if (prior) return 5;
    } else if (!r->port->alive) {
        if (!sync || !notify) return 4;
        if (r->sends == 65535) return 19;
    }
    if (prior && prior->alive && t.names.size() >= DSQ_NAMES) return 6;
    Task::Ref destination;
    if (notify) {
        auto* n = t.lookup(notify);
        if (!n || !n->port->alive) return 20;
        if (disposition == mach::make_once && !n->receive) return 17;
        if (n->port == r->port) return 20;
        if (disposition == mach::make_once) {
            if (!n->port->owner->reserve(*n->port)) return 6;
        } else if (disposition != mach::move_once || !n->once) {
            return 17;
        }
        destination = n->port;
        if (n->once) t.erase_name(notify);
    } else if (disposition != mach::move_once && disposition != mach::make_once) {
        return 4;
    }
    previous = t.import_right(prior, true);
    if (r->port->alive) {
        request = destination;
    } else {
        ++r->sends;
        Task::notify_name(destination, dead_name, name, notifications);
    }
    return 0;
}
} // namespace darling
