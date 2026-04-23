/**
 * bank_protocol.h
 * 银行交易报文协议定义与工具函数
 * 编码：UTF-8
 * 适用：Linux/gcc, Windows/MinGW-w64
 */

#ifndef BANK_PROTOCOL_H
#define BANK_PROTOCOL_H

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>
#include <string.h>
#include "platform_compat.h"

/* ============ 协议常量 ============ */
#define BANK_PORT           9876
#define BANK_MAGIC          0x424E4B20  /* "BNK " */
#define PROTO_VERSION       1
#define MAX_BODY_LEN        4096
#define MAX_PACKET_LEN      ((int)sizeof(bank_header_t) + MAX_BODY_LEN)

/* 交易类型 */
enum {
    MSG_HEARTBEAT = 0x00,   /* 心跳 */
    MSG_LOGIN     = 0x01,   /* 登录 */
    MSG_TRANSFER  = 0x10,   /* 转账 */
    MSG_QUERY     = 0x11,   /* 余额查询 */
    MSG_RESPONSE  = 0x80,   /* 响应 */
    MSG_ERROR     = 0xFF    /* 错误 */
};

/* 响应码 */
enum {
    RESP_OK             = 0,
    RESP_INVALID_AUTH   = 1001,
    RESP_INSUFFICIENT   = 1002,
    RESP_INVALID_ACCT   = 1003,
    RESP_SYSTEM_ERR     = 9999
};

/* ============ 报文头结构（网络字节序） ============ */
#ifdef _WIN32
#pragma pack(push, 1)
typedef struct {
    uint32_t magic;         /* 魔数 0x424E4B20 */
    uint16_t version;       /* 协议版本 */
    uint16_t msg_type;      /* 消息类型 */
    uint32_t body_length;   /* Body长度（不含头） */
    uint32_t checksum;      /* 简单校验和 */
    uint64_t timestamp;     /* 微秒级时间戳 */
    uint32_t seq_no;        /* 报文序号 */
    char     reserved[8];   /* 保留，对齐到32字节 */
} bank_header_t;
#pragma pack(pop)
#else
typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t msg_type;
    uint32_t body_length;
    uint32_t checksum;
    uint64_t timestamp;
    uint32_t seq_no;
    char     reserved[8];
} bank_header_t;
#endif

#define HEADER_SIZE  ((int)sizeof(bank_header_t))  /* 32字节 */

/* ============ 工具函数 ============ */

/* 打印当前时间戳到微秒 */
static inline void print_timestamp(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);
    printf("[%04d-%02d-%02d %02d:%02d:%02d.%06ld] ",
           tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
           tm.tm_hour, tm.tm_min, tm.tm_sec, ts.tv_nsec / 1000);
}

/* 打印带时间戳的消息 */
#define LOG(fmt, ...) do { \
    print_timestamp(); \
    printf("[%-12s:%4d] " fmt, __FUNCTION__, __LINE__, ##__VA_ARGS__); \
} while(0)

/* 打印带颜色高亮的关键步骤（ANSI转义码，仅Linux终端/Windows Terminal） */
#define STEP_COLOR_BEGIN  "\033[1;32m"
#define STEP_COLOR_END    "\033[0m"

#define LOG_STEP(fmt, ...) do { \
    print_timestamp(); \
    printf(STEP_COLOR_BEGIN "[===> STEP] " fmt STEP_COLOR_END, ##__VA_ARGS__); \
} while(0)

/* 计算简单校验和（Adler32简化版） */
static inline uint32_t calc_checksum(const uint8_t *data, size_t len) {
    uint32_t a = 1, b = 0;
    size_t i;
    for (i = 0; i < len; i++) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

/* 主机字节序 ↔ 网络字节序（header整体转换） */
static inline void hton_header(bank_header_t *h) {
    h->magic       = htonl(h->magic);
    h->version     = htons(h->version);
    h->msg_type    = htons(h->msg_type);
    h->body_length = htonl(h->body_length);
    h->checksum    = htonl(h->checksum);
    h->timestamp   = htobe64(h->timestamp);
    h->seq_no      = htonl(h->seq_no);
}

static inline void ntoh_header(bank_header_t *h) {
    h->magic       = ntohl(h->magic);
    h->version     = ntohs(h->version);
    h->msg_type    = ntohs(h->msg_type);
    h->body_length = ntohl(h->body_length);
    h->checksum    = ntohl(h->checksum);
    h->timestamp   = be64toh(h->timestamp);
    h->seq_no      = ntohl(h->seq_no);
}

/* 初始化报文头 */
static inline void init_header(bank_header_t *h, uint16_t type,
                                uint32_t body_len, uint32_t seq) {
    memset(h, 0, sizeof(*h));
    h->magic     = BANK_MAGIC;
    h->version   = PROTO_VERSION;
    h->msg_type  = type;
    h->body_length = body_len;
    h->seq_no    = seq;
    {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        h->timestamp = (uint64_t)ts.tv_sec * 1000000ULL + ts.tv_nsec / 1000;
    }
}

/* 打印报文头信息（调试用） */
static inline void dump_header(const bank_header_t *h, const char *prefix) {
    const char *type_str = "UNKNOWN";
    switch (h->msg_type) {
        case MSG_HEARTBEAT: type_str = "HEARTBEAT"; break;
        case MSG_LOGIN:     type_str = "LOGIN";     break;
        case MSG_TRANSFER:  type_str = "TRANSFER";  break;
        case MSG_QUERY:     type_str = "QUERY";     break;
        case MSG_RESPONSE:  type_str = "RESPONSE";  break;
        case MSG_ERROR:     type_str = "ERROR";     break;
    }
    LOG("%s | Type=%s(%u) Seq=%u BodyLen=%u Checksum=0x%08X\n",
        prefix, type_str, (unsigned)h->msg_type, (unsigned)h->seq_no,
        (unsigned)h->body_length, (unsigned)h->checksum);
}

/* 完整的报文发送（保证发送指定字节数） */
ssize_t send_all(int sockfd, const void *buf, size_t len);

/* 完整的报文接收（保证接收指定字节数，带超时） */
ssize_t recv_all(int sockfd, void *buf, size_t len, int timeout_ms);

#endif /* BANK_PROTOCOL_H */
