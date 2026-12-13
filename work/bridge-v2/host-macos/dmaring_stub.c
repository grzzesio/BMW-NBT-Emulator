#include "glh.h"

int glh_dma_attach(glh_dma *d, const uint8_t payload[28], const char *config_path, volatile LONG *cancel)
{
    (void)d; (void)payload; (void)config_path; (void)cancel;
    return -GLH_EPERM;
}

long long glh_dma_read(glh_dma *d, void *dst, size_t n) { (void)d; (void)dst; (void)n; return -1; }
long long glh_dma_write(glh_dma *d, const void *src, size_t n) { (void)d; (void)src; (void)n; return -1; }
void glh_dma_signal_stop(glh_dma *d) { (void)d; }
void glh_dma_close(glh_dma *d) { (void)d; }
