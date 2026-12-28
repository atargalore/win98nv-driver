/* SPDX-License-Identifier: MIT */
/*
 * Unit tests for Task 16:
 * Unified Windows 98 Control Panel Applet & Display Properties Shell Extension
 * (nv9x.cpl): CPlApplet, IShellPropSheetExt deduplication, 6-tab config
 * round-trip, Restore Defaults, SGLHW.INI sync, gamma LUT, and live Apply.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nv9x_abi.h"
#include "nv9x_config.h"
#include "nv9x_mock_hw.h"
#include "nv9x_pci_ids.h"
#include "vxd_platform.h"
#include "nv9x_cpl.h"

/* -------------------------------------------------------------------------
 * Minimal synthetic GSP firmware builder for real nv9x_vxd_ioctl testing
 * ------------------------------------------------------------------------- */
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

/* -------------------------------------------------------------------------
 * Mock registry, VxD transport, SGLHW.INI sink, and sheet observer
 * ------------------------------------------------------------------------- */
#define MOCK_MAX_REG 128

typedef struct mock_reg_entry {
    char     section[32];
    char     key[48];
    uint32_t value;
} mock_reg_entry_t;

typedef struct mock_cpl_env {
    mock_reg_entry_t reg[MOCK_MAX_REG];
    size_t           reg_count;

    int              vxd_present;
    nv9x_device_t   *dev;
    uint32_t         pid;

    uint32_t         ioctl_count;
    uint32_t         gamma_ioctl_count;
    uint32_t         reload_ioctl_count;
    nv9x_gamma_lut_t last_gamma;

    uint32_t         sglhw_write_count;
    char             sglhw_ini[256];

    uint32_t         sheet_open_count;
    uint32_t         last_initial_tab;
    uint32_t         last_offline_banner;
    uint32_t         last_page_count;
    char             last_titles[NV9X_CPL_PAGE_COUNT][32];

    const char      *boot_log;
} mock_cpl_env_t;

static int mock_reg_read(void *ctx, const char *section, const char *key,
                         uint32_t *out_val)
{
    mock_cpl_env_t *env = (mock_cpl_env_t *)ctx;
    size_t i;

    for (i = 0u; i < env->reg_count; ++i) {
        if (strcmp(env->reg[i].section, section) == 0 &&
            strcmp(env->reg[i].key, key) == 0) {
            *out_val = env->reg[i].value;
            return 0;
        }
    }
    return -1;
}

static int mock_reg_write(void *ctx, const char *section, const char *key,
                          uint32_t val)
{
    mock_cpl_env_t *env = (mock_cpl_env_t *)ctx;
    size_t i;

    for (i = 0u; i < env->reg_count; ++i) {
        if (strcmp(env->reg[i].section, section) == 0 &&
            strcmp(env->reg[i].key, key) == 0) {
            env->reg[i].value = val;
            return 0;
        }
    }
    assert(env->reg_count < MOCK_MAX_REG);
    strncpy(env->reg[env->reg_count].section, section,
            sizeof(env->reg[0].section) - 1u);
    strncpy(env->reg[env->reg_count].key, key,
            sizeof(env->reg[0].key) - 1u);
    env->reg[env->reg_count].value = val;
    env->reg_count += 1u;
    return 0;
}

static int mock_vxd_open_check(void *ctx)
{
    mock_cpl_env_t *env = (mock_cpl_env_t *)ctx;
    return env->vxd_present ? 1 : 0;
}

static int mock_vxd_ioctl(void *ctx, uint32_t code,
                          const void *in_buf, uint32_t in_len,
                          void *out_buf, uint32_t out_len,
                          uint32_t *bytes_ret)
{
    mock_cpl_env_t *env = (mock_cpl_env_t *)ctx;

    if (!env->vxd_present || env->dev == NULL) {
        return -1;
    }
    env->ioctl_count += 1u;
    if (code == NV9X_IOCTL_SET_GAMMA_LUT && in_buf != NULL &&
        in_len >= (uint32_t)sizeof(nv9x_gamma_lut_t)) {
        env->gamma_ioctl_count += 1u;
        memcpy(&env->last_gamma, in_buf, sizeof(env->last_gamma));
    } else if (code == NV9X_IOCTL_RELOAD_CONFIG) {
        env->reload_ioctl_count += 1u;
    }
    return nv9x_vxd_ioctl(env->dev, env->pid, code, in_buf, in_len,
                          out_buf, out_len, bytes_ret);
}

static int mock_write_sglhw_ini(void *ctx, const char *content, size_t len)
{
    mock_cpl_env_t *env = (mock_cpl_env_t *)ctx;
    size_t copy_len = (len < sizeof(env->sglhw_ini) - 1u)
                          ? len
                          : (sizeof(env->sglhw_ini) - 1u);
    memcpy(env->sglhw_ini, content, copy_len);
    env->sglhw_ini[copy_len] = '\0';
    env->sglhw_write_count += 1u;
    return 0;
}

static int mock_read_boot_log(void *ctx, char *buf, size_t cap, size_t *out_len)
{
    mock_cpl_env_t *env = (mock_cpl_env_t *)ctx;
    size_t len;

    if (env->boot_log == NULL || buf == NULL || cap == 0u) {
        return -1;
    }
    len = strlen(env->boot_log);
    if (len >= cap) {
        len = cap - 1u;
    }
    memcpy(buf, env->boot_log, len);
    buf[len] = '\0';
    if (out_len != NULL) {
        *out_len = len;
    }
    return 0;
}

static int mock_open_sheet(void *ctx, nv9x_cpl_sheet_t *sheet)
{
    mock_cpl_env_t *env = (mock_cpl_env_t *)ctx;
    uint32_t i;

    env->sheet_open_count += 1u;
    env->last_initial_tab = sheet->initial_tab;
    env->last_offline_banner = sheet->offline_banner;
    env->last_page_count = sheet->page_count;
    for (i = 0u; i < sheet->page_count && i < NV9X_CPL_PAGE_COUNT; ++i) {
        strncpy(env->last_titles[i], sheet->pages[i].title,
                sizeof(env->last_titles[i]) - 1u);
        env->last_titles[i][sizeof(env->last_titles[i]) - 1u] = '\0';
    }
    return 0;
}

static const nv9x_cpl_ops_t g_mock_ops = {
    mock_reg_read,
    mock_reg_write,
    mock_vxd_open_check,
    mock_vxd_ioctl,
    mock_write_sglhw_ini,
    mock_read_boot_log,
    mock_open_sheet
};

static mock_cpl_env_t *g_reload_env = NULL;

static int mock_vxd_config_load(void *ctx, nv9x_config_t *cfg)
{
    mock_cpl_env_t *env = g_reload_env;
    size_t i;

    (void)ctx;
    if (env == NULL) {
        return 0;
    }
    for (i = 0u; i < env->reg_count; ++i) {
        (void)nv9x_config_set_kv(cfg, env->reg[i].section,
                                 env->reg[i].key, env->reg[i].value);
    }
    return 0;
}

static void setup_mock_dev(nv9x_device_t *dev, nv9x_mock_hw_t **out_hw,
                           uint8_t **out_fw, uint16_t pci_dev_id,
                           mock_cpl_env_t *env)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)calloc(1u, sizeof(*hw));
    size_t fw_sz = 0u;
    uint8_t *fw = build_synthetic_gsp_fw(&fw_sz);

    assert(hw != NULL);
    nv9x_mock_hw_init(hw, pci_dev_id, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 10ULL * 1024ULL * 1024ULL * 1024ULL);
    hw->clock_ms = 1000ULL;
    hw->clock_step_ms = 1ULL;
    hw->disp_vtotal = 813u;
    hw->disp_scanline = 100u;
    /* Keep hw->ops.ctx pointing at hw; route config_load via g_reload_env. */
    g_reload_env = env;
    hw->ops.config_load = mock_vxd_config_load;

    nv9x_mock_hw_install_vbios_fwsec(hw, 0x100u);
    assert(nv9x_mock_hw_register_file(hw, NV9X_GSP_DEFAULT_FW_PATH, fw,
                                      (uint64_t)fw_sz) == 0);
    nv9x_vxd_init_device(dev, &hw->ops);
    assert(nv9x_vxd_init_to_stage(dev, NV9X_STAGE_FULL) == 0);

    env->dev = dev;
    env->pid = 500u;
    env->vxd_present = 1;
    env->boot_log = "BringupStage=7 FULL ready\r\n";

    *out_hw = hw;
    *out_fw = fw;
}

static void teardown_mock_dev(nv9x_device_t *dev, nv9x_mock_hw_t *hw, uint8_t *fw)
{
    assert(nv9x_vxd_system_exit(dev) == 0);
    nv9x_gsp_destroy(dev);
    nv9x_mm_destroy(dev);
    free(fw);
    free(hw);
}

/* -------------------------------------------------------------------------
 * Page-collector helper simulating Win32 LPFNADDPROPSHEETPAGE
 * ------------------------------------------------------------------------- */
typedef struct added_page_list {
    uint32_t count;
    void    *pages[16];
    char     titles[16][32];
} added_page_list_t;

static int NV9X_CPL_CALLBACK collect_added_page(void *hpage, long lparam)
{
    added_page_list_t *list = (added_page_list_t *)(uintptr_t)lparam;
    const nv9x_cpl_page_desc_t *desc = (const nv9x_cpl_page_desc_t *)hpage;

    assert(list != NULL && desc != NULL);
    assert(list->count < 16u);
    list->pages[list->count] = hpage;
    strncpy(list->titles[list->count], desc->title,
            sizeof(list->titles[0]) - 1u);
    list->titles[list->count][sizeof(list->titles[0]) - 1u] = '\0';
    list->count += 1u;
    return 1;
}

static const char *const k_expected_tabs[NV9X_CPL_PAGE_COUNT] = {
    "NV9X", "Direct3D", "OpenGL", "3dfx", "PowerVR", "DOS"
};

/* -------------------------------------------------------------------------
 * Test 1 (Review Focus #5): CPlApplet inquire & CPL_STARTWPARMS tab select
 * ------------------------------------------------------------------------- */
static void test_cpl_applet_inquire_and_startwparms_tab_select(void)
{
    nv9x_device_t dev;
    nv9x_mock_hw_t *hw = NULL;
    uint8_t *fw = NULL;
    mock_cpl_env_t env;
    CPLINFO cpl_info;
    NEWCPLINFOA new_info;
    struct {
        const char *parm;
        uint32_t    expected_tab;
    } cases[] = {
        { "3",        3u },
        { "3dfx",     3u },
        { "3DFX",     3u },
        { "DOS",      5u },
        { "dos",      5u },
        { "PowerVR",  4u },
        { "powervr",  4u },
        { "OpenGL",   2u },
        { "opengl",   2u },
        { "Direct3D", 1u },
        { "DIRECT3D", 1u },
        { "NV9X",     0u },
        { "",         0u },
        { "99",       0u },
        { "unknown",  0u },
    };
    size_t i;

    memset(&env, 0, sizeof(env));
    setup_mock_dev(&dev, &hw, &fw, 0x2206u, &env);
    nv9x_cpl_set_ops(&g_mock_ops, &env);
    nv9x_cpl_reset_sheet_dedup();

    assert(CPlApplet(NULL, CPL_INIT, 0, 0) == 1);
    assert(CPlApplet(NULL, CPL_GETCOUNT, 0, 0) == 1);

    memset(&cpl_info, 0, sizeof(cpl_info));
    assert(CPlApplet(NULL, CPL_INQUIRE, 0, (LPARAM)(uintptr_t)&cpl_info) == 0);
    assert(cpl_info.idIcon == IDI_NV9X_CPL);
    assert(cpl_info.idName == IDS_CPL_NAME);
    assert(cpl_info.idInfo == IDS_CPL_INFO);

    memset(&new_info, 0, sizeof(new_info));
    assert(CPlApplet(NULL, CPL_NEWINQUIRE, 0, (LPARAM)(uintptr_t)&new_info) == 0);
    assert(new_info.dwSize == sizeof(NEWCPLINFOA));
    assert(new_info.hIcon != NULL);
    assert(strcmp(new_info.szName, "NV9X Graphics") == 0);
    assert(strstr(new_info.szInfo, "RTX 30/40") != NULL);

    for (i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        env.last_initial_tab = 999u;
        assert(CPlApplet(NULL, CPL_STARTWPARMS, 0,
                         (LPARAM)(uintptr_t)cases[i].parm) == 1);
        assert(env.last_initial_tab == cases[i].expected_tab);
        assert(env.last_offline_banner == 0u);
        assert(env.last_page_count == NV9X_CPL_PAGE_COUNT);
    }

    assert(CPlApplet(NULL, CPL_DBLCLK, 0, 0) == 0);
    assert(env.last_initial_tab == 0u);
    assert(env.sheet_open_count == (uint32_t)(sizeof(cases) / sizeof(cases[0])) + 1u);
    for (i = 0u; i < NV9X_CPL_PAGE_COUNT; ++i) {
        assert(strcmp(env.last_titles[i], k_expected_tabs[i]) == 0);
    }

    assert(CPlApplet(NULL, CPL_STOP, 0, 0) == 0);
    assert(CPlApplet(NULL, CPL_EXIT, 0, 0) == 0);
    assert(DllCanUnloadNow() == NV9X_S_OK);

    /* Offline / Standard VGA mode: CPlApplet sets offline_banner == 1. */
    env.vxd_present = 0;
    assert(CPlApplet(NULL, CPL_INIT, 0, 0) == 1);
    assert(CPlApplet(NULL, CPL_DBLCLK, 0, 0) == 0);
    assert(env.last_offline_banner == 1u);
    assert(env.last_page_count == NV9X_CPL_PAGE_COUNT);
    assert(CPlApplet(NULL, CPL_STOP, 0, 0) == 0);
    assert(CPlApplet(NULL, CPL_EXIT, 0, 0) == 0);

    nv9x_cpl_set_ops(NULL, NULL);
    teardown_mock_dev(&dev, hw, fw);
    printf("[PASS] test_cpl_applet_inquire_and_startwparms_tab_select\n");
}

/* -------------------------------------------------------------------------
 * Test 2 (Review Focus #5): Dual IShellPropSheetExt::AddPages dedup + VGA
 * ------------------------------------------------------------------------- */
static void test_cpl_dual_shellex_deduplicates_six_pages(void)
{
    nv9x_device_t dev;
    nv9x_mock_hw_t *hw = NULL;
    uint8_t *fw = NULL;
    mock_cpl_env_t env;
    void *cf_raw = NULL;
    void *ext1_raw = NULL;
    void *ext2_raw = NULL;
    void *init_raw = NULL;
    nv9x_com_class_factory_t *cf;
    nv9x_com_prop_sheet_ext_t *ext1;
    nv9x_com_prop_sheet_ext_t *ext2;
    nv9x_com_shell_ext_init_t *sinit;
    nv9x_cpl_sheet_t sheet;
    added_page_list_t list;
    added_page_list_t list_vga;
    static const NV9X_GUID bad_guid = { 0x11111111u, 0x2222u, 0x3333u, { 1, 2, 3, 4, 5, 6, 7, 8 } };
    uint32_t i;

    memset(&env, 0, sizeof(env));
    setup_mock_dev(&dev, &hw, &fw, 0x2206u, &env);
    nv9x_cpl_set_ops(&g_mock_ops, &env);
    nv9x_cpl_reset_sheet_dedup();

    /* Negative COM checks */
    assert(DllGetClassObject(&bad_guid, &NV9X_IID_IClassFactory, &cf_raw) == NV9X_CLASS_E_CLASSNOTAVAILABLE);
    assert(DllGetClassObject(&NV9X_CLSID_CPL, &bad_guid, &cf_raw) == NV9X_E_NOINTERFACE);

    /* Acquire IClassFactory & verify live refcount blocks unload. */
    assert(DllGetClassObject(&NV9X_CLSID_CPL, &NV9X_IID_IClassFactory, &cf_raw) == NV9X_S_OK);
    assert(cf_raw != NULL);
    assert(DllCanUnloadNow() == NV9X_S_FALSE);
    cf = (nv9x_com_class_factory_t *)cf_raw;

    assert(cf->lpVtbl->CreateInstance(cf, NULL, &NV9X_IID_IShellPropSheetExt, &ext1_raw) == NV9X_S_OK);
    assert(cf->lpVtbl->CreateInstance(cf, NULL, &NV9X_IID_IShellPropSheetExt, &ext2_raw) == NV9X_S_OK);
    ext1 = (nv9x_com_prop_sheet_ext_t *)ext1_raw;
    ext2 = (nv9x_com_prop_sheet_ext_t *)ext2_raw;

    /* QI to IShellExtInit and verify Initialize + ReplacePage contract. */
    assert(ext1->lpVtbl->QueryInterface(ext1, &NV9X_IID_IShellExtInit, &init_raw) == NV9X_S_OK);
    sinit = (nv9x_com_shell_ext_init_t *)init_raw;
    assert(sinit->lpVtbl->Initialize(sinit, NULL, NULL, NULL) == NV9X_S_OK);
    assert(ext1->lpVtbl->ReplacePage(ext1, 0u, collect_added_page, 0) == NV9X_E_NOTIMPL);
    sinit->lpVtbl->Release(sinit);

    /* Simulate desk.cpl calling AddPages TWICE with the same sheet context:
     * (1) Same instance twice, AND (2) second instance (dual reg key) same lParam. */
    memset(&list, 0, sizeof(list));
    assert(ext1->lpVtbl->AddPages(ext1, collect_added_page, (long)(uintptr_t)&list) == NV9X_S_OK);
    assert(list.count == NV9X_CPL_PAGE_COUNT);
    assert(ext1->lpVtbl->AddPages(ext1, collect_added_page, (long)(uintptr_t)&list) == NV9X_S_OK);
    assert(list.count == NV9X_CPL_PAGE_COUNT);
    assert(ext2->lpVtbl->AddPages(ext2, collect_added_page, (long)(uintptr_t)&list) == NV9X_S_OK);
    assert(list.count == NV9X_CPL_PAGE_COUNT);

    for (i = 0u; i < NV9X_CPL_PAGE_COUNT; ++i) {
        assert(strcmp(list.titles[i], k_expected_tabs[i]) == 0);
    }

    /* Absent \\.\NV9X.VXD (Standard VGA mode): 0 pages added inside desk.cpl. */
    nv9x_cpl_reset_sheet_dedup();
    env.vxd_present = 0;
    memset(&list_vga, 0, sizeof(list_vga));
    assert(ext1->lpVtbl->AddPages(ext1, collect_added_page, (long)(uintptr_t)&list_vga) == NV9X_S_OK);
    assert(list_vga.count == 0u);

    /* Also verify pure-C builder respects max_pages bound directly. */
    nv9x_cpl_sheet_init(&sheet, &g_mock_ops, &env);
    assert(nv9x_cpl_build_pages(&sheet, 0u) == 0);
    assert(nv9x_cpl_build_pages(&sheet, 3u) == 3);
    assert(nv9x_cpl_build_pages(&sheet, NV9X_CPL_PAGE_COUNT) == (int)NV9X_CPL_PAGE_COUNT);
    for (i = 0u; i < NV9X_CPL_PAGE_COUNT; ++i) {
        assert(strcmp(sheet.pages[i].title, k_expected_tabs[i]) == 0);
    }

    /* Clean COM refcount release -> DllCanUnloadNow() returns S_OK. */
    ext2->lpVtbl->Release(ext2);
    ext1->lpVtbl->Release(ext1);
    cf->lpVtbl->Release(cf);
    assert(DllCanUnloadNow() == NV9X_S_OK);

    /* Resetting dedup allows a fresh desk.cpl opening to add 6 pages again. */
    env.vxd_present = 1;
    nv9x_cpl_reset_sheet_dedup();
    assert(DllGetClassObject(&NV9X_CLSID_CPL, &NV9X_IID_IClassFactory, &cf_raw) == NV9X_S_OK);
    cf = (nv9x_com_class_factory_t *)cf_raw;
    assert(cf->lpVtbl->CreateInstance(cf, NULL, &NV9X_IID_IShellPropSheetExt, &ext1_raw) == NV9X_S_OK);
    ext1 = (nv9x_com_prop_sheet_ext_t *)ext1_raw;
    memset(&list, 0, sizeof(list));
    assert(ext1->lpVtbl->AddPages(ext1, collect_added_page, (long)(uintptr_t)&list) == NV9X_S_OK);
    assert(list.count == NV9X_CPL_PAGE_COUNT);
    ext1->lpVtbl->Release(ext1);
    cf->lpVtbl->Release(cf);
    assert(DllCanUnloadNow() == NV9X_S_OK);

    nv9x_cpl_set_ops(NULL, NULL);
    teardown_mock_dev(&dev, hw, fw);
    printf("[PASS] test_cpl_dual_shellex_deduplicates_six_pages\n");
}

/* -------------------------------------------------------------------------
 * Test 3: 6-tab round-trip, Restore Defaults, SGLHW.INI, and live Apply
 * ------------------------------------------------------------------------- */
static void test_cpl_six_tab_roundtrip_defaults_sglhw_and_apply(void)
{
    nv9x_device_t dev;
    nv9x_mock_hw_t *hw = NULL;
    uint8_t *fw = NULL;
    mock_cpl_env_t env;
    nv9x_cpl_sheet_t s1;
    nv9x_cpl_sheet_t s2;
    uint32_t gen_before;
    uint32_t val = 0u;
    nv9x_gamma_lut_t id_lut;
    char boot_buf[128];
    size_t boot_len = 0u;
    size_t i;

    memset(&env, 0, sizeof(env));
    setup_mock_dev(&dev, &hw, &fw, 0x2206u, &env);
    gen_before = dev.config_gen;

    /* Identity gamma curve at defaults (1000, 1000, 1000). */
    nv9x_cpl_compute_gamma_lut(1000u, 1000u, 1000u, &id_lut);
    assert(id_lut.red[0] == 0u && id_lut.red[255] == 65535u);
    assert(id_lut.green[128] == 128u * 257u);
    assert(id_lut.blue[64] == 64u * 257u);

    nv9x_cpl_sheet_init(&s1, &g_mock_ops, &env);
    assert(nv9x_cpl_probe_device(&s1) == 1);
    assert(s1.caps_valid == 1u);
    assert(s1.caps.pci_device == 0x2206u);
    assert(s1.offline_banner == 0u);

    /* Modify every control across all 6 tabs. */
    /* [Display] */
    s1.cfg.scale_all_modes = 1u;
    s1.cfg.brightness_milli = 1150u;
    s1.cfg.contrast_milli = 1100u;
    s1.cfg.gamma_milli = 1600u;
    s1.cfg.warm_dos_unload = 0u;
    s1.cfg.serial_log = 1u;
    s1.cfg.bringup_stage = 5u;
    s1.cfg.enable_tray_icon = 1u;
    s1.cfg.dib_engine = 0u;

    /* [Direct3D] */
    s1.cfg.d3d_vsync_mode = NV9X_VSYNC_OFF;
    s1.cfg.max_pending_frames = 3u;
    s1.cfg.enable_hw_tnl = 0u;
    s1.cfg.reported_vram_mb = 512u;
    s1.cfg.d3d_anisotropy = 16u;
    s1.cfg.d3d_trilinear = 0u;
    s1.cfg.d3d_lod_bias_quarter_steps = -8;
    s1.cfg.d3d_enable_dxt = 0u;
    s1.cfg.d3d_enable_wbuffer = 0u;
    s1.cfg.d3d_alt_texel_center = 1u;

    /* [OpenGL] */
    s1.cfg.gl_vsync_mode = NV9X_VSYNC_ON;
    s1.cfg.gl_anisotropy = 8u;
    s1.cfg.gl_texture_bit_depth = 32u;
    s1.cfg.gl_depth_precision = 2u;
    s1.cfg.gl_enable_s3tc = 0u;
    s1.cfg.limit_extensions_4kb = 0u;
    s1.cfg.max_gl_version = NV9X_GL_VER_1_5;

    /* [Glide] */
    s1.cfg.glide_board_type = NV9X_GLIDE_BOARD_VOODOO1;
    s1.cfg.voodoo2_pixel_center_fix = 0u;
    s1.cfg.strip_snap_bias = 0u;
    s1.cfg.glide_internal_res = 2u;
    s1.cfg.glide_vsync_mode = NV9X_VSYNC_OFF;
    s1.cfg.glide_gamma_milli = 1750u;
    s1.cfg.glide_tex_filter = 1u;
    s1.cfg.glide_enable_dither = 0u;
    s1.cfg.glide_lfb_mode = 1u;

    /* [PowerVR] */
    s1.cfg.full_rgb_gouraud = 1u;
    s1.cfg.pvr_hw_profile = 1u;
    s1.cfg.pvr_region_size = 64u;
    s1.cfg.pvr_region_y_size = 32u;
    s1.cfg.pvr_alpha_sort = 1u;
    s1.cfg.pvr_enable_shadow_volumes = 0u;
    s1.cfg.pvr_tex_filter = 2u;
    s1.cfg.pvr_res_scale = 2u;
    s1.cfg.pvr_enable_fog = 0u;
    s1.cfg.pvr_enable_dither = 0u;
    s1.cfg.pvr_enable_capture_hotkey = 1u;

    /* [DOS] */
    s1.cfg.dos_scaling = NV9X_DOS_SCALE_INTEGER;
    s1.cfg.dos_filter = 1u;
    s1.cfg.vga_retrace_mode = 1u;
    s1.cfg.vbe_vram_mb = 16u;
    s1.cfg.enable_vbe_lfb = 0u;
    s1.cfg.enable_vbe_af = 0u;
    s1.cfg.dos_text_font = 1u;

    /* Apply: persists HKLM\Software\NV9X\*, writes SGLHW.INI, dispatches
     * NV9X_IOCTL_SET_GAMMA_LUT + NV9X_IOCTL_RELOAD_CONFIG. */
    assert(nv9x_cpl_apply(&s1) == 0);
    assert(env.sglhw_write_count == 1u);
    assert(strstr(env.sglhw_ini, "SW_XRegionSize=64") != NULL);
    assert(strstr(env.sglhw_ini, "SW_YRegionSize=32") != NULL);
    assert(env.gamma_ioctl_count == 1u);
    assert(env.reload_ioctl_count == 1u);
    assert(dev.config_gen == gen_before + 1u);
    assert(s1.last_config_gen == dev.config_gen);

    /* Gamma curve with gamma=1.6, brightness=1.15, contrast=1.1 must brighten midtone & be monotonic. */
    assert(env.last_gamma.red[128] > id_lut.red[128]);
    for (i = 1u; i < NV9X_GAMMA_ENTRIES; ++i) {
        assert(env.last_gamma.red[i] >= env.last_gamma.red[i - 1u]);
        assert(env.last_gamma.green[i] == env.last_gamma.red[i]);
        assert(env.last_gamma.blue[i] == env.last_gamma.red[i]);
    }

    /* Check mock registry holds expected values directly (including signed int32 LodBias). */
    assert(mock_reg_read(&env, "Direct3D", "LodBiasQuarterSteps", &val) == 0);
    assert((int32_t)val == -8);
    assert(mock_reg_read(&env, "PowerVR", "SW_XRegionSize", &val) == 0 && val == 64u);
    assert(mock_reg_read(&env, "PowerVR", "SW_YRegionSize", &val) == 0 && val == 32u);

    /* Reload into a brand-new sheet and assert exact struct-level round-trip. */
    nv9x_cpl_sheet_init(&s2, &g_mock_ops, &env);
    assert(nv9x_cpl_load_config(&s2) == 0);
    assert(memcmp(&s1.cfg, &s2.cfg, sizeof(nv9x_config_t)) == 0);

    /* VxD also reloaded the updated configuration! */
    assert(dev.cfg.pvr_region_size == 64u);
    assert(dev.cfg.pvr_region_y_size == 32u);
    assert(dev.cfg.d3d_lod_bias_quarter_steps == -8);
    assert(dev.cfg.glide_board_type == NV9X_GLIDE_BOARD_VOODOO1);

    /* Per-tab Restore Defaults restores ONLY the requested tab. */
    nv9x_cpl_restore_tab_defaults(&s2, NV9X_CPL_PAGE_POWERVR);
    assert(s2.cfg.pvr_region_size == 32u);
    assert(s2.cfg.pvr_region_y_size == 32u);
    assert(s2.cfg.full_rgb_gouraud == 0u);
    assert(s2.cfg.pvr_hw_profile == 0u);
    assert(s2.cfg.pvr_enable_shadow_volumes == 1u);
    /* Other tabs remain untouched. */
    assert(s2.cfg.enable_hw_tnl == 0u);
    assert(s2.cfg.glide_board_type == NV9X_GLIDE_BOARD_VOODOO1);
    assert(s2.cfg.dos_scaling == NV9X_DOS_SCALE_INTEGER);

    /* Re-apply writes 32x32 back to SGLHW.INI and bumps config_gen again. */
    assert(nv9x_cpl_apply(&s2) == 0);
    assert(env.sglhw_write_count == 2u);
    assert(strstr(env.sglhw_ini, "SW_XRegionSize=32") != NULL);
    assert(strstr(env.sglhw_ini, "SW_YRegionSize=32") != NULL);
    assert(dev.config_gen == gen_before + 2u);

    /* Verify Restore Defaults works across all remaining 5 tabs. */
    nv9x_cpl_restore_tab_defaults(&s2, NV9X_CPL_PAGE_NV9X);
    nv9x_cpl_restore_tab_defaults(&s2, NV9X_CPL_PAGE_DIRECT3D);
    nv9x_cpl_restore_tab_defaults(&s2, NV9X_CPL_PAGE_OPENGL);
    nv9x_cpl_restore_tab_defaults(&s2, NV9X_CPL_PAGE_3DFX);
    nv9x_cpl_restore_tab_defaults(&s2, NV9X_CPL_PAGE_DOS);
    {
        nv9x_config_t def;
        nv9x_config_init_defaults(&def);
        assert(memcmp(&s2.cfg, &def, sizeof(def)) == 0);
    }

    /* Boot log reader works. */
    assert(g_mock_ops.read_boot_log(&env, boot_buf, sizeof(boot_buf), &boot_len) == 0);
    assert(strstr(boot_buf, "BringupStage=7") != NULL);

    /* Offline Apply still persists registry & SGLHW.INI without failing. */
    env.vxd_present = 0;
    s2.cfg.pvr_region_size = 64u;
    s2.cfg.pvr_region_y_size = 32u;
    assert(nv9x_cpl_apply(&s2) == 0);
    assert(s2.offline_banner == 1u);
    assert(strstr(env.sglhw_ini, "SW_XRegionSize=64") != NULL);
    assert(env.reload_ioctl_count == 2u);

    teardown_mock_dev(&dev, hw, fw);
    printf("[PASS] test_cpl_six_tab_roundtrip_defaults_sglhw_and_apply\n");
}

int main(void)
{
    test_cpl_applet_inquire_and_startwparms_tab_select();
    test_cpl_dual_shellex_deduplicates_six_pages();
    test_cpl_six_tab_roundtrip_defaults_sglhw_and_apply();
    printf("PASS: test_m4_cpl\n");
    return 0;
}
