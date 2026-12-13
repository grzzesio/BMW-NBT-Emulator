#include "glh.h"
#include <pthread.h>
#include <stdio.h>
#include <stdarg.h>

static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_log_ready = 0;

void glh_log_init(void)
{
    pthread_mutex_lock(&g_log_lock);
    if (!g_log_ready) {
        setvbuf(stderr, NULL, _IONBF, 0);
        g_log_ready = 1;
    }
    pthread_mutex_unlock(&g_log_lock);
}

void glh_log(const char *fmt, ...)
{
    char buf[2048];
    va_list ap;
    if (!g_log_ready) glh_log_init();
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof buf - 2) n = (int)sizeof buf - 2;
    buf[n++] = '\n';
    pthread_mutex_lock(&g_log_lock);
    fwrite(buf, 1, (size_t)n, stderr);
    fflush(stderr);
    pthread_mutex_unlock(&g_log_lock);
}
