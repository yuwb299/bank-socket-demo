/* platform_compat.h - 跨平台兼容层 (Linux / Windows-MinGW) */
#ifndef PLATFORM_COMPAT_H
#define PLATFORM_COMPAT_H

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
    #endif
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #include <windows.h>
    #include <io.h>
    #include <process.h>
    #include <iphlpapi.h>
    #include <stdint.h>
    #include <stdlib.h>
    #include <string.h>
    #include <time.h>

    /* 字节序转换 (MinGW通常没有endian.h) */
    #ifndef htobe64
        #ifdef __GNUC__
            #define htobe64(x) __builtin_bswap64(x)
            #define be64toh(x) __builtin_bswap64(x)
        #else
            static inline uint64_t _my_bswap64(uint64_t x) {
                return ((x & 0x00000000000000FFULL) << 56) |
                       ((x & 0x000000000000FF00ULL) << 40) |
                       ((x & 0x0000000000FF0000ULL) << 24) |
                       ((x & 0x00000000FF000000ULL) <<  8) |
                       ((x & 0x000000FF00000000ULL) >>  8) |
                       ((x & 0x0000FF0000000000ULL) >> 24) |
                       ((x & 0x00FF000000000000ULL) >> 40) |
                       ((x & 0xFF00000000000000ULL) >> 56);
            }
            #define htobe64(x) _my_bswap64(x)
            #define be64toh(x) _my_bswap64(x)
        #endif
    #endif

    /* socket关闭 */
    #define close_socket(fd) closesocket(fd)

    /* shutdown常量 */
    #ifndef SHUT_WR
        #define SHUT_WR  SD_SEND
        #define SHUT_RD  SD_RECEIVE
        #define SHUT_RDWR SD_BOTH
    #endif

    /* MSG_NOSIGNAL Windows不需要 */
    #ifndef MSG_NOSIGNAL
        #define MSG_NOSIGNAL 0
    #endif

    /* 信号兼容 */
    #ifndef SIGPIPE
        #define SIGPIPE 13
    #endif
    #ifndef SA_RESTART
        #define SA_RESTART 0
    #endif

    /* 线程 */
    #include <pthread.h>
    typedef pthread_t thread_t;
    #define thread_create(th, fn, arg) pthread_create(th, NULL, fn, arg)
    #define thread_detach(th) pthread_detach(th)
    #define thread_join(th) pthread_join(th, NULL)

    /* localtime_r兼容 (Windows localtime_s参数顺序与C11相反) */
    static inline struct tm *compat_localtime_r(const time_t *timep, struct tm *result) {
        struct tm *p = localtime(timep);
        if (p) {
            memcpy(result, p, sizeof(struct tm));
            return result;
        }
        return NULL;
    }
    #define localtime_r compat_localtime_r

    /* Winsock初始化/清理 */
    static inline int wsock_init(void) {
        WSADATA wsaData;
        int r = WSAStartup(MAKEWORD(2, 2), &wsaData);
        if (r != 0) {
            fprintf(stderr, "WSAStartup failed: %d\n", r);
        }
        return r;
    }
    static inline void wsock_cleanup(void) {
        WSACleanup();
    }

    /* Windows TCP状态映射 (MIB_TCP_STATE -> 我们的枚举) */
    static inline int map_windows_tcp_state(DWORD state) {
        return (int)state; /* Windows状态码与Linux /proc/net/tcp一致 */
    }

#else
    /* Linux / POSIX */
    #include <unistd.h>
    #include <arpa/inet.h>
    #include <sys/socket.h>
    #include <netinet/in.h>
    #include <netinet/tcp.h>
    #include <sys/select.h>
    #include <endian.h>
    #include <sys/wait.h>
    #include <pthread.h>

    #define close_socket(fd) close(fd)

    typedef pthread_t thread_t;
    #define thread_create(th, fn, arg) pthread_create(th, NULL, fn, arg)
    #define thread_detach(th) pthread_detach(th)
    #define thread_join(th) pthread_join(th, NULL)

    static inline int wsock_init(void) { return 0; }
    static inline void wsock_cleanup(void) {}

    static inline int map_windows_tcp_state(DWORD state) { (void)state; return 0; }
#endif

#endif
