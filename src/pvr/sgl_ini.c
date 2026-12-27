/* SPDX-License-Identifier: MIT */
/*
 * PowerVR Series 1 SGLHW.INI parser and default formatter.
 *
 * Reuses nv9x_config_format_sglhw_ini() for default generation.
 * Ensures SW_XRegionSize and SW_YRegionSize always return 32 (never 0) when
 * sglhw.ini is missing, empty, or contains 0, preventing POD 2.0 (podpvrx.exe)
 * divide-by-zero crashes.
 */

#include "pvr_internal.h"

#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#endif

static char ini_ascii_lower(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static int ini_str_eq_ci(const char *a, const char *b)
{
    if (a == NULL || b == NULL) {
        return 0;
    }
    while (*a != '\0' && *b != '\0') {
        if (ini_ascii_lower(*a) != ini_ascii_lower(*b)) {
            return 0;
        }
        ++a;
        ++b;
    }
    return (*a == '\0' && *b == '\0') ? 1 : 0;
}

static int ini_is_region_key(const char *section, const char *entry)
{
    if (!ini_str_eq_ci(section, "Default") &&
        !ini_str_eq_ci(section, "PowerVR")) {
        return 0;
    }
    return (ini_str_eq_ci(entry, "SW_XRegionSize") ||
            ini_str_eq_ci(entry, "SW_YRegionSize")) ? 1 : 0;
}

static void ini_copy_trunc(char *dst, int dst_size, const char *src)
{
    size_t n;
    size_t max_copy;

    if (dst == NULL || dst_size <= 0) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    max_copy = (size_t)dst_size - 1u;
    n = strlen(src);
    if (n > max_copy) {
        n = max_copy;
    }
    if (n > 0u) {
        memcpy(dst, src, n);
    }
    dst[n] = '\0';
}

static char *ini_trim(char *s)
{
    size_t len;

    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
        ++s;
    }
    len = strlen(s);
    while (len > 0u &&
           (s[len - 1u] == ' ' || s[len - 1u] == '\t' ||
            s[len - 1u] == '\r' || s[len - 1u] == '\n')) {
        s[--len] = '\0';
    }
    return s;
}

static int ini_parse_file(const char *path, const char *section,
                          const char *entry, char *out_val, size_t out_cap)
{
    FILE *fp;
    char line[512];
    char cur_sec[128];
    int in_target = 0;

    if (path == NULL || path[0] == '\0' || section == NULL || entry == NULL ||
        out_val == NULL || out_cap == 0u) {
        return 0;
    }

    fp = fopen(path, "rb");
    if (fp == NULL) {
        return 0;
    }

    cur_sec[0] = '\0';
    while (fgets(line, (int)sizeof(line), fp) != NULL) {
        char *p = ini_trim(line);
        char *eq;
        char *key;
        char *val;

        if (*p == '\0' || *p == ';' || *p == '#') {
            continue;
        }
        if (*p == '[') {
            char *close = strchr(p + 1, ']');
            if (close != NULL) {
                size_t slen = (size_t)(close - (p + 1));
                char *trimmed;
                if (slen >= sizeof(cur_sec)) {
                    slen = sizeof(cur_sec) - 1u;
                }
                memcpy(cur_sec, p + 1, slen);
                cur_sec[slen] = '\0';
                trimmed = ini_trim(cur_sec);
                in_target = ini_str_eq_ci(trimmed, section);
            }
            continue;
        }
        if (!in_target) {
            continue;
        }
        eq = strchr(p, '=');
        if (eq == NULL) {
            continue;
        }
        *eq = '\0';
        key = ini_trim(p);
        val = ini_trim(eq + 1);
        if (ini_str_eq_ci(key, entry)) {
            ini_copy_trunc(out_val, (int)out_cap, val);
            fclose(fp);
            return 1;
        }
    }

    fclose(fp);
    return 0;
}

static int ini_lookup_raw(const nv9x_pvr_ctx_t *ctx, const char *section,
                          const char *entry, char *out_val, size_t out_cap)
{
    if (ctx != NULL && ctx->has_ini_path != 0u) {
        /* Explicit path override: inspect only this file for determinism. */
        return ini_parse_file(ctx->ini_path, section, entry, out_val, out_cap);
    }

#if defined(_WIN32)
    {
        char mod_path[MAX_PATH + 32];
        DWORD n = GetModuleFileNameA(NULL, mod_path, MAX_PATH);
        if (n > 0u && n < MAX_PATH) {
            char *slash = strrchr(mod_path, '\\');
            if (slash == NULL) {
                slash = strrchr(mod_path, '/');
            }
            if (slash != NULL &&
                (size_t)(slash + 1 - mod_path) + 10u < sizeof(mod_path)) {
                strcpy(slash + 1, "sglhw.ini");
                if (ini_parse_file(mod_path, section, entry, out_val, out_cap)) {
                    return 1;
                }
            }
        }
        n = GetWindowsDirectoryA(mod_path, MAX_PATH);
        if (n > 0u && n < MAX_PATH - 12u) {
            if (mod_path[n - 1u] != '\\') {
                mod_path[n++] = '\\';
            }
            strcpy(mod_path + n, "sglhw.ini");
            if (ini_parse_file(mod_path, section, entry, out_val, out_cap)) {
                return 1;
            }
        }
    }
#endif

    if (ini_parse_file("SGLHW.INI", section, entry, out_val, out_cap)) {
        return 1;
    }
    if (ini_parse_file("sglhw.ini", section, entry, out_val, out_cap)) {
        return 1;
    }
    return 0;
}

static sgl_int32 ini_default_region_size(const nv9x_pvr_ctx_t *ctx,
                                         const char *entry)
{
    uint32_t sz = 32u;

    if (ctx != NULL) {
        if (ini_str_eq_ci(entry, "SW_XRegionSize") &&
            ctx->cfg.pvr_region_size != 0u) {
            sz = ctx->cfg.pvr_region_size;
        } else if (ini_str_eq_ci(entry, "SW_YRegionSize") &&
                   ctx->cfg.pvr_region_y_size != 0u) {
            sz = ctx->cfg.pvr_region_y_size;
        }
    }
    return (sz == 0u) ? 32 : (sgl_int32)sz;
}

size_t nv9x_pvr_ini_format_default(const nv9x_config_t *cfg,
                                   char *buf, size_t cap)
{
    return nv9x_config_format_sglhw_ini(cfg, buf, cap);
}

sgl_bool nv9x_pvr_ini_get_string(const nv9x_pvr_ctx_t *ctx,
                                 char *return_data, int return_size,
                                 const char *default_val,
                                 const char *section, const char *entry)
{
    char raw[256];

    if (return_data == NULL || return_size <= 0 ||
        section == NULL || entry == NULL) {
        return FALSE;
    }

    if (ini_lookup_raw(ctx, section, entry, raw, sizeof(raw))) {
        if (ini_is_region_key(section, entry) &&
            (raw[0] == '\0' || strcmp(raw, "0") == 0)) {
            ini_copy_trunc(return_data, return_size, "32");
        } else {
            ini_copy_trunc(return_data, return_size, raw);
        }
        return TRUE;
    }

    if (ini_is_region_key(section, entry)) {
        if (default_val != NULL && default_val[0] != '\0' &&
            strcmp(default_val, "0") != 0) {
            ini_copy_trunc(return_data, return_size, default_val);
        } else {
            ini_copy_trunc(return_data, return_size, "32");
        }
        return TRUE;
    }

    ini_copy_trunc(return_data, return_size,
                   (default_val != NULL) ? default_val : "");
    return TRUE;
}

sgl_bool nv9x_pvr_ini_get_int(const nv9x_pvr_ctx_t *ctx,
                              sgl_int32 *return_data,
                              sgl_int32 default_val,
                              const char *section, const char *entry)
{
    char raw[128];

    if (return_data == NULL || section == NULL || entry == NULL) {
        return FALSE;
    }

    if (ini_lookup_raw(ctx, section, entry, raw, sizeof(raw)) &&
        raw[0] != '\0') {
        char *endp = NULL;
        long parsed = strtol(raw, &endp, 0);
        if (endp != raw) {
            sgl_int32 val;
            if (parsed > (long)INT32_MAX) {
                val = (sgl_int32)INT32_MAX;
            } else if (parsed < (long)INT32_MIN) {
                val = (sgl_int32)INT32_MIN;
            } else {
                val = (sgl_int32)parsed;
            }
            if (ini_is_region_key(section, entry) && val <= 0) {
                val = 32;
            }
            *return_data = val;
            return TRUE;
        }
    }

    if (ini_is_region_key(section, entry)) {
        *return_data = (default_val > 0)
            ? default_val
            : ini_default_region_size(ctx, entry);
        return TRUE;
    }

    *return_data = default_val;
    return TRUE;
}
