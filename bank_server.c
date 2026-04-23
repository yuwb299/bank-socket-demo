/**
 * bank_server.c
 * 银行交易服务端 —— 模拟核心交易网关
 * 
 * 功能：
 *   1. 监听TCP端口，展示 LISTEN -> SYN_RECV -> ESTABLISHED 状态转换
 *   2. 接收银行交易报文（登录、转账、余额查询）
 *   3. 解析UTF-8 JSON格式的报文体
 *   4. 发送带中文的响应报文
 *   5. 心跳保活与超时断开
 *   6. 每个连接独立线程处理（教学演示用）
 *
 * 编译：
 *   Linux:   gcc -o bank_server bank_server.c bank_protocol.c -Wall -O2 -lpthread
 *   Windows: gcc -o bank_server.exe bank_server.c bank_protocol.c -Wall -O2 -lws2_32 -lpthread -liphlpapi
 * 
 * 注意：本程序为教学演示，简化了认证、持久化、并发安全等环节
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <errno.h>
#include <locale.h>
#include <fcntl.h>

#include "bank_protocol.h"
#include "tcp_state_monitor.h"

/* 模拟账户数据库 */
typedef struct {
    char     acct_id[32];
    char     name[64];      /* UTF-8 */
    double   balance;
    int      auth_ok;
} account_t;

static account_t g_accounts[] = {
    {"62220001", "\xe5\xbc\xa0\xe4\xb8\x89",  100000.00, 0},  /* 张三 */
    {"62220002", "\xe6\x9d\x8e\xe5\x9b\x9b",  250000.50, 0},  /* 李四 */
    {"62220003", "\xe7\x8e\x8b\xe4\xba\x94",   88888.88, 0},  /* 王五 */
    {"62220004", "\xe8\xb5\xb5\xe5\x85\xad",  500000.00, 0},  /* 赵六 */
};
#define NUM_ACCOUNTS (sizeof(g_accounts)/sizeof(g_accounts[0]))

static volatile int g_running = 1;

/* 信号处理：优雅退出 */
static void sig_handler(int sig) {
    LOG("收到信号 %d，服务端准备退出...\n", sig);
    g_running = 0;
}

/* 根据账号查找账户 */
static account_t *find_account(const char *acct_id) {
    size_t i;
    for (i = 0; i < NUM_ACCOUNTS; i++) {
        if (strcmp(g_accounts[i].acct_id, acct_id) == 0)
            return &g_accounts[i];
    }
    return NULL;
}

/* 构造JSON响应（UTF-8） */
static int build_response_json(uint16_t msg_type, uint32_t resp_code,
                                const char *resp_msg,
                                const char *extra_json,
                                char *out_buf, size_t out_size) {
    const char *status = (resp_code == RESP_OK) ? "成功" : "失败";
    int n;
    (void)msg_type;
    n = snprintf(out_buf, out_size,
        "{"
        "\"resp_code\":%u,"
        "\"resp_msg\":\"%s\","
        "\"status\":\"%s\","
        "\"server_time\":%llu,"
        "%s"
        "}",
        resp_code,
        resp_msg,
        status,
        (unsigned long long)time(NULL),
        extra_json ? extra_json : ""
    );
    return (n > 0 && (size_t)n < out_size) ? n : -1;
}

/* 客户端连接上下文 */
typedef struct {
    int client_fd;
    struct sockaddr_in client_addr;
} client_ctx_t;

/* 处理单条客户端连接 */
static void *handle_client_thread(void *arg) {
    client_ctx_t *ctx = (client_ctx_t *)arg;
    int client_fd = ctx->client_fd;
    struct sockaddr_in client_addr = ctx->client_addr;
    free(ctx);

    char client_ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &client_addr.sin_addr, client_ip, sizeof(client_ip));
    int client_port = ntohs(client_addr.sin_port);

    LOG("========================================\n");
    LOG("新客户端连接: %s:%d  [fd=%d]\n", client_ip, client_port, client_fd);
    print_socket_state(client_fd, "连接建立后");
    explain_tcp_state("ESTABLISHED", "三次握手完成，开始业务处理");

    account_t *session_acct = NULL;
    int idle_count = 0;

    while (g_running) {
        /* ---------- 接收报文头 ---------- */
        bank_header_t hdr;
        ssize_t n = recv_all(client_fd, &hdr, HEADER_SIZE, 10000);
        if (n <= 0) {
            if (n == -2) {
                idle_count++;
                if (idle_count >= 6) {
                    LOG("客户端 %s:%d 空闲超时，断开连接\n", client_ip, client_port);
                    break;
                }
                continue;
            }
            LOG("客户端 %s:%d 断开或出错 (n=%zd)\n", client_ip, client_port, n);
            break;
        }
        idle_count = 0;
        ntoh_header(&hdr);

        /* 校验 */
        if (hdr.magic != BANK_MAGIC) {
            LOG("错误的魔数: 0x%08X\n", (unsigned)hdr.magic);
            break;
        }
        if (hdr.body_length > MAX_BODY_LEN) {
            LOG("报文体过长: %u\n", (unsigned)hdr.body_length);
            break;
        }

        dump_header(&hdr, "收到报文");

        /* ---------- 接收报文体 ---------- */
        char body[MAX_BODY_LEN + 1] = {0};
        if (hdr.body_length > 0) {
            n = recv_all(client_fd, body, hdr.body_length, 5000);
            if (n <= 0) {
                LOG("接收报文体失败\n");
                break;
            }
            body[hdr.body_length] = '\0';
            LOG("报文体(%u字节): %s\n", (unsigned)hdr.body_length, body);
        }

        /* ---------- 校验和验证 ---------- */
        uint32_t calc_cs = calc_checksum((uint8_t *)body, hdr.body_length);
        if (calc_cs != hdr.checksum) {
            LOG("校验和错误: 期望0x%08X, 实际0x%08X\n",
                (unsigned)hdr.checksum, (unsigned)calc_cs);
        } else {
            LOG("校验和验证通过\n");
        }

        /* ---------- 业务处理 ---------- */
        char resp_body[MAX_BODY_LEN] = {0};
        int resp_len = 0;
        uint16_t resp_type = MSG_RESPONSE;
        uint32_t resp_code = RESP_OK;

        switch (hdr.msg_type) {
        case MSG_HEARTBEAT: {
            LOG("收到心跳报文，回复PONG\n");
            resp_type = MSG_HEARTBEAT;
            resp_len = build_response_json(resp_type, RESP_OK,
                "心跳响应", "\"pong\":true,", resp_body, sizeof(resp_body));
            break;
        }

        case MSG_LOGIN: {
            char acct_id[32] = {0};
            if (sscanf(body, "{\"acct_id\":\"%31[^\"]\"", acct_id) == 1) {
                session_acct = find_account(acct_id);
                if (session_acct) {
                    session_acct->auth_ok = 1;
                    LOG("用户 [%s] %s 登录成功\n", acct_id, session_acct->name);
                    resp_len = build_response_json(resp_type, RESP_OK,
                        "登录成功",
                        "\"user_name\":\"\xe5\xbc\xa0\xe4\xb8\x89\","
                        "\"welcome_msg\":\"\xe6\xac\xa2\xe8\xbf\x8e\xe4\xbd\xbf\xe7\x94\xa8\xe9\x93\xb6\xe8\xa1\x8c\xe6\xa0\xb8\xe5\xbf\x83\xe4\xba\xa4\xe6\x98\x93\xe7\xb3\xbb\xe7\xbb\x9f\",",
                        resp_body, sizeof(resp_body));
                } else {
                    resp_code = RESP_INVALID_AUTH;
                    resp_len = build_response_json(resp_type, resp_code,
                        "账户不存在", "", resp_body, sizeof(resp_body));
                }
            } else {
                resp_code = RESP_INVALID_AUTH;
                resp_len = build_response_json(resp_type, resp_code,
                    "请求格式错误", "", resp_body, sizeof(resp_body));
            }
            break;
        }

        case MSG_QUERY: {
            if (!session_acct || !session_acct->auth_ok) {
                resp_code = RESP_INVALID_AUTH;
                resp_len = build_response_json(resp_type, resp_code,
                    "请先登录", "", resp_body, sizeof(resp_body));
            } else {
                char extra[512];
                snprintf(extra, sizeof(extra),
                    "\"acct_id\":\"%s\","
                    "\"name\":\"%s\","
                    "\"balance\":%.2f,"
                    "\"currency\":\"CNY\","
                    "\"query_time\":\"%s\",",
                    session_acct->acct_id,
                    session_acct->name,
                    session_acct->balance,
                    "\xe5\x88\x9a\xe5\x88\x9a");  /* "刚刚" */
                resp_len = build_response_json(resp_type, RESP_OK,
                    "查询成功", extra, resp_body, sizeof(resp_body));
                LOG("用户 %s 查询余额: %.2f CNY\n",
                    session_acct->name, session_acct->balance);
            }
            break;
        }

        case MSG_TRANSFER: {
            if (!session_acct || !session_acct->auth_ok) {
                resp_code = RESP_INVALID_AUTH;
                resp_len = build_response_json(resp_type, resp_code,
                    "请先登录", "", resp_body, sizeof(resp_body));
            } else {
                char to_acct[32] = {0};
                double amount = 0;
                if (sscanf(body, "{\"to_acct\":\"%31[^\"]\"", to_acct) == 1) {
                    char *p = strstr(body, "\"amount\":");
                    if (p) amount = atof(p + 9);
                }

                account_t *to = find_account(to_acct);
                if (!to) {
                    resp_code = RESP_INVALID_ACCT;
                    resp_len = build_response_json(resp_type, resp_code,
                        "收款账户不存在", "", resp_body, sizeof(resp_body));
                } else if (amount <= 0 || amount > session_acct->balance) {
                    resp_code = RESP_INSUFFICIENT;
                    resp_len = build_response_json(resp_type, resp_code,
                        "余额不足或金额无效", "", resp_body, sizeof(resp_body));
                } else {
                    session_acct->balance -= amount;
                    to->balance += amount;
                    char extra[512];
                    snprintf(extra, sizeof(extra),
                        "\"from_acct\":\"%s\","
                        "\"to_acct\":\"%s\","
                        "\"amount\":%.2f,"
                        "\"remain\":%.2f,"
                        "\"serial_no\":\"TXN%06u\",",
                        session_acct->acct_id, to_acct,
                        amount, session_acct->balance, hdr.seq_no);
                    resp_len = build_response_json(resp_type, RESP_OK,
                        "转账成功", extra, resp_body, sizeof(resp_body));
                    LOG("转账: %s(%s) -> %s(%s) 金额: %.2f\n",
                        session_acct->name, session_acct->acct_id,
                        to->name, to_acct, amount);
                }
            }
            break;
        }

        default:
            resp_code = RESP_SYSTEM_ERR;
            resp_len = build_response_json(resp_type, resp_code,
                "未知报文类型", "", resp_body, sizeof(resp_body));
            break;
        }

        /* ---------- 发送响应 ---------- */
        bank_header_t resp_hdr;
        init_header(&resp_hdr, resp_type, (uint32_t)resp_len, hdr.seq_no);
        resp_hdr.checksum = calc_checksum((uint8_t *)resp_body, (size_t)resp_len);
        hton_header(&resp_hdr);

        LOG("发送响应: %d字节\n", HEADER_SIZE + resp_len);
        if (send_all(client_fd, &resp_hdr, HEADER_SIZE) < 0 ||
            send_all(client_fd, resp_body, (size_t)resp_len) < 0) {
            LOG("发送响应失败\n");
            break;
        }
    }

    /* ---------- 连接关闭 ---------- */
    LOG("关闭客户端连接 %s:%d [fd=%d]\n", client_ip, client_port, client_fd);
    print_socket_state(client_fd, "关闭前");

    LOG_STEP("调用 shutdown(SHUT_WR) 发送FIN，进入半关闭状态\n");
    shutdown(client_fd, SHUT_WR);
    print_socket_state(client_fd, "shutdown后");
    explain_tcp_state("FIN_WAIT1", "服务端主动关闭，发送FIN");

    /* 等待客户端也关闭（读取剩余数据直到EOF） */
    {
        char drain[256];
        int dn;
        while ((dn = recv(client_fd, drain, sizeof(drain), 0)) > 0) { (void)dn; }
    }

    LOG_STEP("调用 close(fd)，进入TIME_WAIT（若本端先关闭）\n");
    close_socket(client_fd);
    print_socket_state(client_fd, "close后（可能已消失）");
    explain_tcp_state("TIME_WAIT", "确保最后一个ACK被对方收到");

    LOG("========================================\n\n");
    return NULL;
}

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    setlocale(LC_ALL, ".UTF-8");
#else
    setlocale(LC_ALL, "");
#endif

    if (wsock_init() != 0) {
        fprintf(stderr, "网络库初始化失败\n");
        return 1;
    }

    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif

    printf("\n");
    printf("╔═══════════════════════════════════════════════════════════════╗\n");
    printf("║          银行核心交易网关 —— Socket技术演示服务端              ║\n");
    printf("║          Bank Transaction Gateway (Educational)               ║\n");
    printf("╚═══════════════════════════════════════════════════════════════╝\n");
    printf("编码环境: UTF-8 | 编译器: GCC | 协议: 自定义二进制头 + UTF-8 JSON\n");
    printf("\n");

    /* ---------- socket() ---------- */
    LOG_STEP("【Step 1】socket(AF_INET, SOCK_STREAM, 0) 创建监听Socket\n");
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        perror("socket");
        wsock_cleanup();
        exit(EXIT_FAILURE);
    }
    LOG("创建成功，fd=%d\n", listen_fd);
    print_socket_state(listen_fd, "刚创建");
    explain_tcp_state("CLOSED", "Socket刚创建，尚未绑定地址");

    /* ---------- setsockopt ---------- */
    LOG_STEP("【Step 2】setsockopt 配置Socket选项\n");
    {
        int opt = 1;
        setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, (char *)&opt, sizeof(opt));
        setsockopt(listen_fd, IPPROTO_TCP, TCP_NODELAY, (char *)&opt, sizeof(opt));
        setsockopt(listen_fd, SOL_SOCKET, SO_KEEPALIVE, (char *)&opt, sizeof(opt));
#ifdef __linux__
        {
            int idle = 10, interval = 5, count = 3;
            setsockopt(listen_fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
            setsockopt(listen_fd, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof(interval));
            setsockopt(listen_fd, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof(count));
        }
#endif
    }
    print_socket_options(listen_fd, "配置后");
    LOG("选项说明:\n");
    LOG("  SO_REUSEADDR=1 : 快速重启时可复用端口，避免Address in use\n");
    LOG("  TCP_NODELAY=1  : 禁用Nagle算法，降低小包延迟\n");
    LOG("  SO_KEEPALIVE=1 : 开启TCP保活，10秒空闲开始探测\n");

    /* ---------- bind() ---------- */
    LOG_STEP("【Step 3】bind() 绑定地址和端口 %d\n", BANK_PORT);
    struct sockaddr_in serv_addr;
    memset(&serv_addr, 0, sizeof(serv_addr));
    serv_addr.sin_family = AF_INET;
    serv_addr.sin_addr.s_addr = INADDR_ANY;
    serv_addr.sin_port = htons(BANK_PORT);

    if (bind(listen_fd, (struct sockaddr *)&serv_addr, sizeof(serv_addr)) < 0) {
        perror("bind");
        close_socket(listen_fd);
        wsock_cleanup();
        exit(EXIT_FAILURE);
    }
    LOG("绑定成功: 0.0.0.0:%d\n", BANK_PORT);
    print_socket_state(listen_fd, "bind后");

    /* ---------- listen() ---------- */
    LOG_STEP("【Step 4】listen() 开始监听，backlog=128\n");
    if (listen(listen_fd, 128) < 0) {
        perror("listen");
        close_socket(listen_fd);
        wsock_cleanup();
        exit(EXIT_FAILURE);
    }
    LOG("监听成功，等待客户端连接...\n");
    print_socket_state(listen_fd, "listen后");
    explain_tcp_state("LISTEN", "服务端被动打开，等待客户端SYN");

    printf("\n提示：现在可以在另一个终端运行 ./bank_client 进行连接测试\n\n");

    /* ---------- accept() 循环 ---------- */
    while (g_running) {
        struct sockaddr_in client_addr;
        int client_len = sizeof(client_addr);

        LOG_STEP("【Step 5】accept() 阻塞等待新连接...\n");
        int client_fd = accept(listen_fd, (struct sockaddr *)&client_addr, &client_len);
        if (client_fd < 0) {
#ifdef _WIN32
            int err = WSAGetLastError();
            if (err == WSAEINTR) continue;
#else
            if (errno == EINTR) continue;
#endif
            perror("accept");
            continue;
        }

        LOG("accept() 返回新连接 fd=%d\n", client_fd);
        print_socket_state(client_fd, "accept返回");
        print_socket_state(listen_fd, "监听Socket");
        explain_tcp_state("SYN_RECV", "收到客户端SYN，发送SYN+ACK");

        /* 创建线程处理客户端 */
        client_ctx_t *ctx = (client_ctx_t *)malloc(sizeof(client_ctx_t));
        if (!ctx) {
            close_socket(client_fd);
            continue;
        }
        ctx->client_fd = client_fd;
        ctx->client_addr = client_addr;

        thread_t tid;
        if (thread_create(&tid, handle_client_thread, ctx) != 0) {
            LOG("创建线程失败\n");
            free(ctx);
            close_socket(client_fd);
            continue;
        }
        thread_detach(tid);
        LOG("派生线程 TID=%lu 处理客户端\n", (unsigned long)tid);
    }

    /* ---------- 服务端关闭 ---------- */
    LOG_STEP("【Step End】关闭监听Socket，服务端退出\n");
    close_socket(listen_fd);
    wsock_cleanup();
    LOG("服务端已停止\n");
    return 0;
}
