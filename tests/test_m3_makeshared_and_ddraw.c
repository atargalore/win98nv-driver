/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nv9x_abi.h"
#include "nv9x_config.h"
#include "nv9x_pci_ids.h"
#include "nv9x_pushbuf.h"
#include "nv9x_mock_hw.h"
#include "vxd_platform.h"
#include "dd32_shared.h"

#ifndef NV9X_MAKESHARE_EXE
#define NV9X_MAKESHARE_EXE "./build/tools/makeshared"
#endif

#define IMAGE_SCN_MEM_SHARED 0x10000000u

typedef struct parsed_method {
    uint32_t subc;
    uint32_t method;
    uint32_t value;
} parsed_method_t;

static void wr_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void wr_le64(uint8_t *p, uint64_t v)
{
    wr_le32(p, (uint32_t)(v & 0xFFFFFFFFULL));
    wr_le32(p + 4, (uint32_t)(v >> 32));
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint32_t compute_pe_checksum(const uint8_t *buf, size_t size, size_t checksum_off)
{
    uint32_t sum = 0u;
    size_t i;

    for (i = 0u; i < size; i += 2u) {
        uint32_t word;
        uint8_t b0 = (i >= checksum_off && i < checksum_off + 4u) ? 0u : buf[i];
        uint8_t b1 = 0u;

        if (i + 1u < size) {
            b1 = (i + 1u >= checksum_off && i + 1u < checksum_off + 4u) ? 0u : buf[i + 1u];
        }
        word = (uint32_t)b0 | ((uint32_t)b1 << 8);
        sum += word;
        sum = (sum & 0xFFFFu) + (sum >> 16);
    }
    sum = (sum & 0xFFFFu) + (sum >> 16);
    return sum + (uint32_t)size;
}

static uint8_t *read_file(const char *path, size_t *out_size)
{
    FILE *fp = fopen(path, "rb");
    long sz;
    uint8_t *buf;

    if (fp == NULL) {
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    sz = ftell(fp);
    if (sz <= 0) {
        fclose(fp);
        return NULL;
    }
    rewind(fp);
    buf = (uint8_t *)malloc((size_t)sz);
    if (buf == NULL) {
        fclose(fp);
        return NULL;
    }
    if (fread(buf, 1u, (size_t)sz, fp) != (size_t)sz) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    *out_size = (size_t)sz;
    return buf;
}

static void write_file(const char *path, const uint8_t *buf, size_t size)
{
    FILE *fp = fopen(path, "wb");
    assert(fp != NULL);
    assert(fwrite(buf, 1u, size, fp) == size);
    assert(fclose(fp) == 0);
}

static void set_sec_hdr(uint8_t *sec, const char *name,
                        uint32_t vsize, uint32_t va,
                        uint32_t raw_size, uint32_t raw_off,
                        uint32_t chars)
{
    size_t len = strlen(name);
    memset(sec, 0, 40u);
    if (len > 8u) {
        len = 8u;
    }
    memcpy(sec, name, len);
    wr_le32(sec + 8, vsize);
    wr_le32(sec + 12, va);
    wr_le32(sec + 16, raw_size);
    wr_le32(sec + 20, raw_off);
    wr_le32(sec + 36, chars);
}

static uint8_t *build_synthetic_pe32(uint32_t image_base, uint16_t opt_magic,
                                     size_t extra_tail, size_t *out_size,
                                     size_t *out_sec_off, size_t *out_chk_off)
{
    static const char *const names[8] = {
        ".text", ".data", ".bss", ".nvshrd", ".reloc", ".rsrc", ".edata", ".idata"
    };
    static const uint32_t base_chars[8] = {
        0x60000020u, /* CODE | EXECUTE | READ */
        0xC0000040u, /* INITIALIZED_DATA | READ | WRITE */
        0xC0000080u, /* UNINITIALIZED_DATA | READ | WRITE */
        0xC0000040u, /* INITIALIZED_DATA | READ | WRITE */
        0x42000040u, /* INITIALIZED_DATA | DISCARDABLE | READ */
        0x40000040u, /* INITIALIZED_DATA | READ */
        0x40000040u, /* INITIALIZED_DATA | READ */
        0xC0000040u  /* INITIALIZED_DATA | READ | WRITE */
    };
    const uint32_t e_lfanew = 0x80u;
    const uint32_t coff_off = e_lfanew + 4u;
    const uint32_t opt_off = coff_off + 20u;
    const uint16_t opt_size = 224u;
    const uint32_t sec_off = opt_off + opt_size;
    const uint16_t num_secs = 8u;
    const uint32_t hdr_end = 0x400u;
    const uint32_t sec_raw = 0x200u;
    size_t total = (size_t)hdr_end + (7u * (size_t)sec_raw) + extra_tail;
    uint8_t *buf = (uint8_t *)calloc(1u, total);
    uint32_t cur_raw = hdr_end;
    uint32_t i;

    assert(buf != NULL);
    /* DOS header */
    buf[0] = 'M';
    buf[1] = 'Z';
    wr_le32(buf + 0x3Cu, e_lfanew);

    /* PE signature */
    buf[e_lfanew + 0] = 'P';
    buf[e_lfanew + 1] = 'E';
    buf[e_lfanew + 2] = '\0';
    buf[e_lfanew + 3] = '\0';

    /* COFF header */
    wr_le16(buf + coff_off + 0, 0x014Cu); /* i386 */
    wr_le16(buf + coff_off + 2, num_secs);
    wr_le16(buf + coff_off + 16, opt_size);
    wr_le16(buf + coff_off + 18, 0x2102u); /* EXECUTABLE | 32BIT | DLL */

    /* Optional header */
    wr_le16(buf + opt_off + 0, opt_magic);
    wr_le32(buf + opt_off + 28, image_base);
    wr_le32(buf + opt_off + 32, 0x1000u); /* SectionAlignment */
    wr_le32(buf + opt_off + 36, 0x200u);  /* FileAlignment */
    wr_le32(buf + opt_off + 56, 0x9000u); /* SizeOfImage */
    wr_le32(buf + opt_off + 60, hdr_end); /* SizeOfHeaders */
    wr_le32(buf + opt_off + 64, 0xDEADBEEFu); /* Stale checksum */
    wr_le32(buf + opt_off + 92, 16u);     /* NumberOfRvaAndSizes */

    for (i = 0u; i < num_secs; ++i) {
        uint32_t raw_sz = (i == 2u) ? 0u : sec_raw; /* .bss has no raw bytes */
        uint32_t raw_ptr = (i == 2u) ? 0u : cur_raw;
        set_sec_hdr(buf + sec_off + (i * 40u), names[i],
                    0x400u, 0x1000u * (i + 1u), raw_sz, raw_ptr, base_chars[i]);
        if (raw_sz > 0u) {
            memset(buf + raw_ptr, (int)(0x10u + i), raw_sz);
            cur_raw += raw_sz;
        }
    }
    if (extra_tail > 0u) {
        buf[total - 1u] = 0x7Bu;
    }

    *out_size = total;
    *out_sec_off = sec_off;
    *out_chk_off = opt_off + 64u;
    return buf;
}

static int run_makeshared(const char *path)
{
    char cmd[1024];
    int rc = snprintf(cmd, sizeof(cmd), "\"%s\" \"%s\" >/dev/null 2>&1",
                      NV9X_MAKESHARE_EXE, path);
    assert(rc > 0 && (size_t)rc < sizeof(cmd));
    return system(cmd);
}

static void test_makeshared_sets_shared_flag_and_checksum(void)
{
    const char *path_even = "/tmp/nv9x_makeshared_even.dll";
    const char *path_odd = "/tmp/nv9x_makeshared_odd.dll";
    size_t sz = 0u;
    size_t sec_off = 0u;
    size_t chk_off = 0u;
    uint8_t *orig;
    uint8_t *after;
    size_t after_sz = 0u;
    uint32_t expected_chk;
    uint32_t i;

    orig = build_synthetic_pe32(0xB0000000u, 0x010Bu, 0u, &sz, &sec_off, &chk_off);
    write_file(path_even, orig, sz);
    assert(run_makeshared(path_even) == 0);

    after = read_file(path_even, &after_sz);
    assert(after != NULL && after_sz == sz);

    /* Only .text (0) and .nvshrd (3) must have IMAGE_SCN_MEM_SHARED set with original flags preserved. */
    for (i = 0u; i < 8u; ++i) {
        uint32_t before_c = rd_le32(orig + sec_off + (i * 40u) + 36u);
        uint32_t after_c = rd_le32(after + sec_off + (i * 40u) + 36u);
        if (i == 0u || i == 3u) {
            assert(after_c == (before_c | IMAGE_SCN_MEM_SHARED));
        } else {
            assert(after_c == before_c);
            assert((after_c & IMAGE_SCN_MEM_SHARED) == 0u);
        }
    }

    expected_chk = compute_pe_checksum(after, after_sz, chk_off);
    assert(rd_le32(after + chk_off) == expected_chk);
    free(orig);
    free(after);
    remove(path_even);

    /* Also test odd-length file checksum padding. */
    orig = build_synthetic_pe32(0xB0000000u, 0x010Bu, 3u, &sz, &sec_off, &chk_off);
    write_file(path_odd, orig, sz);
    assert(run_makeshared(path_odd) == 0);
    after = read_file(path_odd, &after_sz);
    assert(after != NULL && after_sz == sz);
    expected_chk = compute_pe_checksum(after, after_sz, chk_off);
    assert(rd_le32(after + chk_off) == expected_chk);
    free(orig);
    free(after);
    remove(path_odd);

    printf("[PASS] test_makeshared_sets_shared_flag_and_checksum\n");
}

static void test_makeshared_rejects_bad_image_base_and_malformed_pe(void)
{
    const char *path = "/tmp/nv9x_makeshared_bad.dll";
    size_t sz = 0u;
    size_t sec_off = 0u;
    size_t chk_off = 0u;
    uint8_t *buf;
    uint8_t *after;
    size_t after_sz = 0u;

    /* Non-shared-arena ImageBase (0x10000000). */
    buf = build_synthetic_pe32(0x10000000u, 0x010Bu, 0u, &sz, &sec_off, &chk_off);
    write_file(path, buf, sz);
    assert(run_makeshared(path) != 0);
    after = read_file(path, &after_sz);
    assert(after != NULL && after_sz == sz && memcmp(buf, after, sz) == 0);
    free(buf);
    free(after);

    /* PE32+ (0x020B) must be rejected. */
    buf = build_synthetic_pe32(0xB0000000u, 0x020Bu, 0u, &sz, &sec_off, &chk_off);
    write_file(path, buf, sz);
    assert(run_makeshared(path) != 0);
    after = read_file(path, &after_sz);
    assert(after != NULL && after_sz == sz && memcmp(buf, after, sz) == 0);
    free(buf);
    free(after);

    /* Bad MZ signature. */
    buf = build_synthetic_pe32(0xB0000000u, 0x010Bu, 0u, &sz, &sec_off, &chk_off);
    buf[0] = 'X';
    write_file(path, buf, sz);
    assert(run_makeshared(path) != 0);
    after = read_file(path, &after_sz);
    assert(after != NULL && after_sz == sz && memcmp(buf, after, sz) == 0);
    free(buf);
    free(after);

    /* Out-of-bounds e_lfanew. */
    buf = build_synthetic_pe32(0xB0000000u, 0x010Bu, 0u, &sz, &sec_off, &chk_off);
    wr_le32(buf + 0x3Cu, 0xFFFFFF00u);
    write_file(path, buf, sz);
    assert(run_makeshared(path) != 0);
    after = read_file(path, &after_sz);
    assert(after != NULL && after_sz == sz && memcmp(buf, after, sz) == 0);
    free(buf);
    free(after);

    /* Malformed NumberOfSections overflow. */
    buf = build_synthetic_pe32(0xB0000000u, 0x010Bu, 0u, &sz, &sec_off, &chk_off);
    wr_le16(buf + 0x80u + 4u + 2u, 0xFFFFu);
    write_file(path, buf, sz);
    assert(run_makeshared(path) != 0);
    after = read_file(path, &after_sz);
    assert(after != NULL && after_sz == sz && memcmp(buf, after, sz) == 0);
    free(buf);
    free(after);

    /* Out-of-bounds section raw data. */
    buf = build_synthetic_pe32(0xB0000000u, 0x010Bu, 0u, &sz, &sec_off, &chk_off);
    wr_le32(buf + sec_off + 20u, (uint32_t)sz + 0x200u);
    write_file(path, buf, sz);
    assert(run_makeshared(path) != 0);
    after = read_file(path, &after_sz);
    assert(after != NULL && after_sz == sz && memcmp(buf, after, sz) == 0);
    free(buf);
    free(after);

    /* Missing required .nvshrd section must fail closed without mutation. */
    buf = build_synthetic_pe32(0xB0000000u, 0x010Bu, 0u, &sz, &sec_off, &chk_off);
    memset(buf + sec_off + (3u * 40u), 0, 8u);
    memcpy(buf + sec_off + (3u * 40u), ".other", 6u);
    write_file(path, buf, sz);
    assert(run_makeshared(path) != 0);
    after = read_file(path, &after_sz);
    assert(after != NULL && after_sz == sz && memcmp(buf, after, sz) == 0);
    free(buf);
    free(after);

    remove(path);
    printf("[PASS] test_makeshared_rejects_bad_image_base_and_malformed_pe\n");
}

/* ------------------------------------------------------------------ */
/* Mock VxD transport & booted RTX 4090 helper                        */
/* ------------------------------------------------------------------ */

#define MOCK_EV_DMA_COPY    1u
#define MOCK_EV_DMA_WAIT    2u
#define MOCK_EV_BO_UNMAP    3u
#define MOCK_EV_BO_FREE     4u
#define MOCK_EV_CHAN_SUBMIT 5u

typedef struct mock_pid_transport {
    nv9x_device_t *dev;
    uintptr_t      next_handle;
    uint32_t       open_calls;
    uint32_t       close_calls;
    uint32_t       ioctl_calls;
    uint32_t       lock_calls;
    uint32_t       unlock_calls;
    uint32_t       wait_dma_calls;
    uint32_t       dma_copy_ioctls;
    uint32_t       chan_submit_ioctls;
    uint32_t       gamma_ioctls;
    uint32_t       wait_vblank_ioctls;
    uint32_t       dead_pid;
    uint32_t       dma_wait_busy_once;
    uint32_t       dma_wait_err_once;
    uint32_t       last_closed_pid;
    uint64_t       last_waited_dma_fence;
    uintptr_t      last_ioctl_handle;
    uint32_t       last_ioctl_pid;
    uint32_t       last_dma_src_handle;
    uint32_t       last_dma_dst_handle;
    uint32_t       ev_count;
    uint8_t        ev_log[64];
    struct {
        uintptr_t handle;
        uint32_t  pid;
        uint8_t   open;
    } slots[128];
} mock_pid_transport_t;

static void mock_log_ev(mock_pid_transport_t *t, uint8_t ev)
{
    if (t->ev_count < 64u) {
        t->ev_log[t->ev_count++] = ev;
    }
}

static void mock_lock(void *user_ctx)
{
    mock_pid_transport_t *t = (mock_pid_transport_t *)user_ctx;
    t->lock_calls += 1u;
}

static void mock_unlock(void *user_ctx)
{
    mock_pid_transport_t *t = (mock_pid_transport_t *)user_ctx;
    t->unlock_calls += 1u;
}

static int mock_pid_alive(void *user_ctx, uint32_t pid)
{
    mock_pid_transport_t *t = (mock_pid_transport_t *)user_ctx;
    if (t->dead_pid != 0u && pid == t->dead_pid) {
        return 0;
    }
    return 1;
}

static int mock_wait_dma_fence(void *user_ctx, uint32_t pid,
                               uint64_t fence, uint32_t timeout_ms,
                               uint32_t donotwait)
{
    mock_pid_transport_t *t = (mock_pid_transport_t *)user_ctx;
    (void)pid;
    (void)timeout_ms;

    t->wait_dma_calls += 1u;
    t->last_waited_dma_fence = fence;
    mock_log_ev(t, MOCK_EV_DMA_WAIT);
    if (t->dma_wait_err_once != 0u) {
        t->dma_wait_err_once = 0u;
        return -1; /* hard error */
    }
    if (donotwait != 0u && t->dma_wait_busy_once != 0u) {
        t->dma_wait_busy_once = 0u;
        return 1; /* busy */
    }
    return 0;
}

static uintptr_t mock_open(void *user_ctx, uint32_t pid)
{
    mock_pid_transport_t *t = (mock_pid_transport_t *)user_ctx;
    uintptr_t h = t->next_handle++;
    uint32_t i;

    t->open_calls += 1u;
    for (i = 0u; i < 128u; ++i) {
        if (t->slots[i].open == 0u && t->slots[i].handle == 0u) {
            t->slots[i].handle = h;
            t->slots[i].pid = pid;
            t->slots[i].open = 1u;
            return h;
        }
    }
    assert(0 && "mock slot table exhausted");
    return 0u;
}

static void mock_close(void *user_ctx, uint32_t pid, uintptr_t handle)
{
    mock_pid_transport_t *t = (mock_pid_transport_t *)user_ctx;
    uint32_t i;

    t->close_calls += 1u;
    t->last_closed_pid = pid;
    for (i = 0u; i < 128u; ++i) {
        if (t->slots[i].handle == handle && t->slots[i].pid == pid) {
            t->slots[i].open = 0u;
            return;
        }
    }
    assert(0 && "closing unknown or mismatched PID handle");
}

static int mock_ioctl(void *user_ctx, uint32_t pid, uintptr_t handle,
                      uint32_t code,
                      const void *in_buf, uint32_t in_len,
                      void *out_buf, uint32_t out_len,
                      uint32_t *bytes_ret)
{
    mock_pid_transport_t *t = (mock_pid_transport_t *)user_ctx;
    uint32_t i;
    int found_open = 0;

    for (i = 0u; i < 128u; ++i) {
        if (t->slots[i].handle == handle && t->slots[i].pid == pid &&
            t->slots[i].open != 0u) {
            found_open = 1;
            break;
        }
    }
    assert(found_open == 1);

    t->ioctl_calls += 1u;
    t->last_ioctl_handle = handle;
    t->last_ioctl_pid = pid;
    if (code == NV9X_IOCTL_BO_DMA_COPY) {
        t->dma_copy_ioctls += 1u;
        mock_log_ev(t, MOCK_EV_DMA_COPY);
        if (in_buf != NULL && in_len >= (uint32_t)sizeof(nv9x_dma_copy_req_t)) {
            nv9x_dma_copy_req_t req;
            memcpy(&req, in_buf, sizeof(req));
            t->last_dma_src_handle = req.src_handle;
            t->last_dma_dst_handle = req.dst_handle;
        }
    } else if (code == NV9X_IOCTL_BO_UNMAP) {
        mock_log_ev(t, MOCK_EV_BO_UNMAP);
    } else if (code == NV9X_IOCTL_BO_FREE) {
        mock_log_ev(t, MOCK_EV_BO_FREE);
    } else if (code == NV9X_IOCTL_CHAN_SUBMIT) {
        t->chan_submit_ioctls += 1u;
        mock_log_ev(t, MOCK_EV_CHAN_SUBMIT);
    } else if (code == NV9X_IOCTL_SET_GAMMA_LUT) {
        t->gamma_ioctls += 1u;
    } else if (code == NV9X_IOCTL_WAIT_VBLANK) {
        t->wait_vblank_ioctls += 1u;
    }

    if (t->dev == NULL) {
        return -ENODEV;
    }
    return nv9x_vxd_ioctl(t->dev, pid, code, in_buf, in_len,
                          out_buf, out_len, bytes_ret);
}

static void install_mock_transport(mock_pid_transport_t *t, nv9x_device_t *dev)
{
    nv9x_dd32_vxd_transport_t tr;

    memset(t, 0, sizeof(*t));
    t->dev = dev;
    t->next_handle = 0x1001u;

    memset(&tr, 0, sizeof(tr));
    tr.user_ctx = t;
    tr.open_fn = mock_open;
    tr.close_fn = mock_close;
    tr.ioctl_fn = mock_ioctl;
    tr.lock_fn = mock_lock;
    tr.unlock_fn = mock_unlock;
    tr.pid_alive_fn = mock_pid_alive;
    tr.wait_dma_fence_fn = mock_wait_dma_fence;

    nv9x_dd32_reset_handle_table();
    nv9x_dd32_set_vxd_transport(&tr);
}

static void wr_shdr64(uint8_t *sh, uint32_t name_off, uint32_t type,
                      uint64_t offset, uint64_t size)
{
    memset(sh, 0, 64u);
    wr_le32(sh + 0x00, name_off);
    wr_le32(sh + 0x04, type);
    wr_le64(sh + 0x18, offset);
    wr_le64(sh + 0x20, size);
}

static uint8_t *build_synthetic_gsp_fw(size_t *out_size)
{
    static const char shstrtab[] =
        "\0.shstrtab\0.fwversion\0.fwsignature_ga10x\0.fwimage\0";
    const char *ver_str = "570.144.00";
    const size_t shstr_off = 64u;
    const size_t shstr_sz = sizeof(shstrtab);
    const size_t ver_off = (shstr_off + shstr_sz + 15u) & ~15u;
    const size_t ver_sz = strlen(ver_str) + 1u;
    const size_t sig_off = (ver_off + ver_sz + 15u) & ~15u;
    const size_t sig_sz = 384u;
    const size_t img_off = (sig_off + sig_sz + 4095u) & ~4095u;
    const size_t img_sz = 16384u;
    const size_t shoff = (img_off + img_sz + 15u) & ~15u;
    const uint16_t shnum = 5u;
    const size_t total = shoff + ((size_t)shnum * 64u);
    uint8_t *buf = (uint8_t *)calloc(1u, total);

    assert(buf != NULL);
    buf[0] = 0x7Fu; buf[1] = 'E'; buf[2] = 'L'; buf[3] = 'F';
    buf[4] = 2u; buf[5] = 1u; buf[6] = 1u;
    wr_le16(buf + 16, 2u);
    wr_le16(buf + 18, 62u);
    wr_le32(buf + 20, 1u);
    wr_le64(buf + 40, (uint64_t)shoff);
    wr_le16(buf + 52, 64u);
    wr_le16(buf + 58, 64u);
    wr_le16(buf + 60, shnum);
    wr_le16(buf + 62, 1u);

    memcpy(buf + shstr_off, shstrtab, shstr_sz);
    memcpy(buf + ver_off, ver_str, ver_sz);
    memset(buf + sig_off, 0x5Au, sig_sz);
    memset(buf + img_off, 0xA5u, img_sz);

    wr_shdr64(buf + shoff + (1u * 64u), 1u,  3u, (uint64_t)shstr_off, (uint64_t)shstr_sz);
    wr_shdr64(buf + shoff + (2u * 64u), 11u, 1u, (uint64_t)ver_off,   (uint64_t)ver_sz);
    wr_shdr64(buf + shoff + (3u * 64u), 22u, 1u, (uint64_t)sig_off,   (uint64_t)sig_sz);
    wr_shdr64(buf + shoff + (4u * 64u), 41u, 1u, (uint64_t)img_off,   (uint64_t)img_sz);

    *out_size = total;
    return buf;
}

static nv9x_mock_hw_t *alloc_booted_4090(uint8_t **out_fw, nv9x_device_t *dev)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)calloc(1u, sizeof(*hw));
    size_t fw_sz = 0u;
    uint8_t *fw = build_synthetic_gsp_fw(&fw_sz);
    int rc;

    assert(hw != NULL);
    /* AD102 RTX 4090 with 24 GB VRAM. */
    nv9x_mock_hw_init(hw, 0x2684u, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 24ULL * 1024ULL * 1024ULL * 1024ULL);
    hw->clock_ms = 1000ULL;
    hw->clock_step_ms = 1ULL;
    hw->disp_vtotal = 813u;
    hw->disp_scanline = 100u;
    nv9x_mock_hw_install_vbios_fwsec(hw, 0x100u);
    assert(nv9x_mock_hw_register_file(hw, NV9X_GSP_DEFAULT_FW_PATH, fw,
                                      (uint64_t)fw_sz) == 0);

    nv9x_vxd_init_device(dev, &hw->ops);
    rc = nv9x_vxd_init_to_stage(dev, NV9X_STAGE_FULL);
    assert(rc == 0);
    assert(dev->init_stage == NV9X_STAGE_FULL);
    *out_fw = fw;
    return hw;
}

static void teardown_mock(nv9x_device_t *dev, nv9x_mock_hw_t *hw, uint8_t *fw)
{
    assert(nv9x_vxd_system_exit(dev) == 0);
    nv9x_gsp_destroy(dev);
    nv9x_mm_destroy(dev);
    free(fw);
    free(hw);
}

static uint32_t parse_inc_stream(const uint32_t *words, uint32_t dword_count,
                                 parsed_method_t *out, uint32_t max_out)
{
    uint32_t idx = 0u;
    uint32_t produced = 0u;

    while (idx < dword_count) {
        uint32_t hdr = words[idx++];
        uint32_t op = (hdr >> 29) & 0x7u;
        uint32_t count = (hdr >> 16) & 0x1FFFu;
        uint32_t subc = (hdr >> 13) & 0x7u;
        uint32_t method = (hdr & 0x1FFFu) << 2;
        uint32_t j;

        assert(op == NV9X_PB_OP_INC_METHOD);
        assert(count <= dword_count - idx);
        for (j = 0u; j < count; ++j) {
            if (produced < max_out) {
                out[produced].subc = subc;
                out[produced].method = method + (j * 4u);
                out[produced].value = words[idx + j];
                produced += 1u;
            }
        }
        idx += count;
    }
    return produced;
}

static int find_method(const parsed_method_t *m, uint32_t n,
                       uint32_t method, uint32_t *out_val)
{
    uint32_t i;
    for (i = 0u; i < n; ++i) {
        if (m[i].method == method) {
            if (out_val != NULL) {
                *out_val = m[i].value;
            }
            return 1;
        }
    }
    return 0;
}

static void assert_no_c8b5(const uint32_t *words, uint32_t n)
{
    uint32_t i;
    for (i = 0u; i < n; ++i) {
        assert(words[i] != 0xC8B5u);
    }
}

/* Review Focus #2: Per-PID VxD handle table isolation. */
static void test_nvdd32_per_pid_handle_table_isolation(void)
{
    uint8_t *fw = NULL;
    nv9x_device_t dev;
    nv9x_mock_hw_t *hw = alloc_booted_4090(&fw, &dev);
    mock_pid_transport_t tr;
    uintptr_t h100;
    uintptr_t h100_cached;
    uintptr_t h200;
    uintptr_t h100_reopen;
    nv9x_caps_t caps;
    uint32_t ret_bytes = 0u;

    install_mock_transport(&tr, &dev);

    /* Reject kernel PID 0. */
    assert(nv9x_dd32_get_vxd_handle(0u) == 0u);

    h100 = nv9x_dd32_get_vxd_handle(100u);
    assert(h100 != 0u);
    h100_cached = nv9x_dd32_get_vxd_handle(100u);
    assert(h100_cached == h100);
    assert(tr.open_calls == 1u);

    h200 = nv9x_dd32_get_vxd_handle(200u);
    assert(h200 != 0u && h200 != h100);
    assert(tr.open_calls == 2u);

    assert(nv9x_dd32_is_vxd_handle_open(100u) == 1);
    assert(nv9x_dd32_is_vxd_handle_open(200u) == 1);

    /* Closing PID 100 must leave PID 200 open and functional. */
    assert(nv9x_dd32_close_vxd_handle(100u) == 0);
    assert(tr.close_calls == 1u);
    assert(nv9x_dd32_is_vxd_handle_open(100u) == 0);
    assert(nv9x_dd32_is_vxd_handle_open(200u) == 1);

    memset(&caps, 0, sizeof(caps));
    assert(nv9x_dd32_ioctl(200u, NV9X_IOCTL_GET_CAPS, NULL, 0u,
                           &caps, (uint32_t)sizeof(caps), &ret_bytes) == 0);
    assert(ret_bytes == sizeof(caps));
    assert(caps.abi_magic == NV9X_ABI_MAGIC);
    assert(tr.last_ioctl_handle == h200);
    assert(tr.last_ioctl_pid == 200u);

    /* Reopening PID 100 gets a new distinct handle without disturbing PID 200. */
    h100_reopen = nv9x_dd32_get_vxd_handle(100u);
    assert(h100_reopen != 0u && h100_reopen != h100 && h100_reopen != h200);
    assert(nv9x_dd32_close_vxd_handle(200u) == 0);
    assert(nv9x_dd32_close_vxd_handle(100u) == 0);

    nv9x_dd32_reset_handle_table();
    teardown_mock(&dev, hw, fw);
    printf("[PASS] test_nvdd32_per_pid_handle_table_isolation\n");
}

/* Review Focus #3: VRAM cap never sets sign bit; High VRAM uses 0xC7B5 bounce staging. */
static void test_ddraw_vram_cap_never_sets_sign_bit(void)
{
    static const uint32_t test_mb[4] = { 64u, 128u, 256u, 512u };
    uint8_t *fw = NULL;
    nv9x_device_t dev;
    nv9x_mock_hw_t *hw = alloc_booted_4090(&fw, &dev);
    mock_pid_transport_t tr;
    nv9x_dd_ctx_t *ctx = (nv9x_dd_ctx_t *)calloc(1u, sizeof(*ctx));
    nv9x_ddhalinfo_t hal;
    nv9x_dd_surface_desc_t desc;
    nv9x_dd_surface_t *tex = NULL;
    nv9x_dd_surface_t *rt = NULL;
    nv9x_dd_surface_t *zb = NULL;
    void *ptr = NULL;
    uint32_t pitch = 0u;
    uint32_t ddhal_rc = 0u;
    uint32_t i;
    uint32_t val = 0u;
    parsed_method_t m[64];
    uint32_t nm;
    uint32_t dma_before;

    assert(ctx != NULL);
    install_mock_transport(&tr, &dev);
    assert(nv9x_ddraw_init(ctx, 100u) == 0);
    assert(ctx->hw_caps.vram_total_bytes == 24ULL * 1024ULL * 1024ULL * 1024ULL);

    for (i = 0u; i < 4u; ++i) {
        uint32_t expect = test_mb[i] * 1024u * 1024u;
        ctx->cfg.reported_vram_mb = test_mb[i];
        memset(&hal, 0, sizeof(hal));
        nv9x_ddraw_build_halinfo(ctx, &hal);
        assert(hal.caps.dwVidMemTotal == expect);
        assert(hal.caps.dwVidMemFree == expect);
        assert((hal.caps.dwVidMemTotal & 0x80000000u) == 0u);
        assert((hal.caps.dwVidMemFree & 0x80000000u) == 0u);
    }

    /* Out-of-bounds configs clamp safely to [64, 512] MB (bit 31 strictly 0). */
    ctx->cfg.reported_vram_mb = 16u;
    nv9x_ddraw_build_halinfo(ctx, &hal);
    assert(hal.caps.dwVidMemTotal == 64u * 1024u * 1024u);
    ctx->cfg.reported_vram_mb = 4096u;
    nv9x_ddraw_build_halinfo(ctx, &hal);
    assert(hal.caps.dwVidMemTotal == 512u * 1024u * 1024u);
    assert((hal.caps.dwVidMemTotal & 0x80000000u) == 0u);

    ctx->cfg.reported_vram_mb = 256u;

    /* Static texture, render target, and Z-buffer route to High VRAM (>= 0x10000000). */
    memset(&desc, 0, sizeof(desc));
    desc.width = 256u;
    desc.height = 256u;
    desc.bpp = 32u;
    desc.caps = NV9X_DDSCAPS_VIDEOMEMORY | NV9X_DDSCAPS_TEXTURE;
    assert(nv9x_dd_create_surface(ctx, &desc, &tex, &ddhal_rc) == NV9X_DD_OK);
    assert(ddhal_rc == NV9X_DDHAL_DRIVER_HANDLED);
    assert(tex != NULL && tex->heap == NV9X_HEAP_VRAM_ONLY);
    assert(tex->vram_off >= NV9X_HIGH_VRAM_OFF);

    desc.caps = NV9X_DDSCAPS_VIDEOMEMORY | NV9X_DDSCAPS_3DDEVICE;
    assert(nv9x_dd_create_surface(ctx, &desc, &rt, &ddhal_rc) == NV9X_DD_OK);
    assert(rt != NULL && rt->heap == NV9X_HEAP_VRAM_ONLY);
    assert(rt->vram_off >= NV9X_HIGH_VRAM_OFF);

    desc.caps = NV9X_DDSCAPS_VIDEOMEMORY | NV9X_DDSCAPS_ZBUFFER;
    assert(nv9x_dd_create_surface(ctx, &desc, &zb, &ddhal_rc) == NV9X_DD_OK);
    assert(zb != NULL && zb->heap == NV9X_HEAP_VRAM_ONLY);
    assert(zb->vram_off >= NV9X_HIGH_VRAM_OFF);

    nv9x_ddraw_build_halinfo(ctx, &hal);
    assert(hal.caps.dwVidMemFree < hal.caps.dwVidMemTotal);
    assert((hal.caps.dwVidMemFree & 0x80000000u) == 0u);
    assert((hal.caps.dwCKeyCaps & NV9X_DDCKEYCAPS_DESTBLT) == 0u);
    assert((hal.caps.dwCKeyCaps & NV9X_DDCKEYCAPS_SRCBLT) != 0u);

    /* WRITEONLY Lock skips readback; Unlock uploads via 0xC7B5 and waits before unmap/free. */
    dma_before = tr.dma_copy_ioctls;
    tr.ev_count = 0u;
    tr.wait_dma_calls = 0u;
    assert(nv9x_dd_lock(ctx, tex, NV9X_DDLOCK_WRITEONLY, &ptr, &pitch, &ddhal_rc) == NV9X_DD_OK);
    assert(ptr != NULL && pitch >= 256u * 4u);
    assert(tex->bounce_bo_handle != 0u);
    assert(tex->bounce_vram_off >= NV9X_BAR1_LOCKABLE_OFF &&
           tex->bounce_vram_off < NV9X_BAR1_UC_OFF);
    assert(tr.dma_copy_ioctls == dma_before); /* No readback on WRITEONLY */
    assert(tr.wait_dma_calls == 0u);
    assert(nv9x_dd_unlock(ctx, tex, &ddhal_rc) == NV9X_DD_OK);
    assert(tr.dma_copy_ioctls == dma_before + 1u);
    assert(tr.wait_dma_calls == 1u);
    assert(tr.last_waited_dma_fence != 0ULL);
    assert(tr.ev_count == 4u &&
           tr.ev_log[0] == MOCK_EV_DMA_COPY &&
           tr.ev_log[1] == MOCK_EV_DMA_WAIT &&
           tr.ev_log[2] == MOCK_EV_BO_UNMAP &&
           tr.ev_log[3] == MOCK_EV_BO_FREE);
    assert(tr.last_dma_dst_handle == tex->bo_handle);
    assert(tex->bounce_bo_handle == 0u);
    assert_no_c8b5(ctx->last_pb, ctx->last_pb_dwords);
    nm = parse_inc_stream(ctx->last_pb, ctx->last_pb_dwords, m, 64u);
    assert(find_method(m, nm, NV9X_METH_SET_OBJECT, &val) && val == NV9X_CLS_CE);

    /* READONLY Lock reads back via 0xC7B5 and waits before returning ptr; Unlock skips upload. */
    dma_before = tr.dma_copy_ioctls;
    tr.ev_count = 0u;
    tr.wait_dma_calls = 0u;
    assert(nv9x_dd_lock(ctx, tex, NV9X_DDLOCK_READONLY, &ptr, &pitch, &ddhal_rc) == NV9X_DD_OK);
    assert(tr.dma_copy_ioctls == dma_before + 1u);
    assert(tr.wait_dma_calls == 1u);
    assert(tr.ev_count == 2u &&
           tr.ev_log[0] == MOCK_EV_DMA_COPY &&
           tr.ev_log[1] == MOCK_EV_DMA_WAIT);
    assert(tr.last_dma_src_handle == tex->bo_handle);
    tr.ev_count = 0u;
    assert(nv9x_dd_unlock(ctx, tex, &ddhal_rc) == NV9X_DD_OK);
    assert(tr.dma_copy_ioctls == dma_before + 1u); /* No upload on READONLY */
    assert(tr.ev_count == 2u &&
           tr.ev_log[0] == MOCK_EV_BO_UNMAP &&
           tr.ev_log[1] == MOCK_EV_BO_FREE);
    assert(tex->bounce_bo_handle == 0u);

    /* DONOTWAIT Lock while readback DMA fence is busy keeps bounce BO alive (no UAF). */
    {
        uint32_t saved_bounce_bo;
        uint64_t saved_bounce_ptr;
        uint32_t copy_before = tr.dma_copy_ioctls;

        tr.dma_wait_busy_once = 1u;
        tr.ev_count = 0u;
        assert(nv9x_dd_lock(ctx, tex, NV9X_DDLOCK_READONLY | NV9X_DDLOCK_DONOTWAIT,
                            &ptr, &pitch, &ddhal_rc) == NV9X_DDERR_WASSTILLDRAWING);
        assert(tex->bounce_bo_handle != 0u && tex->bounce_readback_pending == 1u &&
               tex->lock_count == 0u && tex->last_dma_fence != 0ULL);
        assert(tr.ev_count == 2u &&
               tr.ev_log[0] == MOCK_EV_DMA_COPY &&
               tr.ev_log[1] == MOCK_EV_DMA_WAIT);
        saved_bounce_bo = tex->bounce_bo_handle;
        saved_bounce_ptr = tex->bounce_cpu_ptr;

        /* Retrying Lock once fence signals reuses cached bounce BO with zero second DMA copy. */
        tr.ev_count = 0u;
        ptr = NULL;
        assert(nv9x_dd_lock(ctx, tex, NV9X_DDLOCK_READONLY | NV9X_DDLOCK_DONOTWAIT,
                            &ptr, &pitch, &ddhal_rc) == NV9X_DD_OK);
        assert(tr.dma_copy_ioctls == copy_before + 1u);
        assert(tex->bounce_bo_handle == saved_bounce_bo);
        assert(tex->bounce_readback_pending == 0u);
        assert((uintptr_t)ptr == (uintptr_t)saved_bounce_ptr);
        assert(tr.ev_count == 1u && tr.ev_log[0] == MOCK_EV_DMA_WAIT);
        assert(tex->last_dma_fence == 0ULL);
        assert(nv9x_dd_unlock(ctx, tex, &ddhal_rc) == NV9X_DD_OK);
        assert(tex->bounce_bo_handle == 0u);
    }

    /* Fail-closed Unlock when upload DMA wait fails: bounce BO stays attached until next Lock syncs. */
    {
        uint32_t old_bounce_bo;
        assert(nv9x_dd_lock(ctx, tex, NV9X_DDLOCK_WRITEONLY, &ptr, &pitch, &ddhal_rc) == NV9X_DD_OK);
        old_bounce_bo = tex->bounce_bo_handle;
        assert(old_bounce_bo != 0u);
        tr.dma_wait_err_once = 1u;
        tr.ev_count = 0u;
        assert(nv9x_dd_unlock(ctx, tex, &ddhal_rc) == NV9X_DDERR_GENERIC);
        assert(tex->bounce_bo_handle == old_bounce_bo &&
               tex->bounce_upload_pending == 1u &&
               tex->last_dma_fence != 0ULL);
        assert(tr.ev_count == 2u &&
               tr.ev_log[0] == MOCK_EV_DMA_COPY &&
               tr.ev_log[1] == MOCK_EV_DMA_WAIT);

        /* Subsequent Lock waits on prior upload fence, releases old BO cleanly, and proceeds. */
        tr.ev_count = 0u;
        assert(nv9x_dd_lock(ctx, tex, NV9X_DDLOCK_WRITEONLY, &ptr, &pitch, &ddhal_rc) == NV9X_DD_OK);
        assert(tex->bounce_upload_pending == 0u);
        assert(tr.ev_count >= 3u &&
               tr.ev_log[0] == MOCK_EV_DMA_WAIT &&
               tr.ev_log[1] == MOCK_EV_BO_UNMAP &&
               tr.ev_log[2] == MOCK_EV_BO_FREE);
        assert(nv9x_dd_unlock(ctx, tex, &ddhal_rc) == NV9X_DD_OK);
        assert(tex->bounce_bo_handle == 0u);
    }

    /* R/W non-DISCARD Lock reads back AND Unlock uploads (both synchronized). */
    dma_before = tr.dma_copy_ioctls;
    tr.wait_dma_calls = 0u;
    assert(nv9x_dd_lock(ctx, tex, 0u, &ptr, &pitch, &ddhal_rc) == NV9X_DD_OK);
    assert(tr.dma_copy_ioctls == dma_before + 1u);
    assert(tr.wait_dma_calls == 1u);
    assert(nv9x_dd_unlock(ctx, tex, &ddhal_rc) == NV9X_DD_OK);
    assert(tr.dma_copy_ioctls == dma_before + 2u);
    assert(tr.wait_dma_calls == 2u);

    /* R/W DISCARDCONTENTS skips readback AND Unlock uploads. */
    dma_before = tr.dma_copy_ioctls;
    tr.wait_dma_calls = 0u;
    assert(nv9x_dd_lock(ctx, tex, NV9X_DDLOCK_DISCARDCONTENTS, &ptr, &pitch, &ddhal_rc) == NV9X_DD_OK);
    assert(tr.dma_copy_ioctls == dma_before);
    assert(tr.wait_dma_calls == 0u);
    assert(nv9x_dd_unlock(ctx, tex, &ddhal_rc) == NV9X_DD_OK);
    assert(tr.dma_copy_ioctls == dma_before + 1u);
    assert(tr.wait_dma_calls == 1u);

    assert(nv9x_dd_destroy_surface(ctx, zb, &ddhal_rc) == NV9X_DD_OK);
    assert(nv9x_dd_destroy_surface(ctx, rt, &ddhal_rc) == NV9X_DD_OK);
    assert(nv9x_dd_destroy_surface(ctx, tex, &ddhal_rc) == NV9X_DD_OK);

    nv9x_ddraw_build_halinfo(ctx, &hal);
    assert(hal.caps.dwVidMemFree == hal.caps.dwVidMemTotal);

    nv9x_ddraw_shutdown(ctx);
    nv9x_dd32_reset_handle_table();
    free(ctx);
    teardown_mock(&dev, hw, fw);
    printf("[PASS] test_ddraw_vram_cap_never_sets_sign_bit\n");
}

static void test_ddraw_surface_routing_blt_flip_overlay_gamma(void)
{
    uint8_t *fw = NULL;
    nv9x_device_t dev;
    nv9x_mock_hw_t *hw = alloc_booted_4090(&fw, &dev);
    mock_pid_transport_t tr;
    nv9x_dd_ctx_t *ctx = (nv9x_dd_ctx_t *)calloc(1u, sizeof(*ctx));
    nv9x_dd_surface_desc_t desc;
    nv9x_dd_surface_t *primary = NULL;
    nv9x_dd_surface_t *back = NULL;
    nv9x_dd_surface_t *offscreen = NULL;
    nv9x_dd_surface_t *tex_a = NULL;
    nv9x_dd_surface_t *tex_b = NULL;
    nv9x_dd_surface_t *ovl_yuy2 = NULL;
    nv9x_dd_surface_t *ovl_uyvy = NULL;
    nv9x_dd_blt_params_t blt;
    nv9x_dd_rect_t src_r, dst_r;
    nv9x_gamma_lut_t lut;
    parsed_method_t m[64];
    uint32_t nm;
    uint32_t val = 0u;
    uint32_t ddhal_rc = 0u;
    uint32_t scanline = 0u;
    uint32_t in_vblank = 0u;
    uint32_t i;
    uint32_t vb_before;

    assert(ctx != NULL);
    install_mock_transport(&tr, &dev);
    assert(nv9x_ddraw_init(ctx, 200u) == 0);

    /* CanCreateSurface rejects SYSTEMMEMORY and zero dims. */
    memset(&desc, 0, sizeof(desc));
    desc.width = 640u;
    desc.height = 480u;
    desc.bpp = 32u;
    desc.caps = NV9X_DDSCAPS_SYSTEMMEMORY | NV9X_DDSCAPS_OFFSCREENPLAIN;
    assert(nv9x_dd_can_create_surface(ctx, &desc, &ddhal_rc) == NV9X_DDERR_UNSUPPORTED);
    desc.caps = NV9X_DDSCAPS_VIDEOMEMORY | NV9X_DDSCAPS_OFFSCREENPLAIN;
    desc.width = 0u;
    assert(nv9x_dd_can_create_surface(ctx, &desc, &ddhal_rc) == NV9X_DDERR_INVALIDPARAMS);
    desc.width = 640u;
    assert(nv9x_dd_can_create_surface(ctx, &desc, &ddhal_rc) == NV9X_DD_OK);

    /* Primary / Flip surfaces route to 0x04000000 (NV9X_HEAP_BAR1_FLIP). */
    desc.caps = NV9X_DDSCAPS_VIDEOMEMORY | NV9X_DDSCAPS_PRIMARYSURFACE |
                NV9X_DDSCAPS_FLIP | NV9X_DDSCAPS_COMPLEX;
    assert(nv9x_dd_create_surface(ctx, &desc, &primary, &ddhal_rc) == NV9X_DD_OK);
    assert(primary->heap == NV9X_HEAP_BAR1_FLIP);
    assert(primary->vram_off >= NV9X_BAR1_FLIP_OFF &&
           primary->vram_off < NV9X_BAR1_LOCKABLE_OFF);

    desc.caps = NV9X_DDSCAPS_VIDEOMEMORY | NV9X_DDSCAPS_BACKBUFFER | NV9X_DDSCAPS_FLIP;
    assert(nv9x_dd_create_surface(ctx, &desc, &back, &ddhal_rc) == NV9X_DD_OK);
    assert(back->heap == NV9X_HEAP_BAR1_FLIP);
    assert(back->vram_off >= NV9X_BAR1_FLIP_OFF &&
           back->vram_off < NV9X_BAR1_LOCKABLE_OFF);
    primary->attached_id = back->id;

    /* Lockable offscreen 2D surface routes to 0x08000000 (NV9X_HEAP_BAR1_LOCKABLE). */
    desc.width = 128u;
    desc.height = 128u;
    desc.caps = NV9X_DDSCAPS_VIDEOMEMORY | NV9X_DDSCAPS_OFFSCREENPLAIN;
    assert(nv9x_dd_create_surface(ctx, &desc, &offscreen, &ddhal_rc) == NV9X_DD_OK);
    assert(offscreen->heap == NV9X_HEAP_BAR1_LOCKABLE);
    assert(offscreen->vram_off >= NV9X_BAR1_LOCKABLE_OFF &&
           offscreen->vram_off < NV9X_BAR1_UC_OFF);

    /* Two High-VRAM textures for CE 0xC7B5 SRCCOPY. */
    desc.caps = NV9X_DDSCAPS_VIDEOMEMORY | NV9X_DDSCAPS_TEXTURE;
    assert(nv9x_dd_create_surface(ctx, &desc, &tex_a, &ddhal_rc) == NV9X_DD_OK);
    assert(nv9x_dd_create_surface(ctx, &desc, &tex_b, &ddhal_rc) == NV9X_DD_OK);

    /* Blt: COLORFILL (0x902D). */
    memset(&blt, 0, sizeof(blt));
    blt.dst = primary;
    blt.dst_rect.x = 10u; blt.dst_rect.y = 20u;
    blt.dst_rect.w = 64u; blt.dst_rect.h = 32u;
    blt.flags = NV9X_DDBLT_COLORFILL;
    blt.fill_color = 0x00FF00AAu;
    assert(nv9x_dd_blt(ctx, &blt, &ddhal_rc) == NV9X_DD_OK);
    nm = parse_inc_stream(ctx->last_pb, ctx->last_pb_dwords, m, 64u);
    assert(find_method(m, nm, NV9X_METH_SET_OBJECT, &val) && val == NV9X_CLS_2D);
    assert(find_method(m, nm, NV902D_METH_SET_SOLID_PRIM_COLOR, &val) && val == 0x00FF00AAu);

    /* Blt: SRCCOPY offscreen -> primary (0x902D). */
    memset(&blt, 0, sizeof(blt));
    blt.src = offscreen;
    blt.dst = primary;
    blt.src_rect.w = 64u; blt.src_rect.h = 64u;
    blt.dst_rect.w = 64u; blt.dst_rect.h = 64u;
    assert(nv9x_dd_blt(ctx, &blt, &ddhal_rc) == NV9X_DD_OK);
    nm = parse_inc_stream(ctx->last_pb, ctx->last_pb_dwords, m, 64u);
    assert(find_method(m, nm, NV9X_METH_SET_OBJECT, &val) && val == NV9X_CLS_2D);
    assert(find_method(m, nm, NV902D_METH_PIXELS_DST_X0, NULL));

    /* Blt: SRCCOPY High-VRAM -> High-VRAM equal size/pitch (0xC7B5 CE copy). */
    memset(&blt, 0, sizeof(blt));
    blt.src = tex_a;
    blt.dst = tex_b;
    blt.src_rect.w = 128u; blt.src_rect.h = 128u;
    blt.dst_rect.w = 128u; blt.dst_rect.h = 128u;
    assert(nv9x_dd_blt(ctx, &blt, &ddhal_rc) == NV9X_DD_OK);
    assert_no_c8b5(ctx->last_pb, ctx->last_pb_dwords);
    nm = parse_inc_stream(ctx->last_pb, ctx->last_pb_dwords, m, 64u);
    assert(find_method(m, nm, NV9X_METH_SET_OBJECT, &val) && val == NV9X_CLS_CE);

    /* Blt: SRCCOLORKEY (0x902D). */
    memset(&blt, 0, sizeof(blt));
    blt.src = offscreen;
    blt.dst = primary;
    blt.src_rect.w = 64u; blt.src_rect.h = 64u;
    blt.dst_rect.w = 64u; blt.dst_rect.h = 64u;
    blt.flags = NV9X_DDBLT_KEYSRCOVERRIDE;
    blt.src_color_key = 0x00FF00FFu;
    assert(nv9x_dd_blt(ctx, &blt, &ddhal_rc) == NV9X_DD_OK);
    nm = parse_inc_stream(ctx->last_pb, ctx->last_pb_dwords, m, 64u);
    assert(find_method(m, nm, NV9X_METH_SET_OBJECT, &val) && val == NV9X_CLS_2D);
    assert(find_method(m, nm, NV902D_METH_SET_COLOR_KEY, &val) && val == 0x00FF00FFu);
    assert(find_method(m, nm, NV902D_METH_SET_COLOR_KEY_ENABLE, &val) && val == 1u);

    /* Blt: DSTCOLORKEY must return UNSUPPORTED without emitting a misrouted 0x902D blit. */
    {
        uint32_t submits_before = tr.chan_submit_ioctls;
        uint32_t blits_before = ctx->blit_count;

        memset(&blt, 0, sizeof(blt));
        blt.src = offscreen;
        blt.dst = primary;
        blt.src_rect.w = 64u; blt.src_rect.h = 64u;
        blt.dst_rect.w = 64u; blt.dst_rect.h = 64u;
        blt.flags = NV9X_DDBLT_KEYDESTOVERRIDE;
        blt.dst_color_key = 0x00112233u;
        assert(nv9x_dd_blt(ctx, &blt, &ddhal_rc) == NV9X_DDERR_UNSUPPORTED);
        assert(tr.chan_submit_ioctls == submits_before);
        assert(ctx->blit_count == blits_before);

        /* Also reject when combined with KEYSRC. */
        blt.flags = NV9X_DDBLT_KEYDEST | NV9X_DDBLT_KEYSRC;
        assert(nv9x_dd_blt(ctx, &blt, &ddhal_rc) == NV9X_DDERR_UNSUPPORTED);
        assert(tr.chan_submit_ioctls == submits_before);
        assert(ctx->blit_count == blits_before);
    }

    /* Dependent 0x902D blit must wait on pending DMA fence before submitting. */
    {
        tex_a->last_dma_fence = 0x55AAULL;
        tr.ev_count = 0u;
        tr.wait_dma_calls = 0u;
        memset(&blt, 0, sizeof(blt));
        blt.src = tex_a;
        blt.dst = primary;
        blt.src_rect.w = 64u; blt.src_rect.h = 64u;
        blt.dst_rect.w = 64u; blt.dst_rect.h = 64u;
        assert(nv9x_dd_blt(ctx, &blt, &ddhal_rc) == NV9X_DD_OK);
        assert(tr.wait_dma_calls == 1u);
        assert(tr.last_waited_dma_fence == 0x55AAULL);
        assert(tex_a->last_dma_fence == 0ULL);
        assert(tr.ev_count == 2u &&
               tr.ev_log[0] == MOCK_EV_DMA_WAIT &&
               tr.ev_log[1] == MOCK_EV_CHAN_SUBMIT);
    }

    /* Blt: Stretch 64x64 -> 128x128 (du_dx = 0.5, bilinear). */
    memset(&blt, 0, sizeof(blt));
    blt.src = offscreen;
    blt.dst = primary;
    blt.src_rect.w = 64u; blt.src_rect.h = 64u;
    blt.dst_rect.w = 128u; blt.dst_rect.h = 128u;
    assert(nv9x_dd_blt(ctx, &blt, &ddhal_rc) == NV9X_DD_OK);
    nm = parse_inc_stream(ctx->last_pb, ctx->last_pb_dwords, m, 64u);
    assert(find_method(m, nm, NV902D_METH_PIXELS_SAMPLE_MODE, &val) &&
           val == NV902D_SAMPLE_CORNER_BILINEAR);
    assert(find_method(m, nm, NV902D_METH_PIXELS_DST_X0 + 0x10u, &val) &&
           val == 0x80000000u); /* du_dx_frac = 0.5 */
    assert(find_method(m, nm, NV902D_METH_PIXELS_DST_X0 + 0x14u, &val) &&
           val == 0u); /* du_dx_int = 0 */

    /* Pure scanout-pointer Flip (zero 0xC7B5 copy, backing identity swap) + VSync modes. */
    {
        uint64_t orig_prim_va = primary->gpu_va;
        uint64_t orig_back_va = back->gpu_va;
        uint32_t orig_prim_bo = primary->bo_handle;
        uint32_t orig_back_bo = back->bo_handle;
        uint64_t orig_prim_off = primary->vram_off;
        uint64_t orig_back_off = back->vram_off;
        uint32_t dma_before = tr.dma_copy_ioctls;
        uint32_t off_hi = 0u;
        uint32_t off_lo = 0u;

        /* VSYNC_ON waits vblank and flips scanout to orig_back_va without copying. */
        ctx->cfg.d3d_vsync_mode = NV9X_VSYNC_ON;
        vb_before = tr.wait_vblank_ioctls;
        assert(nv9x_dd_flip(ctx, primary, NULL, NV9X_DDFLIP_WAIT, &ddhal_rc) == NV9X_DD_OK);
        assert(tr.wait_vblank_ioctls == vb_before + 1u);
        assert(tr.dma_copy_ioctls == dma_before); /* ZERO 0xC7B5 copy */
        assert(ctx->flip_count == 1u);
        assert(ctx->current_primary_id == primary->id);
        nm = parse_inc_stream(ctx->last_pb, ctx->last_pb_dwords, m, 64u);
        assert(find_method(m, nm, NV9X_METH_SET_OBJECT, &val) && val == NV9X_CLS_DISP_WIN);
        assert(find_method(m, nm, NVC67E_METH_SET_OFFSET_UPPER, &off_hi));
        assert(find_method(m, nm, NVC67E_METH_SET_OFFSET_LOWER, &off_lo));
        assert((((uint64_t)off_hi << 32) | off_lo) == orig_back_va);
        assert(primary->gpu_va == orig_back_va && primary->bo_handle == orig_back_bo &&
               primary->vram_off == orig_back_off);
        assert(back->gpu_va == orig_prim_va && back->bo_handle == orig_prim_bo &&
               back->vram_off == orig_prim_off);
        assert(nv9x_dd_get_flip_status(ctx, primary, NV9X_DDGFS_ISFLIPDONE, &ddhal_rc) == NV9X_DD_OK);

        /* VSYNC_OFF skips vblank and swaps backing identities back to orig_prim_va. */
        ctx->cfg.d3d_vsync_mode = NV9X_VSYNC_OFF;
        vb_before = tr.wait_vblank_ioctls;
        assert(nv9x_dd_flip(ctx, primary, back, 0u, &ddhal_rc) == NV9X_DD_OK);
        assert(tr.wait_vblank_ioctls == vb_before);
        assert(tr.dma_copy_ioctls == dma_before);
        assert(ctx->flip_count == 2u);
        nm = parse_inc_stream(ctx->last_pb, ctx->last_pb_dwords, m, 64u);
        assert(find_method(m, nm, NVC67E_METH_SET_OFFSET_UPPER, &off_hi));
        assert(find_method(m, nm, NVC67E_METH_SET_OFFSET_LOWER, &off_lo));
        assert((((uint64_t)off_hi << 32) | off_lo) == orig_prim_va);
        assert(primary->gpu_va == orig_prim_va && back->gpu_va == orig_back_va);

        /* VSYNC_APP waits vblank without DDFLIP_NOVSYNC, skips with DDFLIP_NOVSYNC. */
        ctx->cfg.d3d_vsync_mode = NV9X_VSYNC_APP;
        vb_before = tr.wait_vblank_ioctls;
        assert(nv9x_dd_flip(ctx, primary, NULL, 0u, &ddhal_rc) == NV9X_DD_OK);
        assert(tr.wait_vblank_ioctls == vb_before + 1u);
        assert(tr.dma_copy_ioctls == dma_before);

        vb_before = tr.wait_vblank_ioctls;
        assert(nv9x_dd_flip(ctx, primary, NULL, NV9X_DDFLIP_NOVSYNC, &ddhal_rc) == NV9X_DD_OK);
        assert(tr.wait_vblank_ioctls == vb_before);
        assert(tr.dma_copy_ioctls == dma_before);
        assert(ctx->flip_count == 4u);
    }

    /* GetScanline & WaitVBlank (mock advances scanline by +512 % vtotal on each read). */
    hw->disp_scanline = 321u;
    assert(nv9x_dd_get_scanline(ctx, &scanline, &in_vblank, &ddhal_rc) == NV9X_DD_OK);
    assert(scanline == ((321u + 512u) % hw->disp_vtotal));
    assert(ctx->last_scanline == scanline && in_vblank == 0u);
    hw->disp_scanline = 260u; /* (260 + 512) % 813 = 772 >= active_height (768) */
    assert(nv9x_dd_get_scanline(ctx, &scanline, &in_vblank, &ddhal_rc) == NV9X_DD_OK);
    assert(scanline == 772u && in_vblank == 1u);
    assert(nv9x_dd_wait_vblank(ctx, 50u, &ddhal_rc) == NV9X_DD_OK);

    /* SetGammaRamp (256 x 16-bit RGB). */
    for (i = 0u; i < NV9X_GAMMA_ENTRIES; ++i) {
        lut.red[i] = (uint16_t)(i * 257u);
        lut.green[i] = (uint16_t)((255u - i) * 257u);
        lut.blue[i] = (uint16_t)(i * 128u);
    }
    assert(nv9x_dd_set_gamma_ramp(ctx, primary, &lut, &ddhal_rc) == NV9X_DD_OK);
    assert(tr.gamma_ioctls == 1u);
    assert(dev.disp != NULL);
    assert(((const nv9x_disp_state_t *)dev.disp)->gamma_lut.green[0] == (uint16_t)(255u * 257u));

    /* UpdateOverlay: YUY2 and UYVY emit 0xC67E window DMA methods. */
    memset(&desc, 0, sizeof(desc));
    desc.width = 320u;
    desc.height = 240u;
    desc.bpp = 16u;
    desc.fourcc = NV9X_FOURCC_YUY2;
    desc.caps = NV9X_DDSCAPS_VIDEOMEMORY | NV9X_DDSCAPS_OVERLAY;
    assert(nv9x_dd_create_surface(ctx, &desc, &ovl_yuy2, &ddhal_rc) == NV9X_DD_OK);

    desc.fourcc = NV9X_FOURCC_UYVY;
    assert(nv9x_dd_create_surface(ctx, &desc, &ovl_uyvy, &ddhal_rc) == NV9X_DD_OK);

    src_r.x = 0u; src_r.y = 0u; src_r.w = 320u; src_r.h = 240u;
    dst_r.x = 16u; dst_r.y = 16u; dst_r.w = 480u; dst_r.h = 360u;
    assert(nv9x_dd_update_overlay(ctx, ovl_yuy2, primary, &src_r, &dst_r,
                                  NV9X_DDOVER_SHOW | NV9X_DDOVER_KEYDEST,
                                  0x00010203u, &ddhal_rc) == NV9X_DD_OK);
    nm = parse_inc_stream(ctx->last_pb, ctx->last_pb_dwords, m, 64u);
    assert(find_method(m, nm, NV9X_METH_SET_OBJECT, &val) && val == NV9X_CLS_DISP_WIN);
    assert(find_method(m, nm, NVC67E_METH_SET_SIZE_IN, &val) &&
           val == ((240u << 16) | 320u));
    assert(find_method(m, nm, NVC67E_METH_SET_SIZE_OUT, &val) &&
           val == ((360u << 16) | 480u));
    assert(find_method(m, nm, NVC67E_METH_SET_VISIBLE, &val) && val == 1u);
    assert(find_method(m, nm, NVC67E_METH_UPDATE, &val) && val == 1u);
    assert(ovl_yuy2->overlay_visible == 1u);

    assert(nv9x_dd_update_overlay(ctx, ovl_uyvy, primary, &src_r, &dst_r,
                                  NV9X_DDOVER_SHOW, 0u, &ddhal_rc) == NV9X_DD_OK);
    nm = parse_inc_stream(ctx->last_pb, ctx->last_pb_dwords, m, 64u);
    assert(find_method(m, nm, NV9X_METH_SET_OBJECT, &val) && val == NV9X_CLS_DISP_WIN);
    assert(find_method(m, nm, NVC67E_METH_SET_PARAMS, &val) && val == NVC67E_FMT_UYVY);
    assert(find_method(m, nm, NVC67E_METH_SET_VISIBLE, &val) && val == 1u);
    assert(ovl_uyvy->overlay_visible == 1u);

    assert(nv9x_dd_update_overlay(ctx, ovl_uyvy, primary, &src_r, &dst_r,
                                  NV9X_DDOVER_HIDE, 0u, &ddhal_rc) == NV9X_DD_OK);
    nm = parse_inc_stream(ctx->last_pb, ctx->last_pb_dwords, m, 64u);
    assert(find_method(m, nm, NV9X_METH_SET_OBJECT, &val) && val == NV9X_CLS_DISP_WIN);
    assert(find_method(m, nm, NVC67E_METH_SET_VISIBLE, &val) && val == 0u);
    assert(ovl_uyvy->overlay_visible == 0u);

    /* Non-YUV surface rejected for UpdateOverlay SHOW. */
    assert(nv9x_dd_update_overlay(ctx, offscreen, primary, &src_r, &dst_r,
                                  NV9X_DDOVER_SHOW, 0u, &ddhal_rc) == NV9X_DDERR_UNSUPPORTED);

    nv9x_ddraw_shutdown(ctx);
    nv9x_dd32_reset_handle_table();
    free(ctx);
    teardown_mock(&dev, hw, fw);
    printf("[PASS] test_ddraw_surface_routing_blt_flip_overlay_gamma\n");
}

static void test_nvdd32_handle_table_refcount_and_reap(void)
{
    mock_pid_transport_t tr;
    uintptr_t h300;
    uintptr_t h_new;
    uint32_t i;

    install_mock_transport(&tr, NULL);

    /* Refcounted deferred close: handle stays open until refcount drops to 0. */
    h300 = nv9x_dd32_acquire_vxd_handle(300u);
    assert(h300 != 0u);
    assert(nv9x_dd32_close_vxd_handle(300u) == 0);
    assert(tr.close_calls == 0u);
    assert(nv9x_dd32_is_vxd_handle_open(300u) == 0);
    assert(nv9x_dd32_get_vxd_handle(300u) == 0u);
    nv9x_dd32_release_vxd_handle(300u, h300);
    assert(tr.close_calls == 1u);
    assert(tr.last_closed_pid == 300u);
    assert(tr.lock_calls > 0u && tr.lock_calls == tr.unlock_calls);

    /* Exhaust all 64 slots with live PIDs; opening PID 2000 must fail. */
    tr.close_calls = 0u;
    for (i = 0u; i < NV9X_DD32_MAX_PID_HANDLES; ++i) {
        assert(nv9x_dd32_get_vxd_handle(1000u + i) != 0u);
    }
    assert(nv9x_dd32_get_vxd_handle(2000u) == 0u);
    assert(tr.close_calls == 0u);

    /* Mark PID 1005 dead; opening PID 2000 must reap PID 1005 and succeed. */
    tr.dead_pid = 1005u;
    h_new = nv9x_dd32_get_vxd_handle(2000u);
    assert(h_new != 0u);
    assert(tr.close_calls == 1u);
    assert(tr.last_closed_pid == 1005u);
    assert(nv9x_dd32_is_vxd_handle_open(1005u) == 0);
    assert(nv9x_dd32_is_vxd_handle_open(1000u) == 1);
    assert(nv9x_dd32_is_vxd_handle_open(2000u) == 1);
    assert(tr.lock_calls == tr.unlock_calls);

    nv9x_dd32_reset_handle_table();
    assert(tr.lock_calls == tr.unlock_calls);
    printf("[PASS] test_nvdd32_handle_table_refcount_and_reap\n");
}

int main(void)
{
    test_makeshared_sets_shared_flag_and_checksum();
    test_makeshared_rejects_bad_image_base_and_malformed_pe();
    test_nvdd32_per_pid_handle_table_isolation();
    test_nvdd32_handle_table_refcount_and_reap();
    test_ddraw_vram_cap_never_sets_sign_bit();
    test_ddraw_surface_routing_blt_flip_overlay_gamma();
    printf("ALL test_m3_makeshared_and_ddraw checks passed.\n");
    return 0;
}
