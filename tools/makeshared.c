/* SPDX-License-Identifier: MIT */
/*
 * Host tool: makeshared <pe-file>
 *
 * Marks .text and .nvshrd sections of a PE32 DLL linked at the Windows 98 SE
 * shared arena (ImageBase == 0xB0000000) with IMAGE_SCN_MEM_SHARED (0x10000000)
 * and recomputes OptionalHeader.CheckSum. Leaves CRT .data/.bss private per
 * process and fails closed if .nvshrd is missing.
 *
 * Strictly validates MZ, PE\0\0, PE32 (0x010B), ImageBase, and all header /
 * section bounds before modifying the file. Never mutates rejected files.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PE_DOS_MAGIC              0x5A4Du
#define PE_NT_SIGNATURE           0x00004550u /* "PE\0\0" LE */
#define PE_OPT_MAGIC_PE32         0x010Bu
#define PE_REQUIRED_IMAGE_BASE    0xB0000000u
#define IMAGE_SCN_MEM_SHARED      0x10000000u

#define PE_DOS_HDR_SIZE           64u
#define PE_COFF_HDR_SIZE          20u
#define PE_OPT32_MIN_SIZE         96u
#define PE_SEC_HDR_SIZE           40u
#define PE_MAX_SECTIONS           96u
#define PE_MAX_FILE_BYTES         (128u * 1024u * 1024u)

static uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static int section_name_eq(const uint8_t name_bytes[8], const char *target)
{
    char name[9];

    memcpy(name, name_bytes, 8u);
    name[8] = '\0';
    return strcmp(name, target) == 0;
}

static int section_should_share(const uint8_t name_bytes[8])
{
    return section_name_eq(name_bytes, ".text") ||
           section_name_eq(name_bytes, ".nvshrd");
}

static uint32_t compute_pe_checksum(const uint8_t *buf, size_t size, size_t chk_off)
{
    uint32_t sum = 0u;
    size_t i;

    for (i = 0u; i < size; i += 2u) {
        uint8_t b0 = (i >= chk_off && i < chk_off + 4u) ? 0u : buf[i];
        uint8_t b1 = 0u;
        uint32_t word;

        if (i + 1u < size) {
            b1 = (i + 1u >= chk_off && i + 1u < chk_off + 4u) ? 0u : buf[i + 1u];
        }
        word = (uint32_t)b0 | ((uint32_t)b1 << 8);
        sum += word;
        sum = (sum & 0xFFFFu) + (sum >> 16);
    }
    sum = (sum & 0xFFFFu) + (sum >> 16);
    return sum + (uint32_t)size;
}

static int load_file(const char *path, uint8_t **out_buf, size_t *out_size)
{
    FILE *fp;
    long sz;
    uint8_t *buf;

    fp = fopen(path, "rb");
    if (fp == NULL) {
        fprintf(stderr, "makeshared: cannot open '%s' for reading\n", path);
        return -1;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fprintf(stderr, "makeshared: fseek failed on '%s'\n", path);
        fclose(fp);
        return -1;
    }
    sz = ftell(fp);
    if (sz < (long)PE_DOS_HDR_SIZE || (uint64_t)sz > (uint64_t)PE_MAX_FILE_BYTES) {
        fprintf(stderr, "makeshared: invalid file size %ld for '%s'\n", sz, path);
        fclose(fp);
        return -1;
    }
    rewind(fp);
    buf = (uint8_t *)malloc((size_t)sz);
    if (buf == NULL) {
        fprintf(stderr, "makeshared: out of memory reading '%s'\n", path);
        fclose(fp);
        return -1;
    }
    if (fread(buf, 1u, (size_t)sz, fp) != (size_t)sz) {
        fprintf(stderr, "makeshared: short read on '%s'\n", path);
        free(buf);
        fclose(fp);
        return -1;
    }
    fclose(fp);
    *out_buf = buf;
    *out_size = (size_t)sz;
    return 0;
}

static int save_file(const char *path, const uint8_t *buf, size_t size)
{
    FILE *fp = fopen(path, "wb");
    if (fp == NULL) {
        fprintf(stderr, "makeshared: cannot open '%s' for writing\n", path);
        return -1;
    }
    if (fwrite(buf, 1u, size, fp) != size) {
        fprintf(stderr, "makeshared: short write on '%s'\n", path);
        fclose(fp);
        return -1;
    }
    if (fclose(fp) != 0) {
        fprintf(stderr, "makeshared: fclose failed on '%s'\n", path);
        return -1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    const char *path;
    uint8_t *buf = NULL;
    size_t size = 0u;
    uint32_t e_lfanew;
    size_t coff_off;
    size_t opt_off;
    size_t sec_off;
    size_t chk_off;
    uint16_t num_secs;
    uint16_t opt_size;
    uint16_t opt_magic;
    uint32_t image_base;
    uint32_t size_of_headers;
    uint32_t i;
    uint32_t shared_count = 0u;
    uint32_t found_nvshrd = 0u;
    uint32_t checksum;

    if (argc != 2 || argv[1] == NULL || argv[1][0] == '\0') {
        fprintf(stderr, "usage: makeshared <pe-file>\n");
        return 1;
    }
    path = argv[1];

    if (load_file(path, &buf, &size) != 0) {
        return 1;
    }

    if (size < PE_DOS_HDR_SIZE || rd_le16(buf) != PE_DOS_MAGIC) {
        fprintf(stderr, "makeshared: invalid MZ header in '%s'\n", path);
        free(buf);
        return 1;
    }

    e_lfanew = rd_le32(buf + 0x3Cu);
    if (e_lfanew < PE_DOS_HDR_SIZE || (size_t)e_lfanew > size - (4u + PE_COFF_HDR_SIZE)) {
        fprintf(stderr, "makeshared: out-of-bounds e_lfanew=0x%08X in '%s'\n",
                e_lfanew, path);
        free(buf);
        return 1;
    }
    if (rd_le32(buf + e_lfanew) != PE_NT_SIGNATURE) {
        fprintf(stderr, "makeshared: invalid PE signature in '%s'\n", path);
        free(buf);
        return 1;
    }

    coff_off = (size_t)e_lfanew + 4u;
    num_secs = rd_le16(buf + coff_off + 2u);
    opt_size = rd_le16(buf + coff_off + 16u);
    if (num_secs == 0u || num_secs > PE_MAX_SECTIONS) {
        fprintf(stderr, "makeshared: invalid section count %u in '%s'\n",
                (unsigned)num_secs, path);
        free(buf);
        return 1;
    }
    if (opt_size < PE_OPT32_MIN_SIZE) {
        fprintf(stderr, "makeshared: optional header too small (%u bytes) in '%s'\n",
                (unsigned)opt_size, path);
        free(buf);
        return 1;
    }

    opt_off = coff_off + PE_COFF_HDR_SIZE;
    if (opt_off > size || (size_t)opt_size > size - opt_off) {
        fprintf(stderr, "makeshared: optional header exceeds file bounds in '%s'\n", path);
        free(buf);
        return 1;
    }

    opt_magic = rd_le16(buf + opt_off);
    if (opt_magic != PE_OPT_MAGIC_PE32) {
        fprintf(stderr, "makeshared: unsupported optional header magic 0x%04X (expected PE32 0x010B)\n",
                (unsigned)opt_magic);
        free(buf);
        return 1;
    }

    image_base = rd_le32(buf + opt_off + 28u);
    if (image_base != PE_REQUIRED_IMAGE_BASE) {
        fprintf(stderr, "makeshared: ImageBase 0x%08X != required shared arena 0x%08X\n",
                image_base, PE_REQUIRED_IMAGE_BASE);
        free(buf);
        return 1;
    }

    sec_off = opt_off + (size_t)opt_size;
    if (sec_off > size || ((size_t)num_secs * PE_SEC_HDR_SIZE) > (size - sec_off)) {
        fprintf(stderr, "makeshared: section table exceeds file bounds in '%s'\n", path);
        free(buf);
        return 1;
    }

    size_of_headers = rd_le32(buf + opt_off + 60u);
    if ((size_t)size_of_headers > size) {
        fprintf(stderr, "makeshared: SizeOfHeaders (%u) exceeds file size (%zu)\n",
                size_of_headers, size);
        free(buf);
        return 1;
    }

    /* Validate every section's raw data bounds before modifying anything. */
    for (i = 0u; i < (uint32_t)num_secs; ++i) {
        const uint8_t *sec = buf + sec_off + ((size_t)i * PE_SEC_HDR_SIZE);
        uint32_t raw_size = rd_le32(sec + 16u);
        uint32_t raw_ptr = rd_le32(sec + 20u);

        if (raw_size > 0u) {
            if ((size_t)raw_ptr > size || (size_t)raw_size > (size - (size_t)raw_ptr)) {
                fprintf(stderr, "makeshared: section %u raw data out of bounds\n", i);
                free(buf);
                return 1;
            }
        }
        if (section_name_eq(sec, ".nvshrd")) {
            found_nvshrd = 1u;
        }
    }

    if (found_nvshrd == 0u) {
        fprintf(stderr, "makeshared: missing required .nvshrd section in '%s'\n", path);
        free(buf);
        return 1;
    }

    /* Apply IMAGE_SCN_MEM_SHARED on .text and .nvshrd only. */
    for (i = 0u; i < (uint32_t)num_secs; ++i) {
        uint8_t *sec = buf + sec_off + ((size_t)i * PE_SEC_HDR_SIZE);
        if (section_should_share(sec)) {
            uint32_t chars = rd_le32(sec + 36u);
            chars |= IMAGE_SCN_MEM_SHARED;
            wr_le32(sec + 36u, chars);
            shared_count += 1u;
        }
    }

    chk_off = opt_off + 64u;
    wr_le32(buf + chk_off, 0u);
    checksum = compute_pe_checksum(buf, size, chk_off);
    wr_le32(buf + chk_off, checksum);

    if (save_file(path, buf, size) != 0) {
        free(buf);
        return 1;
    }

    free(buf);
    (void)shared_count;
    return 0;
}
