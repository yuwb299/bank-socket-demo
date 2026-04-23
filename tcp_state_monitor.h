/**
 * tcp_state_monitor.h
 * TCP连接状态监控：跨平台实现
 *   Linux: 读取 /proc/net/tcp
 *   Windows: 使用 GetTcpTable (iphlpapi)
 */

#ifndef TCP_STATE_MONITOR_H
#define TCP_STATE_MONITOR_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "platform_compat.h"

/* Linux /proc/net/tcp 状态码 (与 Windows MIB_TCP_STATE 一致) */
enum tcp_state {
    TCP_ESTABLISHED = 1,
    TCP_SYN_SENT    = 2,
    TCP_SYN_RECV    = 3,
    TCP_FIN_WAIT1   = 4,
    TCP_FIN_WAIT2   = 5,
    TCP_TIME_WAIT   = 6,
    TCP_CLOSE       = 7,
    TCP_CLOSE_WAIT  = 8,
    TCP_LAST_ACK    = 9,
    TCP_LISTEN      = 10,
    TCP_CLOSING     = 11,
    TCP_NEW_SYN_RECV = 12,
    TCP_MAX_STATES  = 13
};

static const char *tcp_state_names[] = {
    "UNKNOWN", "ESTABLISHED", "SYN_SENT", "SYN_RECV",
    "FIN_WAIT1", "FIN_WAIT2", "TIME_WAIT", "CLOSE",
    "CLOSE_WAIT", "LAST_ACK", "LISTEN", "CLOSING",
    "NEW_SYN_RECV"
};

typedef struct {
    char local_addr[64];
    int  local_port;
    char remote_addr[64];
    int  remote_port;
    int  state_code;
    char state_name[32];
} tcp_conn_info_t;

/* ============ 平台相关实现 ============ */

#ifdef _WIN32

static inline int query_tcp_state(int fd, tcp_conn_info_t *info) {
    memset(info, 0, sizeof(*info));

    /* 获取本地地址 */
    struct sockaddr_in local_addr;
    int local_len = sizeof(local_addr);
    if (getsockname(fd, (struct sockaddr *)&local_addr, &local_len) != 0) {
        strcpy(info->state_name, "GETSOCKNAME_ERR");
        return -1;
    }

    /* 获取远端地址 */
    struct sockaddr_in peer_addr;
    int peer_len = sizeof(peer_addr);
    int has_peer = (getpeername(fd, (struct sockaddr *)&peer_addr, &peer_len) == 0);

    inet_ntop(AF_INET, &local_addr.sin_addr, info->local_addr, sizeof(info->local_addr));
    info->local_port = ntohs(local_addr.sin_port);

    if (has_peer) {
        inet_ntop(AF_INET, &peer_addr.sin_addr, info->remote_addr, sizeof(info->remote_addr));
        info->remote_port = ntohs(peer_addr.sin_port);
    } else {
        strcpy(info->remote_addr, "0.0.0.0");
        info->remote_port = 0;
    }

    /* 使用 GetTcpTable2 查询状态 */
    ULONG size = 0;
    GetTcpTable2(NULL, &size, FALSE);
    PMIB_TCPTABLE2 table = (PMIB_TCPTABLE2)malloc(size);
    if (!table) {
        strcpy(info->state_name, "NO_MEM");
        return -1;
    }

    if (GetTcpTable2(table, &size, FALSE) == NO_ERROR) {
        DWORD i;
        int found = 0;
        for (i = 0; i < table->dwNumEntries; i++) {
            MIB_TCPROW2 *row = &table->table[i];
            if (row->dwLocalPort == (DWORD)info->local_port) {
                /* Windows端口是网络字节序存储的奇怪格式，需要转换 */
                /* 实际上 GetTcpTable 返回的端口已经是主机字节序 */
                found = 1;
                info->state_code = (int)row->dwState;
                if (row->dwState < TCP_MAX_STATES) {
                    strncpy(info->state_name, tcp_state_names[row->dwState], 31);
                } else {
                    strcpy(info->state_name, "UNKNOWN");
                }
                break;
            }
        }
        if (!found) {
            strcpy(info->state_name, "NOT_FOUND");
        }
    } else {
        strcpy(info->state_name, "GETTCPTABLE_ERR");
    }
    free(table);
    return 0;
}

#else /* Linux */

static inline void parse_proc_addr(const char *hex_addr,
                                    char *out_ip, int *out_port) {
    unsigned int addr, port;
    sscanf(hex_addr, "%08X:%04X", &addr, &port);
    struct in_addr in;
    in.s_addr = addr;
    strcpy(out_ip, inet_ntoa(in));
    *out_port = (int)port;
}

static inline int query_tcp_state(int fd, tcp_conn_info_t *info) {
    memset(info, 0, sizeof(*info));

    struct sockaddr_in local_addr;
    socklen_t local_len = sizeof(local_addr);
    if (getsockname(fd, (struct sockaddr *)&local_addr, &local_len) < 0) {
        strcpy(info->state_name, "GETSOCKNAME_ERR");
        return -1;
    }
    uint32_t local_ip = local_addr.sin_addr.s_addr;
    int local_port = ntohs(local_addr.sin_port);

    struct sockaddr_in peer_addr;
    socklen_t peer_len = sizeof(peer_addr);
    int has_peer = (getpeername(fd, (struct sockaddr *)&peer_addr, &peer_len) == 0);

    FILE *fp = fopen("/proc/net/tcp", "r");
    if (!fp) {
        strcpy(info->state_name, "NO_PROCFS");
        return -1;
    }

    char line[512];
    fgets(line, sizeof(line), fp); /* 跳过表头 */

    int found = 0;
    while (fgets(line, sizeof(line), fp)) {
        unsigned int laddr, lport;
        unsigned int state;
        char local_str[32], rem_str[32];

        if (sscanf(line, "%*d: %31s %31s %X", local_str, rem_str, &state) != 3)
            continue;

        sscanf(local_str, "%08X:%04X", &laddr, &lport);

        if (laddr == local_ip && (int)lport == local_port) {
            found = 1;
            info->state_code = (int)state;
            if (state < TCP_MAX_STATES) {
                strncpy(info->state_name, tcp_state_names[state], 31);
            } else {
                strcpy(info->state_name, "UNKNOWN");
            }
            parse_proc_addr(local_str, info->local_addr, &info->local_port);
            parse_proc_addr(rem_str, info->remote_addr, &info->remote_port);
            break;
        }
    }
    fclose(fp);

    if (!found) {
        struct tcp_info ti;
        socklen_t len = sizeof(ti);
        if (getsockopt(fd, IPPROTO_TCP, TCP_INFO, &ti, &len) == 0) {
            info->state_code = ti.tcpi_state;
            if (ti.tcpi_state < TCP_MAX_STATES) {
                strncpy(info->state_name, tcp_state_names[ti.tcpi_state], 31);
            } else {
                strcpy(info->state_name, "UNKNOWN");
            }
        } else {
            strcpy(info->state_name, "NOT_FOUND");
        }
    }

    inet_ntop(AF_INET, &local_addr.sin_addr, info->local_addr, sizeof(info->local_addr));
    info->local_port = local_port;
    if (has_peer) {
        inet_ntop(AF_INET, &peer_addr.sin_addr, info->remote_addr, sizeof(info->remote_addr));
        info->remote_port = ntohs(peer_addr.sin_port);
    } else {
        strcpy(info->remote_addr, "0.0.0.0");
        info->remote_port = 0;
    }

    return 0;
}

#endif /* _WIN32 */

/* ============ 通用工具函数 ============ */

static inline void print_socket_state(int fd, const char *label) {
    tcp_conn_info_t info;
    if (query_tcp_state(fd, &info) != 0) {
        print_timestamp();
        printf("[TCP状态] %-20s | fd=%2d | (查询失败)\n", label, fd);
        return;
    }
    print_timestamp();
    printf("[TCP状态] %-20s | fd=%2d | %s:%d <-> %s:%d | 状态=%s(%d)\n",
           label, fd,
           info.local_addr, info.local_port,
           info.remote_addr, info.remote_port,
           info.state_name, info.state_code);
}

static inline void print_socket_options(int fd, const char *label) {
    int val;
    int len = sizeof(val);
    print_timestamp();
    printf("[Socket选项] %-16s | fd=%2d | ", label, fd);

    if (getsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (char *)&val, &len) == 0)
        printf("REUSEADDR=%d ", val);
    if (getsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (char *)&val, &len) == 0)
        printf("NODELAY=%d ", val);
    if (getsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, (char *)&val, &len) == 0)
        printf("KEEPALIVE=%d ", val);
    if (getsockopt(fd, SOL_SOCKET, SO_SNDBUF, (char *)&val, &len) == 0)
        printf("SNDBUF=%d ", val);
    if (getsockopt(fd, SOL_SOCKET, SO_RCVBUF, (char *)&val, &len) == 0)
        printf("RCVBUF=%d ", val);
    printf("\n");
}

static inline void explain_tcp_state(const char *state_name, const char *context) {
    print_timestamp();
    printf("[TCP状态机] %-16s | 上下文: %s\n", state_name, context);
    printf("            ");
    if (strcmp(state_name, "CLOSED") == 0)
        printf("-> 初始状态，无连接\n");
    else if (strcmp(state_name, "LISTEN") == 0)
        printf("-> 服务端被动打开，等待SYN\n");
    else if (strcmp(state_name, "SYN_SENT") == 0)
        printf("-> 客户端发送SYN，等待SYN+ACK\n");
    else if (strcmp(state_name, "SYN_RECV") == 0)
        printf("-> 服务端收到SYN并发送SYN+ACK，等待ACK\n");
    else if (strcmp(state_name, "ESTABLISHED") == 0)
        printf("-> 三次握手完成，可以传输数据\n");
    else if (strcmp(state_name, "FIN_WAIT1") == 0)
        printf("-> 主动关闭方发送FIN，等待ACK\n");
    else if (strcmp(state_name, "FIN_WAIT2") == 0)
        printf("-> 收到ACK，等待对方FIN\n");
    else if (strcmp(state_name, "CLOSE_WAIT") == 0)
        printf("-> 被动关闭方收到FIN，应用层需调用close()\n");
    else if (strcmp(state_name, "LAST_ACK") == 0)
        printf("-> 被动关闭方发送FIN，等待最后一个ACK\n");
    else if (strcmp(state_name, "TIME_WAIT") == 0)
        printf("-> 主动关闭方等待2MSL，确保对方收到ACK\n");
    else if (strcmp(state_name, "CLOSING") == 0)
        printf("-> 双方同时关闭，罕见\n");
    else
        printf("-> (详见RFC 793)\n");
}

#endif /* TCP_STATE_MONITOR_H */
