/* SPDX-License-Identifier: MIT */
/*
 * Streaming 4 KB PAGEFIXED radix3 scatter-gather GSP firmware loader.
 *
 * Strictly integer-only (zero FP), zero multi-MB PAGECONTIG allocations,
 * zero malloc/heap calls, and stack frames <= 512 bytes for Win98 SE Ring-0.
 */

#include "vxd_platform.h"

#include <string.h>

#define NV9X_R3_MAX_DATA_PAGES  32768u /* 128 MB hard safety cap */
#define NV9X_ELF_SHDR_SIZE      64u
#define NV9X_ELF_EHDR_SIZE      64u
#define NV9X_ELF_MAX_SECTIONS   64u
#define NV9X_ELF_SHT_NOBITS     8u

typedef struct nv9x_r3_track_entry {
    uint64_t lin_addr;
    uint64_t phys;
} nv9x_r3_track_entry_t;

typedef struct nv9x_r3_track_page {
    uint64_t              next_lin_addr;
    uint64_t              next_phys;
    uint32_t              count;
    uint32_t              pad;
    nv9x_r3_track_entry_t entries[NV9X_RADIX3_TRACK_CAP];
} nv9x_r3_track_page_t;

NV9X_STATIC_ASSERT(sizeof(nv9x_r3_track_page_t) <= 4096u,
                   "nv9x_r3_track_page_t must fit inside a 4 KB PAGEFIXED page");

typedef struct nv9x_elf_sections {
    uint64_t shstr_off;
    uint64_t shstr_size;
    uint64_t fwimage_off;
    uint64_t fwimage_size;
    uint64_t fwsig_off;
    uint64_t fwsig_size;
    uint64_t fwver_off;
    uint64_t fwver_size;
    uint64_t boot_off;
    uint64_t boot_size;
    uint64_t digest_off;
    uint64_t digest_size;
    uint8_t  has_fwimage;
    uint8_t  has_fwsig;
    uint8_t  has_fwver;
    uint8_t  has_digest;
} nv9x_elf_sections_t;

static uint32_t g_crc32_table[256];
static uint8_t  g_crc32_ready = 0u;

static void r3_crc32_init(void)
{
    uint32_t i;
    uint32_t b;

    if (g_crc32_ready != 0u) {
        return;
    }
    for (i = 0u; i < 256u; ++i) {
        uint32_t c = i;
        for (b = 0u; b < 8u; ++b) {
            if ((c & 1u) != 0u) {
                c = (c >> 1) ^ 0xEDB88320u;
            } else {
                c >>= 1;
            }
        }
        g_crc32_table[i] = c;
    }
    g_crc32_ready = 1u;
}

static uint32_t r3_crc32_update(uint32_t crc, const uint8_t *buf, uint32_t len)
{
    uint32_t i;

    for (i = 0u; i < len; ++i) {
        uint32_t idx = (crc ^ (uint32_t)buf[i]) & 0xFFu;
        crc = (crc >> 8) ^ g_crc32_table[idx];
    }
    return crc;
}

static uint16_t r3_rd_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t r3_rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t r3_rd_le64(const uint8_t *p)
{
    return (uint64_t)r3_rd_le32(p) | ((uint64_t)r3_rd_le32(p + 4) << 32);
}

static void r3_wr_le64(uint8_t *p, uint64_t v)
{
    uint32_t lo = (uint32_t)(v & 0xFFFFFFFFULL);
    uint32_t hi = (uint32_t)(v >> 32);
    p[0] = (uint8_t)(lo & 0xFFu);
    p[1] = (uint8_t)((lo >> 8) & 0xFFu);
    p[2] = (uint8_t)((lo >> 16) & 0xFFu);
    p[3] = (uint8_t)((lo >> 24) & 0xFFu);
    p[4] = (uint8_t)(hi & 0xFFu);
    p[5] = (uint8_t)((hi >> 8) & 0xFFu);
    p[6] = (uint8_t)((hi >> 16) & 0xFFu);
    p[7] = (uint8_t)((hi >> 24) & 0xFFu);
}

static int r3_read_exact(const nv9x_vxd_ops_t *ops, void *fh,
                         uint64_t offset, uint8_t *dst, uint32_t len)
{
    uint32_t done = 0u;

    while (done < len) {
        uint32_t got = 0u;
        int rc = ops->r0_read(ops->ctx, fh, offset + (uint64_t)done,
                              dst + done, len - done, &got);
        if (rc < 0) {
            return rc;
        }
        if (got == 0u || got > (len - done)) {
            return -EBADMSG;
        }
        done += got;
    }
    return 0;
}

static int r3_alloc_tracked_page(nv9x_device_t *dev, nv9x_radix3_t *r,
                                 void **out_lin, uint64_t *out_phys)
{
    const nv9x_vxd_ops_t *ops = dev->ops;
    nv9x_r3_track_page_t *tp = (nv9x_r3_track_page_t *)r->tracker_cur_lin;
    void *lin;
    uint64_t phys = 0ULL;

    if (tp == NULL || tp->count >= NV9X_RADIX3_TRACK_CAP) {
        uint64_t tp_phys = 0ULL;
        nv9x_r3_track_page_t *new_tp;

        new_tp = (nv9x_r3_track_page_t *)ops->alloc_page_4k(ops->ctx, &tp_phys);
        if (new_tp == NULL) {
            return -ENOMEM;
        }
        memset(new_tp, 0, 4096u);
        if (tp == NULL) {
            r->tracker_head_lin = new_tp;
            r->tracker_head_phys = tp_phys;
        } else {
            tp->next_lin_addr = (uint64_t)(uintptr_t)new_tp;
            tp->next_phys = tp_phys;
        }
        r->tracker_cur_lin = new_tp;
        r->tracker_pages += 1u;
        r->total_pages_allocated += 1u;
        tp = new_tp;
    }

    lin = ops->alloc_page_4k(ops->ctx, &phys);
    if (lin == NULL) {
        return -ENOMEM;
    }
    tp->entries[tp->count].lin_addr = (uint64_t)(uintptr_t)lin;
    tp->entries[tp->count].phys = phys;
    tp->count += 1u;
    r->total_pages_allocated += 1u;

    *out_lin = lin;
    *out_phys = phys;
    return 0;
}

static void r3_pop_last_tracked_page(nv9x_device_t *dev, nv9x_radix3_t *r)
{
    nv9x_r3_track_page_t *tp = (nv9x_r3_track_page_t *)r->tracker_cur_lin;
    uint32_t idx;
    void *lin;
    uint64_t phys;

    if (tp == NULL || tp->count == 0u) {
        return;
    }
    idx = tp->count - 1u;
    lin = (void *)(uintptr_t)tp->entries[idx].lin_addr;
    phys = tp->entries[idx].phys;
    tp->entries[idx].lin_addr = 0ULL;
    tp->entries[idx].phys = 0ULL;
    tp->count = idx;
    if (r->total_pages_allocated > 0u) {
        r->total_pages_allocated -= 1u;
    }
    dev->ops->free_page_4k(dev->ops->ctx, lin, phys);
}

void nv9x_radix3_free(nv9x_device_t *dev, nv9x_radix3_t *r)
{
    nv9x_r3_track_page_t *tp;
    uint64_t tp_phys;

    if (r == NULL) {
        return;
    }
    if (dev != NULL && dev->ops != NULL && dev->ops->free_page_4k != NULL) {
        tp = (nv9x_r3_track_page_t *)r->tracker_head_lin;
        tp_phys = r->tracker_head_phys;
        while (tp != NULL) {
            nv9x_r3_track_page_t *next_tp =
                (nv9x_r3_track_page_t *)(uintptr_t)tp->next_lin_addr;
            uint64_t next_phys = tp->next_phys;
            uint32_t i;

            for (i = 0u; i < tp->count; ++i) {
                void *page_lin = (void *)(uintptr_t)tp->entries[i].lin_addr;
                uint64_t page_phys = tp->entries[i].phys;
                if (page_lin != NULL) {
                    dev->ops->free_page_4k(dev->ops->ctx, page_lin, page_phys);
                }
            }
            dev->ops->free_page_4k(dev->ops->ctx, tp, tp_phys);
            tp = next_tp;
            tp_phys = next_phys;
        }
    }
    memset(r, 0, sizeof(*r));
}

static int r3_stream_into_pages(nv9x_device_t *dev, void *fh, nv9x_radix3_t *r)
{
    const nv9x_vxd_ops_t *ops = dev->ops;
    uint8_t *lvl0;
    uint8_t *cur_lvl1 = NULL;
    uint8_t *cur_lvl2 = NULL;
    uint64_t file_off = 0ULL;
    uint32_t data_idx = 0u;
    int rc;

    rc = r3_alloc_tracked_page(dev, r, &r->lvl0_lin, &r->lvl0_phys);
    if (rc != 0) {
        return rc;
    }
    lvl0 = (uint8_t *)r->lvl0_lin;
    memset(lvl0, 0, 4096u);

    for (;;) {
        void *data_lin = NULL;
        uint64_t data_phys = 0ULL;
        uint32_t got_in_page = 0u;
        uint32_t pt_idx;
        uint32_t l2_idx;
        uint32_t l1_idx;

        if (data_idx >= NV9X_R3_MAX_DATA_PAGES) {
            (void)nv9x_log_write(dev, "FW_LOAD", "firmware exceeds 128 MB cap");
            return -ERANGE;
        }

        rc = r3_alloc_tracked_page(dev, r, &data_lin, &data_phys);
        if (rc != 0) {
            return rc;
        }

        while (got_in_page < 4096u) {
            uint32_t chunk = 0u;
            rc = ops->r0_read(ops->ctx, fh, file_off + (uint64_t)got_in_page,
                              ((uint8_t *)data_lin) + got_in_page,
                              4096u - got_in_page, &chunk);
            if (rc < 0) {
                (void)nv9x_log_write(dev, "FW_LOAD", "r0_read failed rc=%d", rc);
                return rc;
            }
            if (chunk > (4096u - got_in_page)) {
                (void)nv9x_log_write(dev, "FW_LOAD", "r0_read overflow");
                return -EIO;
            }
            if (chunk == 0u) {
                break;
            }
            got_in_page += chunk;
        }

        if (got_in_page == 0u) {
            r3_pop_last_tracked_page(dev, r);
            break;
        }
        if (got_in_page < 4096u) {
            memset(((uint8_t *)data_lin) + got_in_page, 0, 4096u - got_in_page);
        }

        pt_idx = data_idx % NV9X_RADIX3_ENTRIES_PER_PAGE;
        l2_idx = (data_idx / NV9X_RADIX3_ENTRIES_PER_PAGE) % NV9X_RADIX3_ENTRIES_PER_PAGE;
        l1_idx = data_idx / (NV9X_RADIX3_ENTRIES_PER_PAGE * NV9X_RADIX3_ENTRIES_PER_PAGE);

        if (pt_idx == 0u) {
            void *new_l2_lin = NULL;
            uint64_t new_l2_phys = 0ULL;

            if (l2_idx == 0u) {
                void *new_l1_lin = NULL;
                uint64_t new_l1_phys = 0ULL;

                rc = r3_alloc_tracked_page(dev, r, &new_l1_lin, &new_l1_phys);
                if (rc != 0) {
                    return rc;
                }
                memset(new_l1_lin, 0, 4096u);
                r3_wr_le64(lvl0 + (l1_idx * 8u), new_l1_phys);
                cur_lvl1 = (uint8_t *)new_l1_lin;
                if (r->lvl1_first_lin == NULL) {
                    r->lvl1_first_lin = new_l1_lin;
                    r->lvl1_first_phys = new_l1_phys;
                }
                r->lvl1_pages += 1u;
            }

            rc = r3_alloc_tracked_page(dev, r, &new_l2_lin, &new_l2_phys);
            if (rc != 0) {
                return rc;
            }
            memset(new_l2_lin, 0, 4096u);
            r3_wr_le64(cur_lvl1 + (l2_idx * 8u), new_l2_phys);
            cur_lvl2 = (uint8_t *)new_l2_lin;
            if (r->lvl2_first_lin == NULL) {
                r->lvl2_first_lin = new_l2_lin;
                r->lvl2_first_phys = new_l2_phys;
            }
            r->lvl2_pages += 1u;
        }

        r3_wr_le64(cur_lvl2 + (pt_idx * 8u), data_phys);
        file_off += (uint64_t)got_in_page;
        data_idx += 1u;
        r->data_pages = data_idx;

        if (got_in_page < 4096u) {
            break;
        }
    }

    r->fw_size = file_off;
    return 0;
}

static int r3_parse_version(const char *s, uint32_t *out_maj,
                            uint32_t *out_min, uint32_t *out_pat)
{
    uint32_t vals[3];
    uint32_t part = 0u;
    uint32_t digits = 0u;

    vals[0] = 0u;
    vals[1] = 0u;
    vals[2] = 0u;
    while (*s != '\0' && part < 3u) {
        if (*s >= '0' && *s <= '9') {
            vals[part] = (vals[part] * 10u) + (uint32_t)(*s - '0');
            digits += 1u;
        } else if (*s == '.') {
            if (digits == 0u) {
                break;
            }
            part += 1u;
            digits = 0u;
        } else {
            break;
        }
        ++s;
    }
    if (part == 0u && digits == 0u) {
        return -EINVAL;
    }
    *out_maj = vals[0];
    *out_min = vals[1];
    *out_pat = vals[2];
    return 0;
}

static int r3_crc_section(const nv9x_vxd_ops_t *ops, void *fh,
                          uint64_t off, uint64_t size,
                          uint8_t *scratch, uint32_t *out_crc)
{
    uint32_t crc = 0xFFFFFFFFu;
    uint64_t done = 0u;

    while (done < size) {
        uint64_t rem = size - done;
        uint32_t chunk = (rem > 4096ULL) ? 4096u : (uint32_t)rem;
        int rc = r3_read_exact(ops, fh, off + done, scratch, chunk);
        if (rc != 0) {
            return rc;
        }
        crc = r3_crc32_update(crc, scratch, chunk);
        done += (uint64_t)chunk;
    }
    *out_crc = ~crc;
    return 0;
}

static int r3_check_sig_nondegenerate(const nv9x_vxd_ops_t *ops, void *fh,
                                      uint64_t off, uint64_t size,
                                      uint8_t *scratch)
{
    uint32_t sample = (size > 4096ULL) ? 4096u : (uint32_t)size;
    uint32_t i;
    int seen_nz = 0;
    int seen_nff = 0;
    int rc;

    if (size < 64ULL) {
        return -EBADMSG;
    }
    rc = r3_read_exact(ops, fh, off, scratch, sample);
    if (rc != 0) {
        return rc;
    }
    for (i = 0u; i < sample; ++i) {
        if (scratch[i] != 0x00u) {
            seen_nz = 1;
        }
        if (scratch[i] != 0xFFu) {
            seen_nff = 1;
        }
    }
    return (seen_nz && seen_nff) ? 0 : -EBADMSG;
}

static int r3_check_version(nv9x_device_t *dev, void *fh,
                            const nv9x_elf_sections_t *sec,
                            uint32_t expected_branch, nv9x_radix3_t *r)
{
    char ver_buf[64];
    uint32_t vlen;
    int rc;

    memset(ver_buf, 0, sizeof(ver_buf));
    vlen = (sec->fwver_size >= (uint64_t)sizeof(ver_buf))
               ? (uint32_t)(sizeof(ver_buf) - 1u)
               : (uint32_t)sec->fwver_size;
    rc = r3_read_exact(dev->ops, fh, sec->fwver_off, (uint8_t *)ver_buf, vlen);
    if (rc != 0) {
        return rc;
    }
    ver_buf[vlen] = '\0';

    rc = r3_parse_version(ver_buf, &r->fw_version_major,
                          &r->fw_version_minor, &r->fw_version_patch);
    if (rc != 0) {
        (void)nv9x_log_write(dev, "FW_LOAD", "invalid .fwversion '%s'", ver_buf);
        return rc;
    }
    if (expected_branch != 0u && r->fw_version_major != expected_branch) {
        (void)nv9x_log_write(dev, "FW_LOAD",
                             "firmware branch mismatch: got %u.%u.%u, expected %u",
                             r->fw_version_major, r->fw_version_minor,
                             r->fw_version_patch, expected_branch);
        return -EINVAL;
    }
    return 0;
}

static int r3_verify_digest(nv9x_device_t *dev, void *fh,
                            const nv9x_elf_sections_t *sec,
                            uint8_t *scratch, nv9x_radix3_t *r)
{
    nv9x_fw_digest_t dig;
    uint32_t crc_ver = 0u;
    uint32_t crc_sig = 0u;
    uint32_t crc_img = 0u;
    int rc;

    if (sec->digest_size < (uint64_t)sizeof(dig)) {
        (void)nv9x_log_write(dev, "FW_LOAD", "truncated .fwdigest section");
        return -EBADMSG;
    }
    rc = r3_read_exact(dev->ops, fh, sec->digest_off, (uint8_t *)&dig,
                       (uint32_t)sizeof(dig));
    if (rc != 0) {
        return rc;
    }
    if (dig.magic != NV9X_FW_DIGEST_MAGIC || dig.version != 1u) {
        (void)nv9x_log_write(dev, "FW_LOAD", "bad .fwdigest magic/version");
        return -EBADMSG;
    }

    r3_crc32_init();
    rc = r3_crc_section(dev->ops, fh, sec->fwver_off, sec->fwver_size,
                        scratch, &crc_ver);
    if (rc != 0) {
        return rc;
    }
    if (crc_ver != dig.fwver_crc32) {
        (void)nv9x_log_write(dev, "FW_LOAD",
                             "version digest CRC mismatch (got 0x%08X exp 0x%08X)",
                             crc_ver, dig.fwver_crc32);
        return -EBADMSG;
    }

    rc = r3_crc_section(dev->ops, fh, sec->fwsig_off, sec->fwsig_size,
                        scratch, &crc_sig);
    if (rc != 0) {
        return rc;
    }
    if (crc_sig != dig.fwsig_crc32) {
        (void)nv9x_log_write(dev, "FW_LOAD",
                             "signature digest CRC mismatch (got 0x%08X exp 0x%08X)",
                             crc_sig, dig.fwsig_crc32);
        return -EBADMSG;
    }

    rc = r3_crc_section(dev->ops, fh, sec->fwimage_off, sec->fwimage_size,
                        scratch, &crc_img);
    if (rc != 0) {
        return rc;
    }
    if (crc_img != dig.fwimage_crc32) {
        (void)nv9x_log_write(dev, "FW_LOAD",
                             "fwimage digest CRC mismatch (got 0x%08X exp 0x%08X)",
                             crc_img, dig.fwimage_crc32);
        return -EBADMSG;
    }

    r->digest_verified = 1u;
    return 0;
}

static int r3_validate_elf_and_digest(nv9x_device_t *dev, void *fh,
                                      const char *path, uint32_t expected_branch,
                                      nv9x_radix3_t *r)
{
    const nv9x_vxd_ops_t *ops = dev->ops;
    uint8_t hdr_buf[NV9X_ELF_SHDR_SIZE];
    nv9x_elf_sections_t sec;
    uint8_t *scratch = NULL;
    uint64_t scratch_phys = 0ULL;
    uint64_t phoff;
    uint64_t shoff;
    uint16_t ehsize;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
    uint16_t i;
    uint64_t file_size = r->fw_size;
    int rc;

    memset(&sec, 0, sizeof(sec));
    if (file_size < NV9X_ELF_EHDR_SIZE) {
        (void)nv9x_log_write(dev, "FW_LOAD", "truncated ELF header in %s", path);
        return -EBADMSG;
    }

    rc = r3_read_exact(ops, fh, 0ULL, hdr_buf, NV9X_ELF_EHDR_SIZE);
    if (rc != 0) {
        (void)nv9x_log_write(dev, "FW_LOAD", "ELF header read failed rc=%d", rc);
        return rc;
    }
    if (hdr_buf[0] != 0x7Fu || hdr_buf[1] != 'E' || hdr_buf[2] != 'L' || hdr_buf[3] != 'F' ||
        hdr_buf[4] != 2u || hdr_buf[5] != 1u) {
        (void)nv9x_log_write(dev, "FW_LOAD", "invalid ELF64 LE magic in %s", path);
        return -EBADMSG;
    }

    phoff = r3_rd_le64(hdr_buf + 0x20);
    shoff = r3_rd_le64(hdr_buf + 0x28);
    ehsize = r3_rd_le16(hdr_buf + 0x34);
    phentsize = r3_rd_le16(hdr_buf + 0x36);
    phnum = r3_rd_le16(hdr_buf + 0x38);
    shentsize = r3_rd_le16(hdr_buf + 0x3A);
    shnum = r3_rd_le16(hdr_buf + 0x3C);
    shstrndx = r3_rd_le16(hdr_buf + 0x3E);

    if (ehsize < NV9X_ELF_EHDR_SIZE || shentsize < NV9X_ELF_SHDR_SIZE ||
        shnum == 0u || shnum > NV9X_ELF_MAX_SECTIONS || shstrndx >= shnum ||
        shoff == 0ULL) {
        (void)nv9x_log_write(dev, "FW_LOAD", "invalid ELF table geometry in %s", path);
        return -EBADMSG;
    }
    if (shoff > file_size ||
        ((uint64_t)shnum * (uint64_t)shentsize) > (file_size - shoff)) {
        (void)nv9x_log_write(dev, "FW_LOAD", "truncated ELF section table in %s", path);
        return -EBADMSG;
    }
    if (phnum > 0u &&
        (phoff > file_size ||
         ((uint64_t)phnum * (uint64_t)phentsize) > (file_size - phoff))) {
        (void)nv9x_log_write(dev, "FW_LOAD", "truncated ELF program table in %s", path);
        return -EBADMSG;
    }

    /* Read .shstrtab header and table into a temporary 4 KB scratch page. */
    rc = r3_read_exact(ops, fh, shoff + ((uint64_t)shstrndx * (uint64_t)shentsize),
                       hdr_buf, NV9X_ELF_SHDR_SIZE);
    if (rc != 0) {
        return rc;
    }
    sec.shstr_off = r3_rd_le64(hdr_buf + 0x18);
    sec.shstr_size = r3_rd_le64(hdr_buf + 0x20);
    if (sec.shstr_size == 0ULL || sec.shstr_size > 4096ULL ||
        sec.shstr_off > file_size || sec.shstr_size > (file_size - sec.shstr_off)) {
        (void)nv9x_log_write(dev, "FW_LOAD", "truncated ELF shstrtab in %s", path);
        return -EBADMSG;
    }

    scratch = (uint8_t *)ops->alloc_page_4k(ops->ctx, &scratch_phys);
    if (scratch == NULL) {
        return -ENOMEM;
    }
    memset(scratch, 0, 4096u);
    rc = r3_read_exact(ops, fh, sec.shstr_off, scratch, (uint32_t)sec.shstr_size);
    if (rc != 0) {
        (void)nv9x_log_write(dev, "FW_LOAD", "shstrtab read failed rc=%d", rc);
        goto out;
    }
    scratch[sec.shstr_size - 1u] = 0u;

    {
        uint8_t best_sig_prio = 0u;
        int want_ada = (dev != NULL && dev->gpu_desc != NULL &&
                        dev->gpu_desc->is_ada != 0u);

        for (i = 0u; i < shnum; ++i) {
            uint32_t name_off;
            uint32_t sh_type;
            uint64_t sh_off;
            uint64_t sh_sz;
            const char *name;

            rc = r3_read_exact(ops, fh, shoff + ((uint64_t)i * (uint64_t)shentsize),
                               hdr_buf, NV9X_ELF_SHDR_SIZE);
            if (rc != 0) {
                goto out;
            }
            name_off = r3_rd_le32(hdr_buf + 0x00);
            sh_type = r3_rd_le32(hdr_buf + 0x04);
            sh_off = r3_rd_le64(hdr_buf + 0x18);
            sh_sz = r3_rd_le64(hdr_buf + 0x20);

            if (sh_type != NV9X_ELF_SHT_NOBITS && sh_sz > 0ULL) {
                if (sh_off > file_size || sh_sz > (file_size - sh_off)) {
                    (void)nv9x_log_write(dev, "FW_LOAD",
                                         "truncated ELF section %u in %s",
                                         (uint32_t)i, path);
                    rc = -EBADMSG;
                    goto out;
                }
            }
            if (name_off >= (uint32_t)sec.shstr_size) {
                continue;
            }
            name = (const char *)(scratch + name_off);
            if (strcmp(name, ".fwimage") == 0 ||
                strcmp(name, ".fwsignature_ga10x") == 0 ||
                strcmp(name, ".fwsignature_ad10x") == 0 ||
                strcmp(name, ".fwsignature") == 0 ||
                strcmp(name, ".fwversion") == 0 ||
                strcmp(name, ".fwbootloader") == 0 ||
                strcmp(name, ".fwdigest") == 0) {
                if (sh_type == NV9X_ELF_SHT_NOBITS) {
                    (void)nv9x_log_write(dev, "FW_LOAD",
                                         "firmware section %s is SHT_NOBITS in %s",
                                         name, path);
                    rc = -EBADMSG;
                    goto out;
                }
                if (sh_off > file_size || sh_sz > (file_size - sh_off) ||
                    sh_off > 0xFFFFFFFFULL || sh_sz > 0xFFFFFFFFULL) {
                    (void)nv9x_log_write(dev, "FW_LOAD",
                                         "firmware section %s out of bounds in %s",
                                         name, path);
                    rc = -EBADMSG;
                    goto out;
                }
                if (strcmp(name, ".fwimage") == 0) {
                    sec.fwimage_off = sh_off;
                    sec.fwimage_size = sh_sz;
                    sec.has_fwimage = 1u;
                } else if (strcmp(name, ".fwsignature_ga10x") == 0 ||
                           strcmp(name, ".fwsignature_ad10x") == 0 ||
                           strcmp(name, ".fwsignature") == 0) {
                    uint8_t prio = 1u;
                    if (want_ada) {
                        if (strcmp(name, ".fwsignature_ad10x") == 0) {
                            prio = 3u;
                        } else if (strcmp(name, ".fwsignature") == 0) {
                            prio = 2u;
                        }
                    } else {
                        if (strcmp(name, ".fwsignature_ga10x") == 0) {
                            prio = 3u;
                        } else if (strcmp(name, ".fwsignature") == 0) {
                            prio = 2u;
                        }
                    }
                    if (prio > best_sig_prio) {
                        sec.fwsig_off = sh_off;
                        sec.fwsig_size = sh_sz;
                        sec.has_fwsig = 1u;
                        best_sig_prio = prio;
                    }
                } else if (strcmp(name, ".fwversion") == 0) {
                    sec.fwver_off = sh_off;
                    sec.fwver_size = sh_sz;
                    sec.has_fwver = 1u;
                } else if (strcmp(name, ".fwbootloader") == 0) {
                    sec.boot_off = sh_off;
                    sec.boot_size = sh_sz;
                } else if (strcmp(name, ".fwdigest") == 0) {
                    sec.digest_off = sh_off;
                    sec.digest_size = sh_sz;
                    sec.has_digest = 1u;
                }
            }
        }
    }

    if (!sec.has_fwimage || sec.fwimage_size == 0ULL) {
        (void)nv9x_log_write(dev, "FW_LOAD", "missing .fwimage section in %s", path);
        rc = -EBADMSG;
        goto out;
    }
    if (!sec.has_fwsig || sec.fwsig_size == 0ULL) {
        (void)nv9x_log_write(dev, "FW_LOAD", "missing .fwsignature section in %s", path);
        rc = -EBADMSG;
        goto out;
    }
    if (!sec.has_fwver || sec.fwver_size == 0ULL) {
        (void)nv9x_log_write(dev, "FW_LOAD", "missing .fwversion section in %s", path);
        rc = -EBADMSG;
        goto out;
    }

    rc = r3_check_version(dev, fh, &sec, expected_branch, r);
    if (rc != 0) {
        goto out;
    }

    rc = r3_check_sig_nondegenerate(ops, fh, sec.fwsig_off, sec.fwsig_size, scratch);
    if (rc != 0) {
        (void)nv9x_log_write(dev, "FW_LOAD", "invalid/degenerate signature blob");
        goto out;
    }

    if (sec.has_digest != 0u) {
        rc = r3_verify_digest(dev, fh, &sec, scratch, r);
        if (rc != 0) {
            goto out;
        }
    }

    r->fwimage_offset = (uint32_t)sec.fwimage_off;
    r->fwimage_size = (uint32_t)sec.fwimage_size;
    r->sig_offset = (uint32_t)sec.fwsig_off;
    r->sig_size = (uint32_t)sec.fwsig_size;
    r->bootloader_offset = (uint32_t)sec.boot_off;
    r->bootloader_size = (uint32_t)sec.boot_size;
    rc = 0;

out:
    if (scratch != NULL) {
        ops->free_page_4k(ops->ctx, scratch, scratch_phys);
    }
    return rc;
}

int nv9x_radix3_build_from_file(nv9x_device_t *dev, const char *path,
                                uint32_t expected_branch, nv9x_radix3_t *out)
{
    const nv9x_vxd_ops_t *ops;
    void *fh = NULL;
    int rc;

    if (dev == NULL || dev->ops == NULL || path == NULL || out == NULL) {
        return -EINVAL;
    }
    ops = dev->ops;
    if (ops->r0_open == NULL || ops->r0_read == NULL || ops->r0_close == NULL ||
        ops->alloc_page_4k == NULL || ops->free_page_4k == NULL) {
        return -ENOSYS;
    }

    memset(out, 0, sizeof(*out));
    rc = ops->r0_open(ops->ctx, path, &fh);
    if (rc != 0 || fh == NULL) {
        if (rc == 0) {
            rc = -ENOENT;
        }
        (void)nv9x_log_write(dev, "FW_LOAD", "cannot open %s (rc=%d)", path, rc);
        return rc;
    }

    rc = r3_stream_into_pages(dev, fh, out);
    if (rc != 0) {
        goto fail;
    }

    rc = r3_validate_elf_and_digest(dev, fh, path, expected_branch, out);
    if (rc != 0) {
        goto fail;
    }

    ops->r0_close(ops->ctx, fh);
    out->valid = 1u;
    (void)nv9x_log_write(dev, "FW_LOAD",
                         "staged %s v%u.%u.%u (%u data/%u l2/%u l1 pages, 0 contig)",
                         path, out->fw_version_major, out->fw_version_minor,
                         out->fw_version_patch, out->data_pages,
                         out->lvl2_pages, out->lvl1_pages);
    return 0;

fail:
    ops->r0_close(ops->ctx, fh);
    nv9x_radix3_free(dev, out);
    return rc;
}
