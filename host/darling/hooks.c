// SPDX-License-Identifier: GPL-3.0-or-later
// Build Darling's generated client wrappers against the host hooks. The
// wrapper still packs and checks the real call, reply and SCM_RIGHTS index.
#include "wire.h"
#include <string.h>

struct span { void* iov_base; size_t iov_len; };
struct message {
    void* msg_name;
    size_t msg_namelen;
    struct span* msg_iov;
    size_t msg_iovlen;
    void* msg_control;
    size_t msg_controllen;
};
struct __attribute__((packed)) control { uint32_t cmsg_len; int cmsg_level, cmsg_type; };

#define dserver_rpc_hooks_msghdr_t struct message
#define dserver_rpc_hooks_iovec_t struct span
#define dserver_rpc_hooks_cmsghdr_t struct control
#define DSERVER_RPC_HOOKS_CMSG_SPACE(n) (sizeof(struct control) + (n))
#define DSERVER_RPC_HOOKS_CMSG_LEN(n) DSERVER_RPC_HOOKS_CMSG_SPACE(n)
#define DSERVER_RPC_HOOKS_CMSG_FIRSTHDR(m) ((struct control*)(m)->msg_control)
#define DSERVER_RPC_HOOKS_CMSG_DATA(c) ((unsigned char*)((c)+1))
#define DSERVER_RPC_HOOKS_SOL_SOCKET 1
#define DSERVER_RPC_HOOKS_SCM_RIGHTS 1
#define DSERVER_RPC_HOOKS_ATTRIBUTE
#define dserver_rpc_hooks_atomic_save_t unsigned
#define dserver_rpc_hooks_get_architecture() dserver_rpc_architecture_x86_64
#define dserver_rpc_hooks_get_pid lane_pid
#define dserver_rpc_hooks_get_tid lane_tid
#define dserver_rpc_hooks_get_server_address() NULL
#define dserver_rpc_hooks_get_server_address_length() 0
#define dserver_rpc_hooks_memcpy memcpy
#define dserver_rpc_hooks_get_socket() 0
#define dserver_rpc_hooks_get_interrupt_status() (-4)
#define dserver_rpc_hooks_get_bad_message_status() (-74)
#define dserver_rpc_hooks_get_communication_error_status() (-5)
#define dserver_rpc_hooks_get_broken_pipe_status() (-32)
// Per-thread lanes have no guest signal delivery, reply stack or
// incoming descriptors. Reject ancillary data outside the one page grant.
#define dserver_rpc_hooks_atomic_begin(p) ((void)(p))
#define dserver_rpc_hooks_atomic_end(p) ((void)(p))
#define dserver_rpc_hooks_close_fd(fd) ((void)(fd))
#define dserver_rpc_hooks_push_reply(s, m, n) ((void)0)
#define dserver_rpc_hooks_printf(...) ((void)0)

#define dserver_rpc_hooks_send_message send_call
static long send_call(int socket, const struct message* message) {
    if (socket || message->msg_iovlen != 1) return -74;
    int fd = -1;
    if (message->msg_controllen) {
        if (message->msg_controllen != DSERVER_RPC_HOOKS_CMSG_LEN(sizeof(int))) return -74;
        struct control header;
        memcpy(&header, message->msg_control, sizeof header);
        if (header.cmsg_len != message->msg_controllen || header.cmsg_level != 1 ||
            header.cmsg_type != 1) return -74;
        memcpy(&fd, (const char*)message->msg_control + sizeof header, sizeof fd);
        if (fd != 0) return -74;
    }
    return lane_send(message->msg_iov->iov_base, message->msg_iov->iov_len, fd);
}

#define dserver_rpc_hooks_receive_message receive_reply
static long receive_reply(int socket, struct message* message) {
    if (socket || message->msg_iovlen != 1) return -74;
    message->msg_controllen = 0;
    return lane_receive(message->msg_iov->iov_base, message->msg_iov->iov_len);
}

#include <darlingserver/client.c>
