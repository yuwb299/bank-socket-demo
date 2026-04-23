/**
 * bank_client.c
 * 银行交易客户端 —— 模拟柜面/手机银行交易请求
 *
 * 编译：
 *   Linux:   gcc -o bank_client bank_client.c bank_protocol.c -Wall -O2 -lpthread
 *   Windows: gcc -o bank_client.exe bank_client.c bank_protocol.c -Wall -O2 -lws2_32 -lpthread -liphlpapi
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <locale.h>
#include <errno.h>
#include <time.h>

#include "bank_protocol.h"
#include "tcp_state_monitor.h"

static volatile int g_running = 1;

/* 构造并发送报文 */
static int send_packet(int fd, uint16_t msg_type, const char *json_body,
                       uint32_t seq) {
    size_t body_len = json_body ? strlen(json_body) : 0;
    bank_header_t hdr;
    init_header(&hdr, msg_type, (uint32_t)body_len, seq);
    if (body_len > 0) {
        hdr.checksum = calc_checksum((const uint8_t *)json_body, body_len);
    }

    dump_header(&hdr, "发送报文");
    if (body_len > 0) {
        LOG("报文体: %s\n", json_body);
    }

    hton_header(&hdr);
    if (send_all(fd, &hdr, HEADER_SIZE) < 0) {
        LOG("发送头部失败\n");
        return -1;
    }
    if (body_len > 0 && send_all(fd, json_body, body_len) < 0) {
        LOG("发送Body失败\n");
        return -1;
    }
    return 0;
}

/* 接收并解析响应 */
static int recv_response(int fd, char *out_body, size_t out_size) {
    bank_header_t hdr;
    ssize_t n = recv_all(fd, &hdr, HEADER_SIZE, 10000);
    if (n <= 0) {
        LOG("接收响应头部失败 (n=%zd)\n", n);
        return -1;
    }
    ntoh_header(&hdr);
    dump_header(&hdr, "收到响应");

    if (hdr.body_length > 0) {
        if (hdr.body_length >= out_size) {
            LOG("响应体过长\n");
            return -1;
        }
        n = recv_all(fd, out_body, hdr.body_length, 10000);
        if (n <= 0) {
            LOG("接收响应Body失败\n");
            return -1;
        }
        out_body[hdr.body_length] = '\0';
        LOG("响应Body(%u字节): %s\n", (unsigned)hdr.body_length, out_body);
    } else {
        out_body[0] = '\0';
    }
    return 0;
}

/* 交互式演示菜单 */
static void interactive_session(int fd) {
    printf("\n╔═══════════════════════════════════════════════╗\n");
    printf("║        银行交易客户端 —— 交互式演示            ║\n");
    printf("╚═══════════════════════════════════════════════╝\n");
    printf("支持命令:\n");
    printf("  1 : 登录 (acct_id=62220001)\n");
    printf("  2 : 查询余额\n");
    printf("  3 : 转账 10000.00 到 62220002\n");
    printf("  4 : 发送心跳\n");
    printf("  5 : 查看当前TCP连接状态\n");
    printf("  9 : 断开连接\n");
    printf("  0 : 退出\n\n");

    char resp_body[MAX_BODY_LEN];
    int logged_in = 0;
    uint32_t seq = 1;

    while (g_running) {
        printf("请输入命令: ");
        fflush(stdout);
        char cmd[16];
        if (!fgets(cmd, sizeof(cmd), stdin)) break;

        switch (cmd[0]) {
        case '1': {
            LOG_STEP("执行登录操作\n");
            char body[256];
            snprintf(body, sizeof(body),
                "{\"acct_id\":\"62220001\",\"password\":\"123456\"}");
            if (send_packet(fd, MSG_LOGIN, body, seq++) == 0) {
                recv_response(fd, resp_body, sizeof(resp_body));
                if (strstr(resp_body, "resp_code\":0")) {
                    logged_in = 1;
                    printf("\n>>> 登录成功! <<<<<\n\n");
                }
            }
            break;
        }
        case '2': {
            LOG_STEP("执行余额查询\n");
            if (send_packet(fd, MSG_QUERY, "{}", seq++) == 0) {
                recv_response(fd, resp_body, sizeof(resp_body));
                {
                    double balance = 0;
                    char *p = strstr(resp_body, "\"balance\":");
                    if (p) balance = atof(p + 10);
                    printf("\n>>> 当前余额: %.2f CNY <<<<<\n\n", balance);
                }
            }
            break;
        }
        case '3': {
            LOG_STEP("执行转账操作\n");
            char body[256];
            snprintf(body, sizeof(body),
                "{\"to_acct\":\"62220002\",\"amount\":10000.00,"
                "\"remark\":\"测试转账\"}");
            if (send_packet(fd, MSG_TRANSFER, body, seq++) == 0) {
                recv_response(fd, resp_body, sizeof(resp_body));
                if (strstr(resp_body, "resp_code\":0")) {
                    printf("\n>>> 转账成功! <<<<<\n\n");
                } else {
                    printf("\n>>> 转账失败，请检查余额 <<<<<\n\n");
                }
            }
            break;
        }
        case '4': {
            LOG_STEP("发送心跳报文\n");
            if (send_packet(fd, MSG_HEARTBEAT, "{\"ping\":true}", seq++) == 0) {
                recv_response(fd, resp_body, sizeof(resp_body));
                printf("\n>>> 心跳正常 <<<<<\n\n");
            }
            break;
        }
        case '5': {
            print_socket_state(fd, "当前连接");
            break;
        }
        case '9': {
            LOG_STEP("主动断开连接\n");
            print_socket_state(fd, "断开前");

            printf("调用 shutdown(SHUT_WR) 发送FIN\n");
            shutdown(fd, SHUT_WR);
            print_socket_state(fd, "shutdown后");
            explain_tcp_state("FIN_WAIT1", "主动关闭方发送FIN");

            {
                char drain[256];
                int dn;
                while ((dn = recv(fd, drain, sizeof(drain), 0)) > 0) { (void)dn; }
            }
            close_socket(fd);
            printf("\n>>> 连接已断开 <<<<<\n\n");
            return;
        }
        case '0':
            g_running = 0;
            break;
        default:
            printf("未知命令\n");
            break;
        }
    }
}

/* 自动演示模式 */
static void auto_demo(int fd, const char *mode) {
    char resp_body[MAX_BODY_LEN];
    uint32_t seq = 1;

    if (strcmp(mode, "login") == 0) {
        LOG_STEP("【自动演示】登录流程\n");
        char body[256];
        snprintf(body, sizeof(body),
            "{\"acct_id\":\"62220001\",\"password\":\"123456\"}");
        send_packet(fd, MSG_LOGIN, body, seq++);
        recv_response(fd, resp_body, sizeof(resp_body));
    }
    else if (strcmp(mode, "query") == 0) {
        LOG_STEP("【自动演示】登录 -> 查询余额\n");
        char body[256];
        snprintf(body, sizeof(body),
            "{\"acct_id\":\"62220001\",\"password\":\"123456\"}");
        send_packet(fd, MSG_LOGIN, body, seq++);
        recv_response(fd, resp_body, sizeof(resp_body));
#ifdef _WIN32
        Sleep(500);
#else
        usleep(500000);
#endif
        send_packet(fd, MSG_QUERY, "{}", seq++);
        recv_response(fd, resp_body, sizeof(resp_body));
    }
    else if (strcmp(mode, "transfer") == 0) {
        LOG_STEP("【自动演示】登录 -> 转账 -> 查询\n");
        char body[256];
        snprintf(body, sizeof(body),
            "{\"acct_id\":\"62220001\",\"password\":\"123456\"}");
        send_packet(fd, MSG_LOGIN, body, seq++);
        recv_response(fd, resp_body, sizeof(resp_body));
#ifdef _WIN32
        Sleep(500);
#else
        usleep(500000);
#endif

        snprintf(body, sizeof(body),
            "{\"to_acct\":\"62220002\",\"amount\":50000.00}");
        send_packet(fd, MSG_TRANSFER, body, seq++);
        recv_response(fd, resp_body, sizeof(resp_body));
#ifdef _WIN32
        Sleep(500);
#else
        usleep(500000);
#endif

        send_packet(fd, MSG_QUERY, "{}", seq++);
        recv_response(fd, resp_body, sizeof(resp_body));
    }
    else {
        LOG("未知模式 '%s'，使用 interactive 模式\n", mode);
        interactive_session(fd);
        return;
    }

    LOG_STEP("演示完成，准备断开连接\n");
    print_socket_state(fd, "断开前");
    shutdown(fd, SHUT_WR);
    print_socket_state(fd, "shutdown后");
    {
        char drain[256];
        int dn;
        while ((dn = recv(fd, drain, sizeof(drain), 0)) > 0) { (void)dn; }
    }
    close_socket(fd);
    LOG("连接已关闭\n");
}

int main(int argc, char *argv[]) {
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

    const char *server_ip = (argc > 1) ? argv[1] : "127.0.0.1";
    const char *mode = (argc > 2) ? argv[2] : "interactive";

    printf("\n");
    printf("╔═══════════════════════════════════════════════════════════════╗\n");
    printf("║          银行交易客户端 —— Socket技术演示                    ║\n");
    printf("║          Bank Transaction Client (Educational)                ║\n");
    printf("╚═══════════════════════════════════════════════════════════════╝\n");
    printf("服务器: %s:%d | 模式: %s | 编码: UTF-8\n\n",
           server_ip, BANK_PORT, mode);

    /* ---------- socket() ---------- */
    LOG_STEP("【Step 1】socket(AF_INET, SOCK_STREAM, 0) 创建客户端Socket\n");
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        wsock_cleanup();
        exit(EXIT_FAILURE);
    }
    LOG("创建成功，fd=%d\n", fd);
    print_socket_state(fd, "刚创建");
    explain_tcp_state("CLOSED", "Socket刚创建");

    {
        int opt = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (char *)&opt, sizeof(opt));
        setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, (char *)&opt, sizeof(opt));
    }
    print_socket_options(fd, "配置后");

    /* ---------- connect() ---------- */
    LOG_STEP("【Step 2】connect() 连接服务器 %s:%d\n", server_ip, BANK_PORT);
    struct sockaddr_in serv_addr;
    memset(&serv_addr, 0, sizeof(serv_addr));
    serv_addr.sin_family = AF_INET;
    serv_addr.sin_port = htons(BANK_PORT);
    if (inet_pton(AF_INET, server_ip, &serv_addr.sin_addr) <= 0) {
        perror("inet_pton");
        close_socket(fd);
        wsock_cleanup();
        exit(EXIT_FAILURE);
    }

    print_socket_state(fd, "connect前");

    if (connect(fd, (struct sockaddr *)&serv_addr, sizeof(serv_addr)) < 0) {
        perror("connect");
        close_socket(fd);
        wsock_cleanup();
        exit(EXIT_FAILURE);
    }

    LOG("connect() 成功!\n");
    print_socket_state(fd, "connect后");
    explain_tcp_state("ESTABLISHED", "三次握手完成");

    printf("\n【TCP三次握手过程】\n");
    printf("  客户端: CLOSED -> SYN_SENT -> ESTABLISHED\n");
    printf("  服务端: LISTEN   -> SYN_RECV -> ESTABLISHED\n");
    printf("  ① 客户端发送 SYN(seq=x)\n");
    printf("  ② 服务端回复 SYN(seq=y, ack=x+1)\n");
    printf("  ③ 客户端回复 ACK(ack=y+1)，连接建立\n\n");

    /* ---------- 执行业务 ---------- */
    auto_demo(fd, mode);

    wsock_cleanup();
    printf("\n客户端退出\n");
    return 0;
}
