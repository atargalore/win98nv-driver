/* SPDX-License-Identifier: MIT */
#ifndef NV9X_PUSHBUF_H
#define NV9X_PUSHBUF_H

#include <stddef.h>
#include <stdint.h>

#include "nv9x_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Volta/Ampere/Ada GPFIFO DMA_SEC_OP opcodes (bits 31:29), per
 * NVIDIA/open-gpu-kernel-modules src/common/sdk/nvidia/inc/class/clc56f.h:
 *   NVC56F_DMA_SEC_OP_INC_METHOD       = 1 (0x20000000)
 *   NVC56F_DMA_SEC_OP_NON_INC_METHOD   = 3 (0x60000000)
 *   NVC56F_DMA_SEC_OP_IMMD_DATA_METHOD = 4 (0x80000000)
 *   NVC56F_DMA_SEC_OP_ONE_INC          = 5 (0xA0000000)
 */
#define NV9X_PB_OP_INC_METHOD   1u
#define NV9X_PB_OP_NON_INC      3u
#define NV9X_PB_OP_INLINE       4u
#define NV9X_PB_OP_ONE_INC      5u

/* Standard NV9X subchannel assignments. */
#define NV9X_SUBC_3D            0u
#define NV9X_SUBC_COMPUTE       1u
#define NV9X_SUBC_I2M           2u
#define NV9X_SUBC_2D            3u
#define NV9X_SUBC_CE            4u

#define NV9X_PB_MAX_COUNT       0x1FFFu

typedef struct nv9x_pb {
    uint32_t *cur;
    uint32_t *base;
    uint32_t  capacity_dwords;
    uint32_t  count_dwords;
} nv9x_pb_t;

NV9X_INLINE void nv9x_pb_init(nv9x_pb_t *pb, uint32_t *buf, uint32_t capacity_dwords)
{
    if (pb == NULL) {
        return;
    }
    pb->base = buf;
    pb->cur = buf;
    pb->capacity_dwords = capacity_dwords;
    pb->count_dwords = 0u;
}

NV9X_INLINE uint32_t nv9x_pb_remaining(const nv9x_pb_t *pb)
{
    if (pb == NULL || pb->count_dwords >= pb->capacity_dwords) {
        return 0u;
    }
    return pb->capacity_dwords - pb->count_dwords;
}

NV9X_INLINE uint32_t nv9x_pb_hdr_inc(uint32_t subc, uint32_t method, uint32_t count)
{
    return (NV9X_PB_OP_INC_METHOD << 29) |
           ((count & 0x1FFFu) << 16) |
           ((subc & 0x7u) << 13) |
           ((method >> 2) & 0x1FFFu);
}

NV9X_INLINE uint32_t nv9x_pb_hdr_non_inc(uint32_t subc, uint32_t method, uint32_t count)
{
    return (NV9X_PB_OP_NON_INC << 29) |
           ((count & 0x1FFFu) << 16) |
           ((subc & 0x7u) << 13) |
           ((method >> 2) & 0x1FFFu);
}

NV9X_INLINE uint32_t nv9x_pb_hdr_one_inc(uint32_t subc, uint32_t method, uint32_t count)
{
    return (NV9X_PB_OP_ONE_INC << 29) |
           ((count & 0x1FFFu) << 16) |
           ((subc & 0x7u) << 13) |
           ((method >> 2) & 0x1FFFu);
}

NV9X_INLINE int nv9x_pb_emit(nv9x_pb_t *pb, uint32_t subc, uint32_t method,
                             uint32_t count, const uint32_t *words)
{
    uint32_t i;

    if (pb == NULL || pb->base == NULL || pb->cur == NULL) {
        return -1;
    }
    if (subc > 7u || (method & 3u) != 0u || (method >> 2) > 0x1FFFu) {
        return -1;
    }
    if (count > NV9X_PB_MAX_COUNT || (count > 0u && words == NULL)) {
        return -1;
    }
    if (nv9x_pb_remaining(pb) < (1u + count)) {
        return -2;
    }

    pb->cur[0] = nv9x_pb_hdr_inc(subc, method, count);
    for (i = 0u; i < count; ++i) {
        pb->cur[1u + i] = words[i];
    }
    pb->cur += (1u + count);
    pb->count_dwords += (1u + count);
    return 0;
}

NV9X_INLINE int nv9x_pb_emit_1(nv9x_pb_t *pb, uint32_t subc, uint32_t method, uint32_t value)
{
    return nv9x_pb_emit(pb, subc, method, 1u, &value);
}

#ifdef __cplusplus
}
#endif

#endif /* NV9X_PUSHBUF_H */
