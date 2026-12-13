#include "glh.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

struct glh_channel {
    int socket_mode;
    int sock;
    volatile int sock_closed;
    pthread_t control_thread;
    int has_control_thread;
    volatile LONG closing;
    volatile LONG control_eof;
    volatile LONG cancel;
    uint64_t rx_bytes, tx_bytes;
    int port;
    glh_dma *dma;
};

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
}

static void close_socket_once(glh_channel *c)
{
    if (__sync_lock_test_and_set(&c->sock_closed, 1) == 0 && c->sock >= 0) {
        shutdown(c->sock, SHUT_RDWR);
        close(c->sock);
        c->sock = -1;
    }
}

static void *control_main(void *arg)
{
    glh_channel *c = (glh_channel *)arg;
    char buf[4096];
    for (;;) {
        ssize_t got = read(STDIN_FILENO, buf, sizeof buf);
        if (got == 0) break;
        if (got < 0) {
            if (errno == EINTR && !c->closing) continue;
            break;
        }
    }
    if (!c->closing) {
        __sync_lock_test_and_set(&c->control_eof, 1);
        __sync_lock_test_and_set(&c->cancel, 1);
        close_socket_once(c);
    }
    return NULL;
}

static int parse_port(const char *s, int *out)
{
    long v = 0;
    if (!s || !*s) return 0;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9') return 0;
        v = v * 10 + (*p - '0');
        if (v > 65535) return 0;
    }
    if (v < 1) return 0;
    *out = (int)v;
    return 1;
}

int glh_channel_open(glh_channel **out)
{
    glh_channel *c = (glh_channel *)calloc(1, sizeof *c);
    if (!c) return 1;
    c->sock = -1;
    *out = c;
    const char *port_env = getenv("GLHOST_QEMU_PORT");
    if (!port_env || !*port_env) return 0;
    c->socket_mode = 1;
    if (!parse_port(port_env, &c->port)) { glh_log("GLHOST_SOCKET_ERROR invalid GLHOST_QEMU_PORT"); return 2; }

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)c->port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    uint64_t start = now_ms();
    for (;;) {
        int s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s >= 0 && connect(s, (struct sockaddr *)&sa, sizeof sa) == 0) { c->sock = s; break; }
        int e = errno;
        if (s >= 0) close(s);
        if (now_ms() - start >= 10000) {
            glh_log("GLHOST_SOCKET_ERROR connect port=%d error=%d", c->port, e);
            return 2;
        }
        usleep(25000);
    }
    int one = 1;
    if (setsockopt(c->sock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one) != 0) {
        glh_log("GLHOST_SOCKET_ERROR TCP_NODELAY=%d", errno);
        return 2;
    }
    if (pthread_create(&c->control_thread, NULL, control_main, c) != 0) {
        glh_log("GLHOST_SOCKET_ERROR control thread=%d", errno);
        return 2;
    }
    c->has_control_thread = 1;
    glh_log("GLHOST_NATIVE_SOCKET_CONNECTED port=%d", c->port);
    return 0;
}

static long long base_read(glh_channel *c, void *dst, size_t n)
{
    if (c->socket_mode) {
        for (;;) {
            ssize_t r = recv(c->sock, dst, n, 0);
            if (r > 0) { c->rx_bytes += (uint64_t)r; return r; }
            if (r == 0) return 0;
            if (errno == EINTR && !c->cancel) continue;
            return -1;
        }
    }
    ssize_t r = read(STDIN_FILENO, dst, n);
    return r;
}

int glh_channel_read_exact(glh_channel *c, void *dst, size_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n > 0) {
        long long r = c->dma ? glh_dma_read(c->dma, p, n) : base_read(c, p, n);
        if (r <= 0) return 0;
        p += r;
        n -= (size_t)r;
    }
    return 1;
}

int glh_channel_write_base(glh_channel *c, const void *src, size_t n)
{
    const char *p = (const char *)src;
    while (n > 0) {
        if (c->socket_mode) {
            ssize_t r = send(c->sock, p, n, 0);
            if (r <= 0) {
                if (r < 0 && errno == EINTR && !c->cancel) continue;
                return -1;
            }
            c->tx_bytes += (uint64_t)r;
            p += r;
            n -= (size_t)r;
        } else {
            ssize_t put = write(STDOUT_FILENO, p, n);
            if (put <= 0) return -1;
            p += put;
            n -= (size_t)put;
        }
    }
    return 0;
}

int glh_channel_write(glh_channel *c, const void *src, size_t n)
{
    if (!c->dma) return glh_channel_write_base(c, src, n);
    long long r = glh_dma_write(c->dma, src, n);
    return r == (long long)n ? 0 : -1;
}

int glh_channel_is_socket(glh_channel *c) { return c->socket_mode; }
volatile LONG *glh_channel_cancel_flag(glh_channel *c) { return &c->cancel; }
void glh_channel_use_dma(glh_channel *c, glh_dma *d) { c->dma = d; }
glh_dma *glh_channel_dma(glh_channel *c) { return c->dma; }

void glh_channel_shutdown(glh_channel *c)
{
    if (!c || !c->socket_mode) return;
    __sync_lock_test_and_set(&c->closing, 1);
    __sync_lock_test_and_set(&c->cancel, 1);
    close_socket_once(c);
    if (c->has_control_thread) {
        pthread_detach(c->control_thread);
        c->has_control_thread = 0;
    }
    glh_log("GLHOST_NATIVE_SOCKET_COUNTS rx=%llu tx=%llu", (unsigned long long)c->rx_bytes, (unsigned long long)c->tx_bytes);
    glh_log("GLHOST_NATIVE_SOCKET_STOP control_eof=%d control_joined=1", c->control_eof ? 1 : 0);
}
