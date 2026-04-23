# 银行交易报文网络传输演示程序（C/Socket）

> **目标**：通过一套完整的 C 语言 Socket 程序，展示银行核心交易系统的网络通信细节，包括 TCP 状态机转换、二进制报文协议设计、UTF-8 编码处理、心跳保活、优雅关闭等关键技术。
>
> **适用平台**：Linux (Ubuntu/CentOS) + GCC  
> **编码**：UTF-8

---

## 目录结构

```
bank_socket_demo/
├── bank_protocol.h      # 协议定义、报文头结构、工具宏
├── bank_protocol.c      # send_all / recv_all 可靠传输实现
├── tcp_state_monitor.h  # TCP状态监控（读取 /proc/net/tcp + getsockopt）
├── bank_server.c        # 交易服务端（模拟银行核心网关）
├── bank_client.c        # 交易客户端（模拟柜面/手机银行）
├── Makefile             # 编译脚本
└── README.md            # 本文档
```

---

## 快速开始

### 编译

```bash
cd bank_socket_demo
make
```

生成两个可执行文件：
- `bank_server` —— 服务端
- `bank_client` —— 客户端

### 运行服务端

```bash
./bank_server
```

### 运行客户端（另一个终端）

```bash
# 交互模式（推荐学习用）
./bank_client 127.0.0.1 interactive

# 自动演示登录
./bank_client 127.0.0.1 login

# 自动演示登录+查询余额
./bank_client 127.0.0.1 query

# 自动演示登录+转账+查询
./bank_client 127.0.0.1 transfer
```

---

## 核心技术展示

### 1. TCP 状态机可视化

程序在关键节点调用 `print_socket_state()` 和 `explain_tcp_state()`，实时展示当前 Socket 的 TCP 状态：

| 阶段 | 服务端状态 | 客户端状态 | 说明 |
|------|-----------|-----------|------|
| socket() | CLOSED | CLOSED | 刚创建fd |
| bind() | CLOSED | — | 绑定端口 |
| listen() | LISTEN | — | 等待SYN |
| connect() | — | SYN_SENT | 发送SYN |
| accept() | SYN_RECV → ESTABLISHED | — | 收到SYN，回复SYN+ACK |
| connect返回 | — | ESTABLISHED | 收到SYN+ACK，回复ACK |
| 数据传输 | ESTABLISHED | ESTABLISHED | 三次握手完成 |
| shutdown() | FIN_WAIT1 | — | 主动关闭方发送FIN |
| 收到FIN | FIN_WAIT2 | — | 收到ACK，等待对方FIN |
| close() | TIME_WAIT | — | 等待2MSL |

**观察方法**：程序运行时会自动打印状态。你也可以同时打开第三个终端监控：

```bash
# 实时监控TCP连接状态
watch -n 0.5 'cat /proc/net/tcp | grep "$(pidof bank_server)"'

# 或查看socket详细信息
ss -tanp | grep bank_
```

### 2. 银行交易报文协议

采用 **固定长度二进制头 + UTF-8 JSON 报文体** 的设计：

```
+--------+---------+----------+------------+-----------+-----------+--------+----------+
| magic  | version | msg_type | body_length| checksum  | timestamp | seq_no | reserved |
| 4字节  | 2字节   | 2字节    | 4字节      | 4字节     | 8字节     | 4字节  | 8字节    |
+--------+---------+----------+------------+-----------+-----------+--------+----------+
|                                     JSON Body (UTF-8)                                 |
+---------------------------------------------------------------------------------------+
```

- **Magic (0x424E4B20)**：快速识别合法报文，防止垃圾数据
- **Checksum**：Adler32 简化版，验证数据完整性
- **Timestamp**：微秒级时间戳，用于延迟分析和排重
- **Seq No**：报文序号，用于防重放和顺序校验

**金融场景意义**：
- 二进制头保证解析效率和边界清晰
- JSON Body 便于调试和扩展，支持中文 UTF-8
- 固定头长度便于做零拷贝和内存池优化

### 3. Socket 选项详解

```c
SO_REUSEADDR = 1    // 快速重启复用端口，避免"Address in use"
TCP_NODELAY  = 1    // 禁用Nagle算法，降低小包延迟（交易系统必开）
SO_KEEPALIVE = 1    // TCP层保活，检测死连接
TCP_KEEPIDLE = 10   // 10秒空闲后开始探测
TCP_KEEPINTVL= 5    // 探测间隔5秒
TCP_KEEPCNT  = 3    // 连续3次无响应则断开
```

### 4. 可靠传输机制

- `send_all()`：循环发送，处理 `EINTR` 信号中断和部分发送
- `recv_all()`：带 `select()` 超时控制，防止永久阻塞
- 报文边界：先收32字节头 → 根据 `body_length` 收Body → 完整报文交付

### 5. UTF-8 中文处理

```c
setlocale(LC_ALL, "");   // 设置本地化，支持终端输出中文
```

- 报文体使用 UTF-8 编码的 JSON，天然支持中文账户名、交易附言
- 服务端响应包含中文： `"status":"成功"`、`"welcome_msg":"欢迎使用银行核心交易系统"`
- 日志打印使用 `wchar_t` 无关的普通 `char` + UTF-8，兼容所有 Linux 终端

### 6. 心跳与超时

- 客户端可发送 `MSG_HEARTBEAT`，服务端回复 PONG
- 服务端 60 秒无数据自动断开空闲连接，防止资源泄漏
- 生产环境通常配合应用层心跳（如每 30 秒一次），比 TCP Keepalive 更灵敏

### 7. 优雅关闭（Graceful Shutdown）

```
服务端: shutdown(SHUT_WR) → 发送FIN → FIN_WAIT1 → FIN_WAIT2 → TIME_WAIT
客户端: 收到FIN → CLOSE_WAIT → close() → LAST_ACK → 消失
```

程序展示了标准的 TCP 四次挥手过程，解释了 `TIME_WAIT` 存在的意义（等待 2MSL，确保最后一个 ACK 到达）。

---

## 交易类型演示

### 登录（MSG_LOGIN）

请求体：
```json
{"acct_id":"62220001","password":"123456"}
```

响应体：
```json
{"resp_code":0,"resp_msg":"登录成功","status":"成功","server_time":1713840000,"user_name":"张三","welcome_msg":"欢迎使用银行核心交易系统"}
```

### 余额查询（MSG_QUERY）

响应体：
```json
{"resp_code":0,"resp_msg":"查询成功","status":"成功","server_time":1713840000,"acct_id":"62220001","name":"张三","balance":100000.00,"currency":"CNY","query_time":"刚刚"}
```

### 转账（MSG_TRANSFER）

请求体：
```json
{"to_acct":"62220002","amount":10000.00,"remark":"测试转账"}
```

响应体：
```json
{"resp_code":0,"resp_msg":"转账成功","status":"成功","server_time":1713840000,"from_acct":"62220001","to_acct":"62220002","amount":10000.00,"remain":90000.00,"serial_no":"TXN000001"}
```

---

## 扩展思考（供技术人员讨论）

1. **为什么用 fork 而不是线程池/ epoll？**
   - 教学演示优先展示 Socket API 和 TCP 状态机，fork 模型最简单清晰
   - 生产环境应使用 epoll + 线程池（C）或 Netty（Java），参考课程中的模块4/6

2. **如何处理半包/粘包？**
   - 本程序通过固定长度头（32字节）+ `body_length` 字段解决
   - 生产环境可考虑 TLV（Type-Length-Value）或 Protobuf 变长编码

3. **为什么 TIME_WAIT 状态持续 2MSL？**
   - 防止最后一个 ACK 丢失导致对端重发 FIN
   - 防止旧连接的延迟报文干扰新连接（使用相同四元组时）
   - 可通过 `SO_LINGER` 或 `tcp_tw_reuse` 调优，但金融系统不建议激进调优

4. **如何防范重放攻击？**
   - 本程序有序号（seq_no）和时间戳，可扩展为：
   - 服务端维护已处理的 seq_no 窗口（如 10000 个）
   - 时间戳与服务器时间差超过阈值（如 5 秒）则拒绝
   - 结合 Nonce + HMAC-SHA256 签名

---

## 依赖与限制

- **Linux 内核 2.6+**：需要 `/proc/net/tcp` 和 `TCP_INFO` 支持
- **GCC 7+**：支持 C11 标准
- **终端支持 UTF-8**：确保 `LANG=zh_CN.UTF-8` 或类似设置
- **非生产代码**：简化了并发控制、持久化、加密、审计等生产环节

---

## 作者

金融科技部网络编程实战课程教学组  
用于《金融科技网络编程实战》Day 1 / Day 2 实验演示
