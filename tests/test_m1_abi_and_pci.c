#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nv9x_abi.h"
#include "nv9x_config.h"
#include "nv9x_pci_ids.h"
#include "nv9x_pushbuf.h"

/* Exact 32-bit x86 ABI packed sizes (4/8-byte aligned, no hidden padding). */
_Static_assert(sizeof(nv9x_caps_t) == 128u, "nv9x_caps_t size mismatch");
_Static_assert(sizeof(nv9x_caps_t) % 8u == 0u, "nv9x_caps_t must be 8-byte aligned");
_Static_assert(sizeof(nv9x_mode_info_t) == 32u, "nv9x_mode_info_t size mismatch");
_Static_assert(sizeof(nv9x_cursor_req_t) == 24u, "nv9x_cursor_req_t size mismatch");
_Static_assert(sizeof(nv9x_bo_alloc_req_t) == 48u, "nv9x_bo_alloc_req_t size mismatch");
_Static_assert(sizeof(nv9x_bo_alloc_req_t) % 8u == 0u, "nv9x_bo_alloc_req_t must be 8-byte aligned");
_Static_assert(sizeof(nv9x_bo_free_req_t) == 8u, "nv9x_bo_free_req_t size mismatch");
_Static_assert(sizeof(nv9x_bo_map_req_t) == 32u, "nv9x_bo_map_req_t size mismatch");
_Static_assert(sizeof(nv9x_dma_copy_req_t) == 48u, "nv9x_dma_copy_req_t size mismatch");
_Static_assert(sizeof(nv9x_chan_create_req_t) == 24u, "nv9x_chan_create_req_t size mismatch");
_Static_assert(sizeof(nv9x_chan_submit_req_t) == 40u, "nv9x_chan_submit_req_t size mismatch");
_Static_assert(sizeof(nv9x_chan_submit_req_t) % 8u == 0u, "nv9x_chan_submit_req_t must be 8-byte aligned");
_Static_assert(sizeof(nv9x_fence_req_t) == 24u, "nv9x_fence_req_t size mismatch");
_Static_assert(sizeof(nv9x_blit2d_req_t) == 48u, "nv9x_blit2d_req_t size mismatch");
_Static_assert(sizeof(nv9x_gamma_lut_t) == 1536u, "nv9x_gamma_lut_t size mismatch");
_Static_assert(sizeof(nv9x_gamma_lut_t) % 8u == 0u, "nv9x_gamma_lut_t must be 8-byte aligned");
_Static_assert(sizeof(nv9x_dos_state_req_t) == 32u, "nv9x_dos_state_req_t size mismatch");
_Static_assert(sizeof(nv9x_glide_req_t) == 40u, "nv9x_glide_req_t size mismatch");

static void test_abi_constants_and_offsets(void)
{
    assert(NV9X_VXD_ID == 0x7D90u);
    assert(NV9X_ABI_VERSION == 1u);
    assert(NV9X_BAR0_SIZE == 0x01000000u);
    assert(NV9X_BAR1_SIZE == 0x10000000u);
    assert(NV9X_BAR1_SCANOUT_OFF == 0x00000000u);
    assert(NV9X_BAR1_DOS_OFF == 0x02000000u);
    assert(NV9X_BAR1_FLIP_OFF == 0x04000000u);
    assert(NV9X_BAR1_LOCKABLE_OFF == 0x08000000u);
    assert(NV9X_BAR1_UC_OFF == 0x0FF00000u);
    assert(NV9X_HIGH_VRAM_OFF == 0x10000000u);

    /* Ensure all 7 heaps are distinct. */
    assert(NV9X_HEAP_BAR1_SCANOUT == 0u);
    assert(NV9X_HEAP_BAR1_DOS == 1u);
    assert(NV9X_HEAP_BAR1_FLIP == 2u);
    assert(NV9X_HEAP_BAR1_LOCKABLE == 3u);
    assert(NV9X_HEAP_BAR1_UC == 4u);
    assert(NV9X_HEAP_VRAM_ONLY == 5u);
    assert(NV9X_HEAP_SYS_COHERENT_GART == 6u);

    /* Ensure all 22 IOCTL codes are non-zero and pairwise distinct. */
    const uint32_t ioctls[] = {
        NV9X_IOCTL_GET_CAPS,
        NV9X_IOCTL_MODE_LIST,
        NV9X_IOCTL_MODE_SET,
        NV9X_IOCTL_MODE_GET,
        NV9X_IOCTL_GET_SCANLINE,
        NV9X_IOCTL_WAIT_VBLANK,
        NV9X_IOCTL_CURSOR_SET,
        NV9X_IOCTL_BO_ALLOC,
        NV9X_IOCTL_BO_FREE,
        NV9X_IOCTL_BO_MAP,
        NV9X_IOCTL_BO_UNMAP,
        NV9X_IOCTL_BO_DMA_COPY,
        NV9X_IOCTL_CHAN_CREATE,
        NV9X_IOCTL_CHAN_DESTROY,
        NV9X_IOCTL_CHAN_SUBMIT,
        NV9X_IOCTL_CHAN_WAIT_FENCE,
        NV9X_IOCTL_CHAN_QUERY_FENCE,
        NV9X_IOCTL_BLIT_2D,
        NV9X_IOCTL_SET_GAMMA_LUT,
        NV9X_IOCTL_RELOAD_CONFIG,
        NV9X_IOCTL_DOS_STATE,
        NV9X_IOCTL_GLIDE_DISPATCH,
    };
    const size_t n = sizeof(ioctls) / sizeof(ioctls[0]);
    assert(n == 22u);
    for (size_t i = 0; i < n; ++i) {
        assert(ioctls[i] != 0u);
        for (size_t j = i + 1u; j < n; ++j) {
            assert(ioctls[i] != ioctls[j]);
        }
    }

    /* Check natural field alignment offsets on key structs. */
    assert(offsetof(nv9x_caps_t, bar0_phys) == 48u);
    assert(offsetof(nv9x_caps_t, vram_total_bytes) == 64u);
    assert(offsetof(nv9x_bo_alloc_req_t, size) == 0u);
    assert(offsetof(nv9x_bo_alloc_req_t, gpu_va) == 8u);
    assert(offsetof(nv9x_bo_alloc_req_t, vram_off) == 16u);
    assert(offsetof(nv9x_chan_submit_req_t, cmd_user_ptr) == 0u);
    assert(offsetof(nv9x_chan_submit_req_t, fence_out) == 8u);
    assert(offsetof(nv9x_gamma_lut_t, red) == 0u);
    assert(offsetof(nv9x_gamma_lut_t, green) == 512u);
    assert(offsetof(nv9x_gamma_lut_t, blue) == 1024u);
}

static void test_pci_matrix(void)
{
    static const uint16_t ga10x_ids[] = {
        /* GA102 Desktop (8) */
        0x2203u, 0x2204u, 0x2205u, 0x2206u, 0x2207u, 0x2208u, 0x220Au, 0x2216u,
        /* GA103 / GA103M (3) */
        0x2414u, 0x2420u, 0x2460u,
        /* GA104 / GA104M (18) */
        0x2482u, 0x2484u, 0x2486u, 0x2487u, 0x2488u, 0x2489u,
        0x248Cu, 0x248Du, 0x248Eu, 0x24C7u, 0x24C8u, 0x24C9u,
        0x249Cu, 0x249Du, 0x24A0u, 0x24DCu, 0x24DDu, 0x24E0u,
        /* GA106 / GA106M (13) */
        0x2501u, 0x2503u, 0x2504u, 0x2507u, 0x2508u, 0x2509u, 0x2544u,
        0x2520u, 0x2521u, 0x2523u, 0x2560u, 0x2561u, 0x2563u,
        /* GA107 / GA107M / GA107BM (12) */
        0x2582u, 0x2583u, 0x2584u,
        0x25A0u, 0x25A2u, 0x25A5u, 0x25ABu, 0x25ACu,
        0x25E0u, 0x25E2u, 0x25E5u, 0x25ECu
    };
    static const uint16_t ad10x_ids[] = {
        /* AD102 Desktop (5) */
        0x2682u, 0x2684u, 0x2685u, 0x2687u, 0x2689u,
        /* AD103 / AD103M (7) */
        0x2702u, 0x2703u, 0x2704u, 0x2705u, 0x2709u, 0x2717u, 0x2757u,
        /* AD104 / AD104M (6) */
        0x2782u, 0x2783u, 0x2786u, 0x2788u, 0x27A0u, 0x27E0u,
        /* AD106 / AD106M (6) */
        0x2803u, 0x2805u, 0x2808u, 0x2820u, 0x2822u, 0x2860u,
        /* AD107 / AD107M (7) */
        0x2882u, 0x28A0u, 0x28A1u, 0x28A3u, 0x28E0u, 0x28E1u, 0x28E3u
    };
    const nv9x_gpu_desc_t *d;

    assert(nv9x_pci_table_count == 85u);
    assert((sizeof(ga10x_ids) / sizeof(ga10x_ids[0])) +
           (sizeof(ad10x_ids) / sizeof(ad10x_ids[0])) == nv9x_pci_table_count);

    /* Ensure zero duplicate device IDs and non-NULL metadata across table. */
    for (size_t i = 0; i < nv9x_pci_table_count; ++i) {
        assert(nv9x_pci_table[i].vendor_id == 0x10DEu);
        assert(nv9x_pci_table[i].profile_name != NULL);
        assert(nv9x_pci_table[i].family != NULL);
        assert(nv9x_pci_table[i].marketing_name != NULL);
        assert(nv9x_pci_table[i].is_ada <= 1u);
        for (size_t j = i + 1u; j < nv9x_pci_table_count; ++j) {
            assert(nv9x_pci_table[i].device_id != nv9x_pci_table[j].device_id);
        }
    }

    for (size_t i = 0; i < sizeof(ga10x_ids) / sizeof(ga10x_ids[0]); ++i) {
        d = nv9x_lookup_pci_id(0x10DEu, ga10x_ids[i]);
        assert(d != NULL);
        assert(d->vendor_id == 0x10DEu);
        assert(d->device_id == ga10x_ids[i]);
        assert(d->is_ada == 0u);
        assert(d->cls_3d == 0xC797u);
        assert(d->cls_compute == 0xC7C0u);
        assert(d->cls_disp == 0xC670u);
        assert(d->cls_disp_core == 0xC67Du);
        assert(d->cls_ce == 0xC7B5u);
        assert(d->cls_2d == 0x902Du);
        assert(d->cls_i2m == 0xA140u);
        assert(d->cls_usermode == 0xC561u);
        assert(d->cls_gpfifo == 0xC56Fu);
        assert(d->cls_disp_caps == 0xC373u);
        assert(d->cls_disp_cursor == 0xC67Au);
        assert(d->cls_disp_win_imm == 0xC67Bu);
        assert(d->cls_disp_win == 0xC67Eu);
        assert(d->sm_arch == NV9X_SM_ARCH_GA10X);
        assert(d->sm_arch == 0x86u);
    }

    for (size_t i = 0; i < sizeof(ad10x_ids) / sizeof(ad10x_ids[0]); ++i) {
        d = nv9x_lookup_pci_id(0x10DEu, ad10x_ids[i]);
        assert(d != NULL);
        assert(d->vendor_id == 0x10DEu);
        assert(d->device_id == ad10x_ids[i]);
        assert(d->is_ada == 1u);
        assert(d->cls_3d == 0xC997u);
        assert(d->cls_compute == 0xC9C0u);
        assert(d->cls_disp == 0xC770u);
        assert(d->cls_disp_core == 0xC77Du);
        assert(d->cls_ce == 0xC7B5u);
        assert(d->cls_ce != 0xC8B5u);
        assert(d->cls_2d == 0x902Du);
        assert(d->cls_i2m == 0xA140u);
        assert(d->cls_usermode == 0xC561u);
        assert(d->cls_gpfifo == 0xC56Fu);
        assert(d->cls_disp_caps == 0xC373u);
        assert(d->cls_disp_cursor == 0xC67Au);
        assert(d->cls_disp_win_imm == 0xC67Bu);
        assert(d->cls_disp_win == 0xC67Eu);
        assert(d->sm_arch == NV9X_SM_ARCH_AD10X);
        assert(d->sm_arch == 0x89u);
    }

    /* Representative RTX 30-series desktop & laptop family checks. */
    d = nv9x_lookup_pci_id(0x10DEu, 0x2503u);
    assert(d != NULL && strcmp(d->family, "GA106") == 0 && d->cls_3d == 0xC797u && d->sm_arch == 0x86u);
    d = nv9x_lookup_pci_id(0x10DEu, 0x2520u);
    assert(d != NULL && strcmp(d->family, "GA106M") == 0 && d->cls_3d == 0xC797u);
    d = nv9x_lookup_pci_id(0x10DEu, 0x2560u);
    assert(d != NULL && strcmp(d->family, "GA106M") == 0 && d->cls_3d == 0xC797u);
    d = nv9x_lookup_pci_id(0x10DEu, 0x249Cu);
    assert(d != NULL && strcmp(d->family, "GA104M") == 0);
    d = nv9x_lookup_pci_id(0x10DEu, 0x24DCu);
    assert(d != NULL && strcmp(d->family, "GA104M") == 0);
    d = nv9x_lookup_pci_id(0x10DEu, 0x2420u);
    assert(d != NULL && strcmp(d->family, "GA103M") == 0);
    d = nv9x_lookup_pci_id(0x10DEu, 0x2460u);
    assert(d != NULL && strcmp(d->family, "GA103M") == 0);
    d = nv9x_lookup_pci_id(0x10DEu, 0x2582u);
    assert(d != NULL && strcmp(d->family, "GA107") == 0);
    d = nv9x_lookup_pci_id(0x10DEu, 0x25A2u);
    assert(d != NULL && strcmp(d->family, "GA107M") == 0);

    /* Representative RTX 40-series laptop and Ada-silicon RTX 3050 A checks. */
    d = nv9x_lookup_pci_id(0x10DEu, 0x2717u);
    assert(d != NULL && strcmp(d->family, "AD103M") == 0 && d->cls_3d == 0xC997u);
    d = nv9x_lookup_pci_id(0x10DEu, 0x2757u);
    assert(d != NULL && strcmp(d->family, "AD103M") == 0 && d->cls_3d == 0xC997u);
    d = nv9x_lookup_pci_id(0x10DEu, 0x28A0u);
    assert(d != NULL && strcmp(d->family, "AD107M") == 0);
    d = nv9x_lookup_pci_id(0x10DEu, 0x28A1u);
    assert(d != NULL && strcmp(d->family, "AD107M") == 0);
    d = nv9x_lookup_pci_id(0x10DEu, 0x2822u);
    assert(d != NULL && strcmp(d->family, "AD106M") == 0 && d->is_ada == 1u &&
           d->cls_3d == 0xC997u && d->sm_arch == 0x89u);
    d = nv9x_lookup_pci_id(0x10DEu, 0x28A3u);
    assert(d != NULL && strcmp(d->family, "AD107M") == 0 && d->is_ada == 1u &&
           d->cls_3d == 0xC997u && d->sm_arch == 0x89u);
    d = nv9x_lookup_pci_id(0x10DEu, 0x28E3u);
    assert(d != NULL && strcmp(d->family, "AD107M") == 0 && d->is_ada == 1u &&
           d->cls_3d == 0xC997u && d->sm_arch == 0x89u);

    /* Negative lookups: unknown ID, wrong vendor, HD Audio, workstation GL. */
    assert(nv9x_lookup_pci_id(0x10DEu, 0xFFFFu) == NULL);
    assert(nv9x_lookup_pci_id(0x1002u, 0x2206u) == NULL);
    assert(nv9x_lookup_pci_id(0x10DEu, 0x1AEFu) == NULL);
    assert(nv9x_lookup_pci_id(0x10DEu, 0x228Eu) == NULL);
    assert(nv9x_lookup_pci_id(0x10DEu, 0x2230u) == NULL);
}

static void test_unified_config(void)
{
    nv9x_config_t cfg;
    uint32_t val = 0u;
    char ini[256];
    size_t len;

    nv9x_config_init_defaults(&cfg);
    assert(cfg.warm_dos_unload == 1u);
    assert(cfg.enable_hw_tnl == 1u);
    assert(cfg.reported_vram_mb == 256u);
    assert(cfg.limit_extensions_4kb == 1u);
    assert(cfg.voodoo2_pixel_center_fix == 1u);
    assert(cfg.strip_snap_bias == 1u);
    assert(cfg.full_rgb_gouraud == 0u);
    assert(cfg.pvr_region_size == 32u);
    assert(cfg.vbe_vram_mb == 32u);
    assert(cfg.enable_tray_icon == 0u);

    /* Out-of-range clamping. */
    assert(nv9x_config_set_kv(&cfg, "Direct3D", "ReportedVramMB", 9999u) == 0);
    assert(nv9x_config_get_kv(&cfg, "Direct3D", "ReportedVramMB", &val) == 0);
    assert(val == 512u);

    assert(nv9x_config_set_kv(&cfg, "DOS", "VbeVramMB", 128u) == 0);
    assert(nv9x_config_get_kv(&cfg, "DOS", "VbeVramMB", &val) == 0);
    assert(val == 32u);

    assert(nv9x_config_set_kv(&cfg, "Display", "GammaMilli", 100u) == 0);
    assert(nv9x_config_get_kv(&cfg, "Display", "GammaMilli", &val) == 0);
    assert(val == 500u);

    assert(nv9x_config_set_kv(&cfg, "Direct3D", "MaxPendingFrames", 9u) == 0);
    assert(nv9x_config_get_kv(&cfg, "Direct3D", "MaxPendingFrames", &val) == 0);
    assert(val == 3u);

    /* Unknown key fails cleanly. */
    assert(nv9x_config_set_kv(&cfg, "Display", "DoesNotExist", 1u) < 0);
    assert(nv9x_config_get_kv(&cfg, "NoSuchSection", "GammaMilli", &val) < 0);

    /* SGLHW.INI formatting with defaults. */
    memset(ini, 0, sizeof(ini));
    len = nv9x_config_format_sglhw_ini(&cfg, ini, sizeof(ini));
    assert(len > 0u && len < sizeof(ini));
    assert(strstr(ini, "SW_XRegionSize=32") != NULL);
    assert(strstr(ini, "SW_YRegionSize=32") != NULL);

    /* Asymmetric 64x32 update support (used by nv9x.cpl). */
    assert(nv9x_config_set_kv(&cfg, "PowerVR", "SW_XRegionSize", 64u) == 0);
    assert(nv9x_config_set_kv(&cfg, "PowerVR", "SW_YRegionSize", 32u) == 0);
    memset(ini, 0, sizeof(ini));
    len = nv9x_config_format_sglhw_ini(&cfg, ini, sizeof(ini));
    assert(len > 0u && len < sizeof(ini));
    assert(strstr(ini, "SW_XRegionSize=64") != NULL);
    assert(strstr(ini, "SW_YRegionSize=32") != NULL);
}

static void test_pushbuf_emit(void)
{
    uint32_t buf[16];
    nv9x_pb_t pb;
    const uint32_t words[3] = { 0x11111111u, 0x22222222u, 0x33333333u };
    const uint32_t subc = 4u;
    const uint32_t method = 0x0300u;
    const uint32_t count = 3u;
    const uint32_t expected_hdr =
        (1u << 29) | (count << 16) | (subc << 13) | (method >> 2);
    const uint32_t expected_non_inc =
        (3u << 29) | (count << 16) | (subc << 13) | (method >> 2);

    assert(NV9X_PB_OP_INC_METHOD == 1u);
    assert((NV9X_PB_OP_INC_METHOD << 29) == 0x20000000u);
    assert(NV9X_PB_OP_NON_INC == 3u);
    assert((NV9X_PB_OP_NON_INC << 29) == 0x60000000u);
    assert(NV9X_PB_OP_INLINE == 4u);
    assert(NV9X_PB_OP_ONE_INC == 5u);
    assert(nv9x_pb_hdr_non_inc(subc, method, count) == expected_non_inc);

    memset(buf, 0, sizeof(buf));
    nv9x_pb_init(&pb, buf, 6u);
    assert(nv9x_pb_emit(&pb, subc, method, count, words) == 0);
    assert(pb.count_dwords == 4u);
    assert(buf[0] == expected_hdr);
    assert((buf[0] & 0xE0000000u) == 0x20000000u);
    assert(buf[1] == words[0]);
    assert(buf[2] == words[1]);
    assert(buf[3] == words[2]);

    /* Overflow rejected without partial write. */
    assert(nv9x_pb_emit(&pb, subc, method, 2u, words) < 0);
    assert(pb.count_dwords == 4u);
    assert(buf[4] == 0u);

    /* Invalid unaligned method rejected. */
    assert(nv9x_pb_emit(&pb, subc, 0x0302u, 1u, words) < 0);
    assert(pb.count_dwords == 4u);
}

int main(void)
{
    test_abi_constants_and_offsets();
    test_pci_matrix();
    test_unified_config();
    test_pushbuf_emit();
    printf("PASS: test_m1_abi_and_pci\n");
    return 0;
}
