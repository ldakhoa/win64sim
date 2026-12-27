// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "message.h"
#include "ports.h"
#include <bitset>
#include <map>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace darling {
inline void require(bool ok) {
    if (!ok) throw std::logic_error("inconsistent Mach queue");
}

struct Ports::Task {
    static constexpr Word self_name = kTaskSelfName;
    static constexpr Word receive_type = 1 << 17, send_type = 1 << 16;
    static constexpr Word once_type = 1 << 18, dead_type = 1 << 20;
    static constexpr Word invalid_dest = 0x10000003, queue_limit = 5, notify_send_once = 71;

    struct Port;
    using Ref = std::shared_ptr<Port>;
    struct Port {
        // The DSQ region and epoch stay stable for the port's lifetime.
        // Its receive name belongs to one task or is in a queued message.
        Task* owner;
        Word name, slot, epoch;
        bool alive = true;
        Word reserved = 0;
        std::optional<Entry> entry{}; // Memory object ports have no user receive queue.
        Task* receiver = owner;
        std::weak_ptr<Port> transit{};
        std::weak_ptr<Port> backup{};
    };
    struct Right {
        Ref port;
        bool receive;
        Word sends;
        bool once;
        std::weak_ptr<Port> watch{};
        Word type() const {
            if (!port->alive) return dead_type;
            return (receive ? receive_type : 0) | (sends ? send_type : 0) | (once ? once_type : 0);
        }
    };
    struct Carried {
        Word at;
        Ref port;
        bool once;
        bool receive = false;
    };
    struct Envelope {
        dsq_node_t message{};
        Ref reply;
        bool send_once = false;
        bool complex_body = false;
        Word sender = 0; // prefix-local process ID, zero for kernel messages
        std::vector<Carried> carried;
        Word ool_at = 0;
        std::vector<uint8_t> ool;
    };

    Ports* group = nullptr;
    dsq_s_region_t s{};
    dsq_q_region_t q{};
    dsq_view_t view{&s, &q};
    std::bitset<DSQ_SLOTS> slots;
    // Tokens are queue entries. Their corresponding rights stay private to
    // the server, including while a receive is blocked or a task is exiting.
    std::array<std::optional<Envelope>, DSQ_SNODES> tokens{};
    std::map<Word, Right> names;
    AddressSpace space;
    Ref bootstrap;
    Word next = self_name + 0x100;
    Word self_refs = 0;
    // Published tokens plus one guaranteed delivery slot for each live
    // send-once right, including those still in a peer's queue.
    Word committed = 0;
    bool live = false;

    Right* lookup(Word name) {
        const auto it = names.find(name);
        return it == names.end() ? nullptr : &it->second;
    }

    bool target(Word name) const {
        return live && name == self_name && self_refs;
    }

    void update(const Right& r) {
        const auto& p = *r.port;
        require(p.receiver == this && r.receive);
        require(dsq_name_set(&view, p.name, p.slot, DSQ_RIGHT_RECEIVE |
                             (r.sends ? DSQ_RIGHT_SEND : 0), p.epoch));
    }

    bool open(Word name) {
        if (slots.all() || names.size() >= DSQ_NAMES) return false;
        Word slot = 0;
        while (slots.test(slot)) ++slot;
        slots.set(slot);
        s.slots[slot].name = name;
        s.slots[slot].qlimit = queue_limit;
        s.slots[slot].close_reason = DSQ_CLOSE_NONE;
        auto port = std::make_shared<Port>(Port{this, name, slot, dsq_slot_open(&view, slot, 0)});
        const auto [it, added] = names.emplace(name, Right{port, true, 0, false});
        require(added);
        update(it->second);
        return true;
    }

    bool reserve(Port& p) {
        require(p.owner == this && p.alive);
        if (committed == DSQ_SNODES) return false;
        ++p.reserved;
        ++committed;
        return true;
    }

    void cancel(Port& p) {
        require(p.reserved && committed);
        --p.reserved;
        --committed;
    }

    Word publish(Port& p, Envelope msg) {
        if (!p.alive) return invalid_dest;
        if (msg.send_once) require(p.reserved && committed);
        else if (committed == DSQ_SNODES) return send_timeout;
        Word i = 0;
        while (i < tokens.size() && tokens[i]) ++i;
        require(i < tokens.size());
        const Word index = DSQ_TNODES + i;
        auto* node = dsq_node(&view, index);
        node->flags = DSQ_NODE_TOKEN | (msg.message.flags & DSQ_NODE_MADE_SEND);
        node->aux = i;
        node->size = msg.message.size;
        const int result = dsq_publish(&view, p.slot, index, p.epoch,
                                       msg.send_once ? UINT32_MAX : queue_limit,
                                       0, nullptr, nullptr);
        if (result == DSQ_FULL) return send_timeout;
        require(result == DSQ_OK);
        if (msg.send_once) --p.reserved; // convert reservation to a queued token
        else ++committed;
        tokens[i] = std::move(msg);
        return 0;
    }

    Envelope take(Word index) {
        const auto* node = dsq_node(&view, index);
        require(node && (node->flags & DSQ_NODE_TOKEN) && node->aux < tokens.size());
        auto& token = tokens[node->aux];
        require(token.has_value());
        auto msg = std::move(*token);
        token.reset();
        require(committed != 0);
        --committed;
        return msg;
    }

    static void unused(const Ref& reply, Word& notifications) {
        if (!deliverable(reply)) return;
        // XNU reports destruction of an unused send-once right to its
        // receiver. Queue the notification just like any other message.
        Envelope msg{};
        mach::Header h{mach::move_once, sizeof(mach::Header), 0, 0, 0, notify_send_once};
        msg.message.size = sizeof h;
        msg.message.flags = DSQ_NODE_INLINE;
        std::memcpy(msg.message.msg, &h, sizeof h);
        msg.send_once = true;
        require(reply->owner->publish(*reply, std::move(msg)) == 0);
        ++notifications;
    }

    static void discard(const Envelope& msg, Word& notifications) {
        unused(msg.reply, notifications);
        for (const auto& d : msg.carried) {
            if (d.once) unused(d.port, notifications);
            if (d.receive) release_receive(d.port, notifications);
        }
    }

    Word dispatch_mig(std::span<const uint8_t> bytes, const mach::Descriptors& desc,
                      const Ref& reply, Changes* changes);
    Word admit(const Envelope& msg) const;
    Word import_right(const Ref& port, bool once, bool receive = false);

    static bool deliverable(const Ref& p) {
        return p && p->alive && (!p->receiver || p->receiver->live);
    }
    static bool circular(const Ref& port, Ref destination);
    static void detach_receive(Right& r, const Ref& destination);
    static void release_receive(const Ref& port, Word& notifications);
    static void notify_name(const Ref& notify, Word kind, Word name, Word& notifications);
    void erase_name(Word name);
    void dead(Port& port, Word& notifications);

    void close(Port& p, Word& notifications) {
        p.alive = false;
        require(committed >= p.reserved);
        committed -= p.reserved;
        p.reserved = 0;
        dead(p, notifications);
        s.slots[p.slot].close_reason = DSQ_CLOSE_DESTROYED;
        uint64_t head, deq;
        dsq_close(&view, p.slot, &head, &deq);
        uint16_t nodes[DSQ_NODES];
        const Word n = dsq_collect(&view, p.slot, head, deq, nodes);
        require(n == DSQ_LEN(head, deq));
        for (Word i = 0; i < n; ++i) discard(take(nodes[i]), notifications);
        slots.reset(p.slot);
    }
};
} // namespace darling
