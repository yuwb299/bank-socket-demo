/**
 * bank_protocol.c
 * 银行交易报文协议实现：可靠发送/接收、UTF-8处理
 */

#include "bank_protocol.h"
#include <errno.h>

/* 保证发送len字节，处理部分发送和信号中断 */
ssize_t send_all(int sockfd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t total = 0;
    while (total < len) {
        ssize_t n = send(sockfd, (const char *)(p + total), (int)(len - total), MSG_NOSIGNAL);
        if (n < 0) {
#ifdef _WIN32
            int err = WSAGetLastError();
            if (err == WSAEINTR) continue;
            if (err == WSAEWOULDBLOCK) {
                Sleep(1);
                continue;
            }
#else
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                usleep(1000);
                continue;
            }
#endif
            return -1;
        }
        if (n == 0) return -1;
        total += (size_t)n;
    }
    return (ssize_t)total;
}

/* 保证接收len字节，带超时（毫秒） */
ssize_t recv_all(int sockfd, void *buf, size_t len, int timeout_ms) {
    uint8_t *p = (uint8_t *)buf;
    size_t total = 0;

    while (total < len) {
        fd_set rfds;
        struct timeval tv;
        int ret;

        FD_ZERO(&rfds);
        FD_SET((unsigned int)sockfd, &rfds);
        tv.tv_sec  = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;

        ret = select(sockfd + 1, &rfds, NULL, NULL,
                     (timeout_ms < 0) ? NULL : &tv);
        if (ret < 0) {
#ifndef _WIN32
            if (errno == EINTR) continue;
#else
            if (WSAGetLastError() == WSAEINTR) continue;
#endif
            return -1;
        }
        if (ret == 0) {
            LOG("[超时] 等待数据超时 (%d ms)，已接收 %zu/%zu 字节\n",
                timeout_ms, total, len);
            return -2;
        }

        int n = recv(sockfd, (char *)(p + total), (int)(len - total), 0);
        if (n < 0) {
#ifndef _WIN32
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
#else
            int err = WSAGetLastError();
            if (err == WSAEINTR) continue;
            if (err == WSAEWOULDBLOCK) continue;
#endif
            return -1;
        }
        if (n == 0) {
            LOG("[断开] 对端关闭连接，已接收 %zu/%zu 字节\n", total, len);
            return 0;
        }
        total += (size_t)n;
    }
    return (ssize_t)total;
}
