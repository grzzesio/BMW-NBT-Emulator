/* macOS POSIX port of nbt-glhost-v2 glh.h */
#ifndef GLH_H
#define GLH_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

typedef int32_t LONG;

enum {
    GLH_OK = 0, GLH_EPERM = 1, GLH_EINTR = 4, GLH_EIO = 5, GLH_EAGAIN = 11, GLH_EINVAL = 22,
    GLH_EPIPE = 32, GLH_ECONNRESET = 104, GLH_EPROTO = 71
};

#define DMA_REGION_BYTES 135168u
#define DMA_RING_CAP     65536u
#define DMA_OFF_ATTACHED 64u
#define DMA_OFF_STOP     68u
#define DMA_OFF_TX_HEAD  128u
#define DMA_OFF_TX_TAIL  192u
#define DMA_OFF_RX_HEAD  256u
#define DMA_OFF_RX_TAIL  320u
#define DMA_OFF_TX_RING  4096u
#define DMA_OFF_RX_RING  69632u

void glh_log(const char *fmt, ...);
void glh_log_init(void);

typedef struct glh_idle {
    uint64_t last_activity_ns;
} glh_idle;
void glh_idle_init(glh_idle *w);
void glh_idle_touch(glh_idle *w);
void glh_idle_wait(glh_idle *w);
void glh_idle_close(glh_idle *w);

typedef struct glh_dma {
    uint8_t *mmap_base;
    size_t mmap_size;
    uint8_t *remote;
    uint32_t phys;
    uint32_t tx_tail;
    uint32_t rx_head;
    uint8_t *cache;
    uint32_t cache_pos, cache_len;
    uint64_t bytes_read, bytes_written;
    volatile LONG *cancel;
    int last_error;
    glh_idle idle;
} glh_dma;

int  glh_dma_attach(glh_dma *d, const uint8_t payload[28], const char *config_path, volatile LONG *cancel);
long long glh_dma_read(glh_dma *d, void *dst, size_t n);
long long glh_dma_write(glh_dma *d, const void *src, size_t n);
void glh_dma_signal_stop(glh_dma *d);
void glh_dma_close(glh_dma *d);

typedef struct glh_channel glh_channel;
int  glh_channel_open(glh_channel **out);
int  glh_channel_read_exact(glh_channel *c, void *dst, size_t n);
int  glh_channel_write(glh_channel *c, const void *src, size_t n);
int  glh_channel_write_base(glh_channel *c, const void *src, size_t n);
int  glh_channel_is_socket(glh_channel *c);
volatile LONG *glh_channel_cancel_flag(glh_channel *c);
void glh_channel_use_dma(glh_channel *c, glh_dma *d);
glh_dma *glh_channel_dma(glh_channel *c);
void glh_channel_shutdown(glh_channel *c);

uint32_t glh_normalize_op(uint32_t op, uint32_t len);
int glh_validate(uint32_t op, const uint8_t *p, uint32_t len);

void glh_publish_init(void);
void glh_publish_async(uint8_t **pixels, int w, int h, const char *path);
int  glh_publish_sync(const uint8_t *pixels, int w, int h, const char *path);
void glh_publish_shutdown(void);

uint64_t glh_fnv1a64(const uint8_t *p, size_t n);
int glh_shader_cache_lookup(const char *dir, uint64_t hash, uint32_t length, int *blend, char **glsl);

int glh_render_session(glh_channel *ch);
void glh_render_release_dma(void);

static inline uint32_t rd_u32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline int32_t rd_i32(const uint8_t *p) { int32_t v; memcpy(&v, p, 4); return v; }
static inline float rd_f32(const uint8_t *p) { float v; memcpy(&v, p, 4); return v; }

#endif
