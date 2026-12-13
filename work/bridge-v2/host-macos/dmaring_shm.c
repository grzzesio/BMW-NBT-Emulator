#include "glh.h"
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

static int write_allowed(uint32_t off, uint32_t n)
{
    if (n == 4 && (off == 64 || off == 68 || off == 192 || off == 196 || off == 256 || off == 260)) return 1;
    return off >= DMA_OFF_RX_RING && (uint64_t)off + n <= DMA_REGION_BYTES;
}

static int glh_dma_mem_read(glh_dma *d, uint32_t off, void *dst, uint32_t n)
{
    if ((uint64_t)off + n > DMA_REGION_BYTES || off >= DMA_REGION_BYTES) return -GLH_EINVAL;
    if (n == 0) return 0;
    __sync_synchronize();
    memcpy(dst, d->remote + off, n);
    return 0;
}

static int glh_dma_mem_write(glh_dma *d, uint32_t off, const void *src, uint32_t n)
{
    if ((uint64_t)off + n > DMA_REGION_BYTES || off >= DMA_REGION_BYTES) return -GLH_EINVAL;
    if (!write_allowed(off, n)) return -GLH_EPERM;
    if (n == 0) return 0;
    memcpy(d->remote + off, src, n);
    __sync_synchronize();
    return 0;
}

static int read_cursor(glh_dma *d, uint32_t off, uint32_t *out)
{
    uint32_t vc[2], again;
    int rc = glh_dma_mem_read(d, off, vc, 8);
    if (rc) return rc;
    rc = glh_dma_mem_read(d, off, &again, 4);
    if (rc) return rc;
    if (vc[0] != again || vc[1] != ~vc[0]) return 0;
    *out = vc[0];
    return 1;
}

static int publish_cursor(glh_dma *d, uint32_t off, uint32_t v)
{
    uint32_t c = ~v;
    int rc = glh_dma_mem_write(d, off, &v, 4);
    if (rc) return rc;
    __sync_synchronize();
    rc = glh_dma_mem_write(d, off + 4, &c, 4);
    __sync_synchronize();
    return rc;
}

static int cancelled(glh_dma *d) { return d->cancel && *d->cancel != 0; }

static int alloc_cache(glh_dma *d)
{
    d->cache = (uint8_t *)malloc(DMA_RING_CAP);
    d->cache_pos = d->cache_len = 0;
    return d->cache != NULL;
}

long long glh_dma_read(glh_dma *d, void *dst, size_t n)
{
    uint8_t *out = (uint8_t *)dst;
    size_t delivered = 0;
    while (delivered < n) {
        if (d->cache_pos < d->cache_len) {
            size_t take = d->cache_len - d->cache_pos;
            if (take > n - delivered) take = n - delivered;
            memcpy(out + delivered, d->cache + d->cache_pos, take);
            d->cache_pos += (uint32_t)take;
            delivered += take;
            continue;
        }
        if (cancelled(d)) return (long long)delivered;
        uint32_t head;
        int rc = read_cursor(d, DMA_OFF_TX_HEAD, &head);
        if (rc < 0) { d->last_error = GLH_EIO; return delivered ? (long long)delivered : -1; }
        if (rc == 0) { glh_idle_wait(&d->idle); continue; }
        uint32_t avail = head - d->tx_tail;
        if (avail > DMA_RING_CAP) {
            glh_log("GLHOST_DMA_BAD_TX head=%u tail=%u", head, d->tx_tail);
            d->last_error = GLH_EPROTO;
            return -1;
        }
        if (avail == 0) {
            if (delivered) return (long long)delivered;
            glh_idle_wait(&d->idle);
            continue;
        }
        uint32_t pos = d->tx_tail % DMA_RING_CAP;
        uint32_t chunk = DMA_RING_CAP - pos;
        if (chunk > avail) chunk = avail;
        rc = glh_dma_mem_read(d, DMA_OFF_TX_RING + pos, d->cache, chunk);
        if (rc) { d->last_error = GLH_EIO; return delivered ? (long long)delivered : -1; }
        d->tx_tail += chunk;
        if (publish_cursor(d, DMA_OFF_TX_TAIL, d->tx_tail)) { d->last_error = GLH_EIO; return -1; }
        d->cache_pos = 0;
        d->cache_len = chunk;
        d->bytes_read += chunk;
        glh_idle_touch(&d->idle);
    }
    return (long long)delivered;
}

long long glh_dma_write(glh_dma *d, const void *src, size_t n)
{
    const uint8_t *in = (const uint8_t *)src;
    size_t done = 0;
    while (done < n) {
        if (cancelled(d)) { d->last_error = GLH_EPIPE; return done ? (long long)done : -1; }
        uint32_t tail;
        int rc = read_cursor(d, DMA_OFF_RX_TAIL, &tail);
        if (rc < 0) { d->last_error = GLH_EIO; return done ? (long long)done : -1; }
        if (rc == 0) { glh_idle_wait(&d->idle); continue; }
        uint32_t used = d->rx_head - tail;
        if (used > DMA_RING_CAP) {
            glh_log("GLHOST_DMA_BAD_RX head=%u tail=%u", d->rx_head, tail);
            d->last_error = GLH_EPROTO;
            return -1;
        }
        uint32_t free_b = DMA_RING_CAP - used;
        if (free_b == 0) { glh_idle_wait(&d->idle); continue; }
        uint32_t pos = d->rx_head % DMA_RING_CAP;
        uint32_t chunk = DMA_RING_CAP - pos;
        if (chunk > free_b) chunk = free_b;
        if (chunk > n - done) chunk = (uint32_t)(n - done);
        rc = glh_dma_mem_write(d, DMA_OFF_RX_RING + pos, in + done, chunk);
        if (rc) { d->last_error = GLH_EIO; return done ? (long long)done : -1; }
        __sync_synchronize();
        d->rx_head += chunk;
        if (publish_cursor(d, DMA_OFF_RX_HEAD, d->rx_head)) { d->last_error = GLH_EIO; return -1; }
        done += chunk;
        d->bytes_written += chunk;
        glh_idle_touch(&d->idle);
    }
    return (long long)done;
}

void glh_dma_signal_stop(glh_dma *d)
{
    uint32_t one = 1;
    if (d && d->remote) glh_dma_mem_write(d, DMA_OFF_STOP, &one, 4);
}

void glh_dma_close(glh_dma *d)
{
    if (!d) return;
    if (d->mmap_base && d->mmap_base != MAP_FAILED) munmap(d->mmap_base, d->mmap_size);
    d->mmap_base = NULL;
    d->remote = NULL;
    free(d->cache);
    d->cache = NULL;
    glh_idle_close(&d->idle);
}

static int read_shm_config(const char *path, char *ram_path, size_t cap, uint64_t *ram_size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    char line[4096];
    size_t n = fread(line, 1, sizeof line - 1, f);
    fclose(f);
    line[n] = 0;
    char *nl = strpbrk(line, "\r\n");
    if (nl) *nl = 0;
    char *sp = strrchr(line, ' ');
    if (!sp) return 0;
    *sp = 0;
    unsigned long long sz = 0;
    if (sscanf(sp + 1, "%llx", &sz) != 1) return 0;
    if (strlen(line) >= cap) return 0;
    strcpy(ram_path, line);
    *ram_size = sz;
    return 1;
}

int glh_dma_attach(glh_dma *d, const uint8_t payload[28], const char *config_path, volatile LONG *cancel)
{
    memset(d, 0, sizeof *d);
    d->cancel = cancel;
    glh_idle_init(&d->idle);
    if (!config_path || !*config_path) return -1;

    char ram_path[4096];
    uint64_t ram = 0;
    for (int tries = 0; tries < 1000; tries++) {
        if (read_shm_config(config_path, ram_path, sizeof ram_path, &ram)) break;
        if (cancel && *cancel) return -1;
        usleep(5000);
    }
    if (ram != 0x20000000ull) return -1;

    uint32_t phys = rd_u32(payload + 0), length = rd_u32(payload + 4), version = rd_u32(payload + 8);
    const uint8_t *nonce = payload + 12;
    if (version != 2 || length != DMA_REGION_BYTES) return -1;
    if (phys < 0x100000u || (phys & 4095u) != 0 || (uint64_t)phys + length > ram) return -1;

    int fd = open(ram_path, O_RDWR);
    if (fd < 0) return -1;
    void *m = mmap(NULL, (size_t)ram, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return -1;

    d->mmap_base = (uint8_t *)m;
    d->mmap_size = (size_t)ram;
    d->phys = phys;
    d->remote = d->mmap_base + phys;

    uint8_t hdr[44];
    if (glh_dma_mem_read(d, 0, hdr, sizeof hdr)) goto fail;
    if (memcmp(hdr, "NBT_DMA_RING_V2\0", 16) != 0) goto fail;
    if (rd_u32(hdr + 16) != version || rd_u32(hdr + 20) != length || rd_u32(hdr + 24) != DMA_RING_CAP) goto fail;
    if (memcmp(hdr + 28, nonce, 16) != 0) goto fail;
    uint32_t w64 = 1;
    if (glh_dma_mem_read(d, DMA_OFF_ATTACHED, &w64, 4) || w64 != 0) goto fail;
    static const uint32_t counters[4] = { DMA_OFF_TX_HEAD, DMA_OFF_TX_TAIL, DMA_OFF_RX_HEAD, DMA_OFF_RX_TAIL };
    for (int i = 0; i < 4; i++) {
        uint32_t v = 1;
        if (read_cursor(d, counters[i], &v) != 1 || v != 0) goto fail;
    }
    if (!alloc_cache(d)) goto fail;
    d->tx_tail = 0;
    d->rx_head = 0;
    uint32_t one = 1;
    if (glh_dma_mem_write(d, DMA_OFF_ATTACHED, &one, 4)) goto fail;
    glh_log("GLHOST_DMA_ATTACHED_SHM physical=0x%x bytes=%u", phys, length);
    return 0;
fail:
    glh_dma_close(d);
    return -1;
}
