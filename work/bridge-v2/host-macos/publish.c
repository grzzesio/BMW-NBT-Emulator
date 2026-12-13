#include "glh.h"
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define PATH_LIMIT 4095

int glh_publish_sync(const uint8_t *rgba, int w, int h, const char *path)
{
    if (!path || !*path || w <= 0 || h <= 0) return 0;
    char header[64];
    int hl = snprintf(header, sizeof header, "P6\n%d %d\n255\n", w, h);
    size_t row = (size_t)w * 3, total = (size_t)hl + row * (size_t)h;
    uint8_t *file = (uint8_t *)malloc(total);
    if (!file) return 0;
    memcpy(file, header, (size_t)hl);
    uint8_t *dst = file + hl;
    for (int y = 0; y < h; y++) {
        const uint8_t *src = rgba + (size_t)(h - 1 - y) * (size_t)w * 4;
        for (int x = 0; x < w; x++) {
            dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2];
            dst += 3; src += 4;
        }
    }
    size_t plen = strlen(path);
    char *tmp = (char *)malloc(plen + 5);
    if (!tmp) { free(file); return 0; }
    memcpy(tmp, path, plen);
    memcpy(tmp + plen, ".tmp", 5);
    int ok = 0;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        size_t off = 0;
        while (off < total) {
            ssize_t wr = write(fd, file + off, total - off);
            if (wr <= 0) break;
            off += (size_t)wr;
        }
        int cl = close(fd);
        if (off == total && cl == 0) ok = (rename(tmp, path) == 0);
    }
    free(tmp);
    free(file);
    return ok;
}

static struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    pthread_t thread;
    uint8_t *buf;
    size_t cap;
    int w, h;
    char path[PATH_LIMIT + 1];
    int pending, busy, stop, ready;
} P = {
    .lock = PTHREAD_MUTEX_INITIALIZER,
    .changed = PTHREAD_COND_INITIALIZER,
};

static void *publish_main(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&P.lock);
    for (;;) {
        while (!P.pending && !P.stop) pthread_cond_wait(&P.changed, &P.lock);
        if (!P.pending) break;
        P.pending = 0;
        P.busy = 1;
        pthread_mutex_unlock(&P.lock);
        glh_publish_sync(P.buf, P.w, P.h, P.path);
        pthread_mutex_lock(&P.lock);
        P.busy = 0;
        pthread_cond_broadcast(&P.changed);
    }
    pthread_mutex_unlock(&P.lock);
    return NULL;
}

void glh_publish_init(void)
{
    P.ready = (pthread_create(&P.thread, NULL, publish_main, NULL) == 0);
}

void glh_publish_async(uint8_t **pixels, int w, int h, const char *path)
{
    size_t need = (size_t)w * (size_t)h * 4;
    if (!P.ready || !path || strlen(path) > PATH_LIMIT) { glh_publish_sync(*pixels, w, h, path); return; }
    pthread_mutex_lock(&P.lock);
    while (P.pending || P.busy) pthread_cond_wait(&P.changed, &P.lock);
    if (P.cap != need) {
        uint8_t *nb = (uint8_t *)realloc(P.buf, need);
        if (!nb) { pthread_mutex_unlock(&P.lock); glh_publish_sync(*pixels, w, h, path); return; }
        P.buf = nb;
        P.cap = need;
    }
    uint8_t *mine = *pixels;
    *pixels = P.buf;
    P.buf = mine;
    P.w = w;
    P.h = h;
    memcpy(P.path, path, strlen(path) + 1);
    P.pending = 1;
    pthread_cond_broadcast(&P.changed);
    pthread_mutex_unlock(&P.lock);
}

void glh_publish_shutdown(void)
{
    if (!P.ready) return;
    pthread_mutex_lock(&P.lock);
    while (P.pending || P.busy) pthread_cond_wait(&P.changed, &P.lock);
    P.stop = 1;
    pthread_cond_broadcast(&P.changed);
    pthread_mutex_unlock(&P.lock);
    pthread_join(P.thread, NULL);
    P.ready = 0;
}
