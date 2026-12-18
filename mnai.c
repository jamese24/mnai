/* SPDX-License-Identifier: Apache-2.0 */
#ifdef _WIN32
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS 1
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#else
#ifdef __linux__
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#endif
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE 1
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#endif
#include "mnai.h"
#include <errno.h>
#include <float.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <wchar.h>
#include <windows.h>
static bool mnai_u8_to_w(const char *s, wchar_t *w, size_t cap) { if (!s || !w || cap == 0U) { return false; } int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, (int)cap); return n > 0 && (size_t)n <= cap; }
static bool mnai_w_to_u8(const wchar_t *w, char *s, size_t cap) { if (!w || !s || cap == 0U) { return false; } int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w, -1, s, (int)cap, NULL, NULL); return n > 0 && (size_t)n <= cap; }
static bool mnai_pal_is_symlink(const char *p) { wchar_t wp[1024]; if (!mnai_u8_to_w(p, wp, 1024U)) { return false; } DWORD a = GetFileAttributesW(wp); return (a != INVALID_FILE_ATTRIBUTES) && ((a & FILE_ATTRIBUTE_REPARSE_POINT) != 0); }
static bool mnai_pal_is_dir(const char *p) { wchar_t wp[1024]; if (!mnai_u8_to_w(p, wp, 1024U)) { return false; } DWORD a = GetFileAttributesW(wp); return (a != INVALID_FILE_ATTRIBUTES) && ((a & FILE_ATTRIBUTE_REPARSE_POINT) == 0) && ((a & FILE_ATTRIBUTE_DIRECTORY) != 0); }
static bool mnai_pal_is_reg(const char *p) { wchar_t wp[1024]; if (!mnai_u8_to_w(p, wp, 1024U)) { return false; } DWORD a = GetFileAttributesW(wp); return (a != INVALID_FILE_ATTRIBUTES) && ((a & FILE_ATTRIBUTE_REPARSE_POINT) == 0) && ((a & FILE_ATTRIBUTE_DIRECTORY) == 0); }
static int mnai_pal_mkdir_0700(const char *p) { wchar_t wp[1024]; if (!mnai_u8_to_w(p, wp, 1024U)) { return -1; } return _wmkdir(wp); }
static bool mnai_pal_chdir(const char *p) { wchar_t wp[1024]; if (p == NULL || p[0] == '\0' || !mnai_u8_to_w(p, wp, 1024U)) { return false; } return _wchdir(wp) == 0; }
static void mnai_set_binary_stdio(bool in_bin, bool out_bin) { if (in_bin) { (void)_setmode(_fileno(stdin), _O_BINARY); } if (out_bin) { (void)_setmode(_fileno(stdout), _O_BINARY); (void)_setmode(_fileno(stderr), _O_BINARY); } }
static char *mnai_win_w2u8_dup(const wchar_t *w, size_t wn) {
    if (wn == 0U) { char *z = (char *)malloc(1U); if (z != NULL) { z[0] = '\0'; } return z; }
    if (wn > 65536U) { return NULL; }
    int need = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w, (int)wn, NULL, 0, NULL, NULL);
    if (need <= 0) {
        char *bad = (char *)malloc(2U);
        if (bad != NULL) { bad[0] = (char)-1; bad[1] = '\0'; }
        return bad;
    }
    char *s = (char *)malloc((size_t)need + 1U);
    if (s == NULL) { return NULL; }
    int got = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w, (int)wn, s, need, NULL, NULL);
    if (got != need) { free(s); return NULL; }
    s[need] = '\0';
    return s;
}
static bool mnai_win_utf8_argv(int *io_argc, char ***io_argv) {
    const wchar_t *p = GetCommandLineW();
    if (p == NULL) { return false; }
    size_t cap = 16U, argc = 0U, wcap = 256U;
    char **argv = (char **)malloc(cap * sizeof(char *));
    wchar_t *wb = (wchar_t *)malloc(wcap * sizeof(wchar_t));
    if (argv == NULL || wb == NULL) { free(argv); free(wb); return false; }
    while (*p == L' ' || *p == L'\t') { ++p; }
    bool first = true;
    while (*p != L'\0') {
        size_t wn = 0U;
        bool inq = false;
        while (*p != L'\0') {
            if (!inq && (*p == L' ' || *p == L'\t')) { break; }
            if (first) {
                if (*p == L'"') { inq = !inq; ++p; continue; }
                if (wn + 2U >= wcap) { wcap *= 2U; wchar_t *nw = (wchar_t *)realloc(wb, wcap * sizeof(wchar_t)); if (nw == NULL) { goto fail; } wb = nw; }
                wb[wn++] = *p++;
            } else if (*p == L'\\') {
                size_t bs = 0U;
                while (*p == L'\\') { ++bs; ++p; }
                size_t emit = (*p == L'"') ? (bs / 2U) : bs;
                if (wn + emit + 2U >= wcap) {
                    while (wn + emit + 2U >= wcap) { wcap *= 2U; }
                    wchar_t *nw = (wchar_t *)realloc(wb, wcap * sizeof(wchar_t));
                    if (nw == NULL) { goto fail; }
                    wb = nw;
                }
                for (size_t k = 0U; k < emit; ++k) { wb[wn++] = L'\\'; }
                if (*p == L'"') {
                    if ((bs & 1U) != 0U) { wb[wn++] = L'"'; ++p; }
                    else if (inq && p[1] == L'"') { wb[wn++] = L'"'; p += 2; }
                    else { inq = !inq; ++p; }
                }
            } else if (*p == L'"') {
                if (inq && p[1] == L'"') {
                    if (wn + 2U >= wcap) { wcap *= 2U; wchar_t *nw = (wchar_t *)realloc(wb, wcap * sizeof(wchar_t)); if (nw == NULL) { goto fail; } wb = nw; }
                    wb[wn++] = L'"'; p += 2;
                } else { inq = !inq; ++p; }
            } else {
                if (wn + 2U >= wcap) { wcap *= 2U; wchar_t *nw = (wchar_t *)realloc(wb, wcap * sizeof(wchar_t)); if (nw == NULL) { goto fail; } wb = nw; }
                wb[wn++] = *p++;
            }
        }
        if (argc + 2U >= cap) { cap *= 2U; char **na = (char **)realloc(argv, cap * sizeof(char *)); if (na == NULL) { goto fail; } argv = na; }
        char *u8 = mnai_win_w2u8_dup(wb, wn);
        if (u8 == NULL) { goto fail; }
        argv[argc++] = u8;
        first = false;
        while (*p == L' ' || *p == L'\t') { ++p; }
    }
    argv[argc] = NULL;
    free(wb);
    *io_argc = (int)argc;
    *io_argv = argv;
    return true;
fail:
    for (size_t i = 0U; i < argc; ++i) { free(argv[i]); }
    free(argv); free(wb);
    return false;
}
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#include <unistd.h>
#ifndef O_NOFOLLOW
#error "POSIX O_NOFOLLOW is required"
#endif
static bool mnai_pal_is_symlink(const char *p) { struct stat st; return (lstat(p, &st) == 0) && (S_ISLNK(st.st_mode) != 0); }
static bool mnai_pal_is_dir(const char *p) { struct stat st; return (lstat(p, &st) == 0) && !S_ISLNK(st.st_mode) && S_ISDIR(st.st_mode); }
static bool mnai_pal_is_reg(const char *p) { struct stat st; return (lstat(p, &st) == 0) && !S_ISLNK(st.st_mode) && S_ISREG(st.st_mode); }
static int mnai_pal_mkdir_0700(const char *p) { return mkdir(p, 0700); }
static bool mnai_pal_chdir(const char *p) { if (p == NULL || p[0] == '\0') { return false; } return chdir(p) == 0; }
static void mnai_set_binary_stdio(bool in_bin, bool out_bin) { (void)in_bin; (void)out_bin; }
#endif

static uint32_t g_h0[8], g_k[64];
static int g_sha_init = 0;
static void mnai_u160_mul(uint32_t out[5], const uint32_t a[5], const uint32_t b[5]) {
    uint64_t acc[5] = {0, 0, 0, 0, 0};
    for (int i = 0; i < 5; ++i) {
        uint64_t c = 0;
        for (int j = 0; i + j < 5; ++j) { uint64_t v = acc[i + j] + (uint64_t)a[i] * (uint64_t)b[j] + c; acc[i + j] = v & 0xFFFFFFFFULL; c = v >> 32; }
    }
    for (int k = 0; k < 5; ++k) { out[k] = (uint32_t)acc[k]; }
}
static int mnai_u160_le(const uint32_t a[5], const uint32_t b[5]) {
    for (int k = 4; k >= 0; --k) { if (a[k] != b[k]) { return a[k] < b[k] ? 1 : 0; } }
    return 1;
}
static uint32_t mnai_prime_root_frac32(uint32_t p, int cube) {
    uint32_t tgt[5] = {0, 0, cube ? 0U : p, cube ? p : 0U, 0};
    uint64_t lo = 1ULL << 32, hi = 1ULL << 36;
    while (lo + 1ULL < hi) {
        uint64_t mid = lo + ((hi - lo) >> 1);
        uint32_t x[5] = {(uint32_t)(mid & 0xFFFFFFFFULL), (uint32_t)(mid >> 32), 0, 0, 0}, sq[5], pw[5];
        mnai_u160_mul(sq, x, x);
        if (cube) { mnai_u160_mul(pw, sq, x); } else { memcpy(pw, sq, sizeof(pw)); }
        if (mnai_u160_le(pw, tgt)) { lo = mid; } else { hi = mid; }
    }
    return (uint32_t)(lo & 0xFFFFFFFFULL);
}
static void mnai_sha_setup(void) {
    if (g_sha_init) { return; }
    for (uint32_t c = 2U, n = 0U; n < 64U; ++c) {
        int ok = 1;
        for (uint32_t d = 2U; d * d <= c; ++d) { if ((c % d) == 0U) { ok = 0; break; } }
        if (ok) {
            if (n < 8U) { g_h0[n] = mnai_prime_root_frac32(c, 0); }
            g_k[n++] = mnai_prime_root_frac32(c, 1);
        }
    }
    g_sha_init = 1;
}
static uint32_t mnai_rotr(uint32_t x, unsigned int r) { return (x >> r) | (x << (32U - r)); }
static void mnai_sha_blk(uint32_t h[8], const uint8_t b[64]) {
    uint32_t w[64], a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 16; ++i) { w[i] = ((uint32_t)b[i * 4] << 24) | ((uint32_t)b[i * 4 + 1] << 16) | ((uint32_t)b[i * 4 + 2] << 8) | (uint32_t)b[i * 4 + 3]; }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = mnai_rotr(w[i - 15], 7U) ^ mnai_rotr(w[i - 15], 18U) ^ (w[i - 15] >> 3);
        uint32_t s1 = mnai_rotr(w[i - 2], 17U) ^ mnai_rotr(w[i - 2], 19U) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    for (int i = 0; i < 64; ++i) {
        uint32_t t1 = hh + (mnai_rotr(e, 6U) ^ mnai_rotr(e, 11U) ^ mnai_rotr(e, 25U)) + ((e & f) ^ ((~e) & g)) + g_k[i] + w[i];
        uint32_t t2 = (mnai_rotr(a, 2U) ^ mnai_rotr(a, 13U) ^ mnai_rotr(a, 22U)) + ((a & bb) ^ (a & c) ^ (bb & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = bb; bb = a; a = t1 + t2;
    }
    h[0] += a; h[1] += bb; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}
void mnai_sha256(const uint8_t *data, size_t len, uint8_t out32[32]) {
    mnai_sha_setup(); uint32_t h[8]; memcpy(h, g_h0, sizeof(h)); size_t off = 0U;
    while (off + 64U <= len) { mnai_sha_blk(h, data + off); off += 64U; }
    uint8_t tail[128] = {0}; size_t rem = len - off, tot = (rem < 56U) ? 64U : 128U; uint64_t bits = (uint64_t)len * 8ULL;
    if (rem > 0U && data != NULL) { memcpy(tail, data + off, rem); }
    tail[rem] = 0x80U;
    for (int i = 0; i < 8; ++i) { tail[tot - 1U - (size_t)i] = (uint8_t)((bits >> (i * 8)) & 0xFFU); }
    mnai_sha_blk(h, tail);
    if (tot == 128U) { mnai_sha_blk(h, tail + 64U); }
    for (int i = 0; i < 8; ++i) { out32[i * 4] = (uint8_t)(h[i] >> 24); out32[i * 4 + 1] = (uint8_t)(h[i] >> 16); out32[i * 4 + 2] = (uint8_t)(h[i] >> 8); out32[i * 4 + 3] = (uint8_t)h[i]; }
}
void mnai_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]) {
    static const char hx[] = "0123456789abcdef"; uint8_t d[32]; mnai_sha256(data, len, d);
    for (int i = 0; i < 32; ++i) { out_hex[i * 2] = hx[d[i] >> 4]; out_hex[i * 2 + 1] = hx[d[i] & 0x0FU]; }
    out_hex[64] = '\0';
}
typedef struct { uint32_t h[8]; uint8_t buf[64]; size_t blen; uint64_t total; } mnai_sha_ctx_t;
static void mnai_sha_init(mnai_sha_ctx_t *ctx) { mnai_sha_setup(); memcpy(ctx->h, g_h0, sizeof(ctx->h)); ctx->blen = 0U; ctx->total = 0ULL; }
static void mnai_sha_update(mnai_sha_ctx_t *ctx, const uint8_t *data, size_t len) {
    ctx->total += (uint64_t)len; size_t off = 0U;
    if (ctx->blen > 0U) { size_t take = 64U - ctx->blen; if (take > len) { take = len; } memcpy(ctx->buf + ctx->blen, data, take); ctx->blen += take; off += take; if (ctx->blen == 64U) { mnai_sha_blk(ctx->h, ctx->buf); ctx->blen = 0U; } }
    while (off + 64U <= len) { mnai_sha_blk(ctx->h, data + off); off += 64U; }
    if (off < len) { memcpy(ctx->buf, data + off, len - off); ctx->blen = len - off; }
}
static void mnai_sha_final_hex(mnai_sha_ctx_t *ctx, char out_hex[65]) {
    static const char hx[] = "0123456789abcdef"; uint8_t tail[128] = {0};
    size_t rem = ctx->blen, tot = (rem < 56U) ? 64U : 128U; uint64_t bits = ctx->total * 8ULL;
    if (rem > 0U) { memcpy(tail, ctx->buf, rem); }
    tail[rem] = 0x80U;
    for (int i = 0; i < 8; ++i) { tail[tot - 1U - (size_t)i] = (uint8_t)((bits >> (i * 8)) & 0xFFU); }
    mnai_sha_blk(ctx->h, tail); if (tot == 128U) { mnai_sha_blk(ctx->h, tail + 64U); }
    for (int i = 0; i < 8; ++i) { uint8_t b0 = (uint8_t)(ctx->h[i] >> 24), b1 = (uint8_t)(ctx->h[i] >> 16), b2 = (uint8_t)(ctx->h[i] >> 8), b3 = (uint8_t)ctx->h[i]; out_hex[i * 8 + 0] = hx[b0 >> 4]; out_hex[i * 8 + 1] = hx[b0 & 0x0FU]; out_hex[i * 8 + 2] = hx[b1 >> 4]; out_hex[i * 8 + 3] = hx[b1 & 0x0FU]; out_hex[i * 8 + 4] = hx[b2 >> 4]; out_hex[i * 8 + 5] = hx[b2 & 0x0FU]; out_hex[i * 8 + 6] = hx[b3 >> 4]; out_hex[i * 8 + 7] = hx[b3 & 0x0FU]; }
    out_hex[64] = '\0';
}

bool mnai_eval_tool_gate(bool a, bool b, bool c, bool d, bool e, bool f) { return a && b && c && d && e && f; }
bool mnai_is_allowed_mcp_tool(const char *s) {
    static const char *const allow[11] = {
        "workspace_read", "workspace_search", "workspace_list", "workspace_query",
        "workspace_diff", "workspace_guard_scan", "workspace_diagnostics",
        "workspace_sanitizer", "workspace_stage_edit", "workspace_checkpoint",
        "session_checkpoint"
    };
    if (s == NULL) { return false; }
    for (size_t i = 0U; i < 11U; ++i) { if (strcmp(s, allow[i]) == 0) { return true; } }
    return false;
}

static unsigned char mnai_lower_ch(unsigned char c) { return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + 32U) : c; }
static bool mnai_is_word_ch(char c) {
    unsigned char u = (unsigned char)c;
    return (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || u == '_';
}
static bool mnai_seg_eq_ci(const char *s, size_t n, const char *lit) {
    size_t ln = strlen(lit);
    if (n != ln) { return false; }
    for (size_t i = 0U; i < n; ++i) {
        if (mnai_lower_ch((unsigned char)s[i]) != mnai_lower_ch((unsigned char)lit[i])) { return false; }
    }
    return true;
}
static bool mnai_seg_ends_ci(const char *s, size_t n, const char *suf) {
    size_t sn = strlen(suf);
    if (n < sn) { return false; }
    return mnai_seg_eq_ci(s + n - sn, sn, suf);
}
static bool mnai_contains_ci(const char *h, size_t hn, const char *ndl, size_t nn) {
    if (nn == 0U) { return true; }
    if (h == NULL || hn < nn) { return false; }
    for (size_t i = 0U; i + nn <= hn; ++i) {
        bool ok = true;
        for (size_t j = 0U; j < nn; ++j) {
            if (mnai_lower_ch((unsigned char)h[i + j]) != mnai_lower_ch((unsigned char)ndl[j])) { ok = false; break; }
        }
        if (ok) { return true; }
    }
    return false;
}
static bool mnai_has_pair(const char *h, size_t hn, const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    if (h == NULL || hn < la + lb) { return false; }
    for (size_t i = 0U; i + la + lb <= hn; ++i) { if (memcmp(h + i, a, la) == 0 && memcmp(h + i + la, b, lb) == 0) { return true; } }
    return false;
}
static bool mnai_is_dotenv_seg(const char *s, size_t slen) {
    if (slen < 4U) { return false; }
    if (s[0] == '.' && mnai_lower_ch((unsigned char)s[1]) == 'e' && mnai_lower_ch((unsigned char)s[2]) == 'n' && mnai_lower_ch((unsigned char)s[3]) == 'v') { return true; }
    return mnai_seg_ends_ci(s, slen, ".env");
}
static bool mnai_is_alpha_ch(char c) {
    unsigned char u = (unsigned char)c;
    return (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z');
}
static bool mnai_has_ssh_key_name(const char *s, size_t slen, const char *ndl, size_t nn) {
    if (s == NULL || slen < nn) { return false; }
    for (size_t i = 0U; i + nn <= slen; ++i) {
        if (i > 0U && mnai_is_alpha_ch(s[i - 1U])) { continue; }
        bool ok = true;
        for (size_t j = 0U; j < nn; ++j) {
            if (mnai_lower_ch((unsigned char)s[i + j]) != mnai_lower_ch((unsigned char)ndl[j])) { ok = false; break; }
        }
        if (ok) { return true; }
    }
    return false;
}
static bool mnai_is_secret_seg(const char *s, size_t slen) {
    if (mnai_is_dotenv_seg(s, slen)) { return true; }
    if (mnai_seg_ends_ci(s, slen, ".pem") || mnai_seg_ends_ci(s, slen, ".key") ||
        mnai_seg_ends_ci(s, slen, ".p12") || mnai_seg_ends_ci(s, slen, ".pfx")) { return true; }
    if (mnai_seg_eq_ci(s, slen, ".npmrc") || mnai_seg_eq_ci(s, slen, ".netrc") ||
        mnai_seg_eq_ci(s, slen, ".git-credentials") || mnai_seg_eq_ci(s, slen, ".pypirc") ||
        mnai_seg_eq_ci(s, slen, ".ssh") || mnai_seg_eq_ci(s, slen, ".aws") ||
        mnai_seg_eq_ci(s, slen, ".gnupg")) { return true; }
    if (mnai_has_ssh_key_name(s, slen, "id_rsa", 6U) ||
        mnai_has_ssh_key_name(s, slen, "id_ed25519", 10U) ||
        mnai_has_ssh_key_name(s, slen, "id_ecdsa", 8U) ||
        mnai_has_ssh_key_name(s, slen, "id_dsa", 6U)) { return true; }
    return false;
}
static bool mnai_is_secret_path(const char *p) {
    if (p == NULL) { return false; }
    size_t n = strlen(p);
    bool prev_docker = false, prev_kube = false;
    for (size_t pos = 0U; pos < n;) {
        size_t e = pos;
        while (e < n && p[e] != '/' && p[e] != '\\') { ++e; }
        size_t slen = e - pos;
        if (mnai_is_secret_seg(p + pos, slen)) { return true; }
        if (prev_docker && mnai_seg_eq_ci(p + pos, slen, "config.json")) { return true; }
        if (prev_kube && mnai_seg_eq_ci(p + pos, slen, "config")) { return true; }
        prev_docker = mnai_seg_eq_ci(p + pos, slen, ".docker");
        prev_kube = mnai_seg_eq_ci(p + pos, slen, ".kube");
        pos = (e < n) ? (e + 1U) : e;
    }
    return false;
}
static bool mnai_cwd_is_secret(void) {
#ifdef _WIN32
    wchar_t wcwd[2048];
    if (_wgetcwd(wcwd, 2048) == NULL) { return true; }
    char u8[4096];
    if (!mnai_w_to_u8(wcwd, u8, sizeof(u8))) { return true; }
    return mnai_is_secret_path(u8);
#else
    char cwd[4096];
    if (getcwd(cwd, sizeof(cwd)) == NULL) { return true; }
    return mnai_is_secret_path(cwd);
#endif
}
static bool mnai_is_dos_device_seg(const char *s, size_t slen) {
    size_t stem = 0U;
    while (stem < slen && s[stem] != '.') { ++stem; }
    if (stem == 3U) {
        if (mnai_seg_eq_ci(s, 3U, "CON") || mnai_seg_eq_ci(s, 3U, "PRN") ||
            mnai_seg_eq_ci(s, 3U, "AUX") || mnai_seg_eq_ci(s, 3U, "NUL")) { return true; }
    } else if (stem == 4U) {
        if ((mnai_seg_eq_ci(s, 3U, "COM") || mnai_seg_eq_ci(s, 3U, "LPT")) &&
            s[3] >= '1' && s[3] <= '9') { return true; }
    }
    return false;
}
static bool mnai_is_escape_only(const char *p) {
    size_t n = (p != NULL) ? strlen(p) : 0U;
    if (n == 0U || n > MNAI_MAX_PATH_LEN || p[0] == '/' || p[0] == '\\' || p[0] == ':' || p[n - 1U] == '/' || p[n - 1U] == '\\' || memchr(p, ':', n) != NULL) { return true; }
    for (size_t k = 0U; k < n; ++k) { unsigned char uc = (unsigned char)p[k]; if (uc < 32U || uc == 127U) { return true; } }
    for (size_t pos = 0U; pos < n;) {
        size_t e = pos;
        while (e < n && p[e] != '/' && p[e] != '\\') { ++e; }
        size_t slen = e - pos;
        if (slen == 0U || (slen == 1U && p[pos] == '.') || (slen == 2U && p[pos] == '.' && p[pos + 1U] == '.')) { return true; }
        if (p[e - 1U] == '.' || p[e - 1U] == ' ') { return true; }
        if (mnai_is_dos_device_seg(p + pos, slen)) { return true; }
#ifdef _WIN32
        for (size_t k = pos; k + 1U < e; ++k) {
            if (p[k] == '~' && p[k + 1U] >= '0' && p[k + 1U] <= '9') { return true; }
        }
#endif
        pos = e + 1U;
    }
    return false;
}
bool mnai_is_path_denied(const char *p) {
    if (mnai_is_escape_only(p)) { return true; }
    return mnai_is_secret_path(p);
}
static bool mnai_internal_segment(const char *p, size_t n) {
    return mnai_seg_eq_ci(p, n, ".git") || mnai_seg_eq_ci(p, n, ".mnai-stage");
}
static bool mnai_is_internal_rel(const char *p) {
    if (p == NULL) { return true; }
    for (size_t pos = 0U; p[pos] != '\0';) {
        size_t e = pos;
        while (p[e] != '\0' && p[e] != '/' && p[e] != '\\') { ++e; }
        size_t slen = e - pos;
        if (mnai_internal_segment(p + pos, slen)) { return true; }
        if (p[e] == '\0') { break; }
        pos = e + 1U;
    }
    return false;
}
static bool mnai_has_symlink(const char *p) {
    char b[1024]; size_t n = (p != NULL) ? strlen(p) : 0U;
    if (n == 0U || n >= sizeof(b)) { return true; }
    for (size_t i = 1U; i <= n; ++i) {
        if (i == n || p[i] == '/' || p[i] == '\\') { memcpy(b, p, i); b[i] = '\0'; if (mnai_pal_is_symlink(b)) { return true; } }
    }
    return false;
}

enum {
    MNAI_SEC_PEM = 1U,
    MNAI_SEC_SK = 2U,
    MNAI_SEC_GOOGLE = 4U,
    MNAI_SEC_AWS = 8U,
    MNAI_SEC_GITHUB = 16U
};
typedef struct {
    unsigned int kinds;
    uint64_t lines[64];
    size_t line_n;
    size_t total_lines;
} mnai_sec_info_t;
static void mnai_sec_note_line(mnai_sec_info_t *info, unsigned int kind_bits, uint64_t line_no) {
    if (info == NULL) { return; }
    info->kinds |= kind_bits;
    if (line_no > 0ULL) {
        if (info->line_n == 0U || info->lines[info->line_n - 1U] != line_no) {
            if (info->line_n < 64U) { info->lines[info->line_n++] = line_no; }
            ++info->total_lines;
        }
    }
}
static unsigned int mnai_secret_tok_kind_at(const char *t, size_t n, size_t i) {
    if (i + 3U < n && t[i] == 's' && t[i + 1U] == 'k' && t[i + 2U] == '-' && (i == 0U || !mnai_is_word_ch(t[i - 1U])) && mnai_is_word_ch(t[i + 3U])) { return MNAI_SEC_SK; }
    if (i + 6U <= n && memcmp(t + i, "AIz", 3U) == 0 && memcmp(t + i + 3U, "aSy", 3U) == 0) { return MNAI_SEC_GOOGLE; }
    if (i + 4U <= n && memcmp(t + i, "AK", 2U) == 0 && memcmp(t + i + 2U, "IA", 2U) == 0) { return MNAI_SEC_AWS; }
    if (i + 16U <= n && (i == 0U || !mnai_is_word_ch(t[i - 1U])) && memcmp(t + i, "AS", 2U) == 0 && memcmp(t + i + 2U, "IA", 2U) == 0) {
        bool all_alnum = true;
        for (size_t j = 4U; j < 16U; ++j) {
            unsigned char u = (unsigned char)t[i + j];
            if (!((u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9'))) { all_alnum = false; break; }
        }
        if (all_alnum) { return MNAI_SEC_AWS; }
    }
    if (i + 4U <= n && memcmp(t + i, "gh", 2U) == 0 && memcmp(t + i + 2U, "p_", 2U) == 0) { return MNAI_SEC_GITHUB; }
    if (i + 4U <= n && (i == 0U || !mnai_is_word_ch(t[i - 1U])) && memcmp(t + i, "gh", 2U) == 0 &&
        (t[i + 2U] == 'o' || t[i + 2U] == 's' || t[i + 2U] == 'u' || t[i + 2U] == 'r') && t[i + 3U] == '_') { return MNAI_SEC_GITHUB; }
    if (i + 11U <= n && memcmp(t + i, "github_", 7U) == 0 && memcmp(t + i + 7U, "pat_", 4U) == 0) { return MNAI_SEC_GITHUB; }
    return 0U;
}
static bool mnai_line_may_have_secret(const char *t, size_t n) {
    if (t == NULL || n < 4U) { return false; }
    for (size_t i = 0U; i + 3U < n; ++i) {
        char c = t[i];
        if (c == 's' && t[i + 1U] == 'k' && t[i + 2U] == '-') { return true; }
        if (c == 'A' && (t[i + 1U] == 'I' || t[i + 1U] == 'K' || t[i + 1U] == 'S')) { return true; }
        if (c == 'g' && (t[i + 1U] == 'h' || t[i + 1U] == 'i')) { return true; }
        if (c == '-' && t[i + 1U] == '-' && t[i + 2U] == '-' && t[i + 3U] == '-') { return true; }
        if (c == 'P' && t[i + 1U] == 'R' && t[i + 2U] == 'I' && t[i + 3U] == 'V') { return true; }
    }
    return false;
}
static unsigned int mnai_secret_kinds_in(const char *t, size_t n) {
    unsigned int k = 0U;
    if (t == NULL || n < 4U || !mnai_line_may_have_secret(t, n)) { return 0U; }
    for (size_t i = 0U; i < n; ++i) { k |= mnai_secret_tok_kind_at(t, n, i); }
    if (mnai_has_pair(t, n, "-----BE", "GIN ") || mnai_has_pair(t, n, "PRIV", "ATE KEY")) { k |= MNAI_SEC_PEM; }
    return k;
}
bool mnai_has_secret_prefix(const char *t, size_t n) {
    return mnai_secret_kinds_in(t, n) != 0U;
}
unsigned int mnai_budget_zone(uint64_t calls, uint64_t soft_l, uint64_t max_l) { return (calls >= max_l) ? 2U : ((calls >= soft_l) ? 1U : 0U); }
static bool mnai_parse_u64(const char *s, uint64_t *out) {
    size_t n = (s != NULL) ? strlen(s) : 0U; uint64_t v = 0ULL;
    if (n == 0U || n > 18U) { return false; }
    for (size_t i = 0U; i < n; ++i) { if (s[i] < '0' || s[i] > '9') { return false; } v = v * 10ULL + (uint64_t)(s[i] - '0'); }
    *out = v; return true;
}

typedef struct { char *d; size_t n; size_t c; bool bad; } mnai_buf_t;
static void mnai_buf_init(mnai_buf_t *b) { b->d = NULL; b->n = 0U; b->c = 0U; b->bad = false; }
static void mnai_buf_free(mnai_buf_t *b) { free(b->d); b->d = NULL; b->n = 0U; b->c = 0U; }
static bool mnai_buf_reserve(mnai_buf_t *b, size_t add) {
    if (b->bad) { return false; }
    if (add > SIZE_MAX - 1U || b->n > SIZE_MAX - 1U - add) { b->bad = true; return false; }
    size_t need = b->n + add + 1U;
    if (need <= b->c) { return true; }
    size_t nc = (b->c == 0U) ? 256U : b->c;
    while (nc < need) {
        if (nc > (SIZE_MAX / 2U)) { nc = need; break; }
        nc *= 2U;
    }
    char *nd = (char *)realloc(b->d, nc);
    if (nd == NULL) { b->bad = true; return false; }
    b->d = nd; b->c = nc; return true;
}
static void mnai_buf_put(mnai_buf_t *b, const void *s, size_t n) {
    if (!mnai_buf_reserve(b, n)) { return; }
    if (n > 0U && s != NULL) { memcpy(b->d + b->n, s, n); b->n += n; }
    b->d[b->n] = '\0';
}
static void mnai_buf_puts(mnai_buf_t *b, const char *s) { if (s != NULL) { mnai_buf_put(b, s, strlen(s)); } }
static void mnai_buf_putc(mnai_buf_t *b, char ch) { mnai_buf_put(b, &ch, 1U); }
static void mnai_buf_u64(mnai_buf_t *b, uint64_t v) { char t[32]; int n = snprintf(t, sizeof(t), "%llu", (unsigned long long)v); if (n > 0) { mnai_buf_put(b, t, (size_t)n); } }
static void mnai_buf_json_esc(mnai_buf_t *b, const char *s, size_t n) {
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0U; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"') { mnai_buf_puts(b, "\\\""); }
        else if (c == '\\') { mnai_buf_puts(b, "\\\\"); }
        else if (c == '\b') { mnai_buf_puts(b, "\\b"); }
        else if (c == '\f') { mnai_buf_puts(b, "\\f"); }
        else if (c == '\n') { mnai_buf_puts(b, "\\n"); }
        else if (c == '\r') { mnai_buf_puts(b, "\\r"); }
        else if (c == '\t') { mnai_buf_puts(b, "\\t"); }
        else if (c < 0x20U) { char u[7] = {'\\', 'u', '0', '0', hx[c >> 4], hx[c & 0x0FU], '\0'}; mnai_buf_puts(b, u); }
        else { mnai_buf_putc(b, (char)c); }
    }
}
static void mnai_buf_jstr(mnai_buf_t *b, const char *s) {
    mnai_buf_putc(b, '"');
    if (s != NULL) { mnai_buf_json_esc(b, s, strlen(s)); }
    mnai_buf_putc(b, '"');
}
static void mnai_append_sec_meta(mnai_buf_t *jb, const mnai_sec_info_t *info) {
    if (info == NULL || info->kinds == 0U) { return; }
    static const struct { unsigned int bit; const char *name; } map[5] = {
        {MNAI_SEC_SK, "api_key_sk"},
        {MNAI_SEC_AWS, "aws_access_key"},
        {MNAI_SEC_GITHUB, "github_token"},
        {MNAI_SEC_GOOGLE, "google_api_key"},
        {MNAI_SEC_PEM, "pem_private_key"}
    };
    mnai_buf_puts(jb, ",\"secret_kinds\":[");
    bool first = true;
    for (size_t i = 0U; i < 5U; ++i) {
        if ((info->kinds & map[i].bit) != 0U) {
            if (!first) { mnai_buf_putc(jb, ','); }
            first = false;
            mnai_buf_putc(jb, '"'); mnai_buf_puts(jb, map[i].name); mnai_buf_putc(jb, '"');
        }
    }
    mnai_buf_putc(jb, ']');
    if (info->line_n > 0U) {
        mnai_buf_puts(jb, ",\"redacted_lines\":[");
        for (size_t i = 0U; i < info->line_n; ++i) {
            if (i > 0U) { mnai_buf_putc(jb, ','); }
            mnai_buf_u64(jb, info->lines[i]);
        }
        mnai_buf_puts(jb, "],\"redacted_line_count\":");
        mnai_buf_u64(jb, (uint64_t)info->total_lines);
    }
}

static bool mnai_is_tok_delim(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '"' || c == '\'' || c == ',' || c == ';' || c == ')' || c == ']' || c == '}' || c == '>';
}
static bool mnai_pem_line_leaves_open(const char *s, size_t bn, bool was_in_pem) {
    bool open = was_in_pem;
    if (s == NULL || bn < 9U) { return open; }
    for (size_t i = 0U; i < bn;) {
        if (i + 11U <= bn && memcmp(s + i, "-----BE", 7U) == 0 && memcmp(s + i + 7U, "GIN ", 4U) == 0) {
            open = true; i += 11U;
        } else if (i + 9U <= bn && memcmp(s + i, "-----EN", 7U) == 0 && memcmp(s + i + 7U, "D ", 2U) == 0) {
            open = false; i += 9U;
        } else {
            ++i;
        }
    }
    return open;
}
static void mnai_redact_line_ex(const char *s, size_t n, uint64_t line_no, bool *in_pem, bool *out_red, mnai_sec_info_t *info, mnai_buf_t *out) {
    size_t bn = n;
    while (bn > 0U && (s[bn - 1U] == '\n' || s[bn - 1U] == '\r')) { --bn; }
    if (*in_pem) {
        *out_red = true; mnai_sec_note_line(info, MNAI_SEC_PEM, line_no);
        if (out != NULL) { mnai_buf_puts(out, "[REDACTED]"); }
        *in_pem = mnai_pem_line_leaves_open(s, bn, true);
        if (out != NULL) { mnai_buf_put(out, s + bn, n - bn); }
        return;
    }
    if (mnai_has_pair(s, bn, "-----BE", "GIN ") || mnai_has_pair(s, bn, "PRIV", "ATE KEY")) {
        *out_red = true; mnai_sec_note_line(info, MNAI_SEC_PEM, line_no);
        *in_pem = mnai_pem_line_leaves_open(s, bn, false);
        if (out != NULL) { mnai_buf_puts(out, "[REDACTED]"); mnai_buf_put(out, s + bn, n - bn); }
        return;
    }
    unsigned int k = mnai_secret_kinds_in(s, bn);
    if (k == 0U) { if (out != NULL) { mnai_buf_put(out, s, n); } return; }
    *out_red = true; mnai_sec_note_line(info, k, line_no);
    if (out == NULL) { return; }
    for (size_t i = 0U; i < bn;) {
        if (mnai_secret_tok_kind_at(s, bn, i) != 0U) {
            mnai_buf_puts(out, "[REDACTED]");
            while (i < bn && !mnai_is_tok_delim(s[i])) { ++i; }
        } else { mnai_buf_putc(out, s[i]); ++i; }
    }
    mnai_buf_put(out, s + bn, n - bn);
}
static void mnai_redact_bytes_ex(const char *s, size_t n, bool *out_red, size_t *out_lines, mnai_sec_info_t *info, mnai_buf_t *out) {
    bool in_pem = false; *out_red = false; size_t lns = 0U;
    if (info != NULL) { memset(info, 0, sizeof(*info)); }
    for (size_t pos = 0U; pos < n;) {
        size_t e = pos;
        while (e < n && s[e] != '\n') { ++e; }
        if (e < n && s[e] == '\n') { ++e; }
        ++lns; mnai_redact_line_ex(s + pos, e - pos, (uint64_t)lns, &in_pem, out_red, info, out); pos = e;
    }
    if (out->n == 0U && !out->bad) { mnai_buf_put(out, "", 0U); }
    *out_lines = lns;
}
static bool mnai_raw_buf_has_secret_ex(const char *s, size_t n, bool strip_ansi, bool *out_oom) {
    if (out_oom != NULL) { *out_oom = false; }
    if (s == NULL || n == 0U) { return false; }
    bool in_pem = false;
    mnai_buf_t clean; mnai_buf_init(&clean);
    for (size_t pos = 0U; pos < n;) {
        size_t e = pos;
        while (e < n && s[e] != '\n') { ++e; }
        size_t ln = e - pos;
        while (ln > 0U && (s[pos + ln - 1U] == '\r' || s[pos + ln - 1U] == '\n')) { --ln; }
        const char *lp = s + pos;
        size_t ll = ln;
        if (strip_ansi && ll > 0U && memchr(lp, 0x1B, ll) != NULL) {
            clean.n = 0U;
            if (clean.d != NULL) { clean.d[0] = '\0'; }
            for (size_t i = 0U; i < ll;) {
                if ((unsigned char)lp[i] == 0x1BU && i + 1U < ll && lp[i + 1U] == '[') {
                    i += 2U;
                    while (i < ll && !(lp[i] >= '@' && lp[i] <= '~')) { ++i; }
                    if (i < ll) { ++i; }
                } else {
                    mnai_buf_putc(&clean, lp[i++]);
                }
            }
            if (clean.bad) {
                if (out_oom != NULL) { *out_oom = true; }
                mnai_buf_free(&clean);
                return true;
            }
            lp = (clean.d != NULL) ? clean.d : "";
            ll = clean.n;
        }
        if (in_pem) { mnai_buf_free(&clean); return true; }
        if (mnai_has_pair(lp, ll, "-----BE", "GIN ") || mnai_has_pair(lp, ll, "PRIV", "ATE KEY") ||
            mnai_has_pair(lp, ll, "-----EN", "D ") || mnai_secret_kinds_in(lp, ll) != 0U) {
            mnai_buf_free(&clean);
            return true;
        }
        in_pem = mnai_pem_line_leaves_open(lp, ll, in_pem);
        if (in_pem) { mnai_buf_free(&clean); return true; }
        pos = (e < n) ? (e + 1U) : e;
    }
    mnai_buf_free(&clean);
    return false;
}
static bool mnai_raw_buf_has_secret(const char *s, size_t n, bool strip_ansi) {
    return mnai_raw_buf_has_secret_ex(s, n, strip_ansi, NULL);
}

static size_t mnai_utf8_char_len(const uint8_t *s, size_t n) {
    if (s == NULL || n == 0U) { return 0U; }
    uint8_t c = s[0];
    if (c < 0x80U) { return 1U; }
    if (c >= 0xC2U && c <= 0xDFU && n >= 2U && (s[1] & 0xC0U) == 0x80U) { return 2U; }
    if (c >= 0xE0U && c <= 0xEFU && n >= 3U && (s[1] & 0xC0U) == 0x80U && (s[2] & 0xC0U) == 0x80U &&
        !(c == 0xE0U && s[1] < 0xA0U) && !(c == 0xEDU && s[1] >= 0xA0U)) { return 3U; }
    if (c >= 0xF0U && c <= 0xF4U && n >= 4U && (s[1] & 0xC0U) == 0x80U && (s[2] & 0xC0U) == 0x80U &&
        (s[3] & 0xC0U) == 0x80U && !(c == 0xF0U && s[1] < 0x90U) && !(c == 0xF4U && s[1] >= 0x90U)) { return 4U; }
    return 0U;
}

static size_t mnai_utf8_decode(const uint8_t *s, size_t n, uint32_t *out_cp) {
    size_t len = mnai_utf8_char_len(s, n);
    if (len == 0U) { if (out_cp != NULL) { *out_cp = 0U; } return 0U; }
    uint32_t cp = 0U;
    if (len == 1U) { cp = (uint32_t)s[0]; }
    else if (len == 2U) { cp = ((uint32_t)(s[0] & 0x1FU) << 6) | (uint32_t)(s[1] & 0x3FU); }
    else if (len == 3U) { cp = ((uint32_t)(s[0] & 0x0FU) << 12) | ((uint32_t)(s[1] & 0x3FU) << 6) | (uint32_t)(s[2] & 0x3FU); }
    else { cp = ((uint32_t)(s[0] & 0x07U) << 18) | ((uint32_t)(s[1] & 0x3FU) << 12) | ((uint32_t)(s[2] & 0x3FU) << 6) | (uint32_t)(s[3] & 0x3FU); }
    if (out_cp != NULL) { *out_cp = cp; }
    return len;
}

static bool mnai_utf8_ok(const uint8_t *s, size_t n) {
    for (size_t i = 0U; i < n;) {
        uint8_t c = s[i];
        if (c < 0x80U) { ++i; }
        else if (c >= 0xC2U && c <= 0xDFU && i + 1U < n && (s[i + 1U] & 0xC0U) == 0x80U) { i += 2U; }
        else if (c >= 0xE0U && c <= 0xEFU && i + 2U < n && (s[i + 1U] & 0xC0U) == 0x80U && (s[i + 2U] & 0xC0U) == 0x80U && !(c == 0xE0U && s[i + 1U] < 0xA0U) && !(c == 0xEDU && s[i + 1U] >= 0xA0U)) { i += 3U; }
        else if (c >= 0xF0U && c <= 0xF4U && i + 3U < n && (s[i + 1U] & 0xC0U) == 0x80U && (s[i + 2U] & 0xC0U) == 0x80U && (s[i + 3U] & 0xC0U) == 0x80U && !(c == 0xF0U && s[i + 1U] < 0x90U) && !(c == 0xF4U && s[i + 1U] >= 0x90U)) { i += 4U; }
        else { return false; }
    }
    return true;
}
typedef struct { unsigned int need; uint8_t first; } mnai_u8s_t;
static bool mnai_utf8_step(mnai_u8s_t *st, const uint8_t *s, size_t n) {
    for (size_t i = 0U; i < n; ++i) {
        uint8_t c = s[i];
        if (st->need == 0U) {
            if (c < 0x80U) { continue; }
            else if (c >= 0xC2U && c <= 0xDFU) { st->need = 1U; st->first = c; }
            else if (c >= 0xE0U && c <= 0xEFU) { st->need = 2U; st->first = c; }
            else if (c >= 0xF0U && c <= 0xF4U) { st->need = 3U; st->first = c; }
            else { return false; }
        } else {
            if ((c & 0xC0U) != 0x80U) { return false; }
            if (st->first == 0xE0U && st->need == 2U && c < 0xA0U) { return false; }
            if (st->first == 0xEDU && st->need == 2U && c >= 0xA0U) { return false; }
            if (st->first == 0xF0U && st->need == 3U && c < 0x90U) { return false; }
            if (st->first == 0xF4U && st->need == 3U && c >= 0x90U) { return false; }
            --st->need; if (st->need == 0U) { st->first = 0U; }
        }
    }
    return true;
}
#define MNAI_PAYLOAD_MAX 0x3FFFFFFFU
static int mnai_store_pack(const uint8_t *pay, size_t plen, uint8_t **out_b, size_t *out_n) {
    if (plen > MNAI_PAYLOAD_MAX || !mnai_utf8_ok(pay, plen)) { return -1; }
    uint8_t *b = (uint8_t *)malloc(40U + plen);
    if (b == NULL) { return -1; }
    b[0] = 0x4DU; b[1] = 0x4EU; b[2] = 0x01U; b[3] = 0x00U;
    b[4] = (uint8_t)((plen >> 24) & 0xFFU); b[5] = (uint8_t)((plen >> 16) & 0xFFU); b[6] = (uint8_t)((plen >> 8) & 0xFFU); b[7] = (uint8_t)(plen & 0xFFU);
    mnai_sha256(pay, plen, b + 8U);
    if (plen > 0U) { memcpy(b + 40U, pay, plen); }
    *out_b = b; *out_n = 40U + plen; return 0;
}
static int mnai_store_unpack(const uint8_t *raw, size_t rlen, const uint8_t **pay, size_t *plen) {
    if (rlen < 40U || raw[0] != 0x4DU || raw[1] != 0x4EU || raw[2] != 0x01U || raw[3] != 0x00U) { return -1; }
    size_t n = ((size_t)raw[4] << 24) | ((size_t)raw[5] << 16) | ((size_t)raw[6] << 8) | (size_t)raw[7]; uint8_t d[32];
    if (n > MNAI_PAYLOAD_MAX || 40U + n != rlen || !mnai_utf8_ok(raw + 40U, n)) { return -1; }
    mnai_sha256(raw + 40U, n, d);
    if (memcmp(d, raw + 8U, 32U) != 0) { return -1; }
    *pay = raw + 40U; *plen = n; return 0;
}

#ifdef _WIN32
static bool mnai_win_wcs_prefix_ci(const wchar_t *a, const wchar_t *b, size_t n) {
    for (size_t i = 0U; i < n; ++i) {
        wchar_t ca = a[i], cb = b[i];
        if (ca >= L'A' && ca <= L'Z') { ca = (wchar_t)(ca + 32); }
        if (cb >= L'A' && cb <= L'Z') { cb = (wchar_t)(cb + 32); }
        if (ca != cb) { return false; }
    }
    return true;
}
static HANDLE mnai_win_open_reg_nofollow_ex(const char *p, uint64_t max_sz, uint64_t *out_sz, bool *out_policy_deny) {
    if (out_policy_deny != NULL) { *out_policy_deny = false; }
    if (mnai_has_symlink(p)) { if (out_policy_deny != NULL) { *out_policy_deny = true; } return INVALID_HANDLE_VALUE; }
    wchar_t wp[1024];
    if (!mnai_u8_to_w(p, wp, 1024U)) { if (out_policy_deny != NULL) { *out_policy_deny = true; } return INVALID_HANDLE_VALUE; }
    HANDLE h = CreateFileW(wp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        if (out_policy_deny != NULL && (mnai_pal_is_symlink(p) || mnai_pal_is_dir(p))) { *out_policy_deny = true; }
        return INVALID_HANDLE_VALUE;
    }
    if (GetFileType(h) != FILE_TYPE_DISK) { if (out_policy_deny != NULL) { *out_policy_deny = true; } CloseHandle(h); return INVALID_HANDLE_VALUE; }
    BY_HANDLE_FILE_INFORMATION fi;
    if (!GetFileInformationByHandle(h, &fi) ||
        (fi.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) != 0) {
        if (out_policy_deny != NULL) { *out_policy_deny = true; }
        CloseHandle(h); return INVALID_HANDLE_VALUE;
    }
    HANDLE hd = CreateFileW(L".", FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (hd == INVALID_HANDLE_VALUE) { CloseHandle(h); return INVALID_HANDLE_VALUE; }
    wchar_t wroot[2048], wfin[2048];
    DWORD rlen = GetFinalPathNameByHandleW(hd, wroot, 2048U, FILE_NAME_NORMALIZED);
    CloseHandle(hd);
    DWORD flen = GetFinalPathNameByHandleW(h, wfin, 2048U, FILE_NAME_NORMALIZED);
    if (rlen == 0U || rlen >= 2048U || flen == 0U || flen >= 2048U) { CloseHandle(h); return INVALID_HANDLE_VALUE; }
    while (rlen > 0U && wroot[rlen - 1U] == L'\\') { --rlen; }
    if (flen <= rlen + 1U || wfin[rlen] != L'\\' || !mnai_win_wcs_prefix_ci(wfin, wroot, (size_t)rlen)) {
        if (out_policy_deny != NULL) { *out_policy_deny = true; }
        CloseHandle(h); return INVALID_HANDLE_VALUE;
    }
    char rel_fin[4096];
    if (!mnai_w_to_u8(wfin + rlen + 1U, rel_fin, sizeof(rel_fin)) || mnai_is_secret_path(rel_fin)) {
        if (out_policy_deny != NULL) { *out_policy_deny = true; }
        CloseHandle(h); return INVALID_HANDLE_VALUE;
    }
    LARGE_INTEGER li;
    if (!GetFileSizeEx(h, &li) || li.QuadPart < 0) { CloseHandle(h); return INVALID_HANDLE_VALUE; }
    if ((uint64_t)li.QuadPart > max_sz) { CloseHandle(h); errno = EFBIG; return INVALID_HANDLE_VALUE; }
    *out_sz = (uint64_t)li.QuadPart;
    return h;
}
static HANDLE mnai_win_open_reg_nofollow(const char *p, uint64_t max_sz, uint64_t *out_sz) {
    return mnai_win_open_reg_nofollow_ex(p, max_sz, out_sz, NULL);
}
#else
static bool mnai_errno_is_nofollow_deny(int dirfd, const char *seg, int err) {
    if (err == ELOOP) { return true; }
#ifdef EFTYPE
    if (err == EFTYPE) { return true; }
#endif
#ifdef EMLINK
    if (err == EMLINK) { return true; }
#endif
    if (err == ENOTDIR && seg != NULL) {
        struct stat lst;
        if (fstatat(dirfd, seg, &lst, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(lst.st_mode)) { return true; }
    }
    return false;
}
static int mnai_open_rel_nofollow_ex(const char *rel, int flags, bool *out_policy_deny) {
    if (out_policy_deny != NULL) { *out_policy_deny = false; }
    if (rel == NULL || rel[0] == '\0' || rel[0] == '/') {
        if (out_policy_deny != NULL) { *out_policy_deny = true; }
        return -1;
    }
    int dirfd = AT_FDCWD;
    const char *p = rel;
    for (;;) {
        const char *slash = strchr(p, '/');
        if (slash == NULL) {
            if (p[0] == '\0' || strcmp(p, ".") == 0 || strcmp(p, "..") == 0) {
                if (dirfd != AT_FDCWD) { close(dirfd); }
                if (out_policy_deny != NULL) { *out_policy_deny = true; }
                return -1;
            }
            int fd = openat(dirfd, p, flags | O_NOFOLLOW);
            if (fd < 0 && out_policy_deny != NULL && mnai_errno_is_nofollow_deny(dirfd, p, errno)) {
                *out_policy_deny = true;
            }
            if (dirfd != AT_FDCWD) { close(dirfd); }
            return fd;
        }
        size_t slen = (size_t)(slash - p);
        if (slen == 0U || slen >= 256U || (slen == 1U && p[0] == '.') || (slen == 2U && p[0] == '.' && p[1] == '.')) {
            if (dirfd != AT_FDCWD) { close(dirfd); }
            if (out_policy_deny != NULL) { *out_policy_deny = true; }
            return -1;
        }
        char seg[256];
        memcpy(seg, p, slen); seg[slen] = '\0';
        int dflags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW;
#ifdef O_CLOEXEC
        dflags |= O_CLOEXEC;
#endif
        int nextfd = openat(dirfd, seg, dflags);
        if (nextfd < 0 && out_policy_deny != NULL && mnai_errno_is_nofollow_deny(dirfd, seg, errno)) {
            *out_policy_deny = true;
        }
        if (dirfd != AT_FDCWD) { close(dirfd); }
        if (nextfd < 0) { return -1; }
        dirfd = nextfd;
        p = slash + 1;
    }
}
static int mnai_open_rel_nofollow(const char *rel, int flags) {
    return mnai_open_rel_nofollow_ex(rel, flags, NULL);
}
#endif
static uint8_t *mnai_raw_read_nofollow_ex(const char *p, size_t max_sz, size_t *out_n, bool *out_policy_deny) {
    if (out_policy_deny != NULL) { *out_policy_deny = false; }
    if (mnai_has_symlink(p)) { if (out_policy_deny != NULL) { *out_policy_deny = true; } return NULL; }
#ifdef _WIN32
    uint64_t sz64 = 0ULL;
    HANDLE h = mnai_win_open_reg_nofollow_ex(p, (uint64_t)max_sz, &sz64, out_policy_deny);
    if (h == INVALID_HANDLE_VALUE) { return NULL; }
    size_t sz = (size_t)sz64;
    uint8_t *b = (uint8_t *)malloc(sz + 1U);
    if (b == NULL) { CloseHandle(h); return NULL; }
    size_t off = 0U;
    while (off < sz) {
        size_t rem = sz - off;
        DWORD want = (rem > 16777216U) ? 16777216U : (DWORD)rem;
        DWORD got = 0U;
        if (!ReadFile(h, b + off, want, &got, NULL) || got == 0U) { free(b); CloseHandle(h); return NULL; }
        off += (size_t)got;
    }
    uint8_t extra = 0U; DWORD got2 = 0U;
    bool exact = ReadFile(h, &extra, 1U, &got2, NULL) != 0 && got2 == 0U;
    CloseHandle(h);
    if (!exact) { free(b); return NULL; }
    b[sz] = 0U; *out_n = sz; return b;
#else
    int fd = mnai_open_rel_nofollow_ex(p, O_RDONLY | O_NONBLOCK, out_policy_deny);
    if (fd < 0) { return NULL; }
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 0) { close(fd); return NULL; }
    if (!S_ISREG(st.st_mode)) {
        if (out_policy_deny != NULL) { *out_policy_deny = true; }
        close(fd); return NULL;
    }
    if ((uint64_t)st.st_size > (uint64_t)max_sz) { close(fd); errno = EFBIG; return NULL; }
    size_t sz = (size_t)st.st_size;
    uint8_t *b = (uint8_t *)malloc(sz + 1U);
    if (b == NULL) { close(fd); return NULL; }
    size_t off = 0U;
    while (off < sz) {
        ssize_t r = read(fd, b + off, sz - off);
        if (r < 0 && errno == EINTR) { continue; }
        if (r <= 0) { free(b); close(fd); return NULL; }
        off += (size_t)r;
    }
    uint8_t extra;
    if (read(fd, &extra, 1) != 0) { close(fd); free(b); return NULL; }
    close(fd); b[sz] = 0U; *out_n = sz; return b;
#endif
}
static uint8_t *mnai_raw_read_nofollow(const char *p, size_t max_sz, size_t *out_n) {
    return mnai_raw_read_nofollow_ex(p, max_sz, out_n, NULL);
}
static int mnai_publish(const char *p, const uint8_t *d, size_t n, bool replace) {
    if (mnai_has_symlink(p) || strlen(p) >= 512U) { return -1; }
    char tmp[560];
    size_t prefix = 0U;
    for (size_t i = 0U; p[i]; ++i) {
        if (p[i] == '/'
#ifdef _WIN32
            || p[i] == '\\'
#endif
        ) { prefix = i + 1U; }
    }
    memcpy(tmp, p, prefix);
#ifdef _WIN32
    wchar_t wtmp[1024], wp[1024];
    if (!mnai_u8_to_w(p, wp, 1024U)) { return -1; }
    HANDLE fd = INVALID_HANDLE_VALUE;
    for (unsigned int i = 0; i < 64U && fd == INVALID_HANDLE_VALUE; ++i) {
        (void)snprintf(tmp + prefix, sizeof(tmp) - prefix, ".mnai-tmp-%lu-%u", (unsigned long)GetCurrentProcessId(), i);
        if (strcmp(tmp, p) == 0 || !mnai_u8_to_w(tmp, wtmp, 1024U)) { continue; }
        fd = CreateFileW(wtmp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    if (fd == INVALID_HANDLE_VALUE) { return -1; }
    DWORD wr = 0;
    const uint8_t *wd = (n == 0U) ? (const uint8_t *)"" : d;
    bool ok = (uint64_t)n <= (uint64_t)UINT32_MAX && WriteFile(fd, wd, (DWORD)n, &wr, NULL) && (size_t)wr == n && FlushFileBuffers(fd);
    if (!CloseHandle(fd)) { ok = false; }
    if (ok && !mnai_has_symlink(p) && MoveFileExW(wtmp, wp, replace ? MOVEFILE_REPLACE_EXISTING : 0)) { return 0; }
    if (!DeleteFileW(wtmp) && GetLastError() != ERROR_FILE_NOT_FOUND) { return -18; }
    return -1;
#else
    memcpy(tmp + prefix, ".mnai-tmp-XXXXXX", 17U);
    int fd = mkstemp(tmp);
    if (fd < 0) { return -1; }
    size_t off = 0U;
    while (off < n) {
        ssize_t w = write(fd, d + off, n - off);
        if (w < 0 && errno == EINTR) { continue; }
        if (w <= 0) { break; }
        off += (size_t)w;
    }
    bool ok = off == n && fsync(fd) == 0;
    if (close(fd) != 0) { ok = false; }
    if (ok && !mnai_has_symlink(p) && strcmp(tmp, p) != 0) {
        if (replace && rename(tmp, p) == 0) { return 0; }
        if (!replace && link(tmp, p) == 0) {
            return (unlink(tmp) == 0 || errno == ENOENT) ? 0 : -18;
        }
    }
    if (unlink(tmp) != 0 && errno != ENOENT) { return -18; }
    return -1;
#endif
}
#ifndef _WIN32
static int mnai_raw_write_nofollow(const char *p, const uint8_t *d, size_t n) { return mnai_publish(p, d, n, true); }
#endif
static uint8_t *mnai_read_file(const char *p, size_t *out_n) {
    if (mnai_is_path_denied(p) || mnai_is_internal_rel(p)) { return NULL; }
    return mnai_raw_read_nofollow(p, MNAI_PAYLOAD_MAX, out_n);
}
static int mnai_write_file(const char *p, const uint8_t *d, size_t n) {
    if (mnai_is_path_denied(p) || mnai_is_internal_rel(p)) { return -1; }
    return mnai_publish(p, d, n, false);
}
static uint8_t *mnai_read_stdin_bounded(size_t max_sz, size_t *out_n) {
    mnai_buf_t b; mnai_buf_init(&b);
    uint8_t chunk[16384];
    for (;;) {
        size_t rd = fread(chunk, 1U, sizeof(chunk), stdin);
        if (rd > 0U) {
            if (b.n + rd > max_sz) { mnai_buf_free(&b); return NULL; }
            mnai_buf_put(&b, chunk, rd);
            if (b.bad) { mnai_buf_free(&b); return NULL; }
        }
        if (rd < sizeof(chunk)) {
            if (ferror(stdin)) { mnai_buf_free(&b); return NULL; }
            break;
        }
    }
    if (b.d == NULL) {
        mnai_buf_put(&b, "", 0U);
        if (b.bad) { mnai_buf_free(&b); return NULL; }
    }
    *out_n = b.n;
    return (uint8_t *)b.d;
}

static int mnai_hex_val(char c) {
    if (c >= '0' && c <= '9') { return c - '0'; }
    if (c >= 'a' && c <= 'f') { return 10 + (c - 'a'); }
    if (c >= 'A' && c <= 'F') { return 10 + (c - 'A'); }
    return -1;
}
static bool mnai_is_valid_sha256_hex(const char *s) {
    if (s == NULL || strlen(s) != 64U) { return false; }
    for (size_t i = 0U; i < 64U; ++i) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) { return false; }
    }
    return true;
}
static bool mnai_stage_encode_rel(const char *rel, char out_p[512]) {
    static const char hx[] = "0123456789abcdef";
    const char *pfx = ".mnai-stage/s_";
    size_t o = strlen(pfx);
    memcpy(out_p, pfx, o);
    for (size_t i = 0U; rel[i] != '\0'; ++i) {
        unsigned char c = (unsigned char)rel[i];
        if (c == '\\') { c = '/'; }
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') {
            if (o + 6U >= 512U) { return false; }
            out_p[o++] = (char)c;
        } else {
            if (o + 8U >= 512U) { return false; }
            out_p[o++] = '%'; out_p[o++] = hx[c >> 4]; out_p[o++] = hx[c & 0x0FU];
        }
    }
    if (o + 5U >= 512U) { return false; }
    memcpy(out_p + o, ".stg", 5U);
    return true;
}
static bool mnai_valid_decoded_stage_rel(const char *rel, size_t n) {
    if (rel == NULL || n == 0U || n > MNAI_MAX_PATH_LEN) { return false; }
    if (memchr(rel, 0, n) != NULL || memchr(rel, '\\', n) != NULL) { return false; }
    if (!mnai_utf8_ok((const uint8_t *)rel, n)) { return false; }
    if (mnai_is_path_denied(rel) || mnai_is_internal_rel(rel) || mnai_has_secret_prefix(rel, n)) { return false; }
    return true;
}
static bool mnai_stage_decode_leaf(const char *leaf, char out_rel[256]) {
    if (leaf == NULL) { return false; }
    size_t n = strlen(leaf);
    if (n < 7U || n > 255U || strncmp(leaf, "s_", 2U) != 0 || strcmp(leaf + n - 4U, ".stg") != 0) { return false; }
    size_t o = 0U;
    for (size_t i = 2U; i < n - 4U;) {
        if (o + 1U >= 256U) { return false; }
        if (leaf[i] == '%') {
            if (i + 2U >= n - 4U) { return false; }
            int hi = mnai_hex_val(leaf[i + 1U]), lo = mnai_hex_val(leaf[i + 2U]);
            if (hi < 0 || lo < 0) { return false; }
            unsigned int byte_v = (unsigned int)((hi << 4) | lo);
            if (byte_v < 32U || byte_v == 127U) { return false; }
            out_rel[o++] = (char)byte_v; i += 3U;
        } else {
            unsigned char uc = (unsigned char)leaf[i];
            if (uc < 32U || uc == 127U) { return false; }
            out_rel[o++] = leaf[i++];
        }
    }
    out_rel[o] = '\0';
    if (!mnai_valid_decoded_stage_rel(out_rel, o)) { return false; }
    char reenc[512];
    if (!mnai_stage_encode_rel(out_rel, reenc) || strncmp(reenc, ".mnai-stage/", 12U) != 0) { return false; }
    return strcmp(reenc + 12U, leaf) == 0;
}
static bool mnai_is_valid_rev_leaf(const char *leaf) {
    if (leaf == NULL || strlen(leaf) != 135U) { return false; }
    if (strncmp(leaf, "r_", 2U) != 0 || leaf[66] != '_' || strcmp(leaf + 131U, ".rev") != 0) { return false; }
    for (size_t i = 2U; i < 66U; ++i) {
        char c = leaf[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) { return false; }
    }
    for (size_t i = 67U; i < 131U; ++i) {
        char c = leaf[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) { return false; }
    }
    return true;
}
static bool mnai_is_stage_tx_leaf(const char *leaf) {
    return leaf != NULL && (strcmp(leaf, ".mnai-tx") == 0 || strcmp(leaf, ".mnai-stage-tx") == 0);
}
static bool mnai_is_stage_aux_leaf(const char *leaf) {
    if (leaf == NULL) { return false; }
    return strcmp(leaf, "checkpoint.json") == 0 || strcmp(leaf, ".mnai-lock") == 0 ||
           strcmp(leaf, ".recovery") == 0 || strcmp(leaf, ".bak") == 0 ||
           strcmp(leaf, ".prev") == 0 || mnai_is_valid_rev_leaf(leaf);
}
static bool mnai_ensure_stage_dir(void) {
    if (mnai_pal_is_symlink(".mnai-stage")) { return false; }
    if (mnai_pal_is_dir(".mnai-stage")) { return true; }
    if (mnai_pal_mkdir_0700(".mnai-stage") != 0 && !mnai_pal_is_dir(".mnai-stage")) { return false; }
    return !mnai_pal_is_symlink(".mnai-stage") && mnai_pal_is_dir(".mnai-stage");
}

typedef struct { char **v; size_t n; size_t c; } mnai_slist_t;
static char *mnai_strndup(const char *s, size_t n) {
    char *d = (char *)malloc(n + 1U);
    if (d != NULL) { if (n > 0U && s != NULL) { memcpy(d, s, n); } d[n] = '\0'; }
    return d;
}
static char *mnai_strdup(const char *s) { return mnai_strndup(s, strlen(s)); }
static bool mnai_slist_push(mnai_slist_t *l, const char *s) {
    bool fresh = (l->c == 0U && l->v == NULL);
    if (l->n == l->c) {
        size_t nc = (l->c == 0U) ? 16U : l->c * 2U;
        char **nv = (char **)realloc(l->v, nc * sizeof(char *));
        if (nv == NULL) { return false; }
        l->v = nv; l->c = nc;
    }
    char *cp = mnai_strdup(s);
    if (cp == NULL) {
        if (fresh && l->n == 0U) {
            free(l->v);
            l->v = NULL;
            l->c = 0U;
        }
        return false;
    }
    l->v[l->n++] = cp; return true;
}
static void mnai_slist_free(mnai_slist_t *l) {
    for (size_t i = 0U; i < l->n; ++i) { free(l->v[i]); }
    free(l->v); l->v = NULL; l->n = 0U; l->c = 0U;
}
static int mnai_cmp_cstr(const void *a, const void *b) {
    const char *sa = *(const char *const *)a, *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}
static bool mnai_list_dir_names(const char *dir_fs, mnai_slist_t *out) {
#ifdef _WIN32
    char spec[512]; int w = snprintf(spec, sizeof(spec), "%s\\*", dir_fs);
    wchar_t wspec[1024];
    if (w < 0 || (size_t)w >= sizeof(spec) || !mnai_u8_to_w(spec, wspec, 1024U)) { return false; }
    WIN32_FIND_DATAW fdw; HANDLE h = FindFirstFileW(wspec, &fdw);
    if (h == INVALID_HANDLE_VALUE) { return GetLastError() == ERROR_FILE_NOT_FOUND && mnai_pal_is_dir(dir_fs); }
    do {
        char nm[1024];
        if (!mnai_w_to_u8(fdw.cFileName, nm, sizeof(nm))) { FindClose(h); return false; }
        if (strcmp(nm, ".") != 0 && strcmp(nm, "..") != 0) {
            if (!mnai_slist_push(out, nm)) { FindClose(h); return false; }
        }
    } while (FindNextFileW(h, &fdw) != 0);
    if (GetLastError() != ERROR_NO_MORE_FILES) { FindClose(h); return false; }
    FindClose(h);
#else
    DIR *d = opendir(dir_fs);
    if (d == NULL) { return false; }
    struct dirent *de = NULL;
    while ((errno = 0, de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") != 0 && strcmp(de->d_name, "..") != 0) {
            if (!mnai_slist_push(out, de->d_name)) { closedir(d); return false; }
        }
    }
    if (errno != 0) { closedir(d); return false; }
    if (closedir(d) != 0) { return false; }
#endif
    if (out->n > 1U) { qsort(out->v, out->n, sizeof(char *), mnai_cmp_cstr); }
    return true;
}
static const char *g_mnai_self_leaf = NULL;
typedef struct { size_t depth, limit, unavailable, symlinks, sample_n; char sample[4][128]; } mnai_coverage_t;
static void mnai_cov_note(mnai_coverage_t *cov, const char *p) {
    if (cov == NULL || cov->sample_n >= 4U || p == NULL || p[0] == '\0') { return; }
    size_t pn = strlen(p);
    if (mnai_has_secret_prefix(p, pn) || mnai_is_secret_path(p)) { return; }
    size_t cp = pn < 127U ? pn : 127U;
    memcpy(cov->sample[cov->sample_n], p, cp); cov->sample[cov->sample_n][cp] = '\0'; ++cov->sample_n;
}
static void mnai_collect_ws_files(const char *rel_prefix, unsigned int depth, mnai_slist_t *files, mnai_coverage_t *coverage, const char *exclude_seg) {
    if (depth > 16U) { ++coverage->depth; mnai_cov_note(coverage, rel_prefix); return; }
    const char *dir_fs = (rel_prefix[0] == '\0') ? "." : rel_prefix;
    if (rel_prefix[0] != '\0' && (mnai_pal_is_symlink(rel_prefix) || !mnai_pal_is_dir(rel_prefix))) { ++coverage->unavailable; mnai_cov_note(coverage, rel_prefix); return; }
    mnai_slist_t names = {0};
    if (!mnai_list_dir_names(dir_fs, &names)) { mnai_slist_free(&names); ++coverage->unavailable; mnai_cov_note(coverage, dir_fs); return; }
    for (size_t i = 0U; i < names.n; ++i) {
        const char *nm = names.v[i];
        size_t nml = strlen(nm);
        if (mnai_internal_segment(nm, nml) || mnai_is_secret_seg(nm, nml)) { continue; }
        if (exclude_seg != NULL && exclude_seg[0] != '\0' && strcmp(nm, exclude_seg) == 0) { continue; }
        char child[512];
        int w = (rel_prefix[0] == '\0') ? snprintf(child, sizeof(child), "%s", nm) : snprintf(child, sizeof(child), "%s/%s", rel_prefix, nm);
        if (w > 0 && (size_t)w <= MNAI_MAX_PATH_LEN && mnai_is_secret_path(child)) { continue; }
        if (files->n >= 4096U) { coverage->limit += names.n - i; mnai_cov_note(coverage, child); break; }
        if (w > 0 && (size_t)w <= MNAI_MAX_PATH_LEN && mnai_pal_is_symlink(child)) {
            if (depth == 0U && g_mnai_self_leaf != NULL && strcmp(nm, g_mnai_self_leaf) == 0) { continue; }
            ++coverage->symlinks; mnai_cov_note(coverage, child); continue;
        }
        if (w <= 0 || (size_t)w > MNAI_MAX_PATH_LEN || mnai_is_path_denied(child) ||
            mnai_has_secret_prefix(child, (size_t)w) || !mnai_utf8_ok((const uint8_t *)child, (size_t)w)) { ++coverage->unavailable; mnai_cov_note(coverage, child); continue; }
        if (mnai_pal_is_dir(child)) { mnai_collect_ws_files(child, depth + 1U, files, coverage, exclude_seg); }
        else if (!mnai_pal_is_reg(child) || !mnai_slist_push(files, child)) { ++coverage->unavailable; mnai_cov_note(coverage, child); }
    }
    mnai_slist_free(&names);
}

/* =========================================================================
 * Bounded RFC-8259 JSON DOM Parser & Serializer
 * ========================================================================= */
static uint64_t mnai_fnv1a(const char *s, size_t n) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0U; i < n; ++i) {
        h ^= (uint64_t)(unsigned char)s[i];
        h *= 1099511628211ULL;
    }
    return h;
}
typedef enum {
    MNAI_JNULL = 0,
    MNAI_JBOOL = 1,
    MNAI_JNUM = 2,
    MNAI_JSTR = 3,
    MNAI_JARR = 4,
    MNAI_JOBJ = 5
} mnai_jtype_t;

typedef struct mnai_jval mnai_jval_t;
struct mnai_jval {
    mnai_jtype_t type;
    bool b;
    bool pem_masked;
    char *s;
    size_t n;
    mnai_jval_t **items;
    char **keys;
    bool *key_pem_masked;
    size_t cap;
};

static const mnai_jval_t g_mnai_masked_jval = {
    MNAI_JNULL, false, true, NULL, 0U, NULL, NULL, NULL, 0U
};

static void mnai_jval_free(mnai_jval_t *v) {
    if (v == NULL || v == &g_mnai_masked_jval) { return; }
    if (v->type == MNAI_JSTR || v->type == MNAI_JNUM) {
        free(v->s);
    } else if (v->type == MNAI_JARR) {
        for (size_t i = 0U; i < v->n; ++i) { mnai_jval_free(v->items[i]); }
        free(v->items);
    } else if (v->type == MNAI_JOBJ) {
        for (size_t i = 0U; i < v->n; ++i) { free(v->keys[i]); mnai_jval_free(v->items[i]); }
        free(v->keys);
        free(v->items);
        free(v->key_pem_masked);
    }
    free(v);
}
static mnai_jval_t *mnai_jval_new(mnai_jtype_t t) {
    mnai_jval_t *v = (mnai_jval_t *)calloc(1U, sizeof(mnai_jval_t));
    if (v != NULL) { v->type = t; }
    return v;
}
static bool mnai_jarr_push(mnai_jval_t *arr, mnai_jval_t *item) {
    if (arr->n == arr->cap) {
        size_t nc = (arr->cap == 0U) ? 8U : arr->cap * 2U;
        mnai_jval_t **ni = (mnai_jval_t **)realloc(arr->items, nc * sizeof(mnai_jval_t *));
        if (ni == NULL) { return false; }
        arr->items = ni; arr->cap = nc;
    }
    arr->items[arr->n++] = item;
    return true;
}
static bool mnai_jobj_put(mnai_jval_t *obj, char *key, mnai_jval_t *val) {
    if (obj->n == obj->cap) {
        size_t nc = (obj->cap == 0U) ? 8U : obj->cap * 2U;
        char **nk = (char **)realloc(obj->keys, nc * sizeof(char *));
        if (nk == NULL) { return false; }
        obj->keys = nk;
        mnai_jval_t **nv = (mnai_jval_t **)realloc(obj->items, nc * sizeof(mnai_jval_t *));
        if (nv == NULL) { return false; }
        obj->items = nv;
        bool *nm = (bool *)realloc(obj->key_pem_masked, nc * sizeof(bool));
        if (nm == NULL) { return false; }
        obj->key_pem_masked = nm;
        obj->cap = nc;
    }
    obj->keys[obj->n] = key;
    obj->items[obj->n] = val;
    obj->key_pem_masked[obj->n] = false;
    ++obj->n;
    return true;
}
static const mnai_jval_t *mnai_jobj_get(const mnai_jval_t *obj, const char *key) {
    if (obj == NULL || obj->type != MNAI_JOBJ || key == NULL) { return NULL; }
    for (size_t i = 0U; i < obj->n; ++i) {
        if (strcmp(obj->keys[i], key) == 0) { return obj->items[i]; }
    }
    return NULL;
}

typedef struct {
    const char *p;
    const char *end;
    bool reject_dups;
    bool reject_nul_esc;
    unsigned int max_depth;
    size_t nodes;
    size_t max_nodes;
} mnai_jp_t;

static void mnai_jp_ws(mnai_jp_t *jp) {
    while (jp->p < jp->end && (*jp->p == ' ' || *jp->p == '\t' || *jp->p == '\r' || *jp->p == '\n')) { ++jp->p; }
}
static bool mnai_jp_hex4(mnai_jp_t *jp, uint32_t *out) {
    if ((size_t)(jp->end - jp->p) < 4U) { return false; }
    uint32_t v = 0U;
    for (int i = 0; i < 4; ++i) {
        int h = mnai_hex_val(jp->p[i]);
        if (h < 0) { return false; }
        v = (v << 4) | (uint32_t)h;
    }
    jp->p += 4;
    *out = v;
    return true;
}
static bool mnai_jp_read_str(mnai_jp_t *jp, char **out_s, size_t *out_n) {
    if (jp->p >= jp->end || *jp->p != '"') { return false; }
    ++jp->p;
    mnai_buf_t b; mnai_buf_init(&b);
    while (jp->p < jp->end) {
        unsigned char c = (unsigned char)*jp->p++;
        if (c == '"') {
            if (b.bad) { mnai_buf_free(&b); return false; }
            if (b.d == NULL) {
                mnai_buf_put(&b, "", 0U);
                if (b.bad) { mnai_buf_free(&b); return false; }
            }
            *out_s = b.d;
            *out_n = b.n;
            return true;
        }
        if (c < 0x20U) { mnai_buf_free(&b); return false; }
        if (c == '\\') {
            if (jp->p >= jp->end) { mnai_buf_free(&b); return false; }
            char e = *jp->p++;
            if (e == '"' || e == '\\' || e == '/') { mnai_buf_putc(&b, e); }
            else if (e == 'b') { mnai_buf_putc(&b, '\b'); }
            else if (e == 'f') { mnai_buf_putc(&b, '\f'); }
            else if (e == 'n') { mnai_buf_putc(&b, '\n'); }
            else if (e == 'r') { mnai_buf_putc(&b, '\r'); }
            else if (e == 't') { mnai_buf_putc(&b, '\t'); }
            else if (e == 'u') {
                uint32_t cp = 0U;
                if (!mnai_jp_hex4(jp, &cp)) { mnai_buf_free(&b); return false; }
                if (cp >= 0xDC00U && cp <= 0xDFFFU) { mnai_buf_free(&b); return false; }
                if (cp >= 0xD800U && cp <= 0xDBFFU) {
                    if ((size_t)(jp->end - jp->p) < 2U || jp->p[0] != '\\' || jp->p[1] != 'u') { mnai_buf_free(&b); return false; }
                    jp->p += 2;
                    uint32_t lo = 0U;
                    if (!mnai_jp_hex4(jp, &lo) || lo < 0xDC00U || lo > 0xDFFFU) { mnai_buf_free(&b); return false; }
                    cp = 0x10000U + ((cp - 0xD800U) << 10) + (lo - 0xDC00U);
                }
                if (cp == 0U && jp->reject_nul_esc) { mnai_buf_free(&b); return false; }
                if (cp < 0x80U) { mnai_buf_putc(&b, (char)cp); }
                else if (cp < 0x800U) {
                    char u[2]; u[0] = (char)(0xC0U | (cp >> 6)); u[1] = (char)(0x80U | (cp & 0x3FU));
                    mnai_buf_put(&b, u, 2U);
                } else if (cp <= 0xFFFFU) {
                    char u[3]; u[0] = (char)(0xE0U | (cp >> 12)); u[1] = (char)(0x80U | ((cp >> 6) & 0x3FU)); u[2] = (char)(0x80U | (cp & 0x3FU));
                    mnai_buf_put(&b, u, 3U);
                } else {
                    char u[4]; u[0] = (char)(0xF0U | (cp >> 18)); u[1] = (char)(0x80U | ((cp >> 12) & 0x3FU)); u[2] = (char)(0x80U | ((cp >> 6) & 0x3FU)); u[3] = (char)(0x80U | (cp & 0x3FU));
                    mnai_buf_put(&b, u, 4U);
                }
            } else { mnai_buf_free(&b); return false; }
            if (b.bad) { mnai_buf_free(&b); return false; }
        } else {
            mnai_buf_putc(&b, (char)c);
            if (b.bad) { mnai_buf_free(&b); return false; }
        }
    }
    mnai_buf_free(&b);
    return false;
}
static mnai_jval_t *mnai_jp_val(mnai_jp_t *jp, unsigned int depth, bool in_meta) {
    if (depth > jp->max_depth || jp->nodes >= jp->max_nodes) { return NULL; }
    mnai_jp_ws(jp);
    if (jp->p >= jp->end) { return NULL; }
    ++jp->nodes;
    char c = *jp->p;
    if (c == '"') {
        char *s = NULL; size_t sn = 0U;
        if (!mnai_jp_read_str(jp, &s, &sn)) { return NULL; }
        mnai_jval_t *v = mnai_jval_new(MNAI_JSTR);
        if (v == NULL) { free(s); return NULL; }
        v->s = s; v->n = sn; return v;
    }
    if (c == '{') {
        ++jp->p;
        mnai_jval_t *obj = mnai_jval_new(MNAI_JOBJ);
        if (obj == NULL) { return NULL; }
        mnai_jp_ws(jp);
        if (jp->p < jp->end && *jp->p == '}') { ++jp->p; return obj; }
        size_t *dslots = NULL, dcap = 0U;
        for (;;) {
            mnai_jp_ws(jp);
            char *k = NULL; size_t kn = 0U;
            if (!mnai_jp_read_str(jp, &k, &kn)) { free(dslots); mnai_jval_free(obj); return NULL; }
            if (jp->reject_dups && !in_meta) {
                if (dcap == 0U && obj->n < 16U) {
                    for (size_t i = 0U; i < obj->n; ++i) {
                        if (strcmp(obj->keys[i], k) == 0) { free(k); mnai_jval_free(obj); return NULL; }
                    }
                } else {
                    if (dcap == 0U || (obj->n + 1U) * 2U > dcap) {
                        size_t ncap = (dcap == 0U) ? 64U : (dcap * 2U);
                        size_t *ns = (size_t *)calloc(ncap, sizeof(size_t));
                        if (ns == NULL) { free(k); free(dslots); mnai_jval_free(obj); return NULL; }
                        size_t nmask = ncap - 1U;
                        for (size_t i = 0U; i < obj->n; ++i) {
                            size_t sp = (size_t)(mnai_fnv1a(obj->keys[i], strlen(obj->keys[i])) & (uint64_t)nmask);
                            while (ns[sp] != 0U) { sp = (sp + 1U) & nmask; }
                            ns[sp] = i + 1U;
                        }
                        free(dslots); dslots = ns; dcap = ncap;
                    }
                    size_t dmask = dcap - 1U;
                    size_t sp = (size_t)(mnai_fnv1a(k, kn) & (uint64_t)dmask);
                    while (dslots[sp] != 0U) {
                        if (strcmp(obj->keys[dslots[sp] - 1U], k) == 0) { free(k); free(dslots); mnai_jval_free(obj); return NULL; }
                        sp = (sp + 1U) & dmask;
                    }
                }
            }
            mnai_jp_ws(jp);
            if (jp->p >= jp->end || *jp->p != ':') { free(k); free(dslots); mnai_jval_free(obj); return NULL; }
            ++jp->p;
            bool child_meta = in_meta || (strcmp(k, "_meta") == 0);
            mnai_jval_t *val = mnai_jp_val(jp, depth + 1U, child_meta);
            if (val == NULL || !mnai_jobj_put(obj, k, val)) { free(k); mnai_jval_free(val); free(dslots); mnai_jval_free(obj); return NULL; }
            if (dslots != NULL) {
                size_t dmask = dcap - 1U;
                size_t sp = (size_t)(mnai_fnv1a(k, kn) & (uint64_t)dmask);
                while (dslots[sp] != 0U) { sp = (sp + 1U) & dmask; }
                dslots[sp] = obj->n;
            }
            mnai_jp_ws(jp);
            if (jp->p < jp->end && *jp->p == '}') { ++jp->p; free(dslots); return obj; }
            if (jp->p >= jp->end || *jp->p != ',') { free(dslots); mnai_jval_free(obj); return NULL; }
            ++jp->p;
        }
    }
    if (c == '[') {
        ++jp->p;
        mnai_jval_t *arr = mnai_jval_new(MNAI_JARR);
        if (arr == NULL) { return NULL; }
        mnai_jp_ws(jp);
        if (jp->p < jp->end && *jp->p == ']') { ++jp->p; return arr; }
        for (;;) {
            mnai_jval_t *it = mnai_jp_val(jp, depth + 1U, in_meta);
            if (it == NULL || !mnai_jarr_push(arr, it)) { mnai_jval_free(it); mnai_jval_free(arr); return NULL; }
            mnai_jp_ws(jp);
            if (jp->p < jp->end && *jp->p == ']') { ++jp->p; return arr; }
            if (jp->p >= jp->end || *jp->p != ',') { mnai_jval_free(arr); return NULL; }
            ++jp->p;
        }
    }
    if (c == 't' && (size_t)(jp->end - jp->p) >= 4U && memcmp(jp->p, "true", 4U) == 0) {
        jp->p += 4; mnai_jval_t *v = mnai_jval_new(MNAI_JBOOL); if (v != NULL) { v->b = true; } return v;
    }
    if (c == 'f' && (size_t)(jp->end - jp->p) >= 5U && memcmp(jp->p, "false", 5U) == 0) {
        jp->p += 5; mnai_jval_t *v = mnai_jval_new(MNAI_JBOOL); if (v != NULL) { v->b = false; } return v;
    }
    if (c == 'n' && (size_t)(jp->end - jp->p) >= 4U && memcmp(jp->p, "null", 4U) == 0) {
        jp->p += 4; return mnai_jval_new(MNAI_JNULL);
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        const char *st = jp->p;
        if (*jp->p == '-') { ++jp->p; }
        if (jp->p >= jp->end || *jp->p < '0' || *jp->p > '9') { return NULL; }
        if (*jp->p == '0') { ++jp->p; }
        else { while (jp->p < jp->end && *jp->p >= '0' && *jp->p <= '9') { ++jp->p; } }
        if (jp->p < jp->end && *jp->p == '.') {
            ++jp->p;
            if (jp->p >= jp->end || *jp->p < '0' || *jp->p > '9') { return NULL; }
            while (jp->p < jp->end && *jp->p >= '0' && *jp->p <= '9') { ++jp->p; }
        }
        if (jp->p < jp->end && (*jp->p == 'e' || *jp->p == 'E')) {
            ++jp->p;
            if (jp->p < jp->end && (*jp->p == '+' || *jp->p == '-')) { ++jp->p; }
            if (jp->p >= jp->end || *jp->p < '0' || *jp->p > '9') { return NULL; }
            while (jp->p < jp->end && *jp->p >= '0' && *jp->p <= '9') { ++jp->p; }
        }
        size_t nn = (size_t)(jp->p - st);
        mnai_jval_t *v = mnai_jval_new(MNAI_JNUM);
        if (v == NULL) { return NULL; }
        v->s = mnai_strndup(st, nn);
        if (v->s == NULL) { free(v); return NULL; }
        v->n = nn;
        return v;
    }
    return NULL;
}
static mnai_jval_t *mnai_json_parse_ex(const char *src, size_t len, bool reject_dups, bool reject_nul_esc, unsigned int max_depth) {
    if (src == NULL) { return NULL; }
    mnai_jp_t jp;
    jp.p = src;
    jp.end = src + len;
    jp.reject_dups = reject_dups;
    jp.reject_nul_esc = reject_nul_esc;
    jp.max_depth = max_depth;
    jp.nodes = 0U;
    jp.max_nodes = 1000000U;
    mnai_jval_t *v = mnai_jp_val(&jp, 0U, false);
    if (v == NULL) { return NULL; }
    mnai_jp_ws(&jp);
    if (jp.p != jp.end) { mnai_jval_free(v); return NULL; }
    return v;
}
static bool mnai_jval_to_u64(const mnai_jval_t *v, uint64_t *out) {
    if (v == NULL || v->type != MNAI_JNUM || v->s == NULL) { return false; }
    return mnai_parse_u64(v->s, out);
}
static bool mnai_jval_is_valid_id(const mnai_jval_t *v, char out_id[64]) {
    if (v == NULL || v->type == MNAI_JNULL) { memcpy(out_id, "null", 5U); return true; }
    if (v->type == MNAI_JSTR) {
        mnai_buf_t b; mnai_buf_init(&b);
        mnai_buf_putc(&b, '"'); mnai_buf_json_esc(&b, v->s, v->n); mnai_buf_putc(&b, '"');
        if (b.bad || b.n >= 64U) { mnai_buf_free(&b); memcpy(out_id, "null", 5U); return false; }
        memcpy(out_id, b.d, b.n + 1U); mnai_buf_free(&b); return true;
    }
    if (v->type == MNAI_JNUM && v->n > 0U && v->n < 64U) {
        size_t i = (v->s[0] == '-') ? 1U : 0U;
        if (i >= v->n) { memcpy(out_id, "null", 5U); return false; }
        for (; i < v->n; ++i) { if (v->s[i] < '0' || v->s[i] > '9') { memcpy(out_id, "null", 5U); return false; } }
        errno = 0; char *ep = NULL; (void)strtoll(v->s, &ep, 10);
        if (errno != 0 || ep != v->s + v->n) { memcpy(out_id, "null", 5U); return false; }
        memcpy(out_id, v->s, v->n + 1U); return true;
    }
    memcpy(out_id, "null", 5U); return false;
}
static unsigned int mnai_jval_secret_kinds(const mnai_jval_t *v) {
    if (v == NULL) { return 0U; }
    unsigned int k = v->pem_masked ? MNAI_SEC_PEM : 0U;
    if (v->type == MNAI_JSTR && v->s != NULL) { k |= mnai_secret_kinds_in(v->s, v->n); }
    else if (v->type == MNAI_JARR) {
        for (size_t i = 0U; i < v->n; ++i) { k |= mnai_jval_secret_kinds(v->items[i]); }
    } else if (v->type == MNAI_JOBJ) {
        for (size_t i = 0U; i < v->n; ++i) {
            if (v->key_pem_masked != NULL && v->key_pem_masked[i]) { k |= MNAI_SEC_PEM; }
            k |= mnai_secret_kinds_in(v->keys[i], strlen(v->keys[i]));
            k |= mnai_jval_secret_kinds(v->items[i]);
        }
    }
    return k;
}
static bool mnai_jval_has_secret(const mnai_jval_t *v) {
    if (v == NULL) { return false; }
    if (v->pem_masked) { return true; }
    if (v->type == MNAI_JSTR) { return v->s != NULL && mnai_secret_kinds_in(v->s, v->n) != 0U; }
    if (v->type == MNAI_JARR) {
        for (size_t i = 0U; i < v->n; ++i) { if (mnai_jval_has_secret(v->items[i])) { return true; } }
    } else if (v->type == MNAI_JOBJ) {
        for (size_t i = 0U; i < v->n; ++i) {
            if ((v->key_pem_masked != NULL && v->key_pem_masked[i]) ||
                mnai_secret_kinds_in(v->keys[i], strlen(v->keys[i])) != 0U ||
                mnai_jval_has_secret(v->items[i])) { return true; }
        }
    }
    return false;
}
static void mnai_jval_mark_pem(mnai_jval_t *v, bool *io_pem) {
    if (v == NULL || io_pem == NULL) { return; }
    if (v->type == MNAI_JSTR) {
        bool was = *io_pem;
        bool has_hdr = (v->s != NULL) && (mnai_has_pair(v->s, v->n, "-----BE", "GIN ") || mnai_has_pair(v->s, v->n, "PRIV", "ATE KEY"));
        *io_pem = mnai_pem_line_leaves_open(v->s, v->n, was);
        if (was || has_hdr) { v->pem_masked = true; }
        return;
    }
    if (v->type == MNAI_JNULL || v->type == MNAI_JBOOL || v->type == MNAI_JNUM) {
        if (*io_pem) { v->pem_masked = true; }
        return;
    }
    if (v->type == MNAI_JARR) {
        bool was_entry = *io_pem;
        bool all_masked = was_entry;
        for (size_t i = 0U; i < v->n; ++i) {
            mnai_jval_mark_pem(v->items[i], io_pem);
            if (v->items[i] == NULL || !v->items[i]->pem_masked) { all_masked = false; }
        }
        if (all_masked) { v->pem_masked = true; }
        return;
    }
    if (v->type == MNAI_JOBJ) {
        bool was_entry = *io_pem;
        bool all_masked = was_entry;
        for (size_t i = 0U; i < v->n; ++i) {
            bool kwas = *io_pem;
            size_t kn = strlen(v->keys[i]);
            bool khdr = mnai_has_pair(v->keys[i], kn, "-----BE", "GIN ") || mnai_has_pair(v->keys[i], kn, "PRIV", "ATE KEY");
            *io_pem = mnai_pem_line_leaves_open(v->keys[i], kn, kwas);
            bool km = (kwas || khdr);
            if (v->key_pem_masked != NULL && km) { v->key_pem_masked[i] = true; }
            if (!km) { all_masked = false; }
            mnai_jval_mark_pem(v->items[i], io_pem);
            if (v->items[i] == NULL || !v->items[i]->pem_masked) { all_masked = false; }
        }
        if (all_masked) { v->pem_masked = true; }
    }
}
static void mnai_jval_write_json_pem(const mnai_jval_t *v, mnai_buf_t *out, bool redact, bool *io_pem, bool *was_red, mnai_sec_info_t *sec_info) {
    if (v == NULL) { mnai_buf_puts(out, "null"); return; }
    if (v->type == MNAI_JNULL) {
        if (redact && ((io_pem != NULL && *io_pem) || v->pem_masked)) {
            if (was_red != NULL) { *was_red = true; }
            mnai_sec_note_line(sec_info, MNAI_SEC_PEM, 0ULL);
            mnai_buf_puts(out, "\"[REDACTED]\"");
            return;
        }
        mnai_buf_puts(out, "null");
        return;
    }
    if (v->type == MNAI_JBOOL) {
        if (redact && ((io_pem != NULL && *io_pem) || v->pem_masked)) {
            if (was_red != NULL) { *was_red = true; }
            mnai_sec_note_line(sec_info, MNAI_SEC_PEM, 0ULL);
            mnai_buf_puts(out, "\"[REDACTED]\"");
            return;
        }
        mnai_buf_puts(out, v->b ? "true" : "false");
        return;
    }
    if (v->type == MNAI_JNUM) {
        if (redact && ((io_pem != NULL && *io_pem) || v->pem_masked)) {
            if (was_red != NULL) { *was_red = true; }
            mnai_sec_note_line(sec_info, MNAI_SEC_PEM, 0ULL);
            mnai_buf_puts(out, "\"[REDACTED]\"");
            return;
        }
        mnai_buf_put(out, v->s, v->n);
        return;
    }
    if (v->type == MNAI_JSTR) {
        mnai_buf_putc(out, '"');
        if (redact) {
            bool pem_before = (io_pem != NULL && *io_pem) || v->pem_masked;
            if (io_pem != NULL && v->s != NULL) { *io_pem = mnai_pem_line_leaves_open(v->s, v->n, *io_pem); }
            unsigned int k = (v->s != NULL) ? mnai_secret_kinds_in(v->s, v->n) : 0U;
            if (pem_before) { k |= MNAI_SEC_PEM; }
            if (k != 0U) {
                if (was_red != NULL) { *was_red = true; }
                mnai_sec_note_line(sec_info, k, 0ULL);
                mnai_buf_puts(out, "[REDACTED]");
                mnai_buf_putc(out, '"');
                return;
            }
        }
        if (v->s != NULL) { mnai_buf_json_esc(out, v->s, v->n); }
        mnai_buf_putc(out, '"');
        return;
    }
    if (v->type == MNAI_JARR) {
        if (redact && v->pem_masked) {
            if (was_red != NULL) { *was_red = true; }
            mnai_sec_note_line(sec_info, MNAI_SEC_PEM, 0ULL);
        }
        mnai_buf_putc(out, '[');
        for (size_t i = 0U; i < v->n; ++i) {
            if (i > 0U) { mnai_buf_putc(out, ','); }
            mnai_jval_write_json_pem(v->items[i], out, redact, io_pem, was_red, sec_info);
        }
        mnai_buf_putc(out, ']');
        return;
    }
    if (v->type == MNAI_JOBJ) {
        if (redact && v->pem_masked) {
            if (was_red != NULL) { *was_red = true; }
            mnai_sec_note_line(sec_info, MNAI_SEC_PEM, 0ULL);
        }
        mnai_buf_putc(out, '{');
        size_t emitted = 0U;
        bool has_red_key = false;
        for (size_t i = 0U; i < v->n; ++i) {
            size_t kn = strlen(v->keys[i]);
            bool kpem = (io_pem != NULL && *io_pem) || (v->key_pem_masked != NULL && v->key_pem_masked[i]);
            if (redact && io_pem != NULL) { *io_pem = mnai_pem_line_leaves_open(v->keys[i], kn, *io_pem); }
            unsigned int kk = redact ? mnai_secret_kinds_in(v->keys[i], kn) : 0U;
            if (redact && kpem) { kk |= MNAI_SEC_PEM; }
            if (kk != 0U) {
                if (was_red != NULL) { *was_red = true; }
                mnai_sec_note_line(sec_info, kk, 0ULL);
                if (has_red_key) {
                    mnai_buf_t disc; mnai_buf_init(&disc);
                    mnai_jval_write_json_pem(v->items[i], &disc, redact, io_pem, was_red, sec_info);
                    mnai_buf_free(&disc);
                    continue;
                }
                has_red_key = true;
            }
            if (emitted++ > 0U) { mnai_buf_putc(out, ','); }
            mnai_buf_putc(out, '"');
            if (kk != 0U) {
                mnai_buf_puts(out, "[REDACTED]");
            } else {
                mnai_buf_json_esc(out, v->keys[i], kn);
            }
            mnai_buf_puts(out, "\":");
            mnai_jval_write_json_pem(v->items[i], out, redact, io_pem, was_red, sec_info);
        }
        mnai_buf_putc(out, '}');
    }
}
static void mnai_jval_write_json_ex(const mnai_jval_t *v, mnai_buf_t *out, bool redact, bool force_pem_red, bool *was_red, mnai_sec_info_t *sec_info) {
    bool pem = force_pem_red;
    mnai_jval_write_json_pem(v, out, redact, &pem, was_red, sec_info);
}
static void mnai_jval_scalar_str(const mnai_jval_t *v, mnai_buf_t *out) {
    if (v == NULL) { mnai_buf_puts(out, "null"); return; }
    if (v->pem_masked) { mnai_buf_puts(out, "[REDACTED]"); return; }
    if (v->type == MNAI_JNULL) { mnai_buf_puts(out, "null"); return; }
    if (v->type == MNAI_JBOOL) { mnai_buf_puts(out, v->b ? "true" : "false"); return; }
    if (v->type == MNAI_JNUM || v->type == MNAI_JSTR) {
        if (v->type == MNAI_JSTR && v->s != NULL && mnai_secret_kinds_in(v->s, v->n) != 0U) {
            mnai_buf_puts(out, "[REDACTED]");
            return;
        }
        if (v->s != NULL) { mnai_buf_put(out, v->s, v->n); }
        return;
    }
    mnai_jval_write_json_ex(v, out, true, v->pem_masked, NULL, NULL);
}

/* =========================================================================
 * Workspace Read (Single & Batched reads[] under shared 64 KiB cap)
 * ========================================================================= */
static int mnai_op_read_range_ex(const char *rel, uint64_t start_line, uint64_t end_line, size_t max_out_bytes, const char *opt_id, mnai_buf_t *jb, bool *out_red, size_t *out_used_bytes) {
    if (out_red != NULL) { *out_red = false; }
    if (out_used_bytes != NULL) { *out_used_bytes = 0U; }
    if (mnai_is_path_denied(rel) || mnai_is_internal_rel(rel) || mnai_has_symlink(rel) || mnai_has_secret_prefix(rel, strlen(rel))) { return -2; }
    bool ranged = (start_line > 0ULL || end_line > 0ULL);
    uint64_t eff_start = (start_line > 0ULL) ? start_line : 1ULL;
    if (ranged && end_line > 0ULL && end_line < eff_start) { return -2; }
    errno = 0;
    size_t n = 0U;
    size_t max_raw = ranged ? MNAI_MAX_SEARCH_BYTES : max_out_bytes;
    bool pol_deny = false;
    uint8_t *raw = mnai_raw_read_nofollow_ex(rel, max_raw, &n, &pol_deny);
    if (raw == NULL) { return pol_deny ? -2 : (errno == EFBIG ? -15 : -1); }
    if (memchr(raw, 0, n) != NULL || !mnai_utf8_ok(raw, n)) { free(raw); return -1; }
    char hx[65]; mnai_sha256_hex(raw, n, hx);
    bool file_red = mnai_raw_buf_has_secret((const char *)raw, n, false);
    if (!ranged) {
        mnai_buf_t red; mnai_buf_init(&red); bool was_red = false; size_t lines = 0U;
        mnai_sec_info_t sinfo; memset(&sinfo, 0, sizeof(sinfo));
        mnai_redact_bytes_ex((const char *)raw, n, &was_red, &lines, &sinfo, &red);
        free(raw);
        if (red.bad) { mnai_buf_free(&red); return -1; }
        if (red.n > max_out_bytes) { mnai_buf_free(&red); return -15; }
        mnai_buf_puts(jb, "{\"status\":\"ALLOW\"");
        if (opt_id != NULL && opt_id[0] != '\0') { mnai_buf_puts(jb, ",\"id\":\""); mnai_buf_json_esc(jb, opt_id, strlen(opt_id)); mnai_buf_putc(jb, '"'); }
        mnai_buf_puts(jb, ",\"path\":\""); mnai_buf_json_esc(jb, rel, strlen(rel));
        mnai_buf_puts(jb, "\",\"content\":\""); mnai_buf_json_esc(jb, red.d != NULL ? red.d : "", red.n);
        mnai_buf_puts(jb, "\",\"lines\":"); mnai_buf_u64(jb, (uint64_t)lines);
        mnai_buf_puts(jb, ",\"bytes\":"); mnai_buf_u64(jb, (uint64_t)n);
        mnai_buf_puts(jb, was_red ? ",\"redacted\":true" : ",\"redacted\":false");
        if (was_red) { mnai_append_sec_meta(jb, &sinfo); }
        mnai_buf_puts(jb, ",\"sha256\":\""); mnai_buf_puts(jb, (was_red || file_red) ? "[REDACTED]" : hx); mnai_buf_puts(jb, "\"}");
        if (out_red != NULL) { *out_red = was_red; }
        if (out_used_bytes != NULL) { *out_used_bytes = red.n; }
        mnai_buf_free(&red);
        return jb->bad ? -1 : 0;
    }
    mnai_buf_t red; mnai_buf_init(&red); bool in_pem = false, was_red = false;
    mnai_sec_info_t sinfo; memset(&sinfo, 0, sizeof(sinfo));
    uint64_t total_lines = 0ULL, ret_lines = 0ULL, actual_end = 0ULL; size_t slice_bytes = 0U;
    for (size_t pos = 0U; pos < n;) {
        size_t e = pos; while (e < n && raw[e] != '\n') { ++e; }
        if (e < n && raw[e] == '\n') { ++e; }
        ++total_lines; size_t lbytes = e - pos;
        bool in_range = (total_lines >= eff_start) && (end_line == 0ULL || total_lines <= end_line);
        if (in_range) {
            if (slice_bytes + lbytes > max_out_bytes) { free(raw); mnai_buf_free(&red); return -15; }
            slice_bytes += lbytes;
            mnai_redact_line_ex((const char *)raw + pos, lbytes, total_lines, &in_pem, &was_red, &sinfo, &red);
            if (red.n > max_out_bytes) { free(raw); mnai_buf_free(&red); return -15; }
            ++ret_lines; actual_end = total_lines;
        } else {
            size_t bn = lbytes; while (bn > 0U && (raw[pos + bn - 1U] == '\n' || raw[pos + bn - 1U] == '\r')) { --bn; }
            if (in_pem || mnai_has_pair((const char *)raw + pos, bn, "-----BE", "GIN ") ||
                mnai_has_pair((const char *)raw + pos, bn, "PRIV", "ATE KEY") ||
                mnai_secret_kinds_in((const char *)raw + pos, bn) != 0U) {
                file_red = true;
            }
            in_pem = mnai_pem_line_leaves_open((const char *)raw + pos, bn, in_pem);
            if (in_pem) { file_red = true; }
        }
        pos = e;
    }
    free(raw);
    if (red.bad) { mnai_buf_free(&red); return -1; }
    mnai_buf_puts(jb, "{\"status\":\"ALLOW\"");
    if (opt_id != NULL && opt_id[0] != '\0') { mnai_buf_puts(jb, ",\"id\":\""); mnai_buf_json_esc(jb, opt_id, strlen(opt_id)); mnai_buf_putc(jb, '"'); }
    mnai_buf_puts(jb, ",\"path\":\""); mnai_buf_json_esc(jb, rel, strlen(rel));
    mnai_buf_puts(jb, "\",\"content\":\""); mnai_buf_json_esc(jb, red.d != NULL ? red.d : "", red.n);
    mnai_buf_puts(jb, "\",\"lines\":"); mnai_buf_u64(jb, ret_lines);
    mnai_buf_puts(jb, ",\"total_lines\":"); mnai_buf_u64(jb, total_lines);
    mnai_buf_puts(jb, ",\"start_line\":"); mnai_buf_u64(jb, eff_start);
    mnai_buf_puts(jb, ",\"end_line\":"); mnai_buf_u64(jb, actual_end);
    mnai_buf_puts(jb, ",\"bytes\":"); mnai_buf_u64(jb, (uint64_t)slice_bytes);
    mnai_buf_puts(jb, ",\"total_bytes\":"); mnai_buf_u64(jb, (uint64_t)n);
    mnai_buf_puts(jb, was_red ? ",\"redacted\":true" : ",\"redacted\":false");
    if (was_red) { mnai_append_sec_meta(jb, &sinfo); }
    mnai_buf_puts(jb, ",\"sha256\":\""); mnai_buf_puts(jb, (was_red || file_red) ? "[REDACTED]" : hx); mnai_buf_puts(jb, "\"}");
    if (out_red != NULL) { *out_red = was_red; }
    if (out_used_bytes != NULL) { *out_used_bytes = red.n; }
    mnai_buf_free(&red);
    return jb->bad ? -1 : 0;
}
static int mnai_op_read_range(const char *rel, uint64_t start_line, uint64_t end_line, mnai_buf_t *jb) {
    return mnai_op_read_range_ex(rel, start_line, end_line, MNAI_MAX_READ_BYTES, NULL, jb, NULL, NULL);
}

typedef struct {
    const char *id;
    const char *path;
    uint64_t start_line;
    uint64_t end_line;
} mnai_read_req_t;
static int mnai_op_read_batch(const mnai_read_req_t *reqs, size_t n_reqs, mnai_buf_t *jb) {
    if (reqs == NULL || n_reqs == 0U || n_reqs > MNAI_MAX_BATCH_ITEMS) { return -2; }
    size_t non_secret_cnt = 0U;
    for (size_t i = 0U; i < n_reqs; ++i) {
        const char *p = reqs[i].path;
        if (p == NULL || mnai_is_escape_only(p) || mnai_is_internal_rel(p) || mnai_has_secret_prefix(p, strlen(p))) {
            return -2;
        }
        if (!mnai_is_secret_path(p)) {
            ++non_secret_cnt;
            if (mnai_has_symlink(p)) { return -2; }
        }
        uint64_t es = (reqs[i].start_line > 0ULL) ? reqs[i].start_line : 1ULL;
        if ((reqs[i].start_line > 0ULL || reqs[i].end_line > 0ULL) && reqs[i].end_line > 0ULL && reqs[i].end_line < es) {
            return -2;
        }
    }
    if (non_secret_cnt == 0U) { return -2; }
    mnai_buf_t items; mnai_buf_init(&items);
    size_t used_budget = 0U, ok_cnt = 0U, denied_cnt = 0U, err_cnt = 0U;
    bool truncated = false, any_red = false;
    for (size_t i = 0U; i < n_reqs; ++i) {
        if (i > 0U) { mnai_buf_putc(&items, ','); }
        if (mnai_is_secret_path(reqs[i].path)) {
            ++denied_cnt;
            mnai_buf_puts(&items, "{\"status\":\"DENY\"");
            if (reqs[i].id != NULL && reqs[i].id[0] != '\0') { mnai_buf_puts(&items, ",\"id\":\""); mnai_buf_json_esc(&items, reqs[i].id, strlen(reqs[i].id)); mnai_buf_putc(&items, '"'); }
            mnai_buf_puts(&items, ",\"path\":\""); mnai_buf_json_esc(&items, reqs[i].path, strlen(reqs[i].path));
            mnai_buf_puts(&items, "\",\"reason\":\"secret_path_denied\"}");
            continue;
        }
        size_t rem = (used_budget < MNAI_MAX_READ_BYTES) ? (MNAI_MAX_READ_BYTES - used_budget) : 0U;
        if (rem == 0U) {
            truncated = true;
            mnai_buf_puts(&items, "{\"status\":\"TRUNCATED\"");
            if (reqs[i].id != NULL && reqs[i].id[0] != '\0') { mnai_buf_puts(&items, ",\"id\":\""); mnai_buf_json_esc(&items, reqs[i].id, strlen(reqs[i].id)); mnai_buf_putc(&items, '"'); }
            mnai_buf_puts(&items, ",\"path\":\""); mnai_buf_json_esc(&items, reqs[i].path, strlen(reqs[i].path));
            mnai_buf_puts(&items, "\",\"reason\":\"shared_64kib_cap\"}");
            continue;
        }
        mnai_buf_t one; mnai_buf_init(&one);
        bool rred = false; size_t rused = 0U;
        int rc = mnai_op_read_range_ex(reqs[i].path, reqs[i].start_line, reqs[i].end_line, rem, reqs[i].id, &one, &rred, &rused);
        if (rc == -2) {
            mnai_buf_free(&one);
            mnai_buf_free(&items);
            return -2;
        }
        size_t reserve = 260U + (n_reqs - 1U - i) * 360U;
        if (rc == 0 && !one.bad) {
            if (items.n + one.n + reserve > MNAI_MAX_READ_BYTES) {
                truncated = true;
                mnai_buf_puts(&items, "{\"status\":\"TRUNCATED\"");
                if (reqs[i].id != NULL && reqs[i].id[0] != '\0') { mnai_buf_puts(&items, ",\"id\":\""); mnai_buf_json_esc(&items, reqs[i].id, strlen(reqs[i].id)); mnai_buf_putc(&items, '"'); }
                mnai_buf_puts(&items, ",\"path\":\""); mnai_buf_json_esc(&items, reqs[i].path, strlen(reqs[i].path));
                mnai_buf_puts(&items, "\",\"reason\":\"shared_64kib_cap\"}");
            } else {
                mnai_buf_put(&items, one.d, one.n);
                used_budget += rused;
                if (rred) { any_red = true; }
                ++ok_cnt;
            }
        } else if (rc == -15) {
            truncated = true;
            mnai_buf_puts(&items, "{\"status\":\"TRUNCATED\"");
            if (reqs[i].id != NULL && reqs[i].id[0] != '\0') { mnai_buf_puts(&items, ",\"id\":\""); mnai_buf_json_esc(&items, reqs[i].id, strlen(reqs[i].id)); mnai_buf_putc(&items, '"'); }
            mnai_buf_puts(&items, ",\"path\":\""); mnai_buf_json_esc(&items, reqs[i].path, strlen(reqs[i].path));
            mnai_buf_puts(&items, "\",\"reason\":\"shared_64kib_cap\"}");
        } else {
            ++err_cnt;
            mnai_buf_puts(&items, "{\"status\":\"NOT_FOUND\"");
            if (reqs[i].id != NULL && reqs[i].id[0] != '\0') { mnai_buf_puts(&items, ",\"id\":\""); mnai_buf_json_esc(&items, reqs[i].id, strlen(reqs[i].id)); mnai_buf_putc(&items, '"'); }
            mnai_buf_puts(&items, ",\"path\":\""); mnai_buf_json_esc(&items, reqs[i].path, strlen(reqs[i].path));
            mnai_buf_puts(&items, "\",\"reason\":\"io_or_not_found\"}");
        }
        mnai_buf_free(&one);
    }
    if (items.bad) { mnai_buf_free(&items); return -1; }
    mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"batch\":true,\"read_count\":"); mnai_buf_u64(jb, (uint64_t)n_reqs);
    mnai_buf_puts(jb, ",\"ok_count\":"); mnai_buf_u64(jb, (uint64_t)ok_cnt);
    mnai_buf_puts(jb, ",\"denied_count\":"); mnai_buf_u64(jb, (uint64_t)denied_cnt);
    mnai_buf_puts(jb, ",\"error_count\":"); mnai_buf_u64(jb, (uint64_t)err_cnt);
    mnai_buf_puts(jb, truncated ? ",\"truncated\":true" : ",\"truncated\":false");
    mnai_buf_puts(jb, any_red ? ",\"redacted\":true" : ",\"redacted\":false");
    if (truncated) { mnai_buf_puts(jb, ",\"hint\":\"Shared 64 KiB batch cap reached: narrow start_line/end_line or split reads[].\""); }
    mnai_buf_puts(jb, ",\"results\":["); mnai_buf_put(jb, items.d, items.n); mnai_buf_puts(jb, "]}");
    mnai_buf_free(&items);
    return jb->bad ? -1 : 0;
}

/* =========================================================================
 * Streaming Search (patterns[], count_only, context_lines 0..20, fast-path) & List
 * ========================================================================= */
static void mnai_page_key(const char *snapshot, uint64_t skip, char key[96]) {
    char data[96], digest[65];
    (void)snprintf(data, sizeof(data), "%s:%llu", snapshot, (unsigned long long)skip);
    mnai_sha256_hex((const uint8_t *)data, strlen(data), digest);
    (void)snprintf(key, 96U, "%s:%llu", digest, (unsigned long long)skip);
}
#ifdef _WIN32
typedef struct { HANDLE h; uint64_t expected; uint64_t got; } mnai_sfile_t;
static int mnai_sopen(const char *p, size_t max_sz, mnai_sfile_t *sf) {
    sf->h = INVALID_HANDLE_VALUE; sf->expected = 0ULL; sf->got = 0ULL;
    HANDLE h = mnai_win_open_reg_nofollow(p, (uint64_t)max_sz, &sf->expected);
    if (h == INVALID_HANDLE_VALUE) { return -1; }
    sf->h = h; return 0;
}
static int mnai_sread(mnai_sfile_t *sf, uint8_t *buf, size_t cap, size_t *out_n) {
    DWORD want = (cap > 65536U) ? 65536U : (DWORD)cap;
    DWORD got = 0U;
    if (!ReadFile(sf->h, buf, want, &got, NULL)) { return -1; }
    sf->got += (uint64_t)got;
    if (sf->got > sf->expected) { return -1; }
    *out_n = (size_t)got; return 0;
}
static bool mnai_sclose_ok(mnai_sfile_t *sf) {
    uint8_t extra = 0U; DWORD got = 0U;
    bool ok = sf->got == sf->expected && ReadFile(sf->h, &extra, 1U, &got, NULL) != 0 && got == 0U;
    CloseHandle(sf->h); sf->h = INVALID_HANDLE_VALUE; return ok;
}
#else
typedef struct { int fd; uint64_t expected; uint64_t got; } mnai_sfile_t;
static int mnai_sopen(const char *p, size_t max_sz, mnai_sfile_t *sf) {
    sf->fd = -1; sf->expected = 0ULL; sf->got = 0ULL;
    if (mnai_has_symlink(p)) { return -1; }
    int fd = mnai_open_rel_nofollow(p, O_RDONLY | O_NONBLOCK);
    if (fd < 0) { return -1; }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || (uint64_t)st.st_size > (uint64_t)max_sz) { close(fd); return -1; }
    sf->fd = fd; sf->expected = (uint64_t)st.st_size; return 0;
}
static int mnai_sread(mnai_sfile_t *sf, uint8_t *buf, size_t cap, size_t *out_n) {
    for (;;) {
        ssize_t r = read(sf->fd, buf, cap);
        if (r < 0 && errno == EINTR) { continue; }
        if (r < 0) { return -1; }
        sf->got += (uint64_t)r;
        if (sf->got > sf->expected) { return -1; }
        *out_n = (size_t)r; return 0;
    }
}
static bool mnai_sclose_ok(mnai_sfile_t *sf) {
    uint8_t extra = 0U;
    bool ok = sf->got == sf->expected && read(sf->fd, &extra, 1U) == 0;
    close(sf->fd); sf->fd = -1; return ok;
}
#endif
static int mnai_norm_scope_path(const char *rel_in, char out_p[256], bool *out_is_file) {
    out_p[0] = '\0'; *out_is_file = false;
    if (rel_in == NULL || rel_in[0] == '\0' || strcmp(rel_in, ".") == 0) { return 0; }
    if (strchr(rel_in, '\\')) { return -2; }
    size_t dn = strlen(rel_in);
    while (dn > 0U && rel_in[dn - 1U] == '/') { --dn; }
    if (dn == 0U || dn >= 256U) { return -2; }
    memcpy(out_p, rel_in, dn); out_p[dn] = '\0';
    if (!strcmp(out_p, ".")) { out_p[0] = '\0'; return 0; }
    if (mnai_is_path_denied(out_p) || mnai_is_internal_rel(out_p) || mnai_has_symlink(out_p) || mnai_has_secret_prefix(out_p, dn) || !mnai_utf8_ok((const uint8_t *)out_p, dn)) { return -2; }
    if (mnai_pal_is_reg(out_p)) { *out_is_file = true; return 0; }
    if (mnai_pal_is_dir(out_p)) { return 0; }
    return -2;
}

typedef struct {
    size_t line;
    size_t pat_idx;
    char *snip;
    size_t snlen;
    char **before;
    size_t before_n;
    char **after;
    size_t after_n;
} mnai_fhit_t;
static void mnai_fhit_free(mnai_fhit_t *h) {
    free(h->snip);
    for (size_t i = 0U; i < h->before_n; ++i) { free(h->before[i]); }
    free(h->before);
    for (size_t i = 0U; i < h->after_n; ++i) { free(h->after[i]); }
    free(h->after);
    memset(h, 0, sizeof(*h));
}
static char *mnai_clip_utf8_line(const char *s, size_t n, size_t match_pos, size_t match_len, size_t *out_len) {
    if (match_pos > n) { match_pos = n; }
    if (match_len > n - match_pos) { match_len = n - match_pos; }
    size_t eff_mlen = (match_len > 200U) ? 200U : match_len;
    size_t start = 0U;
    if (match_pos + eff_mlen > 200U) { start = (match_pos > 48U) ? (match_pos - 48U) : 0U; }
    while (start < match_pos && ((unsigned char)s[start] & 0xC0U) == 0x80U) { ++start; }
    size_t last = start + 200U;
    if (last < match_pos + eff_mlen) { last = match_pos + eff_mlen; }
    if (last - start > 256U) { last = start + 256U; }
    if (last > n) { last = n; }
    while (last > start && last < n && ((unsigned char)s[last] & 0xC0U) == 0x80U) { --last; }
    size_t slen = last - start;
    bool trunc_right = (n > 200U && last < n);
    char *cp = (char *)malloc(slen + (trunc_right ? 3U : 0U) + 1U);
    if (cp == NULL) {
        if (out_len != NULL) { *out_len = 0U; }
        return NULL;
    }
    if (slen > 0U) { memcpy(cp, s + start, slen); }
    if (trunc_right) {
        memcpy(cp + slen, "...", 3U);
        slen += 3U;
    }
    cp[slen] = '\0';
    if (out_len != NULL) { *out_len = slen; }
    return cp;
}

typedef struct {
    const char *const *pats;
    const size_t *plens;
    size_t n_pats;
    const char *rel_dir;
    const char *cursor;
    const char *include_glob;
    const char *exclude_glob;
    const char *const *exts;
    size_t n_exts;
    bool compact;
    bool count_only;
    bool include_total_count;
    bool ignore_case;
    bool whole_word;
    bool regex;
    bool group_matches;
    unsigned int ctx_lines;
    const char *id;
} mnai_search_req_t;

static bool mnai_glob_match_raw(const char *pat, const char *str) {
    if (pat == NULL || str == NULL) { return false; }
    size_t pn = strlen(pat), sn = strlen(str);
    if (pn > 256U) { return false; }
    bool cur[258], nxt[258];
    memset(cur, 0, (pn + 1U) * sizeof(bool));
    cur[0] = true;
    for (size_t i = 0U; i < pn; ++i) {
        if (cur[i] && pat[i] == '*') {
            if (i + 1U < pn && pat[i + 1U] == '*') {
                cur[i + 2U] = true;
                if (i + 2U < pn && pat[i + 2U] == '/') { cur[i + 3U] = true; }
            } else {
                cur[i + 1U] = true;
            }
        }
    }
    for (size_t si = 0U; si < sn; ++si) {
        char c = str[si];
        memset(nxt, 0, (pn + 1U) * sizeof(bool));
        bool any = false;
        for (size_t i = 0U; i < pn; ++i) {
            if (!cur[i]) { continue; }
            if (pat[i] == '*') {
                if (i + 1U < pn && pat[i + 1U] == '*') { nxt[i] = true; any = true; }
                else if (c != '/') { nxt[i] = true; any = true; }
            } else if (pat[i] == '?') {
                if (c != '/') { nxt[i + 1U] = true; any = true; }
            } else if (pat[i] == c) {
                nxt[i + 1U] = true; any = true;
            }
        }
        if (!any) { return false; }
        for (size_t i = 0U; i < pn; ++i) {
            if (nxt[i] && pat[i] == '*') {
                if (i + 1U < pn && pat[i + 1U] == '*') {
                    nxt[i + 2U] = true;
                    /* Component-boundary globstar: only skip double-star-slash right after slash */
                    if (c == '/' && i + 2U < pn && pat[i + 2U] == '/') { nxt[i + 3U] = true; }
                } else {
                    nxt[i + 1U] = true;
                }
            }
        }
        memcpy(cur, nxt, (pn + 1U) * sizeof(bool));
    }
    return cur[pn];
}
static bool mnai_glob_match_one(const char *pat, const char *path) {
    if (pat == NULL || pat[0] == '\0') { return true; }
    if (path == NULL) { return false; }
    if (strchr(pat, '/') == NULL) {
        const char *sl = strrchr(path, '/');
        const char *base = (sl != NULL) ? (sl + 1) : path;
        return mnai_glob_match_raw(pat, base);
    }
    return mnai_glob_match_raw(pat, path);
}
static bool mnai_glob_valid(const char *pat) {
    if (pat == NULL || pat[0] == '\0') { return true; }
    size_t pn = strlen(pat);
    if (pn > 256U) { return false; }
    const char *lb = strchr(pat, '{');
    const char *rb = strchr(pat, '}');
    if (lb == NULL && rb == NULL) { return true; }
    if (lb == NULL || rb == NULL || rb <= lb + 1) { return false; }
    if (strchr(lb + 1, '{') != NULL || strchr(rb + 1, '}') != NULL) { return false; }
    size_t pre = (size_t)(lb - pat);
    size_t suf = strlen(rb + 1);
    const char *cur = lb + 1;
    size_t alts = 0U;
    for (;;) {
        const char *cm = (const char *)memchr(cur, ',', (size_t)(rb - cur));
        const char *end = (cm != NULL) ? cm : rb;
        size_t mid = (size_t)(end - cur);
        if (pre + mid + suf > 256U) { return false; }
        ++alts;
        if (alts > 16U) { return false; }
        if (cm == NULL) { break; }
        cur = cm + 1;
    }
    return true;
}
static bool mnai_glob_match(const char *pat, const char *path) {
    if (pat == NULL || pat[0] == '\0') { return true; }
    if (path == NULL || !mnai_glob_valid(pat)) { return false; }
    /* Support single-level brace alternation e.g. "*.{c,h}" (up to 16 alternatives) */
    const char *lb = strchr(pat, '{');
    if (lb != NULL) {
        const char *rb = strchr(lb + 1, '}');
        if (rb != NULL && rb > lb + 1) {
            size_t pre = (size_t)(lb - pat);
            size_t suf = strlen(rb + 1);
            const char *cur = lb + 1;
            size_t alts = 0U;
            while (cur <= rb && alts < 16U) {
                const char *cm = (const char *)memchr(cur, ',', (size_t)(rb - cur));
                const char *end = (cm != NULL) ? cm : rb;
                size_t mid = (size_t)(end - cur);
                if (pre + mid + suf <= 256U) {
                    char exp[260];
                    if (pre > 0U) { memcpy(exp, pat, pre); }
                    if (mid > 0U) { memcpy(exp + pre, cur, mid); }
                    if (suf > 0U) { memcpy(exp + pre + mid, rb + 1, suf); }
                    exp[pre + mid + suf] = '\0';
                    if (mnai_glob_match_one(exp, path)) { return true; }
                }
                ++alts;
                if (cm == NULL) { break; }
                cur = cm + 1;
            }
            return false;
        }
    }
    return mnai_glob_match_one(pat, path);
}
static bool mnai_ext_match(const char *path, const char *const *exts, size_t n_exts) {
    if (exts == NULL || n_exts == 0U) { return true; }
    if (path == NULL) { return false; }
    const char *sl = strrchr(path, '/');
    const char *base = (sl != NULL) ? (sl + 1) : path;
    size_t bl = strlen(base);
    for (size_t i = 0U; i < n_exts; ++i) {
        const char *e = exts[i];
        if (e == NULL || e[0] == '\0') { continue; }
        if (e[0] == '.') {
            if (mnai_seg_ends_ci(base, bl, e)) { return true; }
        } else {
            size_t el = strlen(e);
            if (bl > el && base[bl - el - 1U] == '.' && mnai_seg_eq_ci(base + bl - el, el, e)) { return true; }
        }
    }
    return false;
}
static void mnai_path_ext_key(const char *path, char out[32]) {
    const char *sl = strrchr(path, '/');
    const char *base = (sl != NULL) ? (sl + 1) : path;
    const char *dot = strrchr(base, '.');
    if (dot == NULL || dot == base || dot[1] == '\0') {
        (void)snprintf(out, 32U, "(no_ext)");
        return;
    }
    size_t full_n = strlen(dot);
    size_t n = (full_n > 31U) ? 31U : full_n;
    while (n > 0U && n < full_n && ((unsigned char)dot[n] & 0xC0U) == 0x80U) { --n; }
    for (size_t i = 0U; i < n; ++i) { out[i] = (char)mnai_lower_ch((unsigned char)dot[i]); }
    out[n] = '\0';
}

/* Bounded linear-time Thompson NFA regex engine (<= MNAI_MAX_REGEX_STATES, zero backtracking) */
enum {
    MNAI_NFA_NOP = 0,
    MNAI_NFA_CHAR = 1,
    MNAI_NFA_ANY = 2,
    MNAI_NFA_CLASS = 3,
    MNAI_NFA_SPLIT = 4,
    MNAI_NFA_BOL = 5,
    MNAI_NFA_EOL = 6,
    MNAI_NFA_WB = 7,
    MNAI_NFA_NWB = 8,
    MNAI_NFA_NOT_WPREV = 9,
    MNAI_NFA_NOT_WNEXT = 10,
    MNAI_NFA_MATCH = 11
};
typedef struct {
    unsigned char op;
    unsigned char ch;
    uint8_t u8_neg;
    uint8_t u8_n;
    int16_t out1;
    int16_t out2;
    uint8_t bits[16];
    uint32_t u8_lo[32];
    uint32_t u8_hi[32];
} mnai_nfa_st_t;
typedef struct {
    mnai_nfa_st_t st[MNAI_MAX_REGEX_STATES];
    int16_t n_st;
    int16_t start;
    bool ic;
} mnai_nfa_t;
typedef struct { int16_t start; int16_t end; } mnai_nfrag_t;
typedef struct {
    const char *pat;
    size_t len;
    size_t pos;
    bool ic;
    bool err;
    int depth;
    mnai_nfa_t *nfa;
} mnai_nparse_t;

static int16_t mnai_nfa_add(mnai_nparse_t *p, unsigned char op, unsigned char ch, int16_t o1, int16_t o2) {
    if (p->err || p->nfa->n_st >= (int16_t)MNAI_MAX_REGEX_STATES) { p->err = true; return -1; }
    int16_t id = p->nfa->n_st++;
    mnai_nfa_st_t *s = &p->nfa->st[id];
    memset(s, 0, sizeof(*s));
    s->op = op; s->ch = ch; s->out1 = o1; s->out2 = o2;
    return id;
}
static void mnai_nfa_bset(uint8_t bits[16], unsigned char c, bool ic) {
    if (c >= 0x80U) { return; }
    bits[c >> 3] |= (uint8_t)(1U << (c & 7U));
    if (ic) {
        if (c >= 'a' && c <= 'z') { unsigned char u = (unsigned char)(c - 32U); bits[u >> 3] |= (uint8_t)(1U << (u & 7U)); }
        else if (c >= 'A' && c <= 'Z') { unsigned char l = (unsigned char)(c + 32U); bits[l >> 3] |= (uint8_t)(1U << (l & 7U)); }
    }
}
static void mnai_nfa_add_shorthand(uint8_t bits[16], char esc) {
    bool neg = (esc == 'D' || esc == 'W' || esc == 'S');
    char kind = neg ? (char)(esc + 32) : esc;
    for (unsigned int c = 0U; c < 128U; ++c) {
        bool m = false;
        if (kind == 'd') { m = (c >= '0' && c <= '9'); }
        else if (kind == 'w') { m = mnai_is_word_ch((char)c); }
        else if (kind == 's') { m = (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'); }
        if (neg) { m = !m; }
        if (m) { bits[c >> 3] |= (uint8_t)(1U << (c & 7U)); }
    }
}
static bool mnai_nfa_add_u8_range(mnai_nfa_st_t *st, uint32_t lo, uint32_t hi) {
    for (uint8_t k = 0U; k < st->u8_n; ++k) {
        if (st->u8_lo[k] == lo && st->u8_hi[k] == hi) { return true; }
    }
    if (st->u8_n >= 32U) { return false; }
    st->u8_lo[st->u8_n] = lo;
    st->u8_hi[st->u8_n] = hi;
    ++st->u8_n;
    return true;
}
static bool mnai_nfa_read_class_elem(mnai_nparse_t *p, uint32_t *out_cp, char *out_sh) {
    *out_cp = 0U;
    *out_sh = '\0';
    if (p->pos >= p->len) { p->err = true; return false; }
    if (p->pat[p->pos] == '\\') {
        if (p->pos + 1U >= p->len) { p->err = true; return false; }
        unsigned char nx = (unsigned char)p->pat[p->pos + 1U];
        if (nx >= 0x80U) {
            size_t ulen = mnai_utf8_decode((const uint8_t *)(p->pat + p->pos + 1U), p->len - (p->pos + 1U), out_cp);
            if (ulen == 0U) { p->err = true; return false; }
            p->pos += 1U + ulen;
            return true;
        }
        p->pos += 2U;
        char e = (char)nx;
        if (e == 'd' || e == 'D' || e == 'w' || e == 'W' || e == 's' || e == 'S') {
            *out_sh = e;
            return true;
        }
        *out_cp = (e == 't') ? (uint32_t)'\t' : (e == 'n') ? (uint32_t)'\n' : (e == 'r') ? (uint32_t)'\r' : (uint32_t)nx;
        return true;
    }
    if ((unsigned char)p->pat[p->pos] >= 0x80U) {
        size_t ulen = mnai_utf8_decode((const uint8_t *)(p->pat + p->pos), p->len - p->pos, out_cp);
        if (ulen == 0U) { p->err = true; return false; }
        p->pos += ulen;
        return true;
    }
    *out_cp = (uint32_t)(unsigned char)p->pat[p->pos++];
    return true;
}
static mnai_nfrag_t mnai_nfa_emit_u8_seq(mnai_nparse_t *p, const char *seq, size_t ulen) {
    mnai_nfrag_t bad = {-1, -1};
    int16_t first_id = -1, prev_id = -1;
    for (size_t i = 0U; i < ulen; ++i) {
        unsigned char b = (unsigned char)seq[i];
        if (ulen == 1U && p->ic) { b = mnai_lower_ch(b); }
        int16_t id = mnai_nfa_add(p, MNAI_NFA_CHAR, b, -1, -1);
        if (id < 0) { return bad; }
        if (first_id < 0) { first_id = id; }
        if (prev_id >= 0) { p->nfa->st[prev_id].out1 = id; }
        prev_id = id;
    }
    mnai_nfrag_t r = {first_id, prev_id};
    return r;
}
static mnai_nfrag_t mnai_nfa_parse_alt(mnai_nparse_t *p);
static mnai_nfrag_t mnai_nfa_parse_class(mnai_nparse_t *p) {
    mnai_nfrag_t bad = {-1, -1};
    ++p->pos; /* skip '[' */
    bool neg = false;
    if (p->pos < p->len && p->pat[p->pos] == '^') { neg = true; ++p->pos; }
    int16_t id = mnai_nfa_add(p, MNAI_NFA_CLASS, 0U, -1, -1);
    if (id < 0) { return bad; }
    bool pos_u8_all = false;
    bool first = true;
    while (p->pos < p->len) {
        if (p->pat[p->pos] == ']' && !first) { ++p->pos; break; }
        first = false;
        uint32_t cp1 = 0U;
        char sh1 = '\0';
        if (!mnai_nfa_read_class_elem(p, &cp1, &sh1)) { return bad; }
        if (sh1 != '\0') {
            if (p->pos + 1U < p->len && p->pat[p->pos] == '-' && p->pat[p->pos + 1U] != ']') {
                p->err = true;
                return bad;
            }
            mnai_nfa_add_shorthand(p->nfa->st[id].bits, sh1);
            if (sh1 == 'D' || sh1 == 'W' || sh1 == 'S') { pos_u8_all = true; }
            if (p->pos >= p->len) { p->err = true; return bad; }
            continue;
        }
        if (p->pos + 1U < p->len && p->pat[p->pos] == '-' && p->pat[p->pos + 1U] != ']') {
            ++p->pos;
            uint32_t cp2 = 0U;
            char sh2 = '\0';
            if (!mnai_nfa_read_class_elem(p, &cp2, &sh2) || sh2 != '\0' || cp2 < cp1) {
                p->err = true;
                return bad;
            }
            if (cp1 < 0x80U) {
                uint32_t ahi = (cp2 < 0x80U) ? cp2 : 0x7FU;
                for (uint32_t c = cp1; c <= ahi; ++c) {
                    mnai_nfa_bset(p->nfa->st[id].bits, (unsigned char)c, p->ic);
                }
            }
            if (cp2 >= 0x80U && !pos_u8_all) {
                uint32_t ulo = (cp1 >= 0x80U) ? cp1 : 0x80U;
                if (!mnai_nfa_add_u8_range(&p->nfa->st[id], ulo, cp2)) { p->err = true; return bad; }
            }
        } else {
            if (cp1 < 0x80U) {
                mnai_nfa_bset(p->nfa->st[id].bits, (unsigned char)cp1, p->ic);
            } else if (!pos_u8_all) {
                if (!mnai_nfa_add_u8_range(&p->nfa->st[id], cp1, cp1)) { p->err = true; return bad; }
            }
        }
        if (p->pos >= p->len) { p->err = true; return bad; }
    }
    if (first || (p->pos == p->len && p->pat[p->pos - 1U] != ']')) { p->err = true; return bad; }
    if (!neg) {
        if (pos_u8_all) {
            p->nfa->st[id].u8_neg = 1U;
            p->nfa->st[id].u8_n = 0U;
        } else {
            p->nfa->st[id].u8_neg = 0U;
        }
    } else {
        uint8_t *bits = p->nfa->st[id].bits;
        for (size_t i = 0U; i < 16U; ++i) { bits[i] = (uint8_t)(~bits[i]); }
        bits['\n' >> 3] &= (uint8_t)(0xFFU ^ (1U << ('\n' & 7U)));
        if (pos_u8_all) {
            p->nfa->st[id].u8_neg = 0U;
            p->nfa->st[id].u8_n = 0U;
        } else {
            p->nfa->st[id].u8_neg = 1U;
        }
    }
    mnai_nfrag_t r = {id, id}; return r;
}
static mnai_nfrag_t mnai_nfa_parse_atom(mnai_nparse_t *p) {
    mnai_nfrag_t bad = {-1, -1};
    if (p->err || p->pos >= p->len) { p->err = true; return bad; }
    char c = p->pat[p->pos];
    if (c == '(') {
        if (p->depth >= 24) { p->err = true; return bad; }
        ++p->pos; ++p->depth;
        if (p->pos + 1U < p->len && p->pat[p->pos] == '?' && p->pat[p->pos + 1U] == ':') { p->pos += 2U; }
        mnai_nfrag_t sub = mnai_nfa_parse_alt(p);
        --p->depth;
        if (p->err || p->pos >= p->len || p->pat[p->pos] != ')') { p->err = true; return bad; }
        ++p->pos;
        return sub;
    }
    if (c == '[') { return mnai_nfa_parse_class(p); }
    if (c == '.') { ++p->pos; int16_t id = mnai_nfa_add(p, MNAI_NFA_ANY, 0U, -1, -1); mnai_nfrag_t r = {id, id}; return r; }
    if (c == '^') { ++p->pos; int16_t id = mnai_nfa_add(p, MNAI_NFA_BOL, 0U, -1, -1); mnai_nfrag_t r = {id, id}; return r; }
    if (c == '$') { ++p->pos; int16_t id = mnai_nfa_add(p, MNAI_NFA_EOL, 0U, -1, -1); mnai_nfrag_t r = {id, id}; return r; }
    if (c == '\\') {
        if (p->pos + 1U >= p->len) { p->err = true; return bad; }
        if ((unsigned char)p->pat[p->pos + 1U] >= 0x80U) {
            size_t ulen = mnai_utf8_char_len((const uint8_t *)(p->pat + p->pos + 1U), p->len - (p->pos + 1U));
            if (ulen == 0U) { p->err = true; return bad; }
            mnai_nfrag_t uf = mnai_nfa_emit_u8_seq(p, p->pat + p->pos + 1U, ulen);
            p->pos += 1U + ulen;
            return p->err ? bad : uf;
        }
        char e = p->pat[p->pos + 1U]; p->pos += 2U;
        if (e == 'b') { int16_t id = mnai_nfa_add(p, MNAI_NFA_WB, 0U, -1, -1); mnai_nfrag_t r = {id, id}; return r; }
        if (e == 'B') { int16_t id = mnai_nfa_add(p, MNAI_NFA_NWB, 0U, -1, -1); mnai_nfrag_t r = {id, id}; return r; }
        if (e == 'd' || e == 'D' || e == 'w' || e == 'W' || e == 's' || e == 'S') {
            int16_t id = mnai_nfa_add(p, MNAI_NFA_CLASS, 0U, -1, -1);
            if (id < 0) { return bad; }
            mnai_nfa_add_shorthand(p->nfa->st[id].bits, e);
            if (e == 'D' || e == 'W' || e == 'S') { p->nfa->st[id].u8_neg = 1U; }
            mnai_nfrag_t r = {id, id}; return r;
        }
        unsigned char lit = (e == 't') ? '\t' : (e == 'n') ? '\n' : (e == 'r') ? '\r' : (unsigned char)e;
        if (p->ic) { lit = mnai_lower_ch(lit); }
        int16_t id = mnai_nfa_add(p, MNAI_NFA_CHAR, lit, -1, -1);
        mnai_nfrag_t r = {id, id}; return r;
    }
    if (c == '*' || c == '+' || c == '?' || c == '{' || c == ')' || c == '|') { p->err = true; return bad; }
    if ((unsigned char)c >= 0x80U) {
        size_t ulen = mnai_utf8_char_len((const uint8_t *)(p->pat + p->pos), p->len - p->pos);
        if (ulen == 0U) { p->err = true; return bad; }
        mnai_nfrag_t uf = mnai_nfa_emit_u8_seq(p, p->pat + p->pos, ulen);
        p->pos += ulen;
        return p->err ? bad : uf;
    }
    ++p->pos;
    unsigned char lit = p->ic ? mnai_lower_ch((unsigned char)c) : (unsigned char)c;
    int16_t id = mnai_nfa_add(p, MNAI_NFA_CHAR, lit, -1, -1);
    mnai_nfrag_t r = {id, id}; return r;
}
static mnai_nfrag_t mnai_nfa_apply_q(mnai_nparse_t *p, mnai_nfrag_t f, char q, bool lazy) {
    mnai_nfrag_t bad = {-1, -1};
    if (p->err || f.start < 0) { return bad; }
    int16_t sp = mnai_nfa_add(p, MNAI_NFA_SPLIT, 0U, -1, -1);
    int16_t en = mnai_nfa_add(p, MNAI_NFA_NOP, 0U, -1, -1);
    if (p->err) { return bad; }
    if (lazy) {
        p->nfa->st[sp].out1 = en;
        p->nfa->st[sp].out2 = f.start;
    } else {
        p->nfa->st[sp].out1 = f.start;
        p->nfa->st[sp].out2 = en;
    }
    if (q == '*') { p->nfa->st[f.end].out1 = sp; mnai_nfrag_t r = {sp, en}; return r; }
    if (q == '+') { p->nfa->st[f.end].out1 = sp; mnai_nfrag_t r = {f.start, en}; return r; }
    p->nfa->st[f.end].out1 = en; mnai_nfrag_t r = {sp, en}; return r;
}
static mnai_nfrag_t mnai_nfa_parse_quant(mnai_nparse_t *p) {
    mnai_nfrag_t bad = {-1, -1};
    size_t atom_start = p->pos;
    mnai_nfrag_t f = mnai_nfa_parse_atom(p);
    if (p->err) { return bad; }
    size_t atom_end = p->pos;
    if (p->pos < p->len) {
        char q = p->pat[p->pos];
        if (q == '*' || q == '+' || q == '?') {
            ++p->pos;
            bool lazy = false;
            if (p->pos < p->len && p->pat[p->pos] == '?') { ++p->pos; lazy = true; }
            return mnai_nfa_apply_q(p, f, q, lazy);
        }
        if (q == '{') {
            size_t scan = p->pos + 1U;
            unsigned int m = 0U, mx = 0U;
            bool has_m = false, has_comma = false, has_mx = false;
            while (scan < p->len && p->pat[scan] >= '0' && p->pat[scan] <= '9') {
                has_m = true; m = m * 10U + (unsigned int)(p->pat[scan++] - '0');
                if (m > 32U) { break; }
            }
            if (scan < p->len && p->pat[scan] == ',') {
                has_comma = true; ++scan;
                while (scan < p->len && p->pat[scan] >= '0' && p->pat[scan] <= '9') {
                    has_mx = true; mx = mx * 10U + (unsigned int)(p->pat[scan++] - '0');
                    if (mx > 32U) { break; }
                }
            }
            if (!(has_m && scan < p->len && p->pat[scan] == '}' && m <= 32U && (!has_mx || (mx <= 32U && mx >= m)))) {
                p->err = true;
                return bad;
            }
            p->pos = scan + 1U;
            bool lazy = false;
            if (p->pos < p->len && p->pat[p->pos] == '?') { ++p->pos; lazy = true; }
            if (m == 0U && (!has_comma || (has_mx && mx == 0U))) {
                int16_t z = mnai_nfa_add(p, MNAI_NFA_NOP, 0U, -1, -1);
                mnai_nfrag_t r = {z, z}; return r;
            }
            mnai_nfrag_t cur = { -1, -1 };
            if (m == 0U) {
                cur = mnai_nfa_apply_q(p, f, (has_comma && !has_mx) ? '*' : '?', lazy);
                unsigned int extra_opt = has_mx ? (mx > 0U ? mx - 1U : 0U) : 0U;
                for (unsigned int k = 0U; k < extra_opt && !p->err; ++k) {
                    size_t saved_pos = p->pos;
                    p->pos = atom_start;
                    mnai_nfrag_t cp = mnai_nfa_parse_atom(p);
                    if (p->pos != atom_end) { p->err = true; }
                    p->pos = saved_pos;
                    cp = mnai_nfa_apply_q(p, cp, '?', lazy);
                    if (!p->err) { p->nfa->st[cur.end].out1 = cp.start; cur.end = cp.end; }
                }
                return p->err ? bad : cur;
            }
            cur = f;
            for (unsigned int k = 1U; k < m && !p->err; ++k) {
                size_t saved_pos = p->pos;
                p->pos = atom_start;
                mnai_nfrag_t cp = mnai_nfa_parse_atom(p);
                if (p->pos != atom_end) { p->err = true; }
                p->pos = saved_pos;
                if (!p->err) { p->nfa->st[cur.end].out1 = cp.start; cur.end = cp.end; }
            }
            if (has_comma && !has_mx && !p->err) {
                size_t saved_pos = p->pos;
                p->pos = atom_start;
                mnai_nfrag_t cp = mnai_nfa_parse_atom(p);
                if (p->pos != atom_end) { p->err = true; }
                p->pos = saved_pos;
                cp = mnai_nfa_apply_q(p, cp, '*', lazy);
                if (!p->err) { p->nfa->st[cur.end].out1 = cp.start; cur.end = cp.end; }
            } else if (has_mx && mx > m && !p->err) {
                for (unsigned int k = m; k < mx && !p->err; ++k) {
                    size_t saved_pos = p->pos;
                    p->pos = atom_start;
                    mnai_nfrag_t cp = mnai_nfa_parse_atom(p);
                    if (p->pos != atom_end) { p->err = true; }
                    p->pos = saved_pos;
                    cp = mnai_nfa_apply_q(p, cp, '?', lazy);
                    if (!p->err) { p->nfa->st[cur.end].out1 = cp.start; cur.end = cp.end; }
                }
            }
            return p->err ? bad : cur;
        }
    }
    return f;
}
static mnai_nfrag_t mnai_nfa_parse_concat(mnai_nparse_t *p) {
    mnai_nfrag_t bad = {-1, -1};
    bool has = false;
    mnai_nfrag_t cur = {-1, -1};
    while (!p->err && p->pos < p->len && p->pat[p->pos] != '|' && p->pat[p->pos] != ')') {
        mnai_nfrag_t f = mnai_nfa_parse_quant(p);
        if (p->err) { return bad; }
        if (!has) { cur = f; has = true; }
        else { p->nfa->st[cur.end].out1 = f.start; cur.end = f.end; }
    }
    if (!has) {
        int16_t z = mnai_nfa_add(p, MNAI_NFA_NOP, 0U, -1, -1);
        mnai_nfrag_t r = {z, z}; return r;
    }
    return cur;
}
static mnai_nfrag_t mnai_nfa_parse_alt(mnai_nparse_t *p) {
    mnai_nfrag_t bad = {-1, -1};
    mnai_nfrag_t left = mnai_nfa_parse_concat(p);
    while (!p->err && p->pos < p->len && p->pat[p->pos] == '|') {
        ++p->pos;
        mnai_nfrag_t right = mnai_nfa_parse_concat(p);
        if (p->err) { return bad; }
        int16_t sp = mnai_nfa_add(p, MNAI_NFA_SPLIT, 0U, left.start, right.start);
        int16_t en = mnai_nfa_add(p, MNAI_NFA_NOP, 0U, -1, -1);
        if (p->err) { return bad; }
        p->nfa->st[left.end].out1 = en;
        p->nfa->st[right.end].out1 = en;
        left.start = sp; left.end = en;
    }
    return p->err ? bad : left;
}
static bool mnai_nfa_compile(const char *pat, size_t plen, bool ic, bool whole_word, mnai_nfa_t *out) {
    memset(out, 0, sizeof(*out));
    out->ic = ic;
    if (pat == NULL || plen == 0U || plen > 256U) { return false; }
    mnai_nparse_t p = {pat, plen, 0U, ic, false, 0, out};
    mnai_nfrag_t root = mnai_nfa_parse_alt(&p);
    if (p.err || p.pos != plen || root.start < 0) { return false; }
    if (whole_word) {
        int16_t wb1 = mnai_nfa_add(&p, MNAI_NFA_NOT_WPREV, 0U, root.start, -1);
        int16_t wb2 = mnai_nfa_add(&p, MNAI_NFA_NOT_WNEXT, 0U, -1, -1);
        if (p.err) { return false; }
        out->st[root.end].out1 = wb2;
        root.start = wb1; root.end = wb2;
    }
    int16_t m = mnai_nfa_add(&p, MNAI_NFA_MATCH, 0U, -1, -1);
    if (p.err) { return false; }
    out->st[root.end].out1 = m;
    out->start = root.start;
    return true;
}
static bool mnai_nfa_at_wb(const char *txt, size_t tlen, size_t pos) {
    bool lw = (pos > 0U) && mnai_is_word_ch(txt[pos - 1U]);
    bool rw = (pos < tlen) && mnai_is_word_ch(txt[pos]);
    return lw != rw;
}
static bool mnai_nfa_eps_add(const mnai_nfa_t *nfa, int16_t s, size_t start_pos,
                             const char *txt, size_t tlen, size_t pos, bool u8_boundary,
                             uint32_t epoch, uint32_t vis[MNAI_MAX_REGEX_STATES],
                             int16_t out_s[4U * MNAI_MAX_REGEX_STATES],
                             size_t out_st[4U * MNAI_MAX_REGEX_STATES],
                             uint8_t out_w[4U * MNAI_MAX_REGEX_STATES],
                             size_t *out_n, size_t *match_start, uint64_t *steps_left) {
    int16_t stk[MNAI_MAX_REGEX_STATES];
    size_t sp = 0U;
    if (s < 0 || s >= nfa->n_st || vis[s] == epoch) { return false; }
    vis[s] = epoch;
    stk[sp++] = s;
    while (sp > 0U) {
        if (steps_left != NULL) {
            if (*steps_left == 0ULL) { return false; }
            --(*steps_left);
        }
        int16_t cur = stk[--sp];
        const mnai_nfa_st_t *st = &nfa->st[cur];
        if (st->op == MNAI_NFA_MATCH) {
            if (u8_boundary) {
                *match_start = start_pos;
                return true;
            }
            continue;
        }
        if (st->op == MNAI_NFA_NOP) {
            int16_t nx = st->out1;
            if (nx >= 0 && vis[nx] != epoch) { vis[nx] = epoch; stk[sp++] = nx; }
        } else if (st->op == MNAI_NFA_SPLIT) {
            int16_t o2 = st->out2, o1 = st->out1;
            if (o2 >= 0 && vis[o2] != epoch) { vis[o2] = epoch; stk[sp++] = o2; }
            if (o1 >= 0 && vis[o1] != epoch) { vis[o1] = epoch; stk[sp++] = o1; }
        } else if (st->op == MNAI_NFA_BOL) {
            if (pos == 0U && st->out1 >= 0 && vis[st->out1] != epoch) { vis[st->out1] = epoch; stk[sp++] = st->out1; }
        } else if (st->op == MNAI_NFA_EOL) {
            if (pos == tlen && st->out1 >= 0 && vis[st->out1] != epoch) { vis[st->out1] = epoch; stk[sp++] = st->out1; }
        } else if (st->op == MNAI_NFA_WB) {
            if (mnai_nfa_at_wb(txt, tlen, pos) && st->out1 >= 0 && vis[st->out1] != epoch) { vis[st->out1] = epoch; stk[sp++] = st->out1; }
        } else if (st->op == MNAI_NFA_NWB) {
            if (!mnai_nfa_at_wb(txt, tlen, pos) && st->out1 >= 0 && vis[st->out1] != epoch) { vis[st->out1] = epoch; stk[sp++] = st->out1; }
        } else if (st->op == MNAI_NFA_NOT_WPREV) {
            if ((pos == 0U || !mnai_is_word_ch(txt[pos - 1U])) && st->out1 >= 0 && vis[st->out1] != epoch) { vis[st->out1] = epoch; stk[sp++] = st->out1; }
        } else if (st->op == MNAI_NFA_NOT_WNEXT) {
            if ((pos == tlen || !mnai_is_word_ch(txt[pos])) && st->out1 >= 0 && vis[st->out1] != epoch) { vis[st->out1] = epoch; stk[sp++] = st->out1; }
        } else {
            out_s[*out_n] = cur;
            out_st[*out_n] = start_pos;
            out_w[*out_n] = 0U;
            ++(*out_n);
        }
    }
    return false;
}
static bool mnai_nfa_find_first(const mnai_nfa_t *nfa, const char *txt, size_t tlen, size_t from_pos,
                                size_t *out_pos, size_t *out_len, uint64_t *steps_left, bool *out_exhausted) {
    int16_t cur_s[4U * MNAI_MAX_REGEX_STATES], cls_s[4U * MNAI_MAX_REGEX_STATES], nxt_s[4U * MNAI_MAX_REGEX_STATES];
    size_t cur_st[4U * MNAI_MAX_REGEX_STATES], cls_st[4U * MNAI_MAX_REGEX_STATES], nxt_st[4U * MNAI_MAX_REGEX_STATES];
    uint8_t cur_w[4U * MNAI_MAX_REGEX_STATES], cls_w[4U * MNAI_MAX_REGEX_STATES], nxt_w[4U * MNAI_MAX_REGEX_STATES];
    uint32_t vis[MNAI_MAX_REGEX_STATES], nvis[4][MNAI_MAX_REGEX_STATES];
    memset(vis, 0, sizeof(vis));
    memset(nvis, 0, sizeof(nvis));
    size_t cur_n = 0U;
    uint32_t epoch = 0U;
    bool have_best = false;
    size_t best_start = 0U, best_end = 0U;
    for (size_t pos = from_pos; pos <= tlen; ++pos) {
        if (steps_left != NULL && *steps_left == 0ULL) {
            if (out_exhausted != NULL) { *out_exhausted = true; }
            return false;
        }
        ++epoch;
        if (epoch == 0U) { memset(vis, 0, sizeof(vis)); memset(nvis, 0, sizeof(nvis)); epoch = 1U; }
        bool u8_boundary = (pos == tlen || ((unsigned char)txt[pos] & 0xC0U) != 0x80U);
        size_t cls_n = 0U;
        bool hit_match = false;
        size_t m_start = 0U;
        for (size_t i = 0U; i < cur_n; ++i) {
            if (cur_w[i] > 0U) {
                cls_s[cls_n] = cur_s[i];
                cls_st[cls_n] = cur_st[i];
                cls_w[cls_n] = cur_w[i];
                ++cls_n;
                continue;
            }
            if (mnai_nfa_eps_add(nfa, cur_s[i], cur_st[i], txt, tlen, pos, u8_boundary, epoch, vis, cls_s, cls_st, cls_w, &cls_n, &m_start, steps_left)) {
                hit_match = true;
                break;
            }
        }
        if (!hit_match && !have_best && u8_boundary) {
            if (mnai_nfa_eps_add(nfa, nfa->start, pos, txt, tlen, pos, u8_boundary, epoch, vis, cls_s, cls_st, cls_w, &cls_n, &m_start, steps_left)) {
                hit_match = true;
            }
        }
        if (steps_left != NULL && *steps_left == 0ULL) {
            if (out_exhausted != NULL) { *out_exhausted = true; }
            return false;
        }
        if (hit_match) {
            have_best = true;
            best_start = m_start;
            best_end = pos;
        }
        if (pos == tlen) { break; }
        unsigned char c = (unsigned char)txt[pos];
        unsigned char cl = nfa->ic ? mnai_lower_ch(c) : c;
        uint32_t cp_here = (uint32_t)c;
        size_t ulen_here = (c < 0x80U) ? 1U : mnai_utf8_decode((const uint8_t *)(txt + pos), tlen - pos, &cp_here);
        size_t nxt_n = 0U;
        for (size_t i = 0U; i < cls_n; ++i) {
            if (steps_left != NULL) {
                if (*steps_left == 0ULL) { if (out_exhausted != NULL) { *out_exhausted = true; } return false; }
                --(*steps_left);
            }
            if (cls_w[i] > 0U) {
                uint8_t nw = (uint8_t)(cls_w[i] - 1U);
                int16_t ts = cls_s[i];
                if (ts >= 0 && nvis[nw][ts] != epoch) {
                    nvis[nw][ts] = epoch;
                    nxt_s[nxt_n] = ts;
                    nxt_st[nxt_n] = cls_st[i];
                    nxt_w[nxt_n] = nw;
                    ++nxt_n;
                }
                continue;
            }
            const mnai_nfa_st_t *st = &nfa->st[cls_s[i]];
            bool ok = false;
            uint8_t nw = 0U;
            if (st->op == MNAI_NFA_CHAR) {
                ok = (cl == st->ch);
            } else if (st->op == MNAI_NFA_ANY) {
                if (c != '\n' && ulen_here > 0U) {
                    ok = true;
                    nw = (uint8_t)(ulen_here - 1U);
                }
            } else if (st->op == MNAI_NFA_CLASS) {
                if (c < 0x80U) {
                    ok = ((st->bits[c >> 3] & (1U << (c & 7U))) != 0U);
                } else if (ulen_here > 0U) {
                    bool in_u8 = false;
                    for (uint8_t k = 0U; k < st->u8_n; ++k) {
                        if (cp_here >= st->u8_lo[k] && cp_here <= st->u8_hi[k]) { in_u8 = true; break; }
                    }
                    ok = (st->u8_neg != 0U) ? !in_u8 : in_u8;
                    if (ok) { nw = (uint8_t)(ulen_here - 1U); }
                }
            }
            if (ok && st->out1 >= 0 && nvis[nw][st->out1] != epoch) {
                nvis[nw][st->out1] = epoch;
                nxt_s[nxt_n] = st->out1;
                nxt_st[nxt_n] = cls_st[i];
                nxt_w[nxt_n] = nw;
                ++nxt_n;
            }
        }
        if (have_best && nxt_n == 0U) { break; }
        memcpy(cur_s, nxt_s, nxt_n * sizeof(int16_t));
        memcpy(cur_st, nxt_st, nxt_n * sizeof(size_t));
        memcpy(cur_w, nxt_w, nxt_n * sizeof(uint8_t));
        cur_n = nxt_n;
    }
    if (!have_best) { return false; }
    *out_pos = best_start;
    *out_len = best_end - best_start;
    return true;
}

/* Match-group aggregator for group_matches:true */
typedef struct {
    char *text;
    uint64_t occurrences;
    uint64_t files;
    size_t last_file_id;
} mnai_mgrp_t;
typedef struct {
    mnai_mgrp_t *entries;
    size_t n;
    size_t cap;
    size_t *slots;
    size_t slot_cap;
    bool overflow;
    bool key_truncated;
} mnai_mgrp_tab_t;
static void mnai_mgrp_free(mnai_mgrp_tab_t *t) {
    for (size_t i = 0U; i < t->n; ++i) { free(t->entries[i].text); }
    free(t->entries); free(t->slots);
    memset(t, 0, sizeof(*t));
}
static bool mnai_mgrp_rehash(mnai_mgrp_tab_t *t, size_t nsc) {
    size_t *ns = (size_t *)calloc(nsc, sizeof(size_t));
    if (ns == NULL) { return false; }
    size_t mk = nsc - 1U;
    for (size_t i = 0U; i < t->n; ++i) {
        size_t p = (size_t)(mnai_fnv1a(t->entries[i].text, strlen(t->entries[i].text)) & (uint64_t)mk);
        while (ns[p] != 0U) { p = (p + 1U) & mk; }
        ns[p] = i + 1U;
    }
    free(t->slots); t->slots = ns; t->slot_cap = nsc;
    return true;
}
static bool mnai_mgrp_add_n(mnai_mgrp_tab_t *t, const char *s, size_t slen, size_t file_id, uint64_t add_occ, uint64_t add_files) {
    /* Sanitize malformed/partial UTF-8 with U+FFFD without collapsing non-empty matches to "", and bound key length to 4096 B */
    mnai_buf_t norm; mnai_buf_init(&norm);
    const char *ks = s;
    size_t klen = slen;
    if (slen > 4096U || (slen > 0U && !mnai_utf8_ok((const uint8_t *)s, slen))) {
        size_t pos = 0U;
        while (pos < slen) {
            size_t ulen = mnai_utf8_char_len((const uint8_t *)(s + pos), slen - pos);
            if (ulen > 0U) {
                if (norm.n + ulen > 4096U) { t->key_truncated = true; break; }
                mnai_buf_put(&norm, s + pos, ulen);
                pos += ulen;
            } else {
                if (norm.n + 3U > 4096U) { t->key_truncated = true; break; }
                mnai_buf_put(&norm, "\xEF\xBF\xBD", 3U);
                ++pos;
            }
        }
        if (norm.bad) { mnai_buf_free(&norm); return false; }
        ks = (norm.d != NULL) ? norm.d : "";
        klen = norm.n;
    }
    if (t->slot_cap == 0U || (t->n + 1U) * 2U > t->slot_cap) {
        size_t nsc = (t->slot_cap == 0U) ? 64U : (t->slot_cap * 2U);
        if (!mnai_mgrp_rehash(t, nsc)) { mnai_buf_free(&norm); return false; }
    }
    size_t mk = t->slot_cap - 1U;
    size_t p = (size_t)(mnai_fnv1a(ks, klen) & (uint64_t)mk);
    while (t->slots[p] != 0U) {
        size_t idx = t->slots[p] - 1U;
        if (strlen(t->entries[idx].text) == klen && (klen == 0U || memcmp(t->entries[idx].text, ks, klen) == 0)) {
            t->entries[idx].occurrences += add_occ;
            if (file_id == 0U) {
                t->entries[idx].files += add_files;
            } else if (t->entries[idx].last_file_id != file_id) {
                t->entries[idx].last_file_id = file_id;
                t->entries[idx].files += add_files;
            }
            mnai_buf_free(&norm);
            return true;
        }
        p = (p + 1U) & mk;
    }
    if (t->n >= 4096U) { t->overflow = true; mnai_buf_free(&norm); return true; }
    if (t->n == t->cap) {
        size_t nc = (t->cap == 0U) ? 32U : (t->cap * 2U);
        mnai_mgrp_t *ne = (mnai_mgrp_t *)realloc(t->entries, nc * sizeof(mnai_mgrp_t));
        if (ne == NULL) { mnai_buf_free(&norm); return false; }
        t->entries = ne; t->cap = nc;
    }
    char *cp = mnai_strndup(ks, klen);
    mnai_buf_free(&norm);
    if (cp == NULL) { return false; }
    t->entries[t->n].text = cp;
    t->entries[t->n].occurrences = add_occ;
    t->entries[t->n].files = add_files;
    t->entries[t->n].last_file_id = file_id;
    ++t->n;
    t->slots[p] = t->n;
    return true;
}
static bool mnai_mgrp_add(mnai_mgrp_tab_t *t, const char *s, size_t slen, size_t file_id) {
    return mnai_mgrp_add_n(t, s, slen, file_id, 1ULL, 1ULL);
}
static bool mnai_mgrp_merge(mnai_mgrp_tab_t *dst, const mnai_mgrp_tab_t *src, size_t file_id) {
    if (src->overflow) { dst->overflow = true; }
    if (src->key_truncated) { dst->key_truncated = true; }
    for (size_t i = 0U; i < src->n; ++i) {
        if (!mnai_mgrp_add_n(dst, src->entries[i].text, strlen(src->entries[i].text), file_id, src->entries[i].occurrences, 1ULL)) {
            return false;
        }
    }
    return true;
}
static bool mnai_pat_looks_regex(const char *p, size_t n) {
    bool has_lb = false;
    for (size_t i = 0U; i < n; ++i) {
        char c = p[i];
        if (c == '|' || c == '^' || c == '$') { return true; }
        if (c == '.' && i + 1U < n && (p[i + 1U] == '*' || p[i + 1U] == '+')) { return true; }
        if (c == '\\' && i + 1U < n) {
            char e = p[i + 1U];
            if (e == 'd' || e == 'D' || e == 'w' || e == 'W' || e == 's' || e == 'S' || e == 'b' || e == 'B') { return true; }
        }
        if (c == '[') { has_lb = true; }
        if (c == ']' && has_lb) { return true; }
    }
    return false;
}
static int mnai_cmp_mgrp(const void *a, const void *b) {
    const mnai_mgrp_t *ma = (const mnai_mgrp_t *)a, *mb = (const mnai_mgrp_t *)b;
    if (ma->occurrences != mb->occurrences) { return (ma->occurrences > mb->occurrences) ? -1 : 1; }
    return strcmp(ma->text, mb->text);
}

typedef struct {
    const char *const *pats;
    const size_t *plens;
    size_t n_pats;
    bool count_only;
    bool ignore_case;
    bool whole_word;
    bool regex;
    bool group_matches;
    const mnai_nfa_t *nfas;
    mnai_mgrp_tab_t *mgrp;
    size_t cur_file_id;
    unsigned int ctx_lines;
    uint64_t skip;
    size_t base_total;
    size_t base_count;
    size_t *pat_counts;
    size_t *pat_occ;
    uint64_t steps_left;
    bool step_budget_exceeded;
    mnai_buf_t red_scratch;
    char *ring[MNAI_MAX_CONTEXT_LINES];
    size_t ring_head;
    size_t ring_count;
} mnai_sctx_t;

static const char *mnai_memmem(const char *h, size_t hn, const char *ndl, size_t nn) {
    if (nn == 0U) { return h; }
    if (h == NULL || hn < nn) { return NULL; }
    char first = ndl[0];
    size_t pos = 0U, last = hn - nn;
    while (pos <= last) {
        const char *hit = (const char *)memchr(h + pos, (unsigned char)first, (last - pos) + 1U);
        if (hit == NULL) { return NULL; }
        if (nn == 1U || memcmp(hit + 1, ndl + 1, nn - 1U) == 0) { return hit; }
        pos = (size_t)(hit - h) + 1U;
    }
    return NULL;
}
static bool mnai_find_lit_ex(const char *txt, size_t tlen, size_t from_pos,
                             const char *ndl, size_t nn, bool ic, bool ww,
                             size_t *out_pos, size_t *out_len) {
    if (nn == 0U || txt == NULL || from_pos + nn > tlen) { return false; }
    if (!ic) {
        size_t pos = from_pos;
        while (pos + nn <= tlen) {
            const char *hit = mnai_memmem(txt + pos, tlen - pos, ndl, nn);
            if (hit == NULL) { return false; }
            size_t mpos = (size_t)(hit - txt);
            if (!ww || ((mpos == 0U || !mnai_is_word_ch(txt[mpos - 1U])) &&
                        (mpos + nn == tlen || !mnai_is_word_ch(txt[mpos + nn])))) {
                *out_pos = mpos; *out_len = nn; return true;
            }
            pos = mpos + 1U;
        }
        return false;
    }
    unsigned char f0 = mnai_lower_ch((unsigned char)ndl[0]);
    for (size_t pos = from_pos; pos + nn <= tlen; ++pos) {
        if (mnai_lower_ch((unsigned char)txt[pos]) != f0) { continue; }
        bool ok = true;
        for (size_t j = 1U; j < nn; ++j) {
            if (mnai_lower_ch((unsigned char)txt[pos + j]) != mnai_lower_ch((unsigned char)ndl[j])) { ok = false; break; }
        }
        if (ok && (!ww || ((pos == 0U || !mnai_is_word_ch(txt[pos - 1U])) &&
                           (pos + nn == tlen || !mnai_is_word_ch(txt[pos + nn]))))) {
            *out_pos = pos; *out_len = nn; return true;
        }
    }
    return false;
}
static bool mnai_search_proc_line_ex(const char *ldata, size_t llen, bool has_nl, mnai_sctx_t *sc,
                                     bool *in_pem, bool *io_file_red, bool *io_prev_pem_line, mnai_sha_ctx_t *red_sha,
                                     size_t *line_no, size_t *ftotal, size_t *focc, mnai_fhit_t *fhits, size_t *fhit_n) {
    bool has_cr = (llen > 0U && ldata[llen - 1U] == '\r');
    if (has_cr) { --llen; }
    ++(*line_no);
    const char *txt = ldata;
    size_t tlen = llen;
    bool prev_pem = *in_pem;
    bool has_pem_marker = mnai_has_pair(ldata, llen, "-----BE", "GIN ") ||
                          mnai_has_pair(ldata, llen, "-----EN", "D ") ||
                          mnai_has_pair(ldata, llen, "PRIV", "ATE KEY");
    bool line_pem = false;
    if (prev_pem || has_pem_marker || mnai_line_may_have_secret(ldata, llen)) {
        sc->red_scratch.n = 0U;
        if (sc->red_scratch.d != NULL) { sc->red_scratch.d[0] = '\0'; }
        bool masked = false;
        mnai_redact_line_ex(ldata, llen, (uint64_t)(*line_no), in_pem, &masked, NULL, &sc->red_scratch);
        if (sc->red_scratch.bad) { return false; }
        txt = (sc->red_scratch.d != NULL) ? sc->red_scratch.d : "";
        tlen = sc->red_scratch.n;
        if (masked || prev_pem || *in_pem || has_pem_marker) { *io_file_red = true; }
        line_pem = (prev_pem || *in_pem || has_pem_marker);
    }
    if (red_sha != NULL) {
        if (line_pem) {
            if (!(*io_prev_pem_line)) {
                mnai_sha_update(red_sha, (const uint8_t *)"\0PEM\0", 5U);
            }
            *io_prev_pem_line = true;
        } else {
            *io_prev_pem_line = false;
            if (tlen > 0U) { mnai_sha_update(red_sha, (const uint8_t *)txt, tlen); }
            if (has_cr) { mnai_sha_update(red_sha, (const uint8_t *)"\r", 1U); }
            if (has_nl) { mnai_sha_update(red_sha, (const uint8_t *)"\n", 1U); }
        }
    }
    /* Append trailing context to any prior captured hits within ctx_lines. */
    if (!sc->count_only && !sc->group_matches && sc->ctx_lines > 0U && *fhit_n > 0U) {
        size_t need = (size_t)sc->ctx_lines;
        for (size_t hi = *fhit_n; hi > 0U; --hi) {
            mnai_fhit_t *hh = &fhits[hi - 1U];
            if (*line_no <= hh->line || (*line_no - hh->line) > need) { break; }
            if (hh->after_n < need) {
                if (hh->after == NULL) {
                    hh->after = (char **)calloc(need, sizeof(char *));
                    if (hh->after == NULL) { return false; }
                }
                char *cp = mnai_clip_utf8_line(txt, tlen, 0U, 0U, NULL);
                if (cp == NULL) { return false; }
                hh->after[hh->after_n++] = cp;
            }
        }
    }
    size_t first_mpos = 0U, first_mlen = 0U, first_pat = 0U;
    bool any_match = false;
    size_t line_occ_sum = 0U;
    for (size_t pi = 0U; pi < sc->n_pats; ++pi) {
        size_t scan_pos = 0U, pat_occ_line = 0U;
        while (scan_pos <= tlen) {
            size_t mpos = 0U, mlen = 0U;
            bool found = sc->regex
                ? mnai_nfa_find_first(&sc->nfas[pi], txt, tlen, scan_pos, &mpos, &mlen, &sc->steps_left, &sc->step_budget_exceeded)
                : mnai_find_lit_ex(txt, tlen, scan_pos, sc->pats[pi], sc->plens[pi], sc->ignore_case, sc->whole_word, &mpos, &mlen);
            if (sc->step_budget_exceeded) { return false; }
            if (!found) { break; }
            if (!any_match) { any_match = true; first_mpos = mpos; first_mlen = mlen; first_pat = pi; }
            ++pat_occ_line;
            if (sc->group_matches && sc->mgrp != NULL) {
                if (!mnai_mgrp_add(sc->mgrp, txt + mpos, mlen, sc->cur_file_id)) { return false; }
            }
            if (mlen == 0U) {
                if (mpos >= tlen) { break; }
                scan_pos = mpos + 1U;
                while (scan_pos < tlen && ((unsigned char)txt[scan_pos] & 0xC0U) == 0x80U) { ++scan_pos; }
            } else {
                scan_pos = mpos + mlen;
            }
        }
        if (pat_occ_line > 0U) {
            if (sc->pat_counts != NULL) { ++sc->pat_counts[pi]; }
            if (sc->pat_occ != NULL) { sc->pat_occ[pi] += pat_occ_line; }
            line_occ_sum += pat_occ_line;
        }
    }
    if (any_match) {
        size_t gidx = sc->base_total + (*ftotal);
        ++(*ftotal);
        *focc += line_occ_sum;
        if (!sc->count_only && !sc->group_matches && (uint64_t)gidx >= sc->skip && (sc->base_count + (*fhit_n)) < MNAI_MAX_SEARCH_HITS) {
            size_t slen = 0U;
            char *cp = mnai_clip_utf8_line(txt, tlen, first_mpos, first_mlen, &slen);
            if (cp == NULL) { return false; }
            mnai_fhit_t *dst = &fhits[*fhit_n];
            memset(dst, 0, sizeof(*dst));
            dst->line = *line_no;
            dst->pat_idx = first_pat;
            dst->snip = cp;
            dst->snlen = slen;
            if (sc->ctx_lines > 0U && sc->ring_count > 0U) {
                dst->before = (char **)calloc(sc->ring_count, sizeof(char *));
                if (dst->before == NULL) { mnai_fhit_free(dst); return false; }
                size_t cap = (size_t)sc->ctx_lines;
                size_t start_idx = (sc->ring_head + cap - sc->ring_count) % cap;
                for (size_t bi = 0U; bi < sc->ring_count; ++bi) {
                    const char *src_b = sc->ring[(start_idx + bi) % cap];
                    dst->before[bi] = mnai_strdup(src_b != NULL ? src_b : "");
                    if (dst->before[bi] == NULL) { dst->before_n = bi; mnai_fhit_free(dst); return false; }
                }
                dst->before_n = sc->ring_count;
            }
            ++(*fhit_n);
        }
    }
    if (!sc->count_only && !sc->group_matches && sc->ctx_lines > 0U) {
        size_t cap = (size_t)sc->ctx_lines;
        char *rcp = mnai_clip_utf8_line(txt, tlen, 0U, 0U, NULL);
        if (rcp == NULL) { return false; }
        free(sc->ring[sc->ring_head]);
        sc->ring[sc->ring_head] = rcp;
        sc->ring_head = (sc->ring_head + 1U) % cap;
        if (sc->ring_count < cap) { ++sc->ring_count; }
    }
    return true;
}
static bool mnai_stream_search_file_ex(const char *path, mnai_sctx_t *sc, size_t *out_ftotal, size_t *out_focc,
                                       mnai_fhit_t *fhits, size_t *out_fhit_n, char out_hx[65],
                                       bool *out_file_red, char out_red_hx[65]) {
    *out_ftotal = 0U; *out_focc = 0U; *out_fhit_n = 0U;
    if (out_file_red != NULL) { *out_file_red = false; }
    if (out_red_hx != NULL) { out_red_hx[0] = '\0'; }
    sc->ring_head = 0U; sc->ring_count = 0U;
    for (size_t ri = 0U; ri < MNAI_MAX_CONTEXT_LINES; ++ri) { free(sc->ring[ri]); sc->ring[ri] = NULL; }
    mnai_sfile_t sf;
    if (mnai_sopen(path, MNAI_MAX_SEARCH_BYTES, &sf) != 0) { return false; }
    uint8_t *chunk = (uint8_t *)malloc(65536U);
    if (chunk == NULL) { (void)mnai_sclose_ok(&sf); return false; }
    mnai_sha_ctx_t sha, red_sha;
    mnai_sha_init(&sha); mnai_sha_init(&red_sha);
    mnai_u8s_t u8s = {0U, 0U};
    mnai_buf_t lbuf; mnai_buf_init(&lbuf);
    bool in_pem = false, file_red = false, prev_pem_line = false, ok = true; size_t line_no = 0U;
    for (;;) {
        size_t rd = 0U;
        if (mnai_sread(&sf, chunk, 65536U, &rd) != 0) { ok = false; break; }
        if (rd == 0U) { break; }
        if (memchr(chunk, 0, rd) != NULL || !mnai_utf8_step(&u8s, chunk, rd)) { ok = false; break; }
        mnai_sha_update(&sha, chunk, rd);
        size_t pos = 0U;
        while (pos < rd) {
            uint8_t *nl = (uint8_t *)memchr(chunk + pos, '\n', rd - pos);
            size_t e = (nl != NULL) ? (size_t)(nl - chunk) : rd;
            size_t seg = e - pos;
            if (lbuf.n + seg > (2U * 1024U * 1024U)) { ok = false; break; }
            if (lbuf.n == 0U && nl != NULL) {
                char saved = (char)chunk[e];
                chunk[e] = '\0';
                if (!mnai_search_proc_line_ex((const char *)(chunk + pos), seg, true, sc, &in_pem, &file_red, &prev_pem_line, &red_sha, &line_no, out_ftotal, out_focc, fhits, out_fhit_n)) {
                    chunk[e] = (uint8_t)saved; ok = false; break;
                }
                chunk[e] = (uint8_t)saved;
                pos = e + 1U;
            } else {
                if (seg > 0U) { mnai_buf_put(&lbuf, chunk + pos, seg); }
                if (lbuf.bad) { ok = false; break; }
                if (nl != NULL) {
                    if (!mnai_search_proc_line_ex(lbuf.d != NULL ? lbuf.d : "", lbuf.n, true, sc, &in_pem, &file_red, &prev_pem_line, &red_sha, &line_no, out_ftotal, out_focc, fhits, out_fhit_n)) { ok = false; break; }
                    lbuf.n = 0U; if (lbuf.d != NULL) { lbuf.d[0] = '\0'; }
                    pos = e + 1U;
                } else { pos = e; }
            }
        }
        if (!ok) { break; }
    }
    if (ok && lbuf.n > 0U) {
        if (!mnai_search_proc_line_ex(lbuf.d, lbuf.n, false, sc, &in_pem, &file_red, &prev_pem_line, &red_sha, &line_no, out_ftotal, out_focc, fhits, out_fhit_n)) { ok = false; }
    }
    bool closed_ok = mnai_sclose_ok(&sf);
    free(chunk); mnai_buf_free(&lbuf);
    for (size_t ri = 0U; ri < MNAI_MAX_CONTEXT_LINES; ++ri) { free(sc->ring[ri]); sc->ring[ri] = NULL; }
    if (!ok || !closed_ok || u8s.need != 0U) {
        for (size_t k = 0U; k < *out_fhit_n; ++k) { mnai_fhit_free(&fhits[k]); }
        *out_fhit_n = 0U; *out_ftotal = 0U; *out_focc = 0U; return false;
    }
    mnai_sha_final_hex(&sha, out_hx);
    if (out_file_red != NULL) { *out_file_red = file_red; }
    if (out_red_hx != NULL) { mnai_sha_final_hex(&red_sha, out_red_hx); }
    return true;
}
static int mnai_search_v2(const mnai_search_req_t *req, mnai_buf_t *jb) {
    if (req == NULL || req->ctx_lines > MNAI_MAX_CONTEXT_LINES || req->n_pats == 0U || req->n_pats > MNAI_MAX_BATCH_ITEMS) { return -2; }
    if (req->n_exts > MNAI_MAX_BATCH_ITEMS) { return -2; }
    if (!mnai_glob_valid(req->include_glob) || !mnai_glob_valid(req->exclude_glob)) { return -2; }
    uint64_t skip = 0ULL;
    if (req->cursor != NULL) {
        if (req->count_only || req->group_matches || strlen(req->cursor) < 66U || req->cursor[64] != ':' || !mnai_parse_u64(req->cursor + 65, &skip) || skip == 0ULL) { return -2; }
    }
    size_t plens[MNAI_MAX_BATCH_ITEMS];
    for (size_t pi = 0U; pi < req->n_pats; ++pi) {
        size_t pl = (req->pats[pi] != NULL) ? strlen(req->pats[pi]) : 0U;
        if (pl == 0U || pl > 256U || mnai_has_secret_prefix(req->pats[pi], pl)) { return -2; }
        plens[pi] = pl;
    }
    mnai_nfa_t *nfas = NULL;
    if (req->regex) {
        nfas = (mnai_nfa_t *)calloc(req->n_pats, sizeof(mnai_nfa_t));
        if (nfas == NULL) { return -1; }
        for (size_t pi = 0U; pi < req->n_pats; ++pi) {
            if (!mnai_nfa_compile(req->pats[pi], plens[pi], req->ignore_case, req->whole_word, &nfas[pi])) {
                free(nfas); return -2;
            }
        }
    }
    char norm_dir[256] = {0}; bool is_single = false;
    if (mnai_norm_scope_path(req->rel_dir != NULL ? req->rel_dir : "", norm_dir, &is_single) != 0) { free(nfas); return -2; }
    mnai_slist_t raw_files = {0}; mnai_coverage_t coverage = {0};
    if (is_single) { if (!mnai_slist_push(&raw_files, norm_dir)) { mnai_slist_free(&raw_files); free(nfas); return -1; } }
    else { mnai_collect_ws_files(norm_dir, 0U, &raw_files, &coverage, NULL); }
    if (raw_files.n > 1U) { qsort(raw_files.v, raw_files.n, sizeof(char *), mnai_cmp_cstr); }

    mnai_slist_t files = {0};
    size_t filtered_out = 0U;
    for (size_t i = 0U; i < raw_files.n; ++i) {
        const char *p = raw_files.v[i];
        bool keep = mnai_ext_match(p, req->exts, req->n_exts) &&
                    mnai_glob_match(req->include_glob, p) &&
                    !(req->exclude_glob != NULL && req->exclude_glob[0] != '\0' && mnai_glob_match(req->exclude_glob, p));
        if (keep) {
            if (!mnai_slist_push(&files, p)) { mnai_slist_free(&raw_files); mnai_slist_free(&files); free(nfas); return -1; }
        } else {
            ++filtered_out;
        }
    }
    mnai_slist_free(&raw_files);

    mnai_buf_t hits, identity, fcounts;
    mnai_buf_init(&hits); mnai_buf_init(&identity); mnai_buf_init(&fcounts);
    for (size_t pi = 0U; pi < req->n_pats; ++pi) { mnai_buf_put(&identity, req->pats[pi], plens[pi] + 1U); }
    mnai_buf_put(&identity, norm_dir, strlen(norm_dir) + 1U);
    if (req->ctx_lines > 0U) { mnai_buf_puts(&identity, "ctx="); mnai_buf_u64(&identity, (uint64_t)req->ctx_lines); mnai_buf_putc(&identity, '\0'); }
    if (req->ignore_case) { mnai_buf_puts(&identity, "ic=1"); }
    if (req->whole_word) { mnai_buf_puts(&identity, "ww=1"); }
    if (req->regex) { mnai_buf_puts(&identity, "re=1"); }
    if (req->include_glob != NULL) { mnai_buf_puts(&identity, "ig="); mnai_buf_puts(&identity, req->include_glob); mnai_buf_putc(&identity, '\0'); }
    if (req->exclude_glob != NULL) { mnai_buf_puts(&identity, "eg="); mnai_buf_puts(&identity, req->exclude_glob); mnai_buf_putc(&identity, '\0'); }
    for (size_t ei = 0U; ei < req->n_exts; ++ei) { mnai_buf_puts(&identity, "ex="); mnai_buf_puts(&identity, req->exts[ei]); mnai_buf_putc(&identity, '\0'); }

    size_t pat_counts[MNAI_MAX_BATCH_ITEMS] = {0};
    size_t pat_occ[MNAI_MAX_BATCH_ITEMS] = {0};
    mnai_mgrp_tab_t mgrp; memset(&mgrp, 0, sizeof(mgrp));
    mnai_sctx_t sc; memset(&sc, 0, sizeof(sc));
    sc.pats = req->pats; sc.plens = plens; sc.n_pats = req->n_pats;
    sc.count_only = req->count_only; sc.ignore_case = req->ignore_case; sc.whole_word = req->whole_word;
    sc.regex = req->regex; sc.group_matches = req->group_matches;
    sc.nfas = nfas; sc.mgrp = NULL;
    sc.ctx_lines = req->ctx_lines; sc.skip = skip;
    sc.steps_left = MNAI_MAX_REGEX_STEPS;
    sc.step_budget_exceeded = false;
    mnai_buf_init(&sc.red_scratch);

    size_t count = 0U, total = 0U, total_occ = 0U, omitted = 0U, fgroups = 0U, matched_files = 0U, fcount_emitted = 0U;
    bool hit_byte_cap = false, mgrp_oom = false;
    for (size_t i = 0U; i < files.n; ++i) {
        const char *path = files.v[i];
        mnai_buf_put(&identity, path, strlen(path) + 1U);
        mnai_fhit_t fhits[MNAI_MAX_SEARCH_HITS]; size_t ftotal = 0U, focc = 0U, fhit_n = 0U;
        char hx[65], red_hx[65]; bool file_red = false;
        size_t fpat_c[MNAI_MAX_BATCH_ITEMS] = {0};
        size_t fpat_o[MNAI_MAX_BATCH_ITEMS] = {0};
        mnai_mgrp_tab_t fmgrp; memset(&fmgrp, 0, sizeof(fmgrp));
        sc.cur_file_id = i + 1U;
        sc.base_total = total;
        sc.base_count = hit_byte_cap ? MNAI_MAX_SEARCH_HITS : count;
        sc.pat_counts = (req->n_pats > 1U || req->count_only) ? fpat_c : NULL;
        sc.pat_occ = (req->n_pats > 1U || req->count_only) ? fpat_o : NULL;
        sc.mgrp = req->group_matches ? &fmgrp : NULL;
        if (!mnai_stream_search_file_ex(path, &sc, &ftotal, &focc, fhits, &fhit_n, hx, &file_red, red_hx)) {
            mnai_mgrp_free(&fmgrp);
            mnai_buf_putc(&identity, '-'); ++omitted;
            if (sc.step_budget_exceeded) {
                omitted += (files.n - i - 1U);
                break;
            }
            continue;
        }
        /* File validated and closed cleanly: merge file-local counters and groups */
        if (sc.pat_counts != NULL) {
            for (size_t pi = 0U; pi < req->n_pats; ++pi) {
                pat_counts[pi] += fpat_c[pi];
                pat_occ[pi] += fpat_o[pi];
            }
        }
        if (req->group_matches) {
            if (!mnai_mgrp_merge(&mgrp, &fmgrp, i + 1U)) {
                mnai_mgrp_free(&fmgrp);
                mgrp_oom = true;
                break;
            }
        }
        mnai_mgrp_free(&fmgrp);
        if (file_red) {
            mnai_buf_puts(&identity, "RED:");
            mnai_buf_puts(&identity, red_hx);
        } else {
            mnai_buf_puts(&identity, hx);
        }
        total += ftotal;
        total_occ += focc;
        if (ftotal > 0U) {
            ++matched_files;
            if (fcount_emitted < MNAI_MAX_LIST_ENTRIES) {
                if (fcount_emitted++) { mnai_buf_putc(&fcounts, ','); }
                mnai_buf_puts(&fcounts, "{\"path\":\""); mnai_buf_json_esc(&fcounts, path, strlen(path));
                mnai_buf_puts(&fcounts, "\",\"matches\":"); mnai_buf_u64(&fcounts, (uint64_t)ftotal);
                if (focc != ftotal) { mnai_buf_puts(&fcounts, ",\"occurrences\":"); mnai_buf_u64(&fcounts, (uint64_t)focc); }
                mnai_buf_putc(&fcounts, '}');
            }
        }
        if (!req->count_only && !req->group_matches && fhit_n > 0U) {
            size_t emitted_in_file = 0U;
            for (size_t k = 0U; k < fhit_n; ++k) {
                if (!hit_byte_cap) {
                    mnai_buf_t one; mnai_buf_init(&one);
                    if (req->compact) {
                        mnai_buf_puts(&one, "{\"line\":"); mnai_buf_u64(&one, (uint64_t)fhits[k].line);
                        if (req->n_pats > 1U) { mnai_buf_puts(&one, ",\"pattern\":\""); mnai_buf_json_esc(&one, req->pats[fhits[k].pat_idx], plens[fhits[k].pat_idx]); mnai_buf_putc(&one, '"'); }
                        mnai_buf_puts(&one, ",\"snippet\":\""); mnai_buf_json_esc(&one, fhits[k].snip, fhits[k].snlen); mnai_buf_putc(&one, '"');
                    } else {
                        mnai_buf_puts(&one, "{\"path\":\""); mnai_buf_json_esc(&one, path, strlen(path));
                        mnai_buf_puts(&one, "\",\"line\":"); mnai_buf_u64(&one, (uint64_t)fhits[k].line);
                        if (req->n_pats > 1U) { mnai_buf_puts(&one, ",\"pattern\":\""); mnai_buf_json_esc(&one, req->pats[fhits[k].pat_idx], plens[fhits[k].pat_idx]); mnai_buf_putc(&one, '"'); }
                        mnai_buf_puts(&one, ",\"sha256\":\""); mnai_buf_puts(&one, file_red ? "[REDACTED]" : hx);
                        mnai_buf_puts(&one, "\",\"snippet\":\""); mnai_buf_json_esc(&one, fhits[k].snip, fhits[k].snlen); mnai_buf_putc(&one, '"');
                    }
                    if (req->ctx_lines > 0U) {
                        mnai_buf_puts(&one, ",\"before\":[");
                        for (size_t bi = 0U; bi < fhits[k].before_n; ++bi) {
                            if (bi > 0U) { mnai_buf_putc(&one, ','); }
                            mnai_buf_putc(&one, '"'); mnai_buf_json_esc(&one, fhits[k].before[bi], strlen(fhits[k].before[bi])); mnai_buf_putc(&one, '"');
                        }
                        mnai_buf_puts(&one, "],\"after\":[");
                        for (size_t ai = 0U; ai < fhits[k].after_n; ++ai) {
                            if (ai > 0U) { mnai_buf_putc(&one, ','); }
                            mnai_buf_putc(&one, '"'); mnai_buf_json_esc(&one, fhits[k].after[ai], strlen(fhits[k].after[ai])); mnai_buf_putc(&one, '"');
                        }
                        mnai_buf_putc(&one, ']');
                    }
                    mnai_buf_putc(&one, '}');
                    if (!one.bad && hits.n + one.n + 1024U <= MNAI_MAX_READ_BYTES) {
                        if (req->compact) {
                            if (emitted_in_file == 0U) {
                                if (fgroups++) { mnai_buf_putc(&hits, ','); }
                                mnai_buf_puts(&hits, "{\"path\":\""); mnai_buf_json_esc(&hits, path, strlen(path)); mnai_buf_puts(&hits, "\",\"hits\":[");
                            } else { mnai_buf_putc(&hits, ','); }
                        } else {
                            if (count > 0U) { mnai_buf_putc(&hits, ','); }
                        }
                        mnai_buf_put(&hits, one.d, one.n);
                        ++count; ++emitted_in_file;
                    } else {
                        hit_byte_cap = true;
                    }
                    mnai_buf_free(&one);
                }
                mnai_fhit_free(&fhits[k]);
            }
            if (req->compact && emitted_in_file > 0U) { mnai_buf_puts(&hits, "]}"); }
        } else {
            for (size_t k = 0U; k < fhit_n; ++k) { mnai_fhit_free(&fhits[k]); }
        }
    }
    mnai_buf_free(&sc.red_scratch);
    free(nfas);
    if (mgrp_oom) {
        mnai_slist_free(&files); mnai_mgrp_free(&mgrp);
        mnai_buf_free(&identity); mnai_buf_free(&hits); mnai_buf_free(&fcounts);
        return -1;
    }

    size_t unavail_all = coverage.unavailable + coverage.symlinks;
    bool hit_trunc_zero = (!req->count_only && !req->group_matches && hit_byte_cap && count == 0U);
    bool more = !req->count_only && !req->group_matches && count > 0U && (skip + (uint64_t)count < (uint64_t)total);
    bool incomplete = (omitted > 0U) || (coverage.depth > 0U) || (coverage.limit > 0U) || (unavail_all > 0U) || sc.step_budget_exceeded;
    bool grp_incomplete = false;
    char stats[256], snapshot[65], key[96];
    (void)snprintf(stats, sizeof(stats), ",\"scanned_files\":%zu,\"skipped_files\":%zu,\"depth_omissions\":%zu,\"limit_omissions\":%zu,\"unavailable_entries\":%zu", files.n - omitted, omitted, coverage.depth, coverage.limit, unavail_all);
    mnai_slist_free(&files);
    mnai_buf_puts(&identity, stats);
    if (identity.bad || hits.bad || fcounts.bad) { mnai_mgrp_free(&mgrp); mnai_buf_free(&identity); mnai_buf_free(&hits); mnai_buf_free(&fcounts); return -1; }
    mnai_sha256_hex((const uint8_t *)identity.d, identity.n, snapshot); mnai_buf_free(&identity);
    mnai_page_key(snapshot, skip, key);
    if (req->cursor != NULL && (skip >= (uint64_t)total || strcmp(req->cursor, key) != 0)) { mnai_mgrp_free(&mgrp); mnai_buf_free(&hits); mnai_buf_free(&fcounts); return -2; }

    mnai_buf_puts(jb, "{\"status\":\"ALLOW\"");
    if (req->id != NULL && req->id[0] != '\0') { mnai_buf_puts(jb, ",\"id\":\""); mnai_buf_json_esc(jb, req->id, strlen(req->id)); mnai_buf_putc(jb, '"'); }
    if (req->group_matches) {
        if (mgrp.n > 1U) { qsort(mgrp.entries, mgrp.n, sizeof(mnai_mgrp_t), mnai_cmp_mgrp); }
        mnai_buf_puts(jb, ",\"group_matches\":true,\"count\":"); mnai_buf_u64(jb, (uint64_t)total);
        mnai_buf_puts(jb, ",\"total_matches\":"); mnai_buf_u64(jb, (uint64_t)total);
        mnai_buf_puts(jb, ",\"total_occurrences\":"); mnai_buf_u64(jb, (uint64_t)total_occ);
        mnai_buf_puts(jb, ",\"matched_files\":"); mnai_buf_u64(jb, (uint64_t)matched_files);
        mnai_buf_puts(jb, ",\"distinct_matches\":"); mnai_buf_u64(jb, (uint64_t)mgrp.n);
        if (mgrp.overflow) { mnai_buf_puts(jb, ",\"distinct_matches_capped\":true"); }
        if (mgrp.key_truncated) { mnai_buf_puts(jb, ",\"match_group_keys_truncated\":true"); }
        mnai_buf_puts(jb, ",\"match_groups\":[");
        size_t mg_emitted = 0U;
        for (size_t gi = 0U; gi < mgrp.n && gi < 128U; ++gi) {
            mnai_buf_t one; mnai_buf_init(&one);
            mnai_buf_puts(&one, "{\"match\":\""); mnai_buf_json_esc(&one, mgrp.entries[gi].text, strlen(mgrp.entries[gi].text));
            mnai_buf_puts(&one, "\",\"occurrences\":"); mnai_buf_u64(&one, mgrp.entries[gi].occurrences);
            mnai_buf_puts(&one, ",\"files\":"); mnai_buf_u64(&one, mgrp.entries[gi].files);
            mnai_buf_putc(&one, '}');
            if (!one.bad && jb->n + one.n + 1024U <= MNAI_MAX_READ_BYTES) {
                if (mg_emitted++) { mnai_buf_putc(jb, ','); }
                mnai_buf_put(jb, one.d, one.n);
            } else {
                mnai_buf_free(&one); break;
            }
            mnai_buf_free(&one);
        }
        mnai_buf_putc(jb, ']');
        if (mgrp.n > mg_emitted) { mnai_buf_puts(jb, ",\"match_groups_truncated\":true"); }
        grp_incomplete = (mgrp.overflow || mgrp.key_truncated || mgrp.n > mg_emitted);
        mnai_buf_free(&hits); mnai_buf_free(&fcounts);
    } else if (req->count_only) {
        mnai_buf_puts(jb, ",\"count_only\":true,\"count\":"); mnai_buf_u64(jb, (uint64_t)total);
        mnai_buf_puts(jb, ",\"total_matches\":"); mnai_buf_u64(jb, (uint64_t)total);
        mnai_buf_puts(jb, ",\"total_occurrences\":"); mnai_buf_u64(jb, (uint64_t)total_occ);
        mnai_buf_puts(jb, ",\"matched_files\":"); mnai_buf_u64(jb, (uint64_t)matched_files);
        mnai_buf_puts(jb, ",\"file_counts\":["); mnai_buf_put(jb, fcounts.d, fcounts.n); mnai_buf_putc(jb, ']');
        if (matched_files > fcount_emitted) { mnai_buf_puts(jb, ",\"file_counts_truncated\":true"); }
        if (req->n_pats > 1U) {
            mnai_buf_puts(jb, ",\"pattern_counts\":{");
            for (size_t pi = 0U; pi < req->n_pats; ++pi) {
                if (pi > 0U) { mnai_buf_putc(jb, ','); }
                mnai_buf_putc(jb, '"'); mnai_buf_json_esc(jb, req->pats[pi], plens[pi]); mnai_buf_puts(jb, "\":");
                mnai_buf_u64(jb, (uint64_t)pat_counts[pi]);
            }
            mnai_buf_puts(jb, "},\"pattern_occurrences\":{");
            for (size_t pi = 0U; pi < req->n_pats; ++pi) {
                if (pi > 0U) { mnai_buf_putc(jb, ','); }
                mnai_buf_putc(jb, '"'); mnai_buf_json_esc(jb, req->pats[pi], plens[pi]); mnai_buf_puts(jb, "\":");
                mnai_buf_u64(jb, (uint64_t)pat_occ[pi]);
            }
            mnai_buf_putc(jb, '}');
        }
        mnai_buf_free(&hits); mnai_buf_free(&fcounts);
    } else {
        mnai_buf_puts(jb, req->compact ? ",\"compact\":true,\"count\":" : ",\"count\":");
        mnai_buf_u64(jb, (uint64_t)count);
        mnai_buf_puts(jb, ",\"total_matches\":"); mnai_buf_u64(jb, (uint64_t)total);
        mnai_buf_puts(jb, ",\"total_occurrences\":"); mnai_buf_u64(jb, (uint64_t)total_occ);
        mnai_buf_puts(jb, ",\"matched_files\":"); mnai_buf_u64(jb, (uint64_t)matched_files);
        if (req->ctx_lines > 0U) { mnai_buf_puts(jb, ",\"context_lines\":"); mnai_buf_u64(jb, (uint64_t)req->ctx_lines); }
        mnai_buf_puts(jb, req->compact ? ",\"files\":[" : ",\"hits\":[");
        mnai_buf_put(jb, hits.d, hits.n); mnai_buf_free(&hits);
        mnai_buf_putc(jb, ']');
        if (req->include_total_count || more) {
            if (jb->n + fcounts.n + 1024U <= MNAI_MAX_READ_BYTES) {
                mnai_buf_puts(jb, ",\"file_counts\":["); mnai_buf_put(jb, fcounts.d, fcounts.n); mnai_buf_putc(jb, ']');
                if (matched_files > fcount_emitted) { mnai_buf_puts(jb, ",\"file_counts_truncated\":true"); }
            }
        }
        mnai_buf_free(&fcounts);
        if (req->n_pats > 1U) {
            mnai_buf_puts(jb, ",\"pattern_counts\":{");
            for (size_t pi = 0U; pi < req->n_pats; ++pi) {
                if (pi > 0U) { mnai_buf_putc(jb, ','); }
                mnai_buf_putc(jb, '"'); mnai_buf_json_esc(jb, req->pats[pi], plens[pi]); mnai_buf_puts(jb, "\":");
                mnai_buf_u64(jb, (uint64_t)pat_counts[pi]);
            }
            mnai_buf_puts(jb, "},\"pattern_occurrences\":{");
            for (size_t pi = 0U; pi < req->n_pats; ++pi) {
                if (pi > 0U) { mnai_buf_putc(jb, ','); }
                mnai_buf_putc(jb, '"'); mnai_buf_json_esc(jb, req->pats[pi], plens[pi]); mnai_buf_puts(jb, "\":");
                mnai_buf_u64(jb, (uint64_t)pat_occ[pi]);
            }
            mnai_buf_putc(jb, '}');
        }
    }
    mnai_mgrp_free(&mgrp);
    bool rx_sus = false;
    if (sc.step_budget_exceeded) { mnai_buf_puts(jb, ",\"regex_step_budget_exceeded\":true"); }
    if (!req->regex && total == 0U) {
        for (size_t pi = 0U; pi < req->n_pats; ++pi) {
            if (mnai_pat_looks_regex(req->pats[pi], plens[pi])) { rx_sus = true; break; }
        }
        if (rx_sus) { mnai_buf_puts(jb, ",\"regex_suspected\":true"); }
    }
    if (hit_trunc_zero) { mnai_buf_puts(jb, ",\"truncated\":true"); }
    if (filtered_out > 0U) { mnai_buf_puts(jb, ",\"filtered_out_files\":"); mnai_buf_u64(jb, (uint64_t)filtered_out); }
    mnai_buf_puts(jb, ",\"snapshot_sha256\":\""); mnai_buf_puts(jb, snapshot); mnai_buf_putc(jb, '"');
    mnai_buf_puts(jb, stats);
    mnai_buf_puts(jb, incomplete ? ",\"scan_complete\":false" : ",\"scan_complete\":true");
    mnai_buf_puts(jb, (incomplete || more || grp_incomplete || hit_trunc_zero) ? ",\"complete\":false" : ",\"complete\":true");
    if (more) {
        mnai_page_key(snapshot, skip + (uint64_t)count, key);
        mnai_buf_puts(jb, ",\"has_more\":true,\"next_cursor\":\""); mnai_buf_puts(jb, key); mnai_buf_putc(jb, '"');
        if (!incomplete) {
            mnai_buf_puts(jb, ",\"hint\":\"All workspace files were scanned (scan_complete:true; total_matches and total_occurrences are exact). Pass next_cursor only if you need more hit snippets.\"");
        } else {
            mnai_buf_puts(jb, ",\"hint\":\"More matches available and some entries were omitted (see skipped_files/unavailable_entries); pass next_cursor or narrow path.\"");
        }
    } else {
        mnai_buf_puts(jb, ",\"has_more\":false");
        if (rx_sus) {
            mnai_buf_puts(jb, ",\"hint\":\"0 literal matches; pattern contains regex metacharacters -- retry with regex:true.\"");
        } else if (incomplete) {
            mnai_buf_puts(jb, ",\"hint\":\"Some entries were omitted (see skipped_files/unavailable_entries); narrow path to inspect.\"");
        }
    }
    mnai_buf_putc(jb, '}');
    return jb->bad ? -1 : 0;
}
static int mnai_search_ex(const char *const *pats, size_t n_pats, const char *rel_dir, const char *cursor, bool compact, bool count_only, bool include_total_count, unsigned int ctx_lines, mnai_buf_t *jb) {
    mnai_search_req_t req; memset(&req, 0, sizeof(req));
    req.pats = pats; req.n_pats = n_pats; req.rel_dir = rel_dir; req.cursor = cursor;
    req.compact = compact; req.count_only = count_only; req.include_total_count = include_total_count;
    req.ctx_lines = ctx_lines;
    return mnai_search_v2(&req, jb);
}
static int mnai_op_search_batch(const mnai_search_req_t *reqs, size_t n_reqs, mnai_buf_t *jb) {
    if (reqs == NULL || n_reqs == 0U || n_reqs > MNAI_MAX_SEARCH_BATCH) { return -2; }
    mnai_buf_t items; mnai_buf_init(&items);
    bool truncated = false;
    for (size_t i = 0U; i < n_reqs; ++i) {
        if (i > 0U) { mnai_buf_putc(&items, ','); }
        mnai_buf_t one; mnai_buf_init(&one);
        int rc = mnai_search_v2(&reqs[i], &one);
        if (rc != 0 || one.bad) { mnai_buf_free(&one); mnai_buf_free(&items); return rc != 0 ? rc : -1; }
        size_t reserve = 256U + (n_reqs - 1U - i) * 160U;
        if (items.n + one.n + reserve > MNAI_MAX_READ_BYTES) {
            truncated = true;
            mnai_buf_puts(&items, "{\"status\":\"TRUNCATED\"");
            if (reqs[i].id != NULL && reqs[i].id[0] != '\0') { mnai_buf_puts(&items, ",\"id\":\""); mnai_buf_json_esc(&items, reqs[i].id, strlen(reqs[i].id)); mnai_buf_putc(&items, '"'); }
            mnai_buf_puts(&items, ",\"reason\":\"shared_64kib_cap\"}");
        } else {
            mnai_buf_put(&items, one.d, one.n);
        }
        mnai_buf_free(&one);
    }
    if (items.bad) { mnai_buf_free(&items); return -1; }
    mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"batch\":true,\"search_count\":"); mnai_buf_u64(jb, (uint64_t)n_reqs);
    mnai_buf_puts(jb, truncated ? ",\"truncated\":true" : ",\"truncated\":false");
    mnai_buf_puts(jb, ",\"results\":["); mnai_buf_put(jb, items.d, items.n); mnai_buf_puts(jb, "]}");
    mnai_buf_free(&items);
    return jb->bad ? -1 : 0;
}

static bool mnai_stream_stat_file(const char *path, uint64_t *out_bytes, uint64_t *out_lines, bool *out_utf8, char out_hx[65]) {
    *out_bytes = 0ULL; *out_lines = 0ULL; *out_utf8 = false;
    mnai_sfile_t sf;
    if (mnai_sopen(path, MNAI_MAX_SEARCH_BYTES, &sf) != 0) { return false; }
    uint8_t *chunk = (uint8_t *)malloc(65536U);
    if (chunk == NULL) { (void)mnai_sclose_ok(&sf); return false; }
    mnai_sha_ctx_t sha; mnai_sha_init(&sha);
    mnai_u8s_t u8s = {0U, 0U};
    bool ok = true, is_u8 = true; uint64_t nls = 0ULL, tot = 0ULL; uint8_t last_b = 0U;
    for (;;) {
        size_t rd = 0U;
        if (mnai_sread(&sf, chunk, 65536U, &rd) != 0) { ok = false; break; }
        if (rd == 0U) { break; }
        if (is_u8 && (memchr(chunk, 0, rd) != NULL || !mnai_utf8_step(&u8s, chunk, rd))) { is_u8 = false; }
        for (size_t k = 0U; k < rd; ++k) { if (chunk[k] == '\n') { ++nls; } }
        last_b = chunk[rd - 1U]; tot += (uint64_t)rd;
        mnai_sha_update(&sha, chunk, rd);
    }
    bool closed_ok = mnai_sclose_ok(&sf); free(chunk);
    if (!ok || !closed_ok) { return false; }
    if (is_u8 && u8s.need != 0U) { is_u8 = false; }
    mnai_sha_final_hex(&sha, out_hx);
    *out_bytes = tot; *out_utf8 = is_u8;
    *out_lines = (is_u8 && tot > 0ULL) ? (nls + ((last_b != '\n') ? 1ULL : 0ULL)) : 0ULL;
    return true;
}
static int mnai_op_list_ex(const char *rel_dir, const char *cursor, const char *glob_pat,
                           const char *const *exts, size_t n_exts, bool summary_only, mnai_buf_t *jb) {
    uint64_t skip = 0ULL;
    if (n_exts > MNAI_MAX_BATCH_ITEMS) { return -2; }
    if (!mnai_glob_valid(glob_pat)) { return -2; }
    if (cursor && (summary_only || strlen(cursor) < 66U || cursor[64] != ':' || !mnai_parse_u64(cursor + 65, &skip) || skip == 0ULL || (skip % MNAI_MAX_LIST_ENTRIES) != 0ULL)) { return -2; }
    char norm_dir[256] = {0}; bool is_single = false;
    if (mnai_norm_scope_path(rel_dir, norm_dir, &is_single) != 0) { return -2; }
    mnai_slist_t raw_files = {0}; mnai_coverage_t coverage = {0};
    if (is_single) { if (!mnai_slist_push(&raw_files, norm_dir)) { mnai_slist_free(&raw_files); return -1; } }
    else { mnai_collect_ws_files(norm_dir, 0U, &raw_files, &coverage, NULL); }
    if (raw_files.n > 1U) { qsort(raw_files.v, raw_files.n, sizeof(char *), mnai_cmp_cstr); }
    mnai_slist_t files = {0};
    size_t filtered_out = 0U;
    for (size_t i = 0U; i < raw_files.n; ++i) {
        const char *p = raw_files.v[i];
        if (mnai_ext_match(p, exts, n_exts) && mnai_glob_match(glob_pat, p)) {
            if (!mnai_slist_push(&files, p)) { mnai_slist_free(&raw_files); mnai_slist_free(&files); return -1; }
        } else {
            ++filtered_out;
        }
    }
    mnai_slist_free(&raw_files);

    mnai_buf_t entries, identity;
    mnai_buf_init(&entries); mnai_buf_init(&identity);
    mnai_buf_puts(&identity, "list:"); mnai_buf_put(&identity, norm_dir, strlen(norm_dir) + 1U);
    if (glob_pat != NULL) { mnai_buf_puts(&identity, "g="); mnai_buf_puts(&identity, glob_pat); mnai_buf_putc(&identity, '\0'); }
    for (size_t ei = 0U; ei < n_exts; ++ei) { mnai_buf_puts(&identity, "e="); mnai_buf_puts(&identity, exts[ei]); mnai_buf_putc(&identity, '\0'); }
    mnai_mgrp_tab_t ext_tab, dir_tab;
    memset(&ext_tab, 0, sizeof(ext_tab)); memset(&dir_tab, 0, sizeof(dir_tab));
    uint64_t sum_bytes = 0ULL, sum_lines = 0ULL, u8_cnt = 0ULL, bin_cnt = 0ULL;
    size_t count = 0U, total = 0U, omitted = 0U;
    for (size_t i = 0U; i < files.n; ++i) {
        const char *path = files.v[i];
        mnai_buf_put(&identity, path, strlen(path) + 1U);
        uint64_t fbytes = 0ULL, flines = 0ULL; bool is_u8 = false; char hx[65];
        if (!mnai_stream_stat_file(path, &fbytes, &flines, &is_u8, hx)) {
            mnai_buf_putc(&identity, '-'); ++omitted; continue;
        }
        mnai_buf_puts(&identity, hx);
        sum_bytes += fbytes; sum_lines += flines;
        if (is_u8) { ++u8_cnt; } else { ++bin_cnt; }
        if (summary_only) {
            char ek[32]; mnai_path_ext_key(path, ek);
            (void)mnai_mgrp_add(&ext_tab, ek, strlen(ek), i + 1U);
            const char *sl = strchr(path, '/');
            if (sl != NULL) { (void)mnai_mgrp_add(&dir_tab, path, (size_t)(sl - path), i + 1U); }
            else { (void)mnai_mgrp_add(&dir_tab, "(root)", 6U, i + 1U); }
        } else if ((uint64_t)total >= skip && count < MNAI_MAX_LIST_ENTRIES) {
            if (count++) { mnai_buf_putc(&entries, ','); }
            mnai_buf_puts(&entries, "{\"path\":\""); mnai_buf_json_esc(&entries, path, strlen(path));
            mnai_buf_puts(&entries, "\",\"bytes\":"); mnai_buf_u64(&entries, fbytes);
            mnai_buf_puts(&entries, ",\"lines\":"); mnai_buf_u64(&entries, flines);
            mnai_buf_puts(&entries, is_u8 ? ",\"utf8\":true,\"sha256\":\"" : ",\"utf8\":false,\"sha256\":\"");
            mnai_buf_puts(&entries, hx); mnai_buf_puts(&entries, "\"}");
        }
        ++total;
    }
    size_t unavail_all = coverage.unavailable + coverage.symlinks;
    bool more = !summary_only && (skip + (uint64_t)count) < (uint64_t)total;
    bool incomplete = omitted || coverage.depth || coverage.limit || unavail_all;
    char stats[256], snapshot[65], key[96];
    (void)snprintf(stats, sizeof(stats), ",\"scanned_files\":%zu,\"skipped_files\":%zu,\"depth_omissions\":%zu,\"limit_omissions\":%zu,\"unavailable_entries\":%zu", total, omitted, coverage.depth, coverage.limit, unavail_all);
    mnai_slist_free(&files);
    mnai_buf_puts(&identity, stats);
    if (identity.bad || entries.bad) { mnai_mgrp_free(&ext_tab); mnai_mgrp_free(&dir_tab); mnai_buf_free(&identity); mnai_buf_free(&entries); return -1; }
    mnai_sha256_hex((const uint8_t *)identity.d, identity.n, snapshot); mnai_buf_free(&identity);
    mnai_page_key(snapshot, skip, key);
    if (cursor && (skip >= (uint64_t)total || strcmp(cursor, key) != 0)) { mnai_mgrp_free(&ext_tab); mnai_mgrp_free(&dir_tab); mnai_buf_free(&entries); return -2; }

    if (summary_only) {
        if (ext_tab.n > 1U) { qsort(ext_tab.entries, ext_tab.n, sizeof(mnai_mgrp_t), mnai_cmp_mgrp); }
        if (dir_tab.n > 1U) { qsort(dir_tab.entries, dir_tab.n, sizeof(mnai_mgrp_t), mnai_cmp_mgrp); }
        mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"summary_only\":true,\"total_files\":"); mnai_buf_u64(jb, (uint64_t)total);
        mnai_buf_puts(jb, ",\"total_bytes\":"); mnai_buf_u64(jb, sum_bytes);
        mnai_buf_puts(jb, ",\"total_lines\":"); mnai_buf_u64(jb, sum_lines);
        mnai_buf_puts(jb, ",\"utf8_files\":"); mnai_buf_u64(jb, u8_cnt);
        mnai_buf_puts(jb, ",\"binary_files\":"); mnai_buf_u64(jb, bin_cnt);
        mnai_buf_puts(jb, ",\"by_extension\":{");
        for (size_t i = 0U; i < ext_tab.n && i < 128U; ++i) {
            if (i > 0U) { mnai_buf_putc(jb, ','); }
            mnai_buf_putc(jb, '"'); mnai_buf_json_esc(jb, ext_tab.entries[i].text, strlen(ext_tab.entries[i].text));
            mnai_buf_puts(jb, "\":"); mnai_buf_u64(jb, ext_tab.entries[i].occurrences);
        }
        mnai_buf_puts(jb, "},\"by_top_dir\":{");
        for (size_t i = 0U; i < dir_tab.n && i < 128U; ++i) {
            if (i > 0U) { mnai_buf_putc(jb, ','); }
            mnai_buf_putc(jb, '"'); mnai_buf_json_esc(jb, dir_tab.entries[i].text, strlen(dir_tab.entries[i].text));
            mnai_buf_puts(jb, "\":"); mnai_buf_u64(jb, dir_tab.entries[i].occurrences);
        }
        mnai_buf_putc(jb, '}');
        mnai_buf_free(&entries);
    } else {
        mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"count\":"); mnai_buf_u64(jb, (uint64_t)count);
        mnai_buf_puts(jb, ",\"total_files\":"); mnai_buf_u64(jb, (uint64_t)total);
        mnai_buf_puts(jb, ",\"entries\":["); mnai_buf_put(jb, entries.d, entries.n); mnai_buf_free(&entries);
        mnai_buf_putc(jb, ']');
    }
    mnai_mgrp_free(&ext_tab); mnai_mgrp_free(&dir_tab);
    if (filtered_out > 0U) { mnai_buf_puts(jb, ",\"filtered_out_files\":"); mnai_buf_u64(jb, (uint64_t)filtered_out); }
    mnai_buf_puts(jb, ",\"snapshot_sha256\":\""); mnai_buf_puts(jb, snapshot); mnai_buf_putc(jb, '"');
    mnai_buf_puts(jb, stats);
    mnai_buf_puts(jb, (incomplete || more) ? ",\"complete\":false" : ",\"complete\":true");
    if (more) {
        mnai_page_key(snapshot, skip + (uint64_t)count, key);
        mnai_buf_puts(jb, ",\"has_more\":true,\"next_cursor\":\""); mnai_buf_puts(jb, key); mnai_buf_putc(jb, '"');
        mnai_buf_puts(jb, ",\"hint\":\"More files available: pass next_cursor, narrow path/glob/extensions, or set summary_only:true.\"");
    } else {
        mnai_buf_puts(jb, ",\"has_more\":false");
        if (incomplete) { mnai_buf_puts(jb, ",\"hint\":\"Some entries were omitted; narrow path to inspect.\""); }
    }
    mnai_buf_putc(jb, '}');
    return jb->bad ? -1 : 0;
}
static int mnai_op_list(const char *rel_dir, const char *cursor, mnai_buf_t *jb) {
    return mnai_op_list_ex(rel_dir, cursor, NULL, NULL, 0U, false, jb);
}

/* =========================================================================
 * Deterministic Structured-Data Query Engine (CSV/TSV/DSV, JSON, JSONL)
 * ========================================================================= */

typedef struct {
    char *key;
    uint64_t count;
} mnai_hkv_t;
typedef struct {
    mnai_hkv_t *entries;
    size_t n;
    size_t cap;
    size_t *slots; /* 1-based index into entries, 0 = empty */
    size_t slot_cap;
} mnai_hist_t;
static void mnai_hist_free(mnai_hist_t *h) {
    for (size_t i = 0U; i < h->n; ++i) { free(h->entries[i].key); }
    free(h->entries); free(h->slots);
    memset(h, 0, sizeof(*h));
}
static bool mnai_hist_rehash(mnai_hist_t *h, size_t new_sc) {
    size_t *ns = (size_t *)calloc(new_sc, sizeof(size_t));
    if (ns == NULL) { return false; }
    size_t mask = new_sc - 1U;
    for (size_t i = 0U; i < h->n; ++i) {
        size_t pos = (size_t)(mnai_fnv1a(h->entries[i].key, strlen(h->entries[i].key)) & (uint64_t)mask);
        while (ns[pos] != 0U) { pos = (pos + 1U) & mask; }
        ns[pos] = i + 1U;
    }
    free(h->slots);
    h->slots = ns;
    h->slot_cap = new_sc;
    return true;
}
static bool mnai_hist_inc(mnai_hist_t *h, const char *key, size_t klen) {
    if (h->slot_cap == 0U || (h->n + 1U) * 2U > h->slot_cap) {
        size_t nsc = (h->slot_cap == 0U) ? 64U : (h->slot_cap * 2U);
        if (!mnai_hist_rehash(h, nsc)) { return false; }
    }
    size_t mask = h->slot_cap - 1U;
    size_t pos = (size_t)(mnai_fnv1a(key, klen) & (uint64_t)mask);
    while (h->slots[pos] != 0U) {
        size_t idx = h->slots[pos] - 1U;
        if (strlen(h->entries[idx].key) == klen && memcmp(h->entries[idx].key, key, klen) == 0) {
            ++h->entries[idx].count;
            return true;
        }
        pos = (pos + 1U) & mask;
    }
    if (h->n == h->cap) {
        size_t nc = (h->cap == 0U) ? 32U : (h->cap * 2U);
        mnai_hkv_t *ne = (mnai_hkv_t *)realloc(h->entries, nc * sizeof(mnai_hkv_t));
        if (ne == NULL) { return false; }
        h->entries = ne; h->cap = nc;
    }
    char *kcp = mnai_strndup(key, klen);
    if (kcp == NULL) { return false; }
    h->entries[h->n].key = kcp;
    h->entries[h->n].count = 1ULL;
    ++h->n;
    h->slots[pos] = h->n;
    return true;
}
static int mnai_cmp_hkv(const void *a, const void *b) {
    const mnai_hkv_t *ha = (const mnai_hkv_t *)a, *hb = (const mnai_hkv_t *)b;
    return strcmp(ha->key, hb->key);
}

enum {
    MNAI_QAGG_COUNT_ALL = 0,
    MNAI_QAGG_COUNT_NN = 1,
    MNAI_QAGG_SUM = 2,
    MNAI_QAGG_AVG = 3,
    MNAI_QAGG_MIN = 4,
    MNAI_QAGG_MAX = 5,
    MNAI_QAGG_COUNT_DISTINCT = 6
};
typedef struct {
    int op;
    char field[128];
    char alias[128];
} mnai_qagg_spec_t;
typedef struct {
    bool enabled;
    char field[128];
    bool desc;
    bool numeric;
} mnai_qorder_t;
typedef struct {
    const char *field;
    const char *op;
    const char *value;
    const char *const *in_vals;
    size_t n_in_vals;
} mnai_qflt_t;
typedef struct {
    const char *id;
    const char *path;
    const char *format;
    char delimiter;
    bool has_delimiter;
    bool has_header;
    const char *const *headers;
    size_t n_headers;
    const char *array_path;
    const mnai_qflt_t *filters;
    size_t n_filters;
    const char *const *group_by;
    size_t n_group_by;
    const char *const *select;
    size_t n_select;
    const mnai_qagg_spec_t *aggs;
    size_t n_aggs;
    mnai_qorder_t order_by;
    uint64_t limit;
    bool has_limit;
    uint64_t offset;
    bool count_only;
    bool schema_only;
} mnai_qreq_t;

static bool mnai_dbl_finite(double d) { return d >= -DBL_MAX && d <= DBL_MAX; }
static bool mnai_i64_add_checked(int64_t a, int64_t b, int64_t *out) {
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b)) { return false; }
    *out = a + b;
    return true;
}
static bool mnai_parse_strict_num(const char *s, size_t n, double *out_d, bool *out_has_i64, int64_t *out_i64) {
    if (out_has_i64 != NULL) { *out_has_i64 = false; }
    if (out_i64 != NULL) { *out_i64 = 0; }
    if (s == NULL) { return false; }
    size_t a = 0U, b = n;
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) { ++a; }
    while (b > a && (s[b - 1U] == ' ' || s[b - 1U] == '\t' || s[b - 1U] == '\r' || s[b - 1U] == '\n')) { --b; }
    size_t len = b - a;
    if (len == 0U || len >= 96U) { return false; }
    const char *p = s + a;
    size_t i = 0U;
    if (p[i] == '-') { ++i; }
    if (i >= len) { return false; }
    bool is_int = true;
    if (p[i] == '0') {
        ++i;
        if (i < len && p[i] >= '0' && p[i] <= '9') { return false; }
    } else if (p[i] >= '1' && p[i] <= '9') {
        while (i < len && p[i] >= '0' && p[i] <= '9') { ++i; }
    } else { return false; }
    if (i < len && p[i] == '.') {
        is_int = false;
        ++i;
        if (i >= len || p[i] < '0' || p[i] > '9') { return false; }
        while (i < len && p[i] >= '0' && p[i] <= '9') { ++i; }
    }
    if (i < len && (p[i] == 'e' || p[i] == 'E')) {
        is_int = false;
        ++i;
        if (i < len && (p[i] == '+' || p[i] == '-')) { ++i; }
        if (i >= len || p[i] < '0' || p[i] > '9') { return false; }
        while (i < len && p[i] >= '0' && p[i] <= '9') { ++i; }
    }
    if (i != len) { return false; }
    char buf[100];
    memcpy(buf, p, len); buf[len] = '\0';
    if (is_int) {
        errno = 0; char *ep = NULL;
        long long iv = strtoll(buf, &ep, 10);
        if (errno == 0 && ep == buf + len) {
            if (out_has_i64 != NULL) { *out_has_i64 = true; }
            if (out_i64 != NULL) { *out_i64 = (int64_t)iv; }
        }
    }
    errno = 0; char *dp = NULL;
    double dv = strtod(buf, &dp);
    if (errno == ERANGE || dp != buf + len || !mnai_dbl_finite(dv)) { return false; }
    if (dv == 0.0) { dv = 0.0; } /* normalize -0.0 */
    if (out_d != NULL) { *out_d = dv; }
    return true;
}
static size_t mnai_utf8_codepoints(const char *s, size_t n) {
    size_t cp = 0U;
    for (size_t i = 0U; i < n; ++i) {
        if (((unsigned char)s[i] & 0xC0U) != 0x80U) { ++cp; }
    }
    return cp;
}
static void mnai_buf_dbl(mnai_buf_t *b, double d) {
    if (!mnai_dbl_finite(d)) { mnai_buf_puts(b, "null"); return; }
    if (d == 0.0) { mnai_buf_putc(b, '0'); return; }
    char nb[64];
    (void)snprintf(nb, sizeof(nb), "%.17g", d);
    mnai_buf_puts(b, nb);
}
static bool mnai_parse_agg_str(const char *raw, mnai_qagg_spec_t *out) {
    if (raw == NULL || out == NULL) { return false; }
    memset(out, 0, sizeof(*out));
    size_t n = strlen(raw);
    size_t a = 0U, b = n;
    while (a < b && (raw[a] == ' ' || raw[a] == '\t')) { ++a; }
    while (b > a && (raw[b - 1U] == ' ' || raw[b - 1U] == '\t')) { --b; }
    if (b <= a || (b - a) >= 120U) { return false; }
    const char *s = raw + a; size_t sn = b - a;
    const char *lp = (const char *)memchr(s, '(', sn);
    if (lp == NULL) { return false; }
    const char *rp = (const char *)memchr(lp + 1, ')', (size_t)((s + sn) - (lp + 1)));
    if (rp == NULL) { return false; }
    size_t fn_len = (size_t)(lp - s);
    while (fn_len > 0U && (s[fn_len - 1U] == ' ' || s[fn_len - 1U] == '\t')) { --fn_len; }
    const char *fa = lp + 1, *fb = rp;
    while (fa < fb && (*fa == ' ' || *fa == '\t')) { ++fa; }
    while (fb > fa && (fb[-1] == ' ' || fb[-1] == '\t')) { --fb; }
    size_t fl = (size_t)(fb - fa);
    if (fl == 0U || fl >= sizeof(out->field)) { return false; }
    if (mnai_seg_eq_ci(s, fn_len, "count")) {
        out->op = (fl == 1U && fa[0] == '*') ? MNAI_QAGG_COUNT_ALL : MNAI_QAGG_COUNT_NN;
    } else if (mnai_seg_eq_ci(s, fn_len, "sum")) { out->op = MNAI_QAGG_SUM; }
    else if (mnai_seg_eq_ci(s, fn_len, "avg") || mnai_seg_eq_ci(s, fn_len, "mean")) { out->op = MNAI_QAGG_AVG; }
    else if (mnai_seg_eq_ci(s, fn_len, "min")) { out->op = MNAI_QAGG_MIN; }
    else if (mnai_seg_eq_ci(s, fn_len, "max")) { out->op = MNAI_QAGG_MAX; }
    else if (mnai_seg_eq_ci(s, fn_len, "count_distinct") || mnai_seg_eq_ci(s, fn_len, "nunique")) { out->op = MNAI_QAGG_COUNT_DISTINCT; }
    else { return false; }
    if (out->op != MNAI_QAGG_COUNT_ALL && fl == 1U && fa[0] == '*') { return false; }
    memcpy(out->field, fa, fl); out->field[fl] = '\0';
    const char *tail = rp + 1;
    size_t tlen = (size_t)((s + sn) - tail);
    while (tlen > 0U && (*tail == ' ' || *tail == '\t')) { ++tail; --tlen; }
    if (tlen > 0U) {
        if (tlen > 3U && mnai_seg_eq_ci(tail, 2U, "as") && (tail[2] == ' ' || tail[2] == '\t')) {
            tail += 3; tlen -= 3U;
            while (tlen > 0U && (*tail == ' ' || *tail == '\t')) { ++tail; --tlen; }
            if (tlen == 0U || tlen >= sizeof(out->alias)) { return false; }
            memcpy(out->alias, tail, tlen); out->alias[tlen] = '\0';
        } else { return false; }
    } else {
        size_t full_l = (size_t)((rp + 1) - s);
        if (full_l >= sizeof(out->alias)) { full_l = sizeof(out->alias) - 1U; }
        memcpy(out->alias, s, full_l); out->alias[full_l] = '\0';
    }
    return true;
}
static bool mnai_parse_order_str(const char *raw, mnai_qorder_t *out) {
    if (raw == NULL || out == NULL) { return false; }
    memset(out, 0, sizeof(*out));
    size_t n = strlen(raw);
    size_t a = 0U, b = n;
    while (a < b && (raw[a] == ' ' || raw[a] == '\t')) { ++a; }
    while (b > a && (raw[b - 1U] == ' ' || raw[b - 1U] == '\t')) { --b; }
    if (b <= a || (b - a) >= 120U) { return false; }
    const char *s = raw + a; size_t sn = b - a;
    if (s[0] == '-') { out->desc = true; ++s; --sn; }
    else if (s[0] == '+') { out->desc = false; ++s; --sn; }
    else if (sn > 5U && mnai_seg_eq_ci(s + sn - 4U, 4U, "desc") && (s[sn - 5U] == ' ' || s[sn - 5U] == '\t')) {
        out->desc = true; sn -= 5U;
    } else if (sn > 4U && mnai_seg_eq_ci(s + sn - 3U, 3U, "asc") && (s[sn - 4U] == ' ' || s[sn - 4U] == '\t')) {
        out->desc = false; sn -= 4U;
    }
    while (sn > 0U && (s[sn - 1U] == ' ' || s[sn - 1U] == '\t')) { --sn; }
    if (sn == 0U || sn >= sizeof(out->field)) { return false; }
    memcpy(out->field, s, sn); out->field[sn] = '\0';
    out->numeric = true;
    out->enabled = true;
    return true;
}

static void mnai_qabstain(mnai_buf_t *jb, const char *reason) {
    mnai_buf_puts(jb, "{\"status\":\"abstain\",\"reason\":\"");
    mnai_buf_json_esc(jb, reason, strlen(reason));
    mnai_buf_puts(jb, "\",\"doNotRetryShell\":true}");
}
static const char *mnai_qop_norm(const char *op) {
    if (op == NULL) { return NULL; }
    if (strcmp(op, "=") == 0 || strcmp(op, "==") == 0) { return "eq"; }
    if (strcmp(op, "!=") == 0) { return "ne"; }
    if (strcmp(op, ">") == 0) { return "gt"; }
    if (strcmp(op, ">=") == 0) { return "gte"; }
    if (strcmp(op, "<") == 0) { return "lt"; }
    if (strcmp(op, "<=") == 0) { return "lte"; }
    return op;
}
static bool mnai_qop_valid(const char *op_in) {
    const char *op = mnai_qop_norm(op_in);
    if (op == NULL) { return false; }
    return strcmp(op, "eq") == 0 || strcmp(op, "ne") == 0 || strcmp(op, "eq_ci") == 0 ||
           strcmp(op, "contains") == 0 || strcmp(op, "icontains") == 0 ||
           strcmp(op, "exact_contains") == 0 || strcmp(op, "starts_with") == 0 ||
           strcmp(op, "in") == 0 ||
           strcmp(op, "gt") == 0 || strcmp(op, "gte") == 0 ||
           strcmp(op, "lt") == 0 || strcmp(op, "lte") == 0 ||
           strcmp(op, "num_eq") == 0 || strcmp(op, "num_ne") == 0 ||
           strcmp(op, "is_null") == 0 || strcmp(op, "not_null") == 0 ||
           strcmp(op, "len_eq") == 0 || strcmp(op, "len_gt") == 0 ||
           strcmp(op, "len_gte") == 0 || strcmp(op, "len_lt") == 0 ||
           strcmp(op, "len_lte") == 0 || strcmp(op, "array_contains") == 0;
}

enum {
    MNAI_QV_MISSING = 0,
    MNAI_QV_NULL = 1,
    MNAI_QV_MASKED = 2,
    MNAI_QV_BOOL = 3,
    MNAI_QV_NUM = 4,
    MNAI_QV_STR = 5,
    MNAI_QV_ARR = 6,
    MNAI_QV_OBJ = 7
};
typedef struct {
    int kind;
    const char *s;
    size_t sn;
    double num;
    bool has_num;
    bool has_i64;
    int64_t i64;
    bool bval;
    size_t elem_len;
    const mnai_jval_t *jref;
    bool is_csv_empty;
} mnai_qcell_t;

static bool mnai_qmatch_str_op(const char *s, size_t sn, const char *op, const mnai_qflt_t *f) {
    const char *t = (f->value != NULL) ? f->value : "";
    size_t tn = strlen(t);
    if (s == NULL) { return strcmp(op, "ne") == 0; }
    if (strcmp(op, "eq") == 0) { return sn == tn && (sn == 0U || memcmp(s, t, sn) == 0); }
    if (strcmp(op, "ne") == 0) { return !(sn == tn && (sn == 0U || memcmp(s, t, sn) == 0)); }
    if (strcmp(op, "eq_ci") == 0) { return mnai_seg_eq_ci(s, sn, t); }
    if (strcmp(op, "contains") == 0 || strcmp(op, "icontains") == 0) { return mnai_contains_ci(s, sn, t, tn); }
    if (strcmp(op, "exact_contains") == 0) {
        if (tn == 0U) { return true; }
        if (sn < tn) { return false; }
        for (size_t i = 0U; i + tn <= sn; ++i) { if (memcmp(s + i, t, tn) == 0) { return true; } }
        return false;
    }
    if (strcmp(op, "starts_with") == 0) { return sn >= tn && (tn == 0U || memcmp(s, t, tn) == 0); }
    if (strcmp(op, "in") == 0) {
        if (f->in_vals != NULL && f->n_in_vals > 0U) {
            for (size_t i = 0U; i < f->n_in_vals; ++i) {
                const char *iv = (f->in_vals[i] != NULL) ? f->in_vals[i] : "";
                size_t il = strlen(iv);
                if (sn == il && (sn == 0U || memcmp(s, iv, sn) == 0)) { return true; }
            }
            return false;
        }
        size_t pos = 0U;
        for (;;) {
            size_t e = pos;
            while (e < tn && t[e] != ',') { ++e; }
            size_t a = pos, b = e;
            while (a < b && (t[a] == ' ' || t[a] == '\t' || t[a] == '\r' || t[a] == '\n')) { ++a; }
            while (b > a && (t[b - 1U] == ' ' || t[b - 1U] == '\t' || t[b - 1U] == '\r' || t[b - 1U] == '\n')) { --b; }
            size_t in_len = b - a;
            if (sn == in_len && (sn == 0U || memcmp(s, t + a, sn) == 0)) { return true; }
            if (e >= tn) { break; }
            pos = e + 1U;
        }
        return false;
    }
    return false;
}
static int mnai_cmp_i64_dbl(int64_t iv, double dv) {
    /* 2^63 = 9223372036854775808.0 is exact in IEEE-754 double */
    const double two63 = 9223372036854775808.0;
    if (dv >= two63) { return -1; }
    if (dv < -two63) { return 1; }
    if (dv == -two63) { return (iv == INT64_MIN) ? 0 : 1; }
    int64_t di = (int64_t)dv;
    double frac = dv - (double)di;
    if (iv < di) { return -1; }
    if (iv > di) { return 1; }
    if (frac > 0.0) { return -1; }
    if (frac < 0.0) { return 1; }
    return 0;
}
static int mnai_qcmp_num(double a, bool a_i, int64_t ai, double b, bool b_i, int64_t bi) {
    if (a_i && b_i) { return (ai < bi) ? -1 : ((ai > bi) ? 1 : 0); }
    if (a_i && !b_i) { return mnai_cmp_i64_dbl(ai, b); }
    if (!a_i && b_i) { return -mnai_cmp_i64_dbl(bi, a); }
    return (a < b) ? -1 : ((a > b) ? 1 : 0);
}
static bool mnai_qmatch_cell(const mnai_qcell_t *c, const mnai_qflt_t *f) {
    const char *op = mnai_qop_norm(f->op);
    if (op == NULL) { return false; }
    /* Closed-oracle contract: v2 ops ALWAYS evaluate false on MNAI_QV_MASKED */
    if (strcmp(op, "is_null") == 0) {
        if (c->kind == MNAI_QV_MASKED) { return false; }
        return c->kind == MNAI_QV_MISSING || c->kind == MNAI_QV_NULL || c->is_csv_empty;
    }
    if (strcmp(op, "not_null") == 0) {
        if (c->kind == MNAI_QV_MASKED) { return false; }
        return !(c->kind == MNAI_QV_MISSING || c->kind == MNAI_QV_NULL || c->is_csv_empty);
    }
    if (strcmp(op, "gt") == 0 || strcmp(op, "gte") == 0 || strcmp(op, "lt") == 0 ||
        strcmp(op, "lte") == 0 || strcmp(op, "num_eq") == 0 || strcmp(op, "num_ne") == 0) {
        if (c->kind == MNAI_QV_MASKED || !c->has_num) { return false; }
        double rhs = 0.0; bool rhs_i = false; int64_t rhs_i64 = 0;
        const char *tv = (f->value != NULL) ? f->value : "";
        if (!mnai_parse_strict_num(tv, strlen(tv), &rhs, &rhs_i, &rhs_i64)) { return false; }
        int cmp = mnai_qcmp_num(c->num, c->has_i64, c->i64, rhs, rhs_i, rhs_i64);
        if (strcmp(op, "gt") == 0) { return cmp > 0; }
        if (strcmp(op, "gte") == 0) { return cmp >= 0; }
        if (strcmp(op, "lt") == 0) { return cmp < 0; }
        if (strcmp(op, "lte") == 0) { return cmp <= 0; }
        if (strcmp(op, "num_eq") == 0) { return cmp == 0; }
        return cmp != 0;
    }
    if (strcmp(op, "len_eq") == 0 || strcmp(op, "len_gt") == 0 || strcmp(op, "len_gte") == 0 ||
        strcmp(op, "len_lt") == 0 || strcmp(op, "len_lte") == 0) {
        if (c->kind == MNAI_QV_MASKED || c->kind == MNAI_QV_MISSING || c->kind == MNAI_QV_NULL ||
            c->kind == MNAI_QV_BOOL || c->kind == MNAI_QV_NUM) { return false; }
        uint64_t rhs = 0ULL;
        if (f->value == NULL || !mnai_parse_u64(f->value, &rhs)) { return false; }
        uint64_t lv = (uint64_t)c->elem_len;
        if (strcmp(op, "len_eq") == 0) { return lv == rhs; }
        if (strcmp(op, "len_gt") == 0) { return lv > rhs; }
        if (strcmp(op, "len_gte") == 0) { return lv >= rhs; }
        if (strcmp(op, "len_lt") == 0) { return lv < rhs; }
        return lv <= rhs;
    }
    if (strcmp(op, "array_contains") == 0) {
        if (c->kind != MNAI_QV_ARR || c->jref == NULL || c->jref->type != MNAI_JARR) { return false; }
        const char *tv = (f->value != NULL) ? f->value : "";
        size_t tvn = strlen(tv);
        double tn = 0.0; bool t_has_i = false; int64_t ti = 0;
        bool t_is_num = mnai_parse_strict_num(tv, tvn, &tn, &t_has_i, &ti);
        for (size_t i = 0U; i < c->jref->n; ++i) {
            const mnai_jval_t *el = c->jref->items[i];
            if (el == NULL || mnai_jval_has_secret(el)) { continue; }
            if (el->type == MNAI_JSTR) {
                if (el->n == tvn && (tvn == 0U || memcmp(el->s, tv, tvn) == 0)) { return true; }
            } else if (el->type == MNAI_JNUM && t_is_num) {
                double en = 0.0; bool e_has_i = false; int64_t ei = 0;
                if (mnai_parse_strict_num(el->s, el->n, &en, &e_has_i, &ei) &&
                    mnai_qcmp_num(en, e_has_i, ei, tn, t_has_i, ti) == 0) { return true; }
            } else if (el->type == MNAI_JBOOL) {
                const char *bs = el->b ? "true" : "false";
                if (strcmp(bs, tv) == 0) { return true; }
            } else if (el->type == MNAI_JNULL && strcmp(tv, "null") == 0) {
                return true;
            }
        }
        return false;
    }
    /* Legacy v0.4.0 string ops */
    if (c->kind == MNAI_QV_MISSING) { return mnai_qmatch_str_op(NULL, 0U, op, f); }
    if (c->kind == MNAI_QV_MASKED) { return mnai_qmatch_str_op("[REDACTED]", 10U, op, f); }
    if (c->kind == MNAI_QV_NULL) { return mnai_qmatch_str_op("null", 4U, op, f); }
    if (c->kind == MNAI_QV_BOOL) {
        const char *bs = c->bval ? "true" : "false";
        return mnai_qmatch_str_op(bs, strlen(bs), op, f);
    }
    if (c->s != NULL) { return mnai_qmatch_str_op(c->s, c->sn, op, f); }
    if (c->jref != NULL) {
        mnai_buf_t sb; mnai_buf_init(&sb);
        mnai_jval_scalar_str(c->jref, &sb);
        bool ok = !sb.bad && mnai_qmatch_str_op(sb.d != NULL ? sb.d : "", sb.n, op, f);
        mnai_buf_free(&sb);
        return ok;
    }
    return false;
}
static bool mnai_jobj_key_is_masked(const mnai_jval_t *obj, size_t i) {
    if (obj->key_pem_masked != NULL && obj->key_pem_masked[i]) { return true; }
    return mnai_secret_kinds_in(obj->keys[i], strlen(obj->keys[i])) != 0U;
}
static const mnai_jval_t *mnai_qlookup_jval(const mnai_jval_t *row, const char *field) {
    if (row == NULL || field == NULL || field[0] == '\0') { return NULL; }
    if (row->pem_masked) { return &g_mnai_masked_jval; }
    if (row->type == MNAI_JOBJ) {
        for (size_t i = 0U; i < row->n; ++i) {
            if (mnai_jobj_key_is_masked(row, i)) {
                if (strcmp(field, "[REDACTED]") == 0) { return &g_mnai_masked_jval; }
                continue;
            }
            if (strcmp(row->keys[i], field) == 0) { return row->items[i]; }
        }
    }
    const mnai_jval_t *cur = row;
    const char *p = field;
    while (*p != '\0') {
        if (cur == NULL) { return NULL; }
        if (cur->pem_masked) { return &g_mnai_masked_jval; }
        const char *dot = strchr(p, '.');
        size_t slen = (dot != NULL) ? (size_t)(dot - p) : strlen(p);
        if (cur->type == MNAI_JOBJ) {
            const mnai_jval_t *next = NULL;
            for (size_t i = 0U; i < cur->n; ++i) {
                if (mnai_jobj_key_is_masked(cur, i)) {
                    if (slen == 10U && memcmp(p, "[REDACTED]", 10U) == 0) { return &g_mnai_masked_jval; }
                    continue;
                }
                if (strlen(cur->keys[i]) == slen && memcmp(cur->keys[i], p, slen) == 0) { next = cur->items[i]; break; }
            }
            if (next == NULL) { return NULL; }
            cur = next;
        } else if (cur->type == MNAI_JARR) {
            char nb[24];
            if (slen == 0U || slen >= sizeof(nb)) { return NULL; }
            memcpy(nb, p, slen); nb[slen] = '\0';
            uint64_t idx = 0ULL;
            if (!mnai_parse_u64(nb, &idx) || idx >= (uint64_t)cur->n) { return NULL; }
            cur = cur->items[(size_t)idx];
        } else { return NULL; }
        if (dot == NULL) { break; }
        p = dot + 1;
    }
    return cur;
}
static void mnai_qcell_from_csv(const mnai_slist_t *row, const bool *row_masked, int cidx, mnai_qcell_t *out) {
    memset(out, 0, sizeof(*out));
    if (cidx < 0) { out->kind = MNAI_QV_MISSING; return; }
    if ((size_t)cidx >= row->n) {
        out->kind = MNAI_QV_STR; out->s = ""; out->sn = 0U; out->is_csv_empty = true; return;
    }
    if (row_masked != NULL && row_masked[(size_t)cidx]) { out->kind = MNAI_QV_MASKED; return; }
    const char *v = row->v[(size_t)cidx];
    size_t vn = strlen(v);
    out->kind = MNAI_QV_STR; out->s = v; out->sn = vn;
    out->is_csv_empty = (vn == 0U);
    out->elem_len = mnai_utf8_codepoints(v, vn);
    if (vn > 0U && mnai_parse_strict_num(v, vn, &out->num, &out->has_i64, &out->i64)) {
        out->has_num = true;
    }
}
static void mnai_qcell_from_jval(const mnai_jval_t *v, mnai_qcell_t *out) {
    memset(out, 0, sizeof(*out));
    if (v == NULL) { out->kind = MNAI_QV_MISSING; return; }
    if (mnai_jval_has_secret(v)) { out->kind = MNAI_QV_MASKED; return; }
    out->jref = v;
    if (v->type == MNAI_JNULL) { out->kind = MNAI_QV_NULL; return; }
    if (v->type == MNAI_JBOOL) { out->kind = MNAI_QV_BOOL; out->bval = v->b; return; }
    if (v->type == MNAI_JNUM) {
        out->kind = MNAI_QV_NUM; out->s = v->s; out->sn = v->n;
        if (mnai_parse_strict_num(v->s, v->n, &out->num, &out->has_i64, &out->i64)) { out->has_num = true; }
        return;
    }
    if (v->type == MNAI_JSTR) {
        out->kind = MNAI_QV_STR; out->s = v->s; out->sn = v->n;
        out->elem_len = mnai_utf8_codepoints(v->s, v->n);
        if (v->n > 0U && mnai_parse_strict_num(v->s, v->n, &out->num, &out->has_i64, &out->i64)) { out->has_num = true; }
        return;
    }
    if (v->type == MNAI_JARR) { out->kind = MNAI_QV_ARR; out->elem_len = v->n; return; }
    if (v->type == MNAI_JOBJ) { out->kind = MNAI_QV_OBJ; out->elem_len = v->n; return; }
}

typedef struct {
    uint64_t cnt;
    double sum;
    double min_v;
    double max_v;
    int64_t sum_i64;
    int64_t min_i64;
    int64_t max_i64;
    bool has_num;
    bool sum_overflow;
    bool sum_is_i64;
    bool min_is_i64;
    bool max_is_i64;
    bool oom;
    mnai_hist_t distinct;
    bool distinct_capped;
} mnai_qagg_acc_t;
static void mnai_qagg_acc_free(mnai_qagg_acc_t *a) {
    mnai_hist_free(&a->distinct);
    memset(a, 0, sizeof(*a));
}
static void mnai_qcell_distinct_key(const mnai_qcell_t *c, mnai_buf_t *out) {
    char nb[64];
    if (c->kind == MNAI_QV_NULL) {
        mnai_buf_puts(out, "n");
    } else if (c->kind == MNAI_QV_BOOL) {
        mnai_buf_puts(out, c->bval ? "b:1" : "b:0");
    } else if (c->kind == MNAI_QV_NUM) {
        if (c->has_i64) {
            (void)snprintf(nb, sizeof(nb), "i:%lld", (long long)c->i64);
        } else {
            double dv = (c->num == 0.0) ? 0.0 : c->num;
            (void)snprintf(nb, sizeof(nb), "d:%.17g", dv);
        }
        mnai_buf_puts(out, nb);
    } else if (c->kind == MNAI_QV_STR) {
        mnai_buf_puts(out, "s:");
        if (c->s != NULL && c->sn > 0U) { mnai_buf_put(out, c->s, c->sn); }
    } else if (c->kind == MNAI_QV_ARR && c->jref != NULL) {
        mnai_buf_puts(out, "a:");
        mnai_jval_write_json_ex(c->jref, out, true, c->jref->pem_masked, NULL, NULL);
    } else if (c->kind == MNAI_QV_OBJ && c->jref != NULL) {
        mnai_buf_puts(out, "o:");
        mnai_jval_write_json_ex(c->jref, out, true, c->jref->pem_masked, NULL, NULL);
    } else if (c->s != NULL) {
        mnai_buf_puts(out, "s:");
        mnai_buf_put(out, c->s, c->sn);
    }
}
static bool mnai_dbl_add_overflows(double a, double b) {
    if (!mnai_dbl_finite(a) || !mnai_dbl_finite(b)) { return true; }
    if ((a > 0.0 && b > 0.0) || (a < 0.0 && b < 0.0)) {
        double ax = (a < 0.0) ? -a : a;
        double ay = (b < 0.0) ? -b : b;
        if (ax < ay) { double t = ax; ax = ay; ay = t; }
        if (ax >= (DBL_MAX * 0.5)) {
            double rem = DBL_MAX - ax; /* exact by Sterbenz's lemma */
            if (ay > rem) { return true; }
        }
    }
    return false;
}
static void mnai_qagg_acc_step(mnai_qagg_acc_t *a, const mnai_qagg_spec_t *sp, const mnai_qcell_t *c) {
    if (sp->op == MNAI_QAGG_COUNT_ALL) { ++a->cnt; return; }
    if (c->kind == MNAI_QV_MASKED || c->kind == MNAI_QV_MISSING || c->kind == MNAI_QV_NULL || c->is_csv_empty) { return; }
    if (sp->op == MNAI_QAGG_COUNT_NN) { ++a->cnt; return; }
    if (sp->op == MNAI_QAGG_COUNT_DISTINCT) {
        if (a->distinct.n >= 16384U) { a->distinct_capped = true; return; }
        mnai_buf_t tmp; mnai_buf_init(&tmp);
        mnai_qcell_distinct_key(c, &tmp);
        if (tmp.bad) { a->oom = true; mnai_buf_free(&tmp); return; }
        const char *ks = (tmp.d != NULL) ? tmp.d : "";
        size_t prev_n = a->distinct.n;
        if (!mnai_hist_inc(&a->distinct, ks, tmp.n)) { a->oom = true; }
        else if (a->distinct.n > prev_n) { ++a->cnt; }
        mnai_buf_free(&tmp);
        return;
    }
    if (!c->has_num) { return; }
    ++a->cnt;
    if (!a->has_num) {
        a->has_num = true;
        a->min_v = c->num; a->min_is_i64 = c->has_i64; a->min_i64 = c->has_i64 ? c->i64 : 0;
        a->max_v = c->num; a->max_is_i64 = c->has_i64; a->max_i64 = c->has_i64 ? c->i64 : 0;
        a->sum = c->num;
        a->sum_overflow = false;
        if (c->has_i64) { a->sum_is_i64 = true; a->sum_i64 = c->i64; }
        else { a->sum_is_i64 = false; a->sum_i64 = 0; }
    } else {
        if (mnai_qcmp_num(c->num, c->has_i64, c->i64, a->min_v, a->min_is_i64, a->min_i64) < 0) {
            a->min_v = c->num; a->min_is_i64 = c->has_i64; a->min_i64 = c->has_i64 ? c->i64 : 0;
        }
        if (mnai_qcmp_num(c->num, c->has_i64, c->i64, a->max_v, a->max_is_i64, a->max_i64) > 0) {
            a->max_v = c->num; a->max_is_i64 = c->has_i64; a->max_i64 = c->has_i64 ? c->i64 : 0;
        }
        if (a->sum_is_i64) {
            int64_t ns = 0;
            if (c->has_i64 && mnai_i64_add_checked(a->sum_i64, c->i64, &ns)) {
                a->sum_i64 = ns;
                a->sum = (double)ns;
                return;
            }
            a->sum = (double)a->sum_i64;
            a->sum_is_i64 = false;
        }
        if (!a->sum_overflow) {
            if (mnai_dbl_add_overflows(a->sum, c->num)) {
                a->sum_overflow = true;
            } else {
                double s = a->sum + c->num;
                if (!mnai_dbl_finite(s)) { a->sum_overflow = true; }
                else { a->sum = (s == 0.0) ? 0.0 : s; }
            }
        }
    }
}
static void mnai_qagg_eval(const mnai_qagg_acc_t *a, const mnai_qagg_spec_t *sp,
                           bool *out_valid, bool *out_is_u64, uint64_t *out_u64,
                           bool *out_is_i64, int64_t *out_i64, double *out_dbl) {
    *out_valid = false; *out_is_u64 = false; *out_u64 = 0ULL;
    *out_is_i64 = false; *out_i64 = 0; *out_dbl = 0.0;
    if (sp->op == MNAI_QAGG_COUNT_ALL || sp->op == MNAI_QAGG_COUNT_NN || sp->op == MNAI_QAGG_COUNT_DISTINCT) {
        *out_valid = true; *out_is_u64 = true; *out_u64 = a->cnt;
        if (a->cnt <= (uint64_t)INT64_MAX) { *out_is_i64 = true; *out_i64 = (int64_t)a->cnt; }
        *out_dbl = (double)a->cnt;
        return;
    }
    if (!a->has_num) { return; }
    if (sp->op == MNAI_QAGG_MIN) {
        *out_valid = true; *out_is_i64 = a->min_is_i64; *out_i64 = a->min_i64; *out_dbl = a->min_v;
        return;
    }
    if (sp->op == MNAI_QAGG_MAX) {
        *out_valid = true; *out_is_i64 = a->max_is_i64; *out_i64 = a->max_i64; *out_dbl = a->max_v;
        return;
    }
    if (sp->op == MNAI_QAGG_SUM) {
        if (a->sum_is_i64) {
            *out_valid = true; *out_is_i64 = true; *out_i64 = a->sum_i64; *out_dbl = (double)a->sum_i64;
            return;
        }
        if (a->sum_overflow) { return; }
        *out_valid = true; *out_dbl = a->sum;
        return;
    }
    if (a->cnt == 0ULL || (!a->sum_is_i64 && a->sum_overflow)) { return; }
    double num = a->sum_is_i64 ? (double)a->sum_i64 : a->sum;
    double avg = num / (double)a->cnt;
    if (!mnai_dbl_finite(avg)) { return; }
    *out_valid = true; *out_dbl = (avg == 0.0) ? 0.0 : avg;
}
static void mnai_qagg_emit_val(mnai_buf_t *out, const mnai_qagg_acc_t *a, const mnai_qagg_spec_t *sp) {
    bool valid = false, is_u64 = false, is_i64 = false;
    uint64_t u64 = 0ULL; int64_t i64 = 0; double dv = 0.0;
    mnai_qagg_eval(a, sp, &valid, &is_u64, &u64, &is_i64, &i64, &dv);
    if (!valid) { mnai_buf_puts(out, "null"); return; }
    if (is_u64) { mnai_buf_u64(out, u64); return; }
    if (is_i64) {
        char ib[32];
        int n = snprintf(ib, sizeof(ib), "%lld", (long long)i64);
        if (n > 0) { mnai_buf_put(out, ib, (size_t)n); }
        return;
    }
    mnai_buf_dbl(out, dv);
}

typedef struct {
    char *key;
    uint64_t count;
    mnai_qagg_acc_t *aggs;
} mnai_qgrp_row_t;
typedef struct {
    mnai_qgrp_row_t *rows;
    size_t n;
    size_t cap;
    size_t *slots;
    size_t slot_cap;
    size_t n_aggs;
    bool capped;
} mnai_qgrp_tab_t;
static void mnai_qgrp_free(mnai_qgrp_tab_t *t) {
    for (size_t i = 0U; i < t->n; ++i) {
        free(t->rows[i].key);
        if (t->rows[i].aggs != NULL) {
            for (size_t a = 0U; a < t->n_aggs; ++a) { mnai_qagg_acc_free(&t->rows[i].aggs[a]); }
            free(t->rows[i].aggs);
        }
    }
    free(t->rows); free(t->slots);
    memset(t, 0, sizeof(*t));
}
static bool mnai_qgrp_rehash(mnai_qgrp_tab_t *t, size_t nsc) {
    size_t *ns = (size_t *)calloc(nsc, sizeof(size_t));
    if (ns == NULL) { return false; }
    size_t mk = nsc - 1U;
    for (size_t i = 0U; i < t->n; ++i) {
        size_t p = (size_t)(mnai_fnv1a(t->rows[i].key, strlen(t->rows[i].key)) & (uint64_t)mk);
        while (ns[p] != 0U) { p = (p + 1U) & mk; }
        ns[p] = i + 1U;
    }
    free(t->slots); t->slots = ns; t->slot_cap = nsc;
    return true;
}
static mnai_qgrp_row_t *mnai_qgrp_upsert(mnai_qgrp_tab_t *t, const char *key, size_t klen) {
    if (t->slot_cap == 0U || (t->n + 1U) * 2U > t->slot_cap) {
        size_t nsc = (t->slot_cap == 0U) ? 64U : (t->slot_cap * 2U);
        if (!mnai_qgrp_rehash(t, nsc)) { return NULL; }
    }
    size_t mk = t->slot_cap - 1U;
    size_t p = (size_t)(mnai_fnv1a(key, klen) & (uint64_t)mk);
    while (t->slots[p] != 0U) {
        size_t idx = t->slots[p] - 1U;
        if (strlen(t->rows[idx].key) == klen && (klen == 0U || memcmp(t->rows[idx].key, key, klen) == 0)) {
            ++t->rows[idx].count;
            return &t->rows[idx];
        }
        p = (p + 1U) & mk;
    }
    if (t->n >= 4096U) { t->capped = true; return NULL; }
    if (t->n == t->cap) {
        size_t nc = (t->cap == 0U) ? 32U : (t->cap * 2U);
        mnai_qgrp_row_t *nr = (mnai_qgrp_row_t *)realloc(t->rows, nc * sizeof(mnai_qgrp_row_t));
        if (nr == NULL) { return NULL; }
        t->rows = nr; t->cap = nc;
    }
    char *kcp = mnai_strndup(key, klen);
    if (kcp == NULL) { return NULL; }
    mnai_qagg_acc_t *ag = NULL;
    if (t->n_aggs > 0U) {
        ag = (mnai_qagg_acc_t *)calloc(t->n_aggs, sizeof(mnai_qagg_acc_t));
        if (ag == NULL) { free(kcp); return NULL; }
    }
    t->rows[t->n].key = kcp;
    t->rows[t->n].count = 1ULL;
    t->rows[t->n].aggs = ag;
    ++t->n;
    t->slots[p] = t->n;
    return &t->rows[t->n - 1U];
}

typedef struct {
    char *json;
    size_t jlen;
    int key_cls; /* 0 = valid, 1 = null/missing, 2 = masked (uniform rank!) */
    bool has_num;
    double num;
    bool has_i64;
    int64_t i64;
    char *skey;
    uint64_t ord;
} mnai_topk_row_t;
static bool g_mnai_topk_desc = false;
static bool g_mnai_topk_numeric = false;
static int mnai_topk_cmp(const void *va, const void *vb) {
    const mnai_topk_row_t *a = (const mnai_topk_row_t *)va, *b = (const mnai_topk_row_t *)vb;
    /* Valid values ALWAYS sort before null/missing/masked; masked entries share uniform rank */
    if (a->key_cls != b->key_cls) { return (a->key_cls < b->key_cls) ? -1 : 1; }
    if (a->key_cls != 0) { return (a->ord < b->ord) ? -1 : ((a->ord > b->ord) ? 1 : 0); }
    int c = 0;
    if (g_mnai_topk_numeric) {
        if (a->has_num != b->has_num) {
            return a->has_num ? -1 : 1;
        } else if (a->has_num) {
            c = mnai_qcmp_num(a->num, a->has_i64, a->i64, b->num, b->has_i64, b->i64);
        } else {
            const char *sa = (a->skey != NULL) ? a->skey : "";
            const char *sb = (b->skey != NULL) ? b->skey : "";
            c = strcmp(sa, sb);
        }
    } else {
        const char *sa = (a->skey != NULL) ? a->skey : "";
        const char *sb = (b->skey != NULL) ? b->skey : "";
        c = strcmp(sa, sb);
    }
    if (c != 0) { return g_mnai_topk_desc ? -c : c; }
    return (a->ord < b->ord) ? -1 : ((a->ord > b->ord) ? 1 : 0);
}
static void mnai_topk_free_one(mnai_topk_row_t *r) { free(r->json); free(r->skey); memset(r, 0, sizeof(*r)); }

static int g_mnai_qgrp_sort_agg = -1; /* -1 = count, -2 = key, >=0 = agg index */
static bool g_mnai_qgrp_sort_desc = true;
static const mnai_qagg_spec_t *g_mnai_qgrp_specs = NULL;
static int mnai_qgrp_cmp(const void *va, const void *vb) {
    const mnai_qgrp_row_t *a = (const mnai_qgrp_row_t *)va, *b = (const mnai_qgrp_row_t *)vb;
    int c = 0;
    if (g_mnai_qgrp_sort_agg == -2) {
        c = strcmp(a->key, b->key);
        return g_mnai_qgrp_sort_desc ? -c : c;
    }
    if (g_mnai_qgrp_sort_agg == -1) {
        c = (a->count < b->count) ? -1 : ((a->count > b->count) ? 1 : 0);
        if (c != 0) { return g_mnai_qgrp_sort_desc ? -c : c; }
        return strcmp(a->key, b->key);
    }
    bool av = false, au = false, ai = false, bv = false, bu = false, bi = false;
    uint64_t au64 = 0ULL, bu64 = 0ULL;
    int64_t ai64 = 0, bi64 = 0;
    double ad = 0.0, bd = 0.0;
    mnai_qagg_eval(&a->aggs[g_mnai_qgrp_sort_agg], &g_mnai_qgrp_specs[g_mnai_qgrp_sort_agg], &av, &au, &au64, &ai, &ai64, &ad);
    mnai_qagg_eval(&b->aggs[g_mnai_qgrp_sort_agg], &g_mnai_qgrp_specs[g_mnai_qgrp_sort_agg], &bv, &bu, &bu64, &bi, &bi64, &bd);
    if (av != bv) { return av ? -1 : 1; }
    if (av) {
        if (au && bu) { c = (au64 < bu64) ? -1 : ((au64 > bu64) ? 1 : 0); }
        else { c = mnai_qcmp_num(ad, ai, ai64, bd, bi, bi64); }
        if (c != 0) { return g_mnai_qgrp_sort_desc ? -c : c; }
    }
    return strcmp(a->key, b->key);
}

enum {
    MNAI_CTY_INT = 1U,
    MNAI_CTY_NUM = 2U,
    MNAI_CTY_BOOL = 4U,
    MNAI_CTY_STR = 8U,
    MNAI_CTY_ARR = 16U,
    MNAI_CTY_OBJ = 32U,
    MNAI_CTY_NULL = 64U,
    MNAI_CTY_RED = 128U
};
static void mnai_col_type_note(unsigned int *mask, const mnai_qcell_t *c) {
    if (c->kind == MNAI_QV_MASKED) { *mask |= MNAI_CTY_RED; return; }
    if (c->kind == MNAI_QV_MISSING || c->kind == MNAI_QV_NULL || c->is_csv_empty) { *mask |= MNAI_CTY_NULL; return; }
    if (c->kind == MNAI_QV_BOOL) { *mask |= MNAI_CTY_BOOL; return; }
    if (c->kind == MNAI_QV_ARR) { *mask |= MNAI_CTY_ARR; return; }
    if (c->kind == MNAI_QV_OBJ) { *mask |= MNAI_CTY_OBJ; return; }
    if (c->has_num) { *mask |= c->has_i64 ? MNAI_CTY_INT : MNAI_CTY_NUM; return; }
    if (c->s != NULL && (strcmp(c->s, "true") == 0 || strcmp(c->s, "false") == 0)) { *mask |= MNAI_CTY_BOOL; return; }
    *mask |= MNAI_CTY_STR;
}
static void mnai_coltype_note_key(mnai_hist_t *m, const char *col, size_t clen, const mnai_qcell_t *cell) {
    size_t tidx = SIZE_MAX;
    if (m->slot_cap > 0U) {
        size_t mk = m->slot_cap - 1U;
        size_t sp = (size_t)(mnai_fnv1a(col, clen) & (uint64_t)mk);
        while (m->slots[sp] != 0U) {
            size_t ei = m->slots[sp] - 1U;
            if (strlen(m->entries[ei].key) == clen && (clen == 0U || memcmp(m->entries[ei].key, col, clen) == 0)) {
                tidx = ei; break;
            }
            sp = (sp + 1U) & mk;
        }
    }
    if (tidx == SIZE_MAX) {
        size_t prev_n = m->n;
        if (!mnai_hist_inc(m, col, clen) || m->n == prev_n) { return; }
        tidx = m->n - 1U;
        m->entries[tidx].count = 0ULL;
    }
    unsigned int mask = (unsigned int)m->entries[tidx].count;
    mnai_col_type_note(&mask, cell);
    m->entries[tidx].count = (uint64_t)mask;
}
static const char *mnai_col_type_name(unsigned int m) {
    unsigned int non_null = m & ~(MNAI_CTY_NULL);
    if (non_null == 0U) { return "null"; }
    if (non_null == MNAI_CTY_RED) { return "redacted"; }
    non_null &= ~(MNAI_CTY_RED);
    if (non_null == 0U) { return "redacted"; }
    if (non_null == MNAI_CTY_INT) { return "integer"; }
    if (non_null == MNAI_CTY_NUM || non_null == (MNAI_CTY_INT | MNAI_CTY_NUM)) { return "number"; }
    if (non_null == MNAI_CTY_BOOL) { return "boolean"; }
    if (non_null == MNAI_CTY_STR) { return "string"; }
    if (non_null == MNAI_CTY_ARR) { return "array"; }
    if (non_null == MNAI_CTY_OBJ) { return "object"; }
    return "mixed";
}
static bool mnai_csv_next_row(const char *s, size_t n, size_t *io_pos, char delim, mnai_slist_t *out_fields, bool *out_eof, bool *out_err) {
    *out_eof = false; *out_err = false;
    mnai_slist_free(out_fields);
    if (*io_pos >= n) { *out_eof = true; return false; }
    mnai_buf_t cur; mnai_buf_init(&cur);
    bool in_q = false, started = false;
    while (*io_pos < n) {
        char ch = s[*io_pos];
        if (in_q) {
            if (ch == '"') {
                if (*io_pos + 1U < n && s[*io_pos + 1U] == '"') {
                    mnai_buf_putc(&cur, '"'); *io_pos += 2U;
                } else { in_q = false; ++(*io_pos); }
            } else { mnai_buf_putc(&cur, ch); ++(*io_pos); }
        } else {
            if (!started && ch == '"') { in_q = true; started = true; ++(*io_pos); continue; }
            if (ch == delim) {
                if (!mnai_slist_push(out_fields, cur.d != NULL ? cur.d : "")) { mnai_buf_free(&cur); *out_err = true; return false; }
                cur.n = 0U; if (cur.d != NULL) { cur.d[0] = '\0'; }
                started = false; ++(*io_pos); continue;
            }
            if (ch == '\r' || ch == '\n') {
                if (!mnai_slist_push(out_fields, cur.d != NULL ? cur.d : "")) { mnai_buf_free(&cur); *out_err = true; return false; }
                cur.n = 0U; if (cur.d != NULL) { cur.d[0] = '\0'; }
                started = false;
                if (ch == '\r' && *io_pos + 1U < n && s[*io_pos + 1U] == '\n') { *io_pos += 2U; }
                else { ++(*io_pos); }
                mnai_buf_free(&cur);
                if (out_fields->n == 1U && out_fields->v[0][0] == '\0' && *io_pos >= n) {
                    mnai_slist_free(out_fields); *out_eof = true; return false;
                }
                return true;
            }
            mnai_buf_putc(&cur, ch); started = true; ++(*io_pos);
        }
        if (cur.bad) { mnai_buf_free(&cur); *out_err = true; return false; }
    }
    if (in_q) { mnai_buf_free(&cur); *out_err = true; return false; }
    if (started || out_fields->n > 0U) {
        if (!mnai_slist_push(out_fields, cur.d != NULL ? cur.d : "")) { mnai_buf_free(&cur); *out_err = true; return false; }
        mnai_buf_free(&cur);
        return true;
    }
    mnai_buf_free(&cur);
    *out_eof = true;
    return false;
}
static const char *mnai_trim_ws_span(const char *s, size_t *out_len) {
    size_t n = strlen(s);
    size_t a = 0U, b = n;
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) { ++a; }
    while (b > a && (s[b - 1U] == ' ' || s[b - 1U] == '\t' || s[b - 1U] == '\r' || s[b - 1U] == '\n')) { --b; }
    *out_len = b - a;
    return s + a;
}
static void mnai_qemit_str_redacted_ex(mnai_buf_t *out, const char *s, size_t n, bool force_pem, bool *redacted, mnai_sec_info_t *sinfo) {
    mnai_buf_putc(out, '"');
    unsigned int k = mnai_secret_kinds_in(s, n);
    if (force_pem) { k |= MNAI_SEC_PEM; }
    if (k != 0U) {
        *redacted = true;
        mnai_sec_note_line(sinfo, k, 0ULL);
        mnai_buf_puts(out, "[REDACTED]");
    } else {
        mnai_buf_json_esc(out, s, n);
    }
    mnai_buf_putc(out, '"');
}
static void mnai_qemit_str_redacted(mnai_buf_t *out, const char *s, size_t n, bool *redacted, mnai_sec_info_t *sinfo) {
    mnai_qemit_str_redacted_ex(out, s, n, false, redacted, sinfo);
}
static int mnai_csv_col_idx(const mnai_slist_t *cols, const char *name) {
    for (size_t i = 0U; i < cols->n; ++i) {
        if (strcmp(cols->v[i], name) == 0) { return (int)i; }
    }
    return -1;
}
static void mnai_qemit_csv_row(mnai_buf_t *dst, const mnai_slist_t *columns, const mnai_slist_t *cur_row, const bool *row_masked, const mnai_qreq_t *req, bool *redacted, mnai_sec_info_t *sinfo) {
    mnai_buf_putc(dst, '{');
    if (req->n_select == 0U) {
        for (size_t ci = 0U; ci < columns->n; ++ci) {
            if (ci > 0U) { mnai_buf_putc(dst, ','); }
            mnai_qemit_str_redacted(dst, columns->v[ci], strlen(columns->v[ci]), redacted, sinfo);
            mnai_buf_putc(dst, ':');
            if (ci < cur_row->n && row_masked != NULL && row_masked[ci]) {
                mnai_buf_puts(dst, "\"[REDACTED]\"");
            } else {
                const char *v = (ci < cur_row->n) ? cur_row->v[ci] : "";
                mnai_qemit_str_redacted_ex(dst, v, strlen(v), false, redacted, sinfo);
            }
        }
    } else {
        for (size_t si = 0U; si < req->n_select; ++si) {
            if (si > 0U) { mnai_buf_putc(dst, ','); }
            mnai_qemit_str_redacted(dst, req->select[si], strlen(req->select[si]), redacted, sinfo);
            mnai_buf_putc(dst, ':');
            int cidx = mnai_csv_col_idx(columns, req->select[si]);
            if (cidx < 0) { mnai_buf_puts(dst, "null"); }
            else if ((size_t)cidx < cur_row->n && row_masked != NULL && row_masked[(size_t)cidx]) {
                mnai_buf_puts(dst, "\"[REDACTED]\"");
            } else {
                const char *v = ((size_t)cidx < cur_row->n) ? cur_row->v[(size_t)cidx] : "";
                mnai_qemit_str_redacted_ex(dst, v, strlen(v), false, redacted, sinfo);
            }
        }
    }
    mnai_buf_putc(dst, '}');
}
static void mnai_qemit_jval_row(mnai_buf_t *dst, const mnai_jval_t *rec, const mnai_qreq_t *req, bool *redacted, mnai_sec_info_t *sinfo) {
    if (req->n_select == 0U) {
        bool pem = (rec != NULL && rec->pem_masked);
        mnai_jval_write_json_pem(rec, dst, true, &pem, redacted, sinfo);
    } else {
        mnai_buf_putc(dst, '{');
        for (size_t si = 0U; si < req->n_select; ++si) {
            if (si > 0U) { mnai_buf_putc(dst, ','); }
            mnai_qemit_str_redacted(dst, req->select[si], strlen(req->select[si]), redacted, sinfo);
            mnai_buf_putc(dst, ':');
            const mnai_jval_t *sv = mnai_qlookup_jval(rec, req->select[si]);
            bool pem = (sv != NULL && sv->pem_masked);
            mnai_jval_write_json_pem(sv, dst, true, &pem, redacted, sinfo);
        }
        mnai_buf_putc(dst, '}');
    }
}
static bool mnai_topk_fill_key(mnai_topk_row_t *r, const mnai_qcell_t *c, uint64_t ord) {
    r->ord = ord;
    r->has_num = false; r->num = 0.0; r->has_i64 = false; r->i64 = 0; r->skey = NULL;
    if (c->kind == MNAI_QV_MASKED) { r->key_cls = 2; return true; }
    if (c->kind == MNAI_QV_MISSING || c->kind == MNAI_QV_NULL || c->is_csv_empty) { r->key_cls = 1; return true; }
    r->key_cls = 0;
    if (c->has_num) { r->has_num = true; r->num = c->num; r->has_i64 = c->has_i64; r->i64 = c->i64; }
    if (c->kind == MNAI_QV_BOOL) { r->skey = mnai_strdup(c->bval ? "true" : "false"); }
    else if (c->s != NULL) { r->skey = mnai_strndup(c->s, c->sn); }
    else if (c->jref != NULL) {
        mnai_buf_t sb; mnai_buf_init(&sb);
        mnai_jval_scalar_str(c->jref, &sb);
        if (sb.bad) { mnai_buf_free(&sb); return false; }
        r->skey = (sb.d != NULL) ? mnai_strndup(sb.d, sb.n) : mnai_strdup("");
        mnai_buf_free(&sb);
    } else { r->skey = mnai_strdup(""); }
    return r->skey != NULL;
}
static bool mnai_topk_push(mnai_topk_row_t *buf, size_t *io_n, size_t cap_k, size_t *io_bytes,
                           const mnai_qcell_t *key_cell, uint64_t ord, const char *row_json, size_t row_len, bool *io_overflow) {
    if (cap_k == 0U) { return true; }
    mnai_topk_row_t cand; memset(&cand, 0, sizeof(cand));
    if (!mnai_topk_fill_key(&cand, key_cell, ord)) { return false; }
    if (*io_n < cap_k) {
        if (*io_bytes + row_len > (4U * MNAI_MAX_READ_BYTES)) { free(cand.skey); *io_overflow = true; return true; }
        cand.json = mnai_strndup(row_json, row_len);
        if (cand.json == NULL) { free(cand.skey); return false; }
        cand.jlen = row_len;
        *io_bytes += row_len;
        buf[(*io_n)++] = cand;
        return true;
    }
    size_t worst = 0U;
    for (size_t i = 1U; i < *io_n; ++i) {
        if (mnai_topk_cmp(&buf[i], &buf[worst]) > 0) { worst = i; }
    }
    if (mnai_topk_cmp(&cand, &buf[worst]) >= 0) { free(cand.skey); return true; }
    size_t new_bytes = (*io_bytes - buf[worst].jlen) + row_len;
    if (new_bytes > (4U * MNAI_MAX_READ_BYTES)) { free(cand.skey); *io_overflow = true; return true; }
    cand.json = mnai_strndup(row_json, row_len);
    if (cand.json == NULL) { free(cand.skey); return false; }
    cand.jlen = row_len;
    mnai_topk_free_one(&buf[worst]);
    buf[worst] = cand;
    *io_bytes = new_bytes;
    return true;
}
static int mnai_cmp_qgrp_key_asc(const void *va, const void *vb) {
    const mnai_qgrp_row_t *a = (const mnai_qgrp_row_t *)va, *b = (const mnai_qgrp_row_t *)vb;
    return strcmp(a->key, b->key);
}

static int mnai_op_query_content(const char *path, const char *content, size_t clen, const char *sha_hex, const mnai_qreq_t *req, mnai_buf_t *jb, size_t *out_total_rows, size_t *out_matched_rows, size_t *out_ret_rows, bool *out_redacted) {
    if (out_total_rows != NULL) { *out_total_rows = 0U; }
    if (out_matched_rows != NULL) { *out_matched_rows = 0U; }
    if (out_ret_rows != NULL) { *out_ret_rows = 0U; }
    if (out_redacted != NULL) { *out_redacted = false; }
    if (mnai_is_path_denied(path) || mnai_is_internal_rel(path) || mnai_has_secret_prefix(path, strlen(path))) { return -2; }
    if (memchr(content, 0, clen) != NULL || !mnai_utf8_ok((const uint8_t *)content, clen)) { mnai_qabstain(jb, "binary, NUL, or invalid UTF-8 content is not supported"); return 0; }
    if (clen > MNAI_MAX_DIAG_BYTES) { mnai_qabstain(jb, "input exceeds maximum structured query size"); return 0; }
    for (size_t i = 0U; i < req->n_filters; ++i) {
        if (!mnai_qop_valid(req->filters[i].op)) { mnai_qabstain(jb, "unsupported filter op"); return 0; }
    }
    if (req->n_aggs > 16U) { mnai_qabstain(jb, "aggregates exceeds maximum of 16"); return 0; }
    const char *fmt_in = (req->format != NULL && req->format[0] != '\0') ? req->format : "auto";
    const char *fmt = NULL;
    char delim = req->has_delimiter ? req->delimiter : ',';
    if (strcmp(fmt_in, "auto") == 0) {
        size_t pl = strlen(path);
        if (req->has_delimiter) { fmt = "csv"; }
        else if (mnai_seg_ends_ci(path, pl, ".csv")) { fmt = "csv"; }
        else if (mnai_seg_ends_ci(path, pl, ".tsv")) { fmt = "csv"; delim = '\t'; }
        else if (mnai_seg_ends_ci(path, pl, ".jsonl") || mnai_seg_ends_ci(path, pl, ".ndjson")) { fmt = "jsonl"; }
        else if (mnai_seg_ends_ci(path, pl, ".json")) { fmt = "json"; }
        else {
            size_t p = 0U;
            if (clen >= 3U && (unsigned char)content[0] == 0xEFU && (unsigned char)content[1] == 0xBBU && (unsigned char)content[2] == 0xBFU) { p = 3U; }
            while (p < clen && (content[p] == ' ' || content[p] == '\t' || content[p] == '\r' || content[p] == '\n')) { ++p; }
            fmt = (p < clen && (content[p] == '{' || content[p] == '[')) ? "json" : "csv";
        }
    } else if (strcmp(fmt_in, "csv") == 0 || strcmp(fmt_in, "dsv") == 0) { fmt = "csv"; }
    else if (strcmp(fmt_in, "tsv") == 0) { fmt = "csv"; if (!req->has_delimiter) { delim = '\t'; } }
    else if (strcmp(fmt_in, "json") == 0) { fmt = "json"; }
    else if (strcmp(fmt_in, "jsonl") == 0 || strcmp(fmt_in, "ndjson") == 0) { fmt = "jsonl"; }
    else { mnai_qabstain(jb, "unsupported query format"); return 0; }

    uint64_t limit = req->has_limit ? req->limit : 50ULL;
    if (limit > 200ULL) { limit = 200ULL; }
    uint64_t offset = req->offset;
    bool emit_rows = !req->count_only && !req->schema_only;
    bool order_is_grp_metric = false;
    if (req->order_by.enabled && req->n_group_by > 0U) {
        if (strcmp(req->order_by.field, "key") == 0 || strcmp(req->order_by.field, "count") == 0 ||
            strcmp(req->order_by.field, "count(*)") == 0) {
            order_is_grp_metric = true;
        } else {
            for (size_t ai = 0U; ai < req->n_aggs; ++ai) {
                if (strcmp(req->aggs[ai].alias, req->order_by.field) == 0) { order_is_grp_metric = true; break; }
            }
        }
    }
    bool use_topk = emit_rows && req->order_by.enabled && (req->n_group_by == 0U || !order_is_grp_metric);
    size_t topk_cap = 0U;
    if (use_topk) {
        if (offset > (uint64_t)MNAI_MAX_TOPK_ROWS || limit > (uint64_t)MNAI_MAX_TOPK_ROWS ||
            offset + limit > (uint64_t)MNAI_MAX_TOPK_ROWS) {
            mnai_qabstain(jb, "order_by requires offset + limit <= 1024");
            return 0;
        }
        topk_cap = (size_t)(offset + limit);
    }

    mnai_slist_t columns = {0}, avail_arrs = {0};
    char *resolved_ap = NULL;
    mnai_buf_t root_meta_buf, rows_buf, sample_row_buf;
    mnai_buf_init(&root_meta_buf); mnai_buf_init(&rows_buf); mnai_buf_init(&sample_row_buf);
    mnai_qgrp_tab_t *grps = NULL;
    if (req->n_group_by > 0U) {
        grps = (mnai_qgrp_tab_t *)calloc(req->n_group_by, sizeof(mnai_qgrp_tab_t));
        if (grps == NULL) { return -1; }
        for (size_t gi = 0U; gi < req->n_group_by; ++gi) { grps[gi].n_aggs = req->n_aggs; }
    }
    mnai_qagg_acc_t *aggs = NULL;
    if (req->n_aggs > 0U) {
        aggs = (mnai_qagg_acc_t *)calloc(req->n_aggs, sizeof(mnai_qagg_acc_t));
        if (aggs == NULL) { free(grps); return -1; }
    }
    mnai_topk_row_t *topk = NULL;
    size_t topk_n = 0U, topk_bytes = 0U;
    if (use_topk && topk_cap > 0U) {
        topk = (mnai_topk_row_t *)calloc(topk_cap, sizeof(mnai_topk_row_t));
        if (topk == NULL) { free(grps); free(aggs); return -1; }
        g_mnai_topk_desc = req->order_by.desc;
        g_mnai_topk_numeric = req->order_by.numeric;
    }
    mnai_hist_t col_type_map; memset(&col_type_map, 0, sizeof(col_type_map));
    bool has_sample_row = false;
    size_t total_rows = 0U, matched_rows = 0U, ret_rows = 0U;
    bool truncated = false, redacted = false, rows_overflow = false, mem_err = false;
    bool file_red = mnai_raw_buf_has_secret(content, clen, false);
    mnai_sec_info_t sinfo; memset(&sinfo, 0, sizeof(sinfo));

    if (strcmp(fmt, "csv") == 0) {
        size_t pos = 0U;
        if (clen >= 3U && (unsigned char)content[0] == 0xEFU && (unsigned char)content[1] == 0xBBU && (unsigned char)content[2] == 0xBFU) { pos = 3U; }
        size_t trim_chk = pos;
        while (trim_chk < clen && (content[trim_chk] == ' ' || content[trim_chk] == '\t' || content[trim_chk] == '\r' || content[trim_chk] == '\n')) { ++trim_chk; }
        if (trim_chk < clen) {
            mnai_slist_t first_row = {0}; bool eof = false, cerr = false;
            if (!mnai_csv_next_row(content, clen, &pos, delim, &first_row, &eof, &cerr)) {
                mnai_slist_free(&first_row);
                for (size_t gi = 0U; gi < req->n_group_by; ++gi) { mnai_qgrp_free(&grps[gi]); }
                for (size_t ai = 0U; ai < req->n_aggs; ++ai) { mnai_qagg_acc_free(&aggs[ai]); }
                free(grps); free(aggs); free(topk); mnai_hist_free(&col_type_map);
                mnai_buf_free(&root_meta_buf); mnai_buf_free(&rows_buf); mnai_buf_free(&sample_row_buf);
                if (cerr) { mnai_qabstain(jb, "malformed CSV: unclosed quoted field"); return 0; }
                return 0;
            }
            bool use_first_as_data = false, in_pem = false;
            if (req->n_headers > 0U) {
                for (size_t hi = 0U; hi < req->n_headers; ++hi) {
                    if (!mnai_slist_push(&columns, req->headers[hi])) { mem_err = true; }
                }
                use_first_as_data = !req->has_header;
                if (req->has_header) {
                    for (size_t ci = 0U; ci < first_row.n; ++ci) {
                        bool hpem = in_pem;
                        size_t cl = strlen(first_row.v[ci]);
                        in_pem = mnai_pem_line_leaves_open(first_row.v[ci], cl, in_pem);
                        unsigned int hk = mnai_secret_kinds_in(first_row.v[ci], cl);
                        if (hpem || in_pem) { hk |= MNAI_SEC_PEM; }
                        if (hk != 0U) { file_red = true; }
                    }
                }
            } else if (!req->has_header) {
                for (size_t ci = 0U; ci < first_row.n; ++ci) {
                    char cn[32]; (void)snprintf(cn, sizeof(cn), "col%zu", ci);
                    (void)mnai_slist_push(&columns, cn);
                }
                use_first_as_data = true;
            } else {
                bool any_nonempty = false;
                for (size_t ci = 0U; ci < first_row.n; ++ci) {
                    size_t tl = 0U; const char *ts = mnai_trim_ws_span(first_row.v[ci], &tl);
                    if (tl > 0U) { any_nonempty = true; }
                    bool hpem = in_pem;
                    in_pem = mnai_pem_line_leaves_open(ts, tl, in_pem);
                    unsigned int hk = mnai_secret_kinds_in(ts, tl);
                    if (hpem) { hk |= MNAI_SEC_PEM; }
                    if (hk != 0U) {
                        redacted = true; mnai_sec_note_line(&sinfo, hk, 0ULL);
                        if (!mnai_slist_push(&columns, "[REDACTED]")) { cerr = true; break; }
                    } else {
                        char *hcp = mnai_strndup(ts, tl);
                        if (hcp == NULL || !mnai_slist_push(&columns, hcp)) { free(hcp); cerr = true; break; }
                        free(hcp);
                    }
                }
                if (cerr || columns.n == 0U || !any_nonempty) {
                    mnai_slist_free(&first_row); mnai_slist_free(&columns);
                    for (size_t gi = 0U; gi < req->n_group_by; ++gi) { mnai_qgrp_free(&grps[gi]); }
                    for (size_t ai = 0U; ai < req->n_aggs; ++ai) { mnai_qagg_acc_free(&aggs[ai]); }
                    free(grps); free(aggs); free(topk); mnai_hist_free(&col_type_map);
                    mnai_buf_free(&root_meta_buf); mnai_buf_free(&rows_buf); mnai_buf_free(&sample_row_buf);
                    mnai_qabstain(jb, "malformed CSV: empty header row"); return 0;
                }
            }
            int flt_idx[64], gb_idx[16], agg_idx[16];
            size_t nf = req->n_filters < 64U ? req->n_filters : 64U;
            for (size_t fi = 0U; fi < nf; ++fi) { flt_idx[fi] = mnai_csv_col_idx(&columns, req->filters[fi].field); }
            size_t ngb = req->n_group_by < 16U ? req->n_group_by : 16U;
            for (size_t gi = 0U; gi < ngb; ++gi) { gb_idx[gi] = mnai_csv_col_idx(&columns, req->group_by[gi]); }
            for (size_t ai = 0U; ai < req->n_aggs; ++ai) { agg_idx[ai] = mnai_csv_col_idx(&columns, req->aggs[ai].field); }
            int ord_idx = use_topk ? mnai_csv_col_idx(&columns, req->order_by.field) : -1;

            mnai_slist_t row = {0};
            bool *row_masked = NULL;
            size_t row_masked_cap = 0U;
            for (bool first_iter = true; ; first_iter = false) {
                mnai_slist_t *cur_row = NULL;
                if (first_iter && use_first_as_data) { cur_row = &first_row; }
                else {
                    if (!mnai_csv_next_row(content, clen, &pos, delim, &row, &eof, &cerr)) { break; }
                    cur_row = &row;
                }
                if (cur_row->n == 1U) {
                    size_t tl = 0U; (void)mnai_trim_ws_span(cur_row->v[0], &tl);
                    if (tl == 0U) { continue; }
                }
                ++total_rows;
                if (cur_row->n > row_masked_cap) {
                    bool *nm = (bool *)realloc(row_masked, cur_row->n * sizeof(bool));
                    if (nm == NULL) { mem_err = true; break; }
                    row_masked = nm; row_masked_cap = cur_row->n;
                }
                /* Ordered per-cell PEM & inline secret walk BEFORE any filter/group/agg/sort/emit */
                for (size_t ci = 0U; ci < cur_row->n; ++ci) {
                    bool cpem = in_pem;
                    size_t cl = strlen(cur_row->v[ci]);
                    in_pem = mnai_pem_line_leaves_open(cur_row->v[ci], cl, in_pem);
                    unsigned int sk = mnai_secret_kinds_in(cur_row->v[ci], cl);
                    if (cpem) { sk |= MNAI_SEC_PEM; }
                    row_masked[ci] = (sk != 0U);
                    if (sk != 0U) { redacted = true; mnai_sec_note_line(&sinfo, sk, 0ULL); }
                }
                if (req->schema_only && total_rows <= 64U) {
                    for (size_t ci = 0U; ci < columns.n; ++ci) {
                        mnai_qcell_t cell; mnai_qcell_from_csv(cur_row, row_masked, (int)ci, &cell);
                        mnai_coltype_note_key(&col_type_map, columns.v[ci], strlen(columns.v[ci]), &cell);
                    }
                    if (!has_sample_row) {
                        mnai_qemit_csv_row(&sample_row_buf, &columns, cur_row, row_masked, req, &redacted, &sinfo);
                        has_sample_row = !sample_row_buf.bad;
                    }
                }
                bool match = true;
                for (size_t fi = 0U; fi < req->n_filters; ++fi) {
                    int cidx = (fi < 64U) ? flt_idx[fi] : mnai_csv_col_idx(&columns, req->filters[fi].field);
                    mnai_qcell_t cell; mnai_qcell_from_csv(cur_row, row_masked, cidx, &cell);
                    if (!mnai_qmatch_cell(&cell, &req->filters[fi])) { match = false; break; }
                }
                if (!match) { continue; }
                size_t midx = matched_rows++;
                mnai_qcell_t agg_cells[16];
                for (size_t ai = 0U; ai < req->n_aggs; ++ai) {
                    mnai_qcell_from_csv(cur_row, row_masked, agg_idx[ai], &agg_cells[ai]);
                    mnai_qagg_acc_step(&aggs[ai], &req->aggs[ai], &agg_cells[ai]);
                }
                for (size_t gi = 0U; gi < req->n_group_by; ++gi) {
                    int cidx = (gi < 16U) ? gb_idx[gi] : mnai_csv_col_idx(&columns, req->group_by[gi]);
                    const char *gv = "<missing>"; size_t gl = 9U;
                    if (cidx >= 0) {
                        if ((size_t)cidx < cur_row->n && row_masked[(size_t)cidx]) { gv = "[REDACTED]"; gl = 10U; }
                        else { gv = ((size_t)cidx < cur_row->n) ? cur_row->v[(size_t)cidx] : ""; gl = strlen(gv); }
                    }
                    mnai_qgrp_row_t *gr = mnai_qgrp_upsert(&grps[gi], gv, gl);
                    if (gr != NULL) {
                        for (size_t ai = 0U; ai < req->n_aggs; ++ai) {
                            mnai_qagg_acc_step(&gr->aggs[ai], &req->aggs[ai], &agg_cells[ai]);
                        }
                    }
                }
                if (use_topk) {
                    mnai_buf_t one; mnai_buf_init(&one);
                    mnai_qemit_csv_row(&one, &columns, cur_row, row_masked, req, &redacted, &sinfo);
                    mnai_qcell_t kcell; mnai_qcell_from_csv(cur_row, row_masked, ord_idx, &kcell);
                    if (one.bad || !mnai_topk_push(topk, &topk_n, topk_cap, &topk_bytes, &kcell, (uint64_t)midx, one.d ? one.d : "", one.n, &rows_overflow)) {
                        mnai_buf_free(&one); mem_err = true; break;
                    }
                    mnai_buf_free(&one);
                } else if (emit_rows && (uint64_t)midx >= offset) {
                    if ((uint64_t)ret_rows >= limit) { truncated = true; }
                    else if (rows_buf.n > MNAI_MAX_READ_BYTES) { rows_overflow = true; }
                    else {
                        if (ret_rows++) { mnai_buf_putc(&rows_buf, ','); }
                        mnai_qemit_csv_row(&rows_buf, &columns, cur_row, row_masked, req, &redacted, &sinfo);
                        if (rows_buf.n > MNAI_MAX_READ_BYTES) { rows_overflow = true; }
                    }
                }
            }
            free(row_masked);
            mnai_slist_free(&first_row);
            mnai_slist_free(&row);
            if (cerr) {
                mnai_slist_free(&columns);
                for (size_t gi = 0U; gi < req->n_group_by; ++gi) { mnai_qgrp_free(&grps[gi]); }
                for (size_t ai = 0U; ai < req->n_aggs; ++ai) { mnai_qagg_acc_free(&aggs[ai]); }
                for (size_t ti = 0U; ti < topk_n; ++ti) { mnai_topk_free_one(&topk[ti]); }
                free(grps); free(aggs); free(topk); mnai_hist_free(&col_type_map);
                mnai_buf_free(&root_meta_buf); mnai_buf_free(&rows_buf); mnai_buf_free(&sample_row_buf);
                mnai_qabstain(jb, "malformed CSV: unclosed quoted field"); return 0;
            }
        }
    } else if (strcmp(fmt, "json") == 0) {
        size_t ts = 0U;
        if (clen >= 3U && (unsigned char)content[0] == 0xEFU && (unsigned char)content[1] == 0xBBU && (unsigned char)content[2] == 0xBFU) { ts = 3U; }
        while (ts < clen && (content[ts] == ' ' || content[ts] == '\t' || content[ts] == '\r' || content[ts] == '\n')) { ++ts; }
        if (ts < clen) {
            mnai_jval_t *root = mnai_json_parse_ex(content + ts, clen - ts, false, true, 32U);
            if (root == NULL) {
                for (size_t gi = 0U; gi < req->n_group_by; ++gi) { mnai_qgrp_free(&grps[gi]); }
                for (size_t ai = 0U; ai < req->n_aggs; ++ai) { mnai_qagg_acc_free(&aggs[ai]); }
                free(grps); free(aggs); free(topk); mnai_hist_free(&col_type_map);
                mnai_buf_free(&root_meta_buf); mnai_buf_free(&rows_buf); mnai_buf_free(&sample_row_buf);
                mnai_qabstain(jb, "malformed JSON"); return 0;
            }
            bool root_pem = false;
            mnai_jval_mark_pem(root, &root_pem);
            if (mnai_jval_has_secret(root)) { file_red = true; }
            const mnai_jval_t *arr_node = NULL;
            const mnai_jval_t *single_rec = NULL;
            if (req->array_path != NULL && req->array_path[0] != '\0') {
                const mnai_jval_t *tgt = mnai_qlookup_jval(root, req->array_path);
                if (tgt != NULL && tgt->pem_masked) { tgt = NULL; }
                if (tgt == NULL || tgt->type != MNAI_JARR) {
                    bool had_tgt = (tgt != NULL);
                    mnai_jval_free(root);
                    for (size_t gi = 0U; gi < req->n_group_by; ++gi) { mnai_qgrp_free(&grps[gi]); }
                    for (size_t ai = 0U; ai < req->n_aggs; ++ai) { mnai_qagg_acc_free(&aggs[ai]); }
                    free(grps); free(aggs); free(topk); mnai_hist_free(&col_type_map);
                    mnai_buf_free(&root_meta_buf); mnai_buf_free(&rows_buf); mnai_buf_free(&sample_row_buf);
                    mnai_qabstain(jb, !had_tgt ? "array_path not found in JSON" : "array_path is not a JSON array");
                    return 0;
                }
                resolved_ap = mnai_strdup(req->array_path);
                arr_node = tgt;
            } else if (root->type == MNAI_JARR) {
                arr_node = root;
            } else if (root->type == MNAI_JOBJ) {
                size_t meta_cnt = 0U;
                bool meta_has_red_key = false;
                const mnai_jval_t *only_arr = NULL;
                for (size_t i = 0U; i < root->n; ++i) {
                    bool km = (root->key_pem_masked != NULL && root->key_pem_masked[i]);
                    if (root->items[i]->type == MNAI_JARR) {
                        const char *ak = root->keys[i];
                        size_t akl = strlen(ak);
                        unsigned int ak_sec = (km ? MNAI_SEC_PEM : 0U) | mnai_secret_kinds_in(ak, akl);
                        if (ak_sec != 0U) {
                            redacted = true;
                            mnai_sec_note_line(&sinfo, ak_sec, 0ULL);
                            ak = "[REDACTED]";
                        }
                        (void)mnai_slist_push(&avail_arrs, ak);
                        if (avail_arrs.n == 1U) { only_arr = root->items[i]; }
                        else { only_arr = NULL; }
                    } else if (root->items[i]->type != MNAI_JOBJ) {
                        size_t rkl = strlen(root->keys[i]);
                        unsigned int rk_sec = (km ? MNAI_SEC_PEM : 0U) | mnai_secret_kinds_in(root->keys[i], rkl);
                        if (rk_sec != 0U && meta_has_red_key) {
                            redacted = true;
                            mnai_sec_note_line(&sinfo, rk_sec, 0ULL);
                            mnai_buf_t disc; mnai_buf_init(&disc);
                            bool mpem = root->items[i]->pem_masked;
                            mnai_jval_write_json_pem(root->items[i], &disc, true, &mpem, &redacted, &sinfo);
                            mnai_buf_free(&disc);
                            continue;
                        }
                        if (rk_sec != 0U) { meta_has_red_key = true; }
                        if (meta_cnt++) { mnai_buf_putc(&root_meta_buf, ','); }
                        mnai_qemit_str_redacted_ex(&root_meta_buf, root->keys[i], rkl, km, &redacted, &sinfo);
                        mnai_buf_putc(&root_meta_buf, ':');
                        bool mpem = root->items[i]->pem_masked;
                        mnai_jval_write_json_pem(root->items[i], &root_meta_buf, true, &mpem, &redacted, &sinfo);
                    }
                }
                if (avail_arrs.n > 1U) { qsort(avail_arrs.v, avail_arrs.n, sizeof(char *), mnai_cmp_cstr); }
                if (avail_arrs.n == 1U) {
                    resolved_ap = mnai_strdup(avail_arrs.v[0]);
                    arr_node = only_arr;
                } else {
                    single_rec = root;
                }
            } else {
                single_rec = root;
            }
            size_t rec_n = (arr_node != NULL) ? arr_node->n : ((single_rec != NULL) ? 1U : 0U);
            total_rows = rec_n;
            mnai_hist_t col_set; memset(&col_set, 0, sizeof(col_set));
            for (size_t i = 0U; i < rec_n && i < 64U; ++i) {
                const mnai_jval_t *rec = (arr_node != NULL) ? arr_node->items[i] : single_rec;
                if (rec != NULL && rec->type == MNAI_JOBJ) {
                    for (size_t ki = 0U; ki < rec->n && col_set.n < 1024U; ++ki) {
                        const char *ck = rec->keys[ki];
                        size_t ckl = strlen(ck);
                        unsigned int ck_sec = ((rec->key_pem_masked != NULL && rec->key_pem_masked[ki]) ? MNAI_SEC_PEM : 0U) | mnai_secret_kinds_in(ck, ckl);
                        if (ck_sec != 0U) {
                            ck = "[REDACTED]"; ckl = 10U; redacted = true;
                            mnai_sec_note_line(&sinfo, ck_sec, 0ULL);
                        }
                        (void)mnai_hist_inc(&col_set, ck, ckl);
                    }
                }
            }
            for (size_t ci = 0U; ci < col_set.n; ++ci) { (void)mnai_slist_push(&columns, col_set.entries[ci].key); }
            mnai_hist_free(&col_set);
            if (columns.n > 1U) { qsort(columns.v, columns.n, sizeof(char *), mnai_cmp_cstr); }
            for (size_t i = 0U; i < rec_n; ++i) {
                const mnai_jval_t *rec = (arr_node != NULL) ? arr_node->items[i] : single_rec;
                unsigned int rsec = mnai_jval_secret_kinds(rec);
                if (rsec != 0U) { redacted = true; mnai_sec_note_line(&sinfo, rsec, 0ULL); }
                if (req->schema_only && i < 64U) {
                    for (size_t ci = 0U; ci < columns.n; ++ci) {
                        mnai_qcell_t cell; mnai_qcell_from_jval(mnai_qlookup_jval(rec, columns.v[ci]), &cell);
                        mnai_coltype_note_key(&col_type_map, columns.v[ci], strlen(columns.v[ci]), &cell);
                    }
                    if (!has_sample_row) {
                        mnai_qemit_jval_row(&sample_row_buf, rec, req, &redacted, &sinfo);
                        has_sample_row = !sample_row_buf.bad;
                    }
                }
                bool match = true;
                for (size_t fi = 0U; fi < req->n_filters; ++fi) {
                    mnai_qcell_t cell; mnai_qcell_from_jval(mnai_qlookup_jval(rec, req->filters[fi].field), &cell);
                    if (!mnai_qmatch_cell(&cell, &req->filters[fi])) { match = false; break; }
                }
                if (!match) { continue; }
                size_t midx = matched_rows++;
                mnai_qcell_t agg_cells[16];
                for (size_t ai = 0U; ai < req->n_aggs; ++ai) {
                    mnai_qcell_from_jval(mnai_qlookup_jval(rec, req->aggs[ai].field), &agg_cells[ai]);
                    mnai_qagg_acc_step(&aggs[ai], &req->aggs[ai], &agg_cells[ai]);
                }
                for (size_t gi = 0U; gi < req->n_group_by; ++gi) {
                    const mnai_jval_t *gv = mnai_qlookup_jval(rec, req->group_by[gi]);
                    mnai_buf_t sb; mnai_buf_init(&sb);
                    const char *gs = "<missing>"; size_t gl = 9U;
                    if (gv != NULL) {
                        if (mnai_jval_has_secret(gv)) {
                            redacted = true; mnai_sec_note_line(&sinfo, mnai_jval_secret_kinds(gv), 0ULL);
                            gs = "[REDACTED]"; gl = 10U;
                        } else {
                            mnai_jval_scalar_str(gv, &sb);
                            gs = (sb.d != NULL) ? sb.d : ""; gl = sb.n;
                            unsigned int sk = mnai_secret_kinds_in(gs, gl);
                            if (sk != 0U) { redacted = true; mnai_sec_note_line(&sinfo, sk, 0ULL); gs = "[REDACTED]"; gl = 10U; }
                        }
                    }
                    mnai_qgrp_row_t *gr = mnai_qgrp_upsert(&grps[gi], gs, gl);
                    mnai_buf_free(&sb);
                    if (gr != NULL) {
                        for (size_t ai = 0U; ai < req->n_aggs; ++ai) {
                            mnai_qagg_acc_step(&gr->aggs[ai], &req->aggs[ai], &agg_cells[ai]);
                        }
                    }
                }
                if (use_topk) {
                    mnai_buf_t one; mnai_buf_init(&one);
                    mnai_qemit_jval_row(&one, rec, req, &redacted, &sinfo);
                    mnai_qcell_t kcell; mnai_qcell_from_jval(mnai_qlookup_jval(rec, req->order_by.field), &kcell);
                    if (one.bad || !mnai_topk_push(topk, &topk_n, topk_cap, &topk_bytes, &kcell, (uint64_t)midx, one.d ? one.d : "", one.n, &rows_overflow)) {
                        mnai_buf_free(&one); mem_err = true; break;
                    }
                    mnai_buf_free(&one);
                } else if (emit_rows && (uint64_t)midx >= offset) {
                    if ((uint64_t)ret_rows >= limit) { truncated = true; }
                    else if (rows_buf.n > MNAI_MAX_READ_BYTES) { rows_overflow = true; }
                    else {
                        if (ret_rows++) { mnai_buf_putc(&rows_buf, ','); }
                        mnai_qemit_jval_row(&rows_buf, rec, req, &redacted, &sinfo);
                        if (rows_buf.n > MNAI_MAX_READ_BYTES) { rows_overflow = true; }
                    }
                }
            }
            mnai_jval_free(root);
        }
    } else {
        /* JSONL streaming line-by-line */
        size_t pos = 0U, line_no = 0U;
        if (clen >= 3U && (unsigned char)content[0] == 0xEFU && (unsigned char)content[1] == 0xBBU && (unsigned char)content[2] == 0xBFU) { pos = 3U; }
        mnai_hist_t col_set; memset(&col_set, 0, sizeof(col_set));
        bool in_pem = false;
        while (pos < clen) {
            size_t e = pos;
            while (e < clen && content[e] != '\n') { ++e; }
            size_t le = (e > pos && content[e - 1U] == '\r') ? (e - 1U) : e;
            ++line_no;
            size_t a = pos, b = le;
            while (a < b && (content[a] == ' ' || content[a] == '\t')) { ++a; }
            while (b > a && (content[b - 1U] == ' ' || content[b - 1U] == '\t')) { --b; }
            pos = (e < clen) ? (e + 1U) : e;
            if (a == b) { continue; }
            mnai_jval_t *rec = mnai_json_parse_ex(content + a, b - a, false, true, 32U);
            if (rec == NULL) {
                char msg[64]; (void)snprintf(msg, sizeof(msg), "malformed JSONL at line %zu", line_no);
                mnai_hist_free(&col_set);
                mnai_slist_free(&columns); mnai_slist_free(&avail_arrs); free(resolved_ap);
                for (size_t gi = 0U; gi < req->n_group_by; ++gi) { mnai_qgrp_free(&grps[gi]); }
                for (size_t ai = 0U; ai < req->n_aggs; ++ai) { mnai_qagg_acc_free(&aggs[ai]); }
                for (size_t ti = 0U; ti < topk_n; ++ti) { mnai_topk_free_one(&topk[ti]); }
                free(grps); free(aggs); free(topk); mnai_hist_free(&col_type_map);
                mnai_buf_free(&root_meta_buf); mnai_buf_free(&rows_buf); mnai_buf_free(&sample_row_buf);
                mnai_qabstain(jb, msg); return 0;
            }
            mnai_jval_mark_pem(rec, &in_pem);
            unsigned int rsec = mnai_jval_secret_kinds(rec);
            if (rsec != 0U) { redacted = true; mnai_sec_note_line(&sinfo, rsec, 0ULL); }
            if (total_rows < 64U && rec->type == MNAI_JOBJ) {
                for (size_t ki = 0U; ki < rec->n && col_set.n < 1024U; ++ki) {
                    const char *ck = rec->keys[ki]; size_t ckl = strlen(ck);
                    unsigned int ck_sec = ((rec->key_pem_masked != NULL && rec->key_pem_masked[ki]) ? MNAI_SEC_PEM : 0U) | mnai_secret_kinds_in(ck, ckl);
                    bool km = (ck_sec != 0U);
                    if (km) {
                        ck = "[REDACTED]"; ckl = 10U; redacted = true;
                        mnai_sec_note_line(&sinfo, ck_sec, 0ULL);
                    }
                    (void)mnai_hist_inc(&col_set, ck, ckl);
                    if (req->schema_only) {
                        mnai_qcell_t cell; mnai_qcell_from_jval(km ? &g_mnai_masked_jval : rec->items[ki], &cell);
                        mnai_coltype_note_key(&col_type_map, ck, ckl, &cell);
                    }
                }
                if (req->schema_only && !has_sample_row) {
                    mnai_qemit_jval_row(&sample_row_buf, rec, req, &redacted, &sinfo);
                    has_sample_row = !sample_row_buf.bad;
                }
            }
            ++total_rows;
            bool match = true;
            for (size_t fi = 0U; fi < req->n_filters; ++fi) {
                mnai_qcell_t cell; mnai_qcell_from_jval(mnai_qlookup_jval(rec, req->filters[fi].field), &cell);
                if (!mnai_qmatch_cell(&cell, &req->filters[fi])) { match = false; break; }
            }
            if (match) {
                size_t midx = matched_rows++;
                mnai_qcell_t agg_cells[16];
                for (size_t ai = 0U; ai < req->n_aggs; ++ai) {
                    mnai_qcell_from_jval(mnai_qlookup_jval(rec, req->aggs[ai].field), &agg_cells[ai]);
                    mnai_qagg_acc_step(&aggs[ai], &req->aggs[ai], &agg_cells[ai]);
                }
                for (size_t gi = 0U; gi < req->n_group_by; ++gi) {
                    const mnai_jval_t *gv = mnai_qlookup_jval(rec, req->group_by[gi]);
                    mnai_buf_t sb; mnai_buf_init(&sb);
                    const char *gs = "<missing>"; size_t gl = 9U;
                    if (gv != NULL) {
                        if (mnai_jval_has_secret(gv)) {
                            redacted = true; mnai_sec_note_line(&sinfo, mnai_jval_secret_kinds(gv), 0ULL);
                            gs = "[REDACTED]"; gl = 10U;
                        } else {
                            mnai_jval_scalar_str(gv, &sb);
                            gs = (sb.d != NULL) ? sb.d : ""; gl = sb.n;
                            unsigned int sk = mnai_secret_kinds_in(gs, gl);
                            if (sk != 0U) { redacted = true; mnai_sec_note_line(&sinfo, sk, 0ULL); gs = "[REDACTED]"; gl = 10U; }
                        }
                    }
                    mnai_qgrp_row_t *gr = mnai_qgrp_upsert(&grps[gi], gs, gl);
                    mnai_buf_free(&sb);
                    if (gr != NULL) {
                        for (size_t ai = 0U; ai < req->n_aggs; ++ai) {
                            mnai_qagg_acc_step(&gr->aggs[ai], &req->aggs[ai], &agg_cells[ai]);
                        }
                    }
                }
                if (use_topk) {
                    mnai_buf_t one; mnai_buf_init(&one);
                    mnai_qemit_jval_row(&one, rec, req, &redacted, &sinfo);
                    mnai_qcell_t kcell; mnai_qcell_from_jval(mnai_qlookup_jval(rec, req->order_by.field), &kcell);
                    if (one.bad || !mnai_topk_push(topk, &topk_n, topk_cap, &topk_bytes, &kcell, (uint64_t)midx, one.d ? one.d : "", one.n, &rows_overflow)) {
                        mnai_buf_free(&one); mnai_jval_free(rec); mem_err = true; break;
                    }
                    mnai_buf_free(&one);
                } else if (emit_rows && (uint64_t)midx >= offset) {
                    if ((uint64_t)ret_rows >= limit) { truncated = true; }
                    else if (rows_buf.n > MNAI_MAX_READ_BYTES) { rows_overflow = true; }
                    else {
                        if (ret_rows++) { mnai_buf_putc(&rows_buf, ','); }
                        mnai_qemit_jval_row(&rows_buf, rec, req, &redacted, &sinfo);
                        if (rows_buf.n > MNAI_MAX_READ_BYTES) { rows_overflow = true; }
                    }
                }
            }
            mnai_jval_free(rec);
        }
        for (size_t ci = 0U; ci < col_set.n; ++ci) { (void)mnai_slist_push(&columns, col_set.entries[ci].key); }
        mnai_hist_free(&col_set);
        if (columns.n > 1U) { qsort(columns.v, columns.n, sizeof(char *), mnai_cmp_cstr); }
    }

    if (use_topk && !mem_err) {
        if (topk_n > 1U) {
            g_mnai_topk_desc = req->order_by.desc;
            g_mnai_topk_numeric = req->order_by.numeric;
            qsort(topk, topk_n, sizeof(mnai_topk_row_t), mnai_topk_cmp);
        }
        if ((uint64_t)matched_rows > offset + limit) { truncated = true; }
        for (size_t i = (size_t)offset; i < topk_n && (uint64_t)ret_rows < limit; ++i) {
            if (rows_buf.n + topk[i].jlen > MNAI_MAX_READ_BYTES) { rows_overflow = true; break; }
            if (ret_rows++) { mnai_buf_putc(&rows_buf, ','); }
            mnai_buf_put(&rows_buf, topk[i].json, topk[i].jlen);
        }
    }

    bool any_capped = false;
    for (size_t ai = 0U; ai < req->n_aggs; ++ai) {
        if (aggs[ai].distinct_capped) { any_capped = true; }
        if (aggs[ai].oom) { mem_err = true; }
    }
    for (size_t gi = 0U; gi < req->n_group_by; ++gi) {
        if (grps[gi].capped) { any_capped = true; }
        for (size_t ri = 0U; ri < grps[gi].n; ++ri) {
            for (size_t ai = 0U; ai < req->n_aggs; ++ai) {
                if (grps[gi].rows[ri].aggs[ai].distinct_capped) { any_capped = true; }
                if (grps[gi].rows[ri].aggs[ai].oom) { mem_err = true; }
            }
        }
    }

    mnai_buf_t out; mnai_buf_init(&out);
    mnai_buf_puts(&out, "{\"status\":\"ok\"");
    if (req->id != NULL && req->id[0] != '\0') { mnai_buf_puts(&out, ",\"id\":\""); mnai_buf_json_esc(&out, req->id, strlen(req->id)); mnai_buf_putc(&out, '"'); }
    mnai_buf_puts(&out, ",\"path\":\""); mnai_buf_json_esc(&out, path, strlen(path));
    mnai_buf_puts(&out, "\",\"format\":\""); mnai_buf_puts(&out, fmt);
    mnai_buf_puts(&out, "\",\"sha256\":\""); mnai_buf_puts(&out, (redacted || file_red) ? "[REDACTED]" : sha_hex); mnai_buf_putc(&out, '"');
    if (resolved_ap != NULL) {
        mnai_buf_puts(&out, ",\"resolved_array_path\":");
        mnai_qemit_str_redacted(&out, resolved_ap, strlen(resolved_ap), &redacted, &sinfo);
    } else if (avail_arrs.n > 0U) {
        mnai_buf_puts(&out, ",\"available_array_paths\":[");
        for (size_t i = 0U; i < avail_arrs.n; ++i) {
            if (i > 0U) { mnai_buf_putc(&out, ','); }
            mnai_qemit_str_redacted(&out, avail_arrs.v[i], strlen(avail_arrs.v[i]), &redacted, &sinfo);
        }
        mnai_buf_putc(&out, ']');
    }
    if (root_meta_buf.n > 0U) {
        mnai_buf_puts(&out, ",\"root_metadata\":{"); mnai_buf_put(&out, root_meta_buf.d, root_meta_buf.n); mnai_buf_putc(&out, '}');
    }
    mnai_buf_puts(&out, ",\"columns\":[");
    for (size_t i = 0U; i < columns.n; ++i) {
        if (i > 0U) { mnai_buf_putc(&out, ','); }
        mnai_qemit_str_redacted(&out, columns.v[i], strlen(columns.v[i]), &redacted, &sinfo);
    }
    mnai_buf_puts(&out, "],\"total_rows\":"); mnai_buf_u64(&out, (uint64_t)total_rows);
    mnai_buf_puts(&out, ",\"matched_rows\":"); mnai_buf_u64(&out, (uint64_t)matched_rows);
    mnai_buf_puts(&out, ",\"returned_rows\":"); mnai_buf_u64(&out, (uint64_t)ret_rows);
    mnai_buf_puts(&out, truncated ? ",\"truncated\":true" : ",\"truncated\":false");
    if (any_capped) { mnai_buf_puts(&out, ",\"complete\":false,\"caps_reached\":true"); }
    mnai_buf_puts(&out, redacted ? ",\"redacted\":true" : ",\"redacted\":false");
    if (redacted) { mnai_append_sec_meta(&out, &sinfo); }
    if (req->schema_only) {
        mnai_buf_puts(&out, ",\"schema_only\":true");
        if (col_type_map.n > 0U) {
            mnai_buf_puts(&out, ",\"column_types\":{");
            for (size_t ci = 0U; ci < columns.n; ++ci) {
                if (ci > 0U) { mnai_buf_putc(&out, ','); }
                mnai_qemit_str_redacted(&out, columns.v[ci], strlen(columns.v[ci]), &redacted, &sinfo);
                mnai_buf_puts(&out, ":\"");
                unsigned int m = 0U;
                for (size_t k = 0U; k < col_type_map.n; ++k) {
                    if (strcmp(col_type_map.entries[k].key, columns.v[ci]) == 0) { m = (unsigned int)col_type_map.entries[k].count; break; }
                }
                mnai_buf_puts(&out, mnai_col_type_name(m));
                mnai_buf_putc(&out, '"');
            }
            mnai_buf_putc(&out, '}');
        }
        if (has_sample_row && sample_row_buf.n > 0U && sample_row_buf.n < 8192U) {
            mnai_buf_puts(&out, ",\"sample_row\":");
            mnai_buf_put(&out, sample_row_buf.d, sample_row_buf.n);
        }
    }
    if (req->n_aggs > 0U) {
        mnai_buf_puts(&out, ",\"aggregates\":{");
        for (size_t ai = 0U; ai < req->n_aggs; ++ai) {
            if (ai > 0U) { mnai_buf_putc(&out, ','); }
            mnai_qemit_str_redacted(&out, req->aggs[ai].alias, strlen(req->aggs[ai].alias), &redacted, &sinfo);
            mnai_buf_putc(&out, ':');
            mnai_qagg_emit_val(&out, &aggs[ai], &req->aggs[ai]);
        }
        mnai_buf_putc(&out, '}');
    }
    if (req->n_group_by > 0U) {
        mnai_buf_puts(&out, ",\"histograms\":{");
        for (size_t gi = 0U; gi < req->n_group_by; ++gi) {
            if (gi > 0U) { mnai_buf_putc(&out, ','); }
            mnai_qemit_str_redacted(&out, req->group_by[gi], strlen(req->group_by[gi]), &redacted, &sinfo);
            mnai_buf_puts(&out, ":{");
            if (grps[gi].n > 1U) { qsort(grps[gi].rows, grps[gi].n, sizeof(mnai_qgrp_row_t), mnai_cmp_qgrp_key_asc); }
            for (size_t hi = 0U; hi < grps[gi].n; ++hi) {
                if (hi > 0U) { mnai_buf_putc(&out, ','); }
                mnai_buf_putc(&out, '"'); mnai_buf_json_esc(&out, grps[gi].rows[hi].key, strlen(grps[gi].rows[hi].key)); mnai_buf_puts(&out, "\":");
                mnai_buf_u64(&out, grps[gi].rows[hi].count);
            }
            mnai_buf_putc(&out, '}');
        }
        mnai_buf_putc(&out, '}');
        if (req->n_aggs > 0U || req->order_by.enabled) {
            g_mnai_qgrp_sort_agg = -1;
            g_mnai_qgrp_sort_desc = req->order_by.enabled ? req->order_by.desc : true;
            g_mnai_qgrp_specs = req->aggs;
            if (req->order_by.enabled) {
                if (strcmp(req->order_by.field, "key") == 0) { g_mnai_qgrp_sort_agg = -2; }
                else if (strcmp(req->order_by.field, "count") == 0 || strcmp(req->order_by.field, "count(*)") == 0) { g_mnai_qgrp_sort_agg = -1; }
                else {
                    for (size_t ai = 0U; ai < req->n_aggs; ++ai) {
                        if (strcmp(req->aggs[ai].alias, req->order_by.field) == 0) { g_mnai_qgrp_sort_agg = (int)ai; break; }
                    }
                }
            }
            mnai_buf_puts(&out, ",\"groups_sorted\":{");
            for (size_t gi = 0U; gi < req->n_group_by; ++gi) {
                if (gi > 0U) { mnai_buf_putc(&out, ','); }
                mnai_qemit_str_redacted(&out, req->group_by[gi], strlen(req->group_by[gi]), &redacted, &sinfo);
                mnai_buf_puts(&out, ":[");
                if (grps[gi].n > 1U) { qsort(grps[gi].rows, grps[gi].n, sizeof(mnai_qgrp_row_t), mnai_qgrp_cmp); }
                size_t gcap_lim = req->has_limit ? (size_t)limit : 200U;
                if (gcap_lim > 200U) { gcap_lim = 200U; }
                size_t gstart = (offset < (uint64_t)grps[gi].n) ? (size_t)offset : grps[gi].n;
                size_t grem = grps[gi].n - gstart;
                size_t gcnt = (grem < gcap_lim) ? grem : gcap_lim;
                for (size_t hi = 0U; hi < gcnt; ++hi) {
                    size_t ridx = gstart + hi;
                    if (hi > 0U) { mnai_buf_putc(&out, ','); }
                    mnai_buf_puts(&out, "{\"key\":\""); mnai_buf_json_esc(&out, grps[gi].rows[ridx].key, strlen(grps[gi].rows[ridx].key));
                    mnai_buf_puts(&out, "\",\"count\":"); mnai_buf_u64(&out, grps[gi].rows[ridx].count);
                    for (size_t ai = 0U; ai < req->n_aggs; ++ai) {
                        mnai_buf_putc(&out, ',');
                        mnai_qemit_str_redacted(&out, req->aggs[ai].alias, strlen(req->aggs[ai].alias), &redacted, &sinfo);
                        mnai_buf_putc(&out, ':');
                        mnai_qagg_emit_val(&out, &grps[gi].rows[ridx].aggs[ai], &req->aggs[ai]);
                    }
                    mnai_buf_putc(&out, '}');
                }
                mnai_buf_putc(&out, ']');
            }
            mnai_buf_putc(&out, '}');
        }
    }
    if (emit_rows) {
        mnai_buf_puts(&out, ",\"rows\":["); mnai_buf_put(&out, rows_buf.d, rows_buf.n); mnai_buf_putc(&out, ']');
    }
    mnai_buf_putc(&out, '}');

    if (out_total_rows != NULL) { *out_total_rows = total_rows; }
    if (out_matched_rows != NULL) { *out_matched_rows = matched_rows; }
    if (out_ret_rows != NULL) { *out_ret_rows = ret_rows; }
    if (out_redacted != NULL) { *out_redacted = redacted; }

    if (mem_err || out.bad) {
        mnai_buf_free(&out); mnai_buf_free(&root_meta_buf); mnai_buf_free(&rows_buf); mnai_buf_free(&sample_row_buf);
        mnai_slist_free(&columns); mnai_slist_free(&avail_arrs); free(resolved_ap); mnai_hist_free(&col_type_map);
        for (size_t gi = 0U; gi < req->n_group_by; ++gi) { mnai_qgrp_free(&grps[gi]); }
        for (size_t ai = 0U; ai < req->n_aggs; ++ai) { mnai_qagg_acc_free(&aggs[ai]); }
        for (size_t ti = 0U; ti < topk_n; ++ti) { mnai_topk_free_one(&topk[ti]); }
        free(grps); free(aggs); free(topk);
        return -1;
    }

    if (rows_overflow || out.n > MNAI_MAX_READ_BYTES) {
        mnai_buf_puts(jb, "{\"status\":\"abstain\"");
        if (req->id != NULL && req->id[0] != '\0') { mnai_buf_puts(jb, ",\"id\":\""); mnai_buf_json_esc(jb, req->id, strlen(req->id)); mnai_buf_putc(jb, '"'); }
        mnai_buf_puts(jb, ",\"reason\":\"query output exceeds 64 KiB cap; narrow select/filters/limit or set count_only=true\",\"doNotRetryShell\":true,\"path\":\"");
        mnai_buf_json_esc(jb, path, strlen(path));
        mnai_buf_puts(jb, "\",\"sha256\":\""); mnai_buf_puts(jb, (redacted || file_red) ? "[REDACTED]" : sha_hex);
        mnai_buf_puts(jb, "\",\"total_rows\":"); mnai_buf_u64(jb, (uint64_t)total_rows);
        mnai_buf_puts(jb, ",\"matched_rows\":"); mnai_buf_u64(jb, (uint64_t)matched_rows);
        mnai_buf_puts(jb, ",\"columns\":[");
        for (size_t i = 0U; i < columns.n; ++i) {
            if (i > 0U) { mnai_buf_putc(jb, ','); }
            mnai_qemit_str_redacted(jb, columns.v[i], strlen(columns.v[i]), &redacted, &sinfo);
        }
        mnai_buf_puts(jb, "],\"outputBytes\":"); mnai_buf_u64(jb, (uint64_t)out.n);
        mnai_buf_puts(jb, ",\"maxOutputBytes\":"); mnai_buf_u64(jb, (uint64_t)MNAI_MAX_READ_BYTES);
        mnai_buf_putc(jb, '}');
    } else {
        mnai_buf_put(jb, out.d, out.n);
    }

    mnai_buf_free(&out); mnai_buf_free(&root_meta_buf); mnai_buf_free(&rows_buf); mnai_buf_free(&sample_row_buf);
    mnai_slist_free(&columns); mnai_slist_free(&avail_arrs); free(resolved_ap); mnai_hist_free(&col_type_map);
    for (size_t gi = 0U; gi < req->n_group_by; ++gi) { mnai_qgrp_free(&grps[gi]); }
    for (size_t ai = 0U; ai < req->n_aggs; ++ai) { mnai_qagg_acc_free(&aggs[ai]); }
    for (size_t ti = 0U; ti < topk_n; ++ti) { mnai_topk_free_one(&topk[ti]); }
    free(grps); free(aggs); free(topk);
    return jb->bad ? -1 : 0;
}
static int mnai_op_query_one(const mnai_qreq_t *req, mnai_buf_t *jb) {
    if (req == NULL || req->path == NULL || mnai_is_path_denied(req->path) || mnai_is_internal_rel(req->path) || mnai_has_symlink(req->path) || mnai_has_secret_prefix(req->path, strlen(req->path))) { return -2; }
    errno = 0; size_t fn = 0U; bool pol_deny = false;
    uint8_t *raw = mnai_raw_read_nofollow_ex(req->path, MNAI_MAX_DIAG_BYTES, &fn, &pol_deny);
    if (raw == NULL) {
        if (pol_deny) { return -2; }
        if (errno == EFBIG) { mnai_qabstain(jb, "input exceeds maximum structured query size (4 MiB)"); return 0; }
        return -1;
    }
    char hx[65]; mnai_sha256_hex(raw, fn, hx);
    int rc = mnai_op_query_content(req->path, (const char *)raw, fn, hx, req, jb, NULL, NULL, NULL, NULL);
    free(raw);
    return rc;
}
static int mnai_op_query_batch(const char *default_path, const mnai_qreq_t *reqs, size_t n_reqs, mnai_buf_t *jb) {
    if (n_reqs > MNAI_MAX_BATCH_ITEMS) { mnai_qabstain(jb, "queries batch exceeds maximum of 16 items"); return 0; }
    if (reqs == NULL || n_reqs == 0U) { mnai_qabstain(jb, "queries batch cannot be empty"); return 0; }
    if (default_path != NULL && default_path[0] != '\0') {
        if (mnai_is_escape_only(default_path) || mnai_is_internal_rel(default_path) || mnai_has_secret_prefix(default_path, strlen(default_path))) { return -2; }
    }
    const char *eff_paths[MNAI_MAX_BATCH_ITEMS];
    size_t non_secret_cnt = 0U, missing_path_cnt = 0U;
    for (size_t i = 0U; i < n_reqs; ++i) {
        const char *tp = (reqs[i].path != NULL && reqs[i].path[0] != '\0') ? reqs[i].path : default_path;
        eff_paths[i] = tp;
        if (tp == NULL || tp[0] == '\0') {
            ++missing_path_cnt;
            continue;
        }
        if (mnai_is_escape_only(tp) || mnai_is_internal_rel(tp) || mnai_has_secret_prefix(tp, strlen(tp))) { return -2; }
        if (!mnai_is_secret_path(tp)) {
            ++non_secret_cnt;
            if (mnai_has_symlink(tp)) { return -2; }
        }
    }
    if (non_secret_cnt == 0U) { return -2; }
    if (missing_path_cnt > 0U) { mnai_qabstain(jb, "each batch query requires path (or a top-level default path)"); return 0; }
    typedef struct { char *path; uint8_t *raw; size_t len; char sha[65]; } qcache_t;
    qcache_t cache[MNAI_MAX_BATCH_ITEMS];
    size_t cache_n = 0U;
    mnai_buf_t results, summaries;
    mnai_buf_init(&results); mnai_buf_init(&summaries);
    size_t ok_cnt = 0U, abst_cnt = 0U, denied_cnt = 0U;
    bool any_red = false;
    int fatal_rc = 0;

    for (size_t i = 0U; i < n_reqs; ++i) {
        const char *tp = eff_paths[i];
        char auto_id[24];
        const char *qid = (reqs[i].id != NULL && reqs[i].id[0] != '\0') ? reqs[i].id : NULL;
        if (qid == NULL) {
            (void)snprintf(auto_id, sizeof(auto_id), "q%zu", i);
            qid = auto_id;
        }
        if (mnai_is_secret_path(tp)) {
            ++denied_cnt;
            if (i > 0U) { mnai_buf_putc(&results, ','); mnai_buf_putc(&summaries, ','); }
            mnai_buf_puts(&results, "{\"status\":\"DENY\",\"id\":\""); mnai_buf_json_esc(&results, qid, strlen(qid));
            mnai_buf_puts(&results, "\",\"path\":\""); mnai_buf_json_esc(&results, tp, strlen(tp));
            mnai_buf_puts(&results, "\",\"reason\":\"secret_path_denied\"}");
            mnai_buf_puts(&summaries, "{\"id\":\""); mnai_buf_json_esc(&summaries, qid, strlen(qid));
            mnai_buf_puts(&summaries, "\",\"path\":\""); mnai_buf_json_esc(&summaries, tp, strlen(tp));
            mnai_buf_puts(&summaries, "\",\"status\":\"DENY\",\"matched_rows\":0,\"returned_rows\":0}");
            continue;
        }
        size_t ci = cache_n;
        for (size_t k = 0U; k < cache_n; ++k) {
            if (strcmp(cache[k].path, tp) == 0) { ci = k; break; }
        }
        if (ci == cache_n) {
            errno = 0; size_t fn = 0U; bool pol_deny = false;
            uint8_t *raw = mnai_raw_read_nofollow_ex(tp, MNAI_MAX_DIAG_BYTES, &fn, &pol_deny);
            if (raw == NULL) {
                fatal_rc = pol_deny ? -2 : ((errno == EFBIG) ? -15 : -1);
                break;
            }
            cache[ci].path = mnai_strdup(tp);
            if (cache[ci].path == NULL) { free(raw); fatal_rc = -1; break; }
            cache[ci].raw = raw;
            cache[ci].len = fn;
            mnai_sha256_hex(raw, fn, cache[ci].sha);
            ++cache_n;
        }
        mnai_qreq_t sub_req = reqs[i];
        sub_req.id = qid;
        sub_req.path = tp;
        mnai_buf_t one; mnai_buf_init(&one);
        size_t tot_r = 0U, mat_r = 0U, ret_r = 0U; bool rred = false;
        int rc = mnai_op_query_content(tp, (const char *)cache[ci].raw, cache[ci].len, cache[ci].sha, &sub_req, &one, &tot_r, &mat_r, &ret_r, &rred);
        if (rc != 0 || one.bad) { mnai_buf_free(&one); fatal_rc = (rc != 0) ? rc : -1; break; }
        bool is_ok = (one.d != NULL && strncmp(one.d, "{\"status\":\"ok\"", 14U) == 0);
        if (is_ok) { ++ok_cnt; } else { ++abst_cnt; }
        if (rred) { any_red = true; }
        if (i > 0U) { mnai_buf_putc(&results, ','); mnai_buf_putc(&summaries, ','); }
        mnai_buf_put(&results, one.d, one.n);
        mnai_buf_free(&one);
        mnai_buf_puts(&summaries, "{\"id\":\""); mnai_buf_json_esc(&summaries, sub_req.id, strlen(sub_req.id));
        mnai_buf_puts(&summaries, "\",\"path\":\""); mnai_buf_json_esc(&summaries, tp, strlen(tp));
        mnai_buf_puts(&summaries, is_ok ? "\",\"status\":\"ok\",\"matched_rows\":" : "\",\"status\":\"abstain\",\"matched_rows\":");
        mnai_buf_u64(&summaries, (uint64_t)mat_r);
        mnai_buf_puts(&summaries, ",\"returned_rows\":"); mnai_buf_u64(&summaries, (uint64_t)ret_r);
        mnai_buf_putc(&summaries, '}');
    }
    for (size_t k = 0U; k < cache_n; ++k) { free(cache[k].path); free(cache[k].raw); }
    if (fatal_rc != 0) { mnai_buf_free(&results); mnai_buf_free(&summaries); return fatal_rc; }

    const char *bstat = (abst_cnt == 0U && denied_cnt == 0U) ? "ok" : (ok_cnt > 0U ? "partial" : "abstain");
    mnai_buf_t out; mnai_buf_init(&out);
    mnai_buf_puts(&out, "{\"status\":\""); mnai_buf_puts(&out, bstat);
    mnai_buf_puts(&out, "\",\"batch\":true,\"query_count\":"); mnai_buf_u64(&out, (uint64_t)n_reqs);
    mnai_buf_puts(&out, ",\"ok_count\":"); mnai_buf_u64(&out, (uint64_t)ok_cnt);
    mnai_buf_puts(&out, ",\"denied_count\":"); mnai_buf_u64(&out, (uint64_t)denied_cnt);
    mnai_buf_puts(&out, ",\"abstain_count\":"); mnai_buf_u64(&out, (uint64_t)abst_cnt);
    mnai_buf_puts(&out, any_red ? ",\"redacted\":true" : ",\"redacted\":false");
    mnai_buf_puts(&out, ",\"results\":["); mnai_buf_put(&out, results.d, results.n); mnai_buf_puts(&out, "]}");
    mnai_buf_free(&results);

    if (!out.bad && out.n > MNAI_MAX_READ_BYTES) {
        mnai_buf_puts(jb, "{\"status\":\"abstain\",\"batch\":true,\"reason\":\"batched query output exceeds 64 KiB cap; narrow select/filters/limit or set count_only=true\",\"doNotRetryShell\":true,\"query_count\":");
        mnai_buf_u64(jb, (uint64_t)n_reqs);
        mnai_buf_puts(jb, ",\"outputBytes\":"); mnai_buf_u64(jb, (uint64_t)out.n);
        mnai_buf_puts(jb, ",\"maxOutputBytes\":"); mnai_buf_u64(jb, (uint64_t)MNAI_MAX_READ_BYTES);
        mnai_buf_puts(jb, ",\"summaries\":["); mnai_buf_put(jb, summaries.d, summaries.n); mnai_buf_puts(jb, "]}");
    } else if (!out.bad) {
        mnai_buf_put(jb, out.d, out.n);
    }
    mnai_buf_free(&out); mnai_buf_free(&summaries);
    return jb->bad ? -1 : 0;
}

/* =========================================================================
 * Stage, Revision Binding, & Multi-Hunk Bounded Diff / Compact Review
 * ========================================================================= */
enum {
    MNAI_REVIEW_LIMIT = -11,
    MNAI_BASE_UNAVAILABLE = -12,
    MNAI_STALE = -13,
    MNAI_BAD_PROPOSAL = -14,
    MNAI_CKPT_ERR = -16,
    MNAI_ROLLBACK_ERR = -17,
    MNAI_CLEANUP_ERR = -18
};
typedef struct { bool present; size_t bytes; char sha[65]; } mnai_revision_t;
static const char *mnai_edit_error(int rc) {
    switch (rc) {
        case MNAI_REVIEW_LIMIT: return "ERR_REVIEW_SIZE_LIMIT";
        case MNAI_BASE_UNAVAILABLE: return "ERR_BASE_UNAVAILABLE";
        case MNAI_STALE: return "ERR_STALE_REVISION";
        case MNAI_BAD_PROPOSAL: return "ERR_INVALID_PROPOSAL";
        case MNAI_CKPT_ERR: return "ERR_INCOMPLETE_OR_UNSTABLE_CHECKPOINT";
        case MNAI_ROLLBACK_ERR: return "ERR_APPLY_ROLLBACK_CONFLICT";
        case MNAI_CLEANUP_ERR: return "ERR_STAGE_CLEANUP_FAILED";
        default: return "DENY";
    }
}
static int mnai_edit_path(const char *rel, char sp[512]) {
    if (rel == NULL || !mnai_valid_decoded_stage_rel(rel, strlen(rel)) ||
        mnai_has_symlink(rel) || !mnai_stage_encode_rel(rel, sp) ||
        mnai_pal_is_symlink(".mnai-stage")) { return -2; }
    return strlen(sp + sizeof(".mnai-stage/") - 1U) <= 255U ? 0 : MNAI_REVIEW_LIMIT;
}
static int mnai_edit_presence(const char *p) {
#ifdef _WIN32
    wchar_t wp[1024];
    if (!mnai_u8_to_w(p, wp, 1024U)) { return -1; }
    DWORD a = GetFileAttributesW(wp);
    if (a == INVALID_FILE_ATTRIBUTES) {
        DWORD e = GetLastError();
        return (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) ? 0 : -1;
    }
    return (a & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) ? -1 : 1;
#else
    struct stat st;
    if (lstat(p, &st) != 0) { return errno == ENOENT ? 0 : -1; }
    return S_ISREG(st.st_mode) ? 1 : -1;
#endif
}
static bool mnai_exact_stage_leaf(const char *path) {
    mnai_slist_t leaves = {0};
    bool found = false;
    if (mnai_list_dir_names(".mnai-stage", &leaves)) {
        for (size_t i = 0U; i < leaves.n; ++i) {
            if (strcmp(leaves.v[i], path + sizeof(".mnai-stage/") - 1U) == 0) { found = true; break; }
        }
    }
    mnai_slist_free(&leaves);
    return found;
}
static int mnai_revision_read(const char *p, bool proposal, mnai_revision_t *rev, uint8_t **data) {
    int bad = proposal ? MNAI_BAD_PROPOSAL : MNAI_BASE_UNAVAILABLE;
    int state = mnai_edit_presence(p);
    memset(rev, 0, sizeof(*rev));
    if (data != NULL) { *data = NULL; }
    if (state < 0 || mnai_has_symlink(p)) { return bad; }
    if (state == 0) { return 0; }
    if (proposal && !mnai_exact_stage_leaf(p)) { return MNAI_BAD_PROPOSAL; }
    uint8_t *buf = mnai_raw_read_nofollow(p, MNAI_MAX_REVIEW_BYTES, &rev->bytes);
    if (buf == NULL || !mnai_utf8_ok(buf, rev->bytes) || memchr(buf, 0, rev->bytes) != NULL ||
        (proposal && mnai_has_secret_prefix((const char *)buf, rev->bytes))) { free(buf); return bad; }
    mnai_sha256_hex(buf, rev->bytes, rev->sha);
    rev->present = true;
    if (data != NULL) { *data = buf; } else { free(buf); }
    return 0;
}
static int mnai_revision_check(const char *p, bool proposal, const mnai_revision_t *expected) {
    mnai_revision_t now;
    int rc = mnai_revision_read(p, proposal, &now, NULL);
    if (rc != 0) { return rc; }
    return now.present == expected->present && strcmp(now.sha, expected->sha) == 0 ? 0 : MNAI_STALE;
}
static void mnai_revision_fields(mnai_buf_t *jb, const mnai_revision_t *base, const char *proposal) {
    mnai_buf_puts(jb, base->present ? ",\"base_present\":true,\"base_sha256\":\"" : ",\"base_present\":false,\"base_sha256\":null");
    if (base->present) { mnai_buf_puts(jb, base->sha); mnai_buf_putc(jb, '"'); }
    mnai_buf_puts(jb, ",\"proposal_sha256\":\""); mnai_buf_puts(jb, proposal); mnai_buf_putc(jb, '"');
}
static void mnai_revision_path(const char *rel, const char *proposal, char path[160]) {
    char key[65]; mnai_sha256_hex((const uint8_t *)rel, strlen(rel), key);
    (void)snprintf(path, 160U, ".mnai-stage/r_%s_%s.rev", key, proposal);
}
static int mnai_revision_binding(const char *path, const char *binding) {
    int state = mnai_edit_presence(path);
    if (state == 0) { return 1; }
    if (state < 0) { return MNAI_BAD_PROPOSAL; }
    size_t n = 0U; uint8_t *raw = mnai_raw_read_nofollow(path, 160U, &n);
    if (raw == NULL) { return MNAI_BAD_PROPOSAL; }
    bool ok = n == strlen(binding) && memcmp(raw, binding, n) == 0;
    free(raw);
    return ok ? 0 : MNAI_STALE;
}
static void mnai_revision_text(const mnai_revision_t *base, const char *proposal, char binding[160]) {
    (void)snprintf(binding, 160U, "mnai.revision.v1 %s %s\n", base->present ? base->sha : "absent", proposal);
}
#ifdef _WIN32
typedef BY_HANDLE_FILE_INFORMATION mnai_file_id;
static bool mnai_file_identity(const char *p, mnai_file_id *id) {
    wchar_t wp[1024];
    if (!mnai_u8_to_w(p, wp, 1024U)) { return false; }
    HANDLE fd = CreateFileW(wp, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                            OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (fd == INVALID_HANDLE_VALUE) { return false; }
    bool ok = GetFileInformationByHandle(fd, id) != 0;
    CloseHandle(fd);
    return ok;
}
static bool mnai_same_id(mnai_file_id a, mnai_file_id b) {
    return a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
           a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow;
}
#else
typedef struct stat mnai_file_id;
static bool mnai_file_identity(const char *p, mnai_file_id *id) { return lstat(p, id) == 0; }
static bool mnai_same_id(mnai_file_id a, mnai_file_id b) { return a.st_dev == b.st_dev && a.st_ino == b.st_ino; }
#endif
static bool mnai_unique_target(const char *rel) {
    if (!mnai_pal_is_dir(".mnai-stage")) { return true; }
    mnai_file_id self, other;
    if (!mnai_file_identity(rel, &self)) { return false; }
    mnai_slist_t leaves = {0};
    bool ok = mnai_list_dir_names(".mnai-stage", &leaves);
    for (size_t i = 0U; ok && i < leaves.n; ++i) {
        char p[256];
        if (!mnai_stage_decode_leaf(leaves.v[i], p) || strcmp(p, rel) == 0 ||
            mnai_is_internal_rel(p) || mnai_has_symlink(p)) { continue; }
        if (mnai_file_identity(p, &other) && mnai_same_id(self, other)) { ok = false; }
    }
    mnai_slist_free(&leaves);
    return ok;
}
static int mnai_snapshot_ex(mnai_buf_t *cf_out, size_t *wc, size_t *sc, char ws_hx[65], char st_hx[65], const char *scope_dir, const char *exclude_seg, bool ignore_symlinks, size_t *omitted_sym, mnai_buf_t *eb, int stage_dirfd, bool allow_own_stage_tx);
#ifndef _WIN32
static bool mnai_stage_dir_same(int dirfd) {
    struct stat st_fd, st_p;
    return fstat(dirfd, &st_fd) == 0 && lstat(".mnai-stage", &st_p) == 0 &&
           S_ISDIR(st_fd.st_mode) && S_ISDIR(st_p.st_mode) &&
           st_fd.st_dev == st_p.st_dev && st_fd.st_ino == st_p.st_ino;
}
static bool mnai_stage_list_fd(int dirfd, mnai_slist_t *out) {
    int dfd = dup(dirfd);
    if (dfd < 0) { return false; }
    DIR *d = fdopendir(dfd);
    if (d == NULL) { close(dfd); return false; }
    rewinddir(d);
    bool ok = true;
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(d);
        if (e == NULL) { if (errno != 0) { ok = false; } break; }
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) { continue; }
        if (!mnai_slist_push(out, e->d_name)) { ok = false; break; }
    }
    if (closedir(d) != 0) { ok = false; }
    return ok;
}
static int mnai_stage_publish_at(int dirfd, const char *leaf, const uint8_t *d, size_t n, bool replace, bool *out_visible) {
    if (out_visible != NULL) { *out_visible = false; }
    if (leaf == NULL || leaf[0] == '\0' || strchr(leaf, '/') != NULL || strcmp(leaf, ".") == 0 || strcmp(leaf, "..") == 0) { return -1; }
    struct stat st;
    if (fstatat(dirfd, leaf, &st, AT_SYMLINK_NOFOLLOW) == 0 && !S_ISREG(st.st_mode)) { return -1; }
    char tmp[64];
    int fd = -1;
    unsigned long pid = (unsigned long)getpid();
    for (unsigned int i = 0U; i < 128U && fd < 0; ++i) {
        (void)snprintf(tmp, sizeof(tmp), ".mnai-tmp-%lu-%u", pid, i);
        if (strcmp(tmp, leaf) == 0) { continue; }
        int oflags = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW;
#ifdef O_CLOEXEC
        oflags |= O_CLOEXEC;
#endif
        fd = openat(dirfd, tmp, oflags, 0600);
    }
    if (fd < 0) { return -1; }
    size_t off = 0U;
    while (off < n) {
        ssize_t w = write(fd, d + off, n - off);
        if (w < 0 && errno == EINTR) { continue; }
        if (w <= 0) { break; }
        off += (size_t)w;
    }
    bool ok = off == n && fsync(fd) == 0;
    if (close(fd) != 0) { ok = false; }
    if (ok && fstatat(dirfd, leaf, &st, AT_SYMLINK_NOFOLLOW) == 0 && !S_ISREG(st.st_mode)) { ok = false; }
    if (ok) {
        if (replace) {
            if (renameat(dirfd, tmp, dirfd, leaf) == 0) {
                if (out_visible != NULL) { *out_visible = true; }
                return (fsync(dirfd) == 0 || errno == EINVAL) ? 0 : -1;
            }
        } else {
            if (linkat(dirfd, tmp, dirfd, leaf, 0) == 0) {
                if (out_visible != NULL) { *out_visible = true; }
                int urc = unlinkat(dirfd, tmp, 0);
                int uerr = errno;
                int frc = (fsync(dirfd) == 0 || errno == EINVAL) ? 0 : -1;
                if (urc != 0 && uerr != ENOENT) { return MNAI_CLEANUP_ERR; }
                return (frc == 0) ? 0 : -1;
            }
        }
    }
    if (unlinkat(dirfd, tmp, 0) != 0 && errno != ENOENT) { return MNAI_CLEANUP_ERR; }
    return -1;
}
static uint8_t *mnai_stage_read_at(int dirfd, const char *leaf, size_t max_sz, size_t *out_n) {
    if (leaf == NULL || leaf[0] == '\0' || strchr(leaf, '/') != NULL) { return NULL; }
    int oflags = O_RDONLY | O_NOFOLLOW | O_NONBLOCK;
#ifdef O_CLOEXEC
    oflags |= O_CLOEXEC;
#endif
    int fd = openat(dirfd, leaf, oflags);
    if (fd < 0) { return NULL; }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || (uint64_t)st.st_size > (uint64_t)max_sz) { close(fd); return NULL; }
    size_t sz = (size_t)st.st_size;
    uint8_t *b = (uint8_t *)malloc(sz + 1U);
    if (b == NULL) { close(fd); return NULL; }
    size_t off = 0U;
    while (off < sz) {
        ssize_t r = read(fd, b + off, sz - off);
        if (r < 0 && errno == EINTR) { continue; }
        if (r <= 0) { free(b); close(fd); return NULL; }
        off += (size_t)r;
    }
    uint8_t extra;
    if (read(fd, &extra, 1) != 0) { close(fd); free(b); return NULL; }
    close(fd); b[sz] = 0U; *out_n = sz;
    return b;
}
static int mnai_stage_revision_check_at(int dirfd, const char *leaf, const mnai_revision_t *expected) {
    struct stat st;
    if (fstatat(dirfd, leaf, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        if (errno == ENOENT) { return expected->present ? MNAI_STALE : 0; }
        return MNAI_BAD_PROPOSAL;
    }
    if (!S_ISREG(st.st_mode)) { return MNAI_BAD_PROPOSAL; }
    if (!expected->present) { return MNAI_STALE; }
    mnai_slist_t leaves = {0};
    if (!mnai_stage_list_fd(dirfd, &leaves)) { mnai_slist_free(&leaves); return MNAI_BAD_PROPOSAL; }
    bool exact = false;
    for (size_t i = 0U; i < leaves.n; ++i) { if (strcmp(leaves.v[i], leaf) == 0) { exact = true; break; } }
    mnai_slist_free(&leaves);
    if (!exact) { return MNAI_BAD_PROPOSAL; }
    size_t n = 0U;
    uint8_t *buf = mnai_stage_read_at(dirfd, leaf, MNAI_MAX_REVIEW_BYTES, &n);
    if (buf == NULL || !mnai_utf8_ok(buf, n) || memchr(buf, 0, n) != NULL ||
        mnai_has_secret_prefix((const char *)buf, n)) { free(buf); return MNAI_BAD_PROPOSAL; }
    char hx[65]; mnai_sha256_hex(buf, n, hx);
    free(buf);
    return (n == expected->bytes && strcmp(hx, expected->sha) == 0) ? 0 : MNAI_STALE;
}
static int mnai_stage_binding_check_at(int dirfd, const char *meta_leaf, const char *binding) {
    struct stat st;
    if (fstatat(dirfd, meta_leaf, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        if (errno == ENOENT) { return 1; }
        return MNAI_BAD_PROPOSAL;
    }
    if (!S_ISREG(st.st_mode)) { return MNAI_BAD_PROPOSAL; }
    size_t n = 0U;
    uint8_t *raw = mnai_stage_read_at(dirfd, meta_leaf, 160U, &n);
    if (raw == NULL) { return MNAI_BAD_PROPOSAL; }
    bool ok = n == strlen(binding) && memcmp(raw, binding, n) == 0;
    free(raw);
    return ok ? 0 : MNAI_STALE;
}
static bool mnai_unique_target_at(int dirfd, const char *rel) {
    mnai_file_id self, other;
    if (!mnai_file_identity(rel, &self)) { return false; }
    mnai_slist_t leaves = {0};
    bool ok = mnai_stage_list_fd(dirfd, &leaves);
    for (size_t i = 0U; ok && i < leaves.n; ++i) {
        char p[256];
        if (!mnai_stage_decode_leaf(leaves.v[i], p) || strcmp(p, rel) == 0 ||
            mnai_is_internal_rel(p) || mnai_has_symlink(p)) { continue; }
        if (mnai_file_identity(p, &other) && mnai_same_id(self, other)) { ok = false; }
    }
    mnai_slist_free(&leaves);
    return ok;
}
static bool mnai_stage_has_active_tx_at(int dirfd) {
    struct stat st;
    if (fstatat(dirfd, ".mnai-tx", &st, AT_SYMLINK_NOFOLLOW) == 0 || errno != ENOENT) { return true; }
    if (fstatat(dirfd, ".mnai-stage-tx", &st, AT_SYMLINK_NOFOLLOW) == 0 || errno != ENOENT) { return true; }
    return false;
}
static int mnai_stage_open_prev_dir_at(int stage_dirfd) {
    bool created = (mkdirat(stage_dirfd, ".prev", 0700) == 0);
    if (!created && errno != EEXIST) { return -1; }
    int dflags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW;
#ifdef O_CLOEXEC
    dflags |= O_CLOEXEC;
#endif
    int pfd = openat(stage_dirfd, ".prev", dflags);
    if (pfd < 0) { return -1; }
    struct stat pst;
    if (fstat(pfd, &pst) != 0 || !S_ISDIR(pst.st_mode) ||
        (created && fsync(stage_dirfd) != 0 && errno != EINVAL)) {
        close(pfd);
        return -1;
    }
    return pfd;
}
static bool mnai_stage_restore_prev_at(int stage_dirfd, int prev_dirfd, const char *leaf,
                                       const char *exp_sha, size_t exp_len) {
    if (prev_dirfd < 0 || leaf == NULL || leaf[0] == '\0') { return false; }
    size_t dn = 0U;
    uint8_t *db = mnai_stage_read_at(prev_dirfd, leaf, MNAI_MAX_REVIEW_BYTES, &dn);
    if (db == NULL) { return false; }
    char dhx[65];
    mnai_sha256_hex(db, dn, dhx);
    free(db);
    if (dn != exp_len || (exp_sha != NULL && strcmp(dhx, exp_sha) != 0)) { return false; }
    if (renameat(prev_dirfd, leaf, stage_dirfd, leaf) != 0) { return false; }
    return (fsync(prev_dirfd) == 0 || errno == EINVAL) && (fsync(stage_dirfd) == 0 || errno == EINVAL);
}
static bool mnai_stage_unlink_prev_at(int prev_dirfd, const char *leaf) {
    if (prev_dirfd < 0 || leaf == NULL || leaf[0] == '\0') { return false; }
    if (unlinkat(prev_dirfd, leaf, 0) != 0 && errno != ENOENT) { return false; }
    return (fsync(prev_dirfd) == 0 || errno == EINVAL);
}
#else
static bool mnai_win_stage_has_active_tx(void) {
    DWORD a1 = GetFileAttributesW(L".mnai-stage\\.mnai-tx");
    if (a1 != INVALID_FILE_ATTRIBUTES) { return true; }
    DWORD e1 = GetLastError();
    if (e1 != ERROR_FILE_NOT_FOUND && e1 != ERROR_PATH_NOT_FOUND) { return true; }
    DWORD a2 = GetFileAttributesW(L".mnai-stage\\.mnai-stage-tx");
    if (a2 != INVALID_FILE_ATTRIBUTES) { return true; }
    DWORD e2 = GetLastError();
    if (e2 != ERROR_FILE_NOT_FOUND && e2 != ERROR_PATH_NOT_FOUND) { return true; }
    return false;
}
static bool mnai_win_ensure_stage_subdir(const char *sub_dir, DWORD exp_vol) {
    if (mnai_pal_is_symlink(sub_dir)) { return false; }
    if (!mnai_pal_is_dir(sub_dir)) {
        if (mnai_pal_mkdir_0700(sub_dir) != 0 && !mnai_pal_is_dir(sub_dir)) { return false; }
    }
    wchar_t wsub[1024];
    if (!mnai_u8_to_w(sub_dir, wsub, 1024U)) { return false; }
    HANDLE sh = CreateFileW(wsub, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (sh == INVALID_HANDLE_VALUE) { return false; }
    BY_HANDLE_FILE_INFORMATION sfi;
    bool ok = GetFileInformationByHandle(sh, &sfi) != 0 &&
              (sfi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
              (sfi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
              sfi.dwVolumeSerialNumber == exp_vol;
    CloseHandle(sh);
    return ok;
}
static int mnai_win_save_prev(const char *leaf, const uint8_t *raw, size_t len, DWORD exp_vol) {
    if (!mnai_win_ensure_stage_subdir(".mnai-stage/.prev", exp_vol)) { return -1; }
    char pp[560];
    int w = snprintf(pp, sizeof(pp), ".mnai-stage/.prev/%s", leaf);
    if (w <= 0 || (size_t)w >= sizeof(pp)) { return -1; }
    return mnai_publish(pp, raw, len, true);
}
static bool mnai_win_restore_prev(const char *leaf, const char *dst_sp, const char *exp_sha, size_t exp_len) {
    char pp[560];
    int w = snprintf(pp, sizeof(pp), ".mnai-stage/.prev/%s", leaf);
    if (w <= 0 || (size_t)w >= sizeof(pp)) { return false; }
    size_t dn = 0U;
    uint8_t *db = mnai_raw_read_nofollow(pp, MNAI_MAX_REVIEW_BYTES, &dn);
    if (db == NULL) { return false; }
    char dhx[65];
    mnai_sha256_hex(db, dn, dhx);
    free(db);
    if (dn != exp_len || (exp_sha != NULL && strcmp(dhx, exp_sha) != 0)) { return false; }
    wchar_t wsrc[1024], wdst[1024];
    if (!mnai_u8_to_w(pp, wsrc, 1024U) || !mnai_u8_to_w(dst_sp, wdst, 1024U)) { return false; }
    return MoveFileExW(wsrc, wdst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}
static bool mnai_win_unlink_prev(const char *leaf) {
    char pp[560];
    int w = snprintf(pp, sizeof(pp), ".mnai-stage/.prev/%s", leaf);
    if (w <= 0 || (size_t)w >= sizeof(pp)) { return false; }
    wchar_t wpp[1024];
    if (!mnai_u8_to_w(pp, wpp, 1024U)) { return false; }
    return DeleteFileW(wpp) != 0 || GetLastError() == ERROR_FILE_NOT_FOUND;
}
#endif
static int mnai_commit_stage(const char *rel, const char *sp, const char *content, size_t n, const mnai_revision_t *base,
                             const mnai_revision_t *previous, const char *metadata, const char *binding,
                             bool do_checkpoint, size_t *cp_wcnt, size_t *cp_scnt,
                             char cp_ws_hx[65], char cp_st_hx[65], char cp_hx[65], size_t *cp_osym, bool *cp_done) {
    if (cp_done != NULL) { *cp_done = false; }
    if (!mnai_ensure_stage_dir()) { return -1; }
    if (strncmp(sp, ".mnai-stage/", 12U) != 0 || strncmp(metadata, ".mnai-stage/", 12U) != 0) { return -1; }
    const char *sp_leaf = sp + 12U;
    const char *meta_leaf = metadata + 12U;
#ifdef _WIN32
    HANDLE dirh = CreateFileW(L".mnai-stage", FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (dirh == INVALID_HANDLE_VALUE) { return -1; }
    BY_HANDLE_FILE_INFORMATION dinfo;
    if (!GetFileInformationByHandle(dirh, &dinfo) || (dinfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (dinfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) { CloseHandle(dirh); return -1; }
    HANDLE lock = CreateFileW(L".mnai-stage\\.mnai-lock", GENERIC_WRITE, 0, NULL, CREATE_NEW,
                               FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (lock == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        CloseHandle(dirh);
        return (err == ERROR_FILE_EXISTS || err == ERROR_SHARING_VIOLATION) ? MNAI_STALE : -1;
    }
    if (mnai_win_stage_has_active_tx()) { CloseHandle(lock); CloseHandle(dirh); return MNAI_STALE; }
#else
    int lock = open(".mnai-stage", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (lock < 0) { return -1; }
    if (flock(lock, LOCK_EX | LOCK_NB) != 0) { close(lock); return MNAI_STALE; }
    if (!mnai_stage_dir_same(lock) || mnai_stage_has_active_tx_at(lock)) { close(lock); return MNAI_STALE; }
    int prev_dirfd = -1;
#endif
    uint8_t *prev_raw = NULL;
    size_t prev_len = 0U;
    uint8_t *prev_cp = NULL;
    size_t prev_cp_len = 0U;
    char prev_cp_sha[65] = {0};
    bool prev_cp_present = false;
    bool saved_prev_disk = false;
    bool saved_prev_cp_disk = false;
    bool wrote_stx = false;
    bool wrote_meta = false;
    bool published_stage = false;
    bool published_cp = false;
#ifdef _WIN32
    int rc = base->present && !mnai_unique_target(rel) ? MNAI_STALE : mnai_revision_check(sp, true, previous);
#else
    int rc = base->present && !mnai_unique_target_at(lock, rel) ? MNAI_STALE : mnai_stage_revision_check_at(lock, sp_leaf, previous);
#endif
    if (rc == 0 && previous->present) {
#ifdef _WIN32
        prev_raw = mnai_raw_read_nofollow(sp, MNAI_MAX_REVIEW_BYTES, &prev_len);
#else
        prev_raw = mnai_stage_read_at(lock, sp_leaf, MNAI_MAX_REVIEW_BYTES, &prev_len);
#endif
        if (prev_raw == NULL || prev_len != previous->bytes) { rc = MNAI_STALE; }
        else {
            char phx[65]; mnai_sha256_hex(prev_raw, prev_len, phx);
            if (strcmp(phx, previous->sha) != 0) { rc = MNAI_STALE; }
        }
    }
    if (rc == 0) { rc = mnai_revision_check(rel, false, base); }
    int bind_pre = 0;
    if (rc == 0) {
#ifdef _WIN32
        bind_pre = mnai_revision_binding(metadata, binding);
#else
        bind_pre = mnai_stage_binding_check_at(lock, meta_leaf, binding);
#endif
        if (bind_pre < 0) { rc = bind_pre; }
    }
    if (rc == 0 && do_checkpoint) {
#ifdef _WIN32
        DWORD cpa = GetFileAttributesW(L".mnai-stage\\checkpoint.json");
        if (cpa != INVALID_FILE_ATTRIBUTES) {
            if ((cpa & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0) { rc = MNAI_CKPT_ERR; }
            else {
                prev_cp = mnai_raw_read_nofollow(".mnai-stage/checkpoint.json", MNAI_MAX_REVIEW_BYTES, &prev_cp_len);
                if (prev_cp == NULL) { rc = MNAI_CKPT_ERR; }
                else { mnai_sha256_hex(prev_cp, prev_cp_len, prev_cp_sha); prev_cp_present = true; }
            }
        } else {
            DWORD cpe = GetLastError();
            if (cpe != ERROR_FILE_NOT_FOUND && cpe != ERROR_PATH_NOT_FOUND) { rc = MNAI_CKPT_ERR; }
        }
#else
        struct stat cpst;
        if (fstatat(lock, "checkpoint.json", &cpst, AT_SYMLINK_NOFOLLOW) == 0) {
            if (!S_ISREG(cpst.st_mode)) { rc = MNAI_CKPT_ERR; }
            else {
                prev_cp = mnai_stage_read_at(lock, "checkpoint.json", MNAI_MAX_REVIEW_BYTES, &prev_cp_len);
                if (prev_cp == NULL) { rc = MNAI_CKPT_ERR; }
                else { mnai_sha256_hex(prev_cp, prev_cp_len, prev_cp_sha); prev_cp_present = true; }
            }
        } else if (errno != ENOENT) { rc = MNAI_CKPT_ERR; }
#endif
    }
    /* Persist previous proposal (and previous checkpoint) under .mnai-stage/.prev/ + fsynced .mnai-stage-tx BEFORE overwriting */
    if (rc == 0 && (previous->present || prev_cp_present || do_checkpoint)) {
#ifndef _WIN32
        if (previous->present || prev_cp_present) {
            prev_dirfd = mnai_stage_open_prev_dir_at(lock);
            if (prev_dirfd < 0) { rc = -1; }
        }
#endif
        if (rc == 0 && previous->present) {
#ifdef _WIN32
            int sprc = mnai_win_save_prev(sp_leaf, prev_raw, prev_len, dinfo.dwVolumeSerialNumber);
            if (sprc != 0) { rc = sprc; }
            else { saved_prev_disk = true; }
#else
            int sprc = mnai_stage_publish_at(prev_dirfd, sp_leaf, prev_raw, prev_len, true, NULL);
            if (sprc != 0) { rc = sprc; }
            else { saved_prev_disk = true; }
#endif
        }
        if (rc == 0 && prev_cp_present) {
#ifdef _WIN32
            int cprc = mnai_win_save_prev("checkpoint.json", prev_cp, prev_cp_len, dinfo.dwVolumeSerialNumber);
            if (cprc != 0) { rc = cprc; }
            else { saved_prev_cp_disk = true; }
#else
            int cprc = mnai_stage_publish_at(prev_dirfd, "checkpoint.json", prev_cp, prev_cp_len, true, NULL);
            if (cprc != 0) { rc = cprc; }
            else { saved_prev_cp_disk = true; }
#endif
        }
        if (rc == 0) {
            char prop_hx[65];
            mnai_sha256_hex((const uint8_t *)(content != NULL ? content : ""), n, prop_hx);
            mnai_buf_t stx; mnai_buf_init(&stx);
            mnai_buf_puts(&stx, "mnai.stage.tx.v1 ");
            mnai_buf_puts(&stx, prop_hx);
            mnai_buf_putc(&stx, '\n');
            mnai_buf_puts(&stx, sp_leaf); mnai_buf_putc(&stx, '\t');
            mnai_buf_puts(&stx, meta_leaf); mnai_buf_putc(&stx, '\t');
            if (previous->present) {
                mnai_buf_puts(&stx, ".prev/"); mnai_buf_puts(&stx, sp_leaf);
                mnai_buf_putc(&stx, '\t'); mnai_buf_puts(&stx, previous->sha);
            } else {
                mnai_buf_puts(&stx, "absent\tabsent");
            }
            mnai_buf_putc(&stx, '\n');
            if (prev_cp_present) {
                mnai_buf_puts(&stx, "checkpoint.json\t-\t.prev/checkpoint.json\t");
                mnai_buf_puts(&stx, prev_cp_sha);
                mnai_buf_putc(&stx, '\n');
            }
            if (stx.bad) { rc = -1; }
            else {
#ifdef _WIN32
                int stx_rc = mnai_publish(".mnai-stage/.mnai-stage-tx", (const uint8_t *)stx.d, stx.n, false);
                if (stx_rc == 0) { wrote_stx = true; }
                else { rc = stx_rc; }
#else
                bool stx_vis = false;
                int stx_rc = mnai_stage_dir_same(lock) ? mnai_stage_publish_at(lock, ".mnai-stage-tx", (const uint8_t *)stx.d, stx.n, false, &stx_vis) : MNAI_STALE;
                if (stx_rc == 0) {
                    wrote_stx = true;
                } else {
                    if (stx_vis) { wrote_stx = true; }
                    rc = stx_rc;
                }
#endif
            }
            mnai_buf_free(&stx);
        }
    }
    if (rc == 0 && bind_pre == 1) {
#ifdef _WIN32
        rc = mnai_publish(metadata, (const uint8_t *)binding, strlen(binding), false);
        if (rc == 0) { wrote_meta = true; }
#else
        bool meta_vis = false;
        rc = mnai_stage_dir_same(lock) ? mnai_stage_publish_at(lock, meta_leaf, (const uint8_t *)binding, strlen(binding), false, &meta_vis) : MNAI_STALE;
        if (meta_vis) { wrote_meta = true; }
#endif
    }
#ifdef _WIN32
    if (rc == 0) { rc = mnai_revision_check(sp, true, previous); }
    if (rc == 0) { rc = mnai_revision_check(rel, false, base); }
    if (rc == 0 && mnai_revision_binding(metadata, binding) != 0) { rc = MNAI_STALE; }
#else
    if (rc == 0) { rc = mnai_stage_revision_check_at(lock, sp_leaf, previous); }
    if (rc == 0) { rc = mnai_revision_check(rel, false, base); }
    if (rc == 0 && mnai_stage_binding_check_at(lock, meta_leaf, binding) != 0) { rc = MNAI_STALE; }
#endif
    if (rc == 0) {
#ifdef _WIN32
        rc = mnai_publish(sp, (const uint8_t *)content, n, previous->present);
        if (rc == 0) { published_stage = true; }
#else
        bool sp_vis = false;
        rc = mnai_stage_dir_same(lock) ? mnai_stage_publish_at(lock, sp_leaf, (const uint8_t *)content, n, previous->present, &sp_vis) : MNAI_STALE;
        if (sp_vis) { published_stage = true; }
#endif
        if (rc == 0) {
            /* Re-verify live file and stage dir identity under the SAME lock; roll back on drift. */
            mnai_revision_t live_after = {0};
            int arc = mnai_revision_read(rel, false, &live_after, NULL);
            if (arc != 0 || live_after.present != base->present ||
                (base->present && (live_after.bytes != base->bytes || strcmp(live_after.sha, base->sha) != 0))) {
                rc = MNAI_STALE;
            }
#ifndef _WIN32
            if (rc == 0 && !mnai_stage_dir_same(lock)) { rc = MNAI_STALE; }
#endif
        }
    }
    if (rc == 0 && do_checkpoint) {
        size_t wcnt = 0U, scnt = 0U, osym1 = 0U, osym2 = 0U;
        mnai_buf_t cf, confirm;
#ifdef _WIN32
        int sfd = -1;
#else
        int sfd = lock;
#endif
        int c1 = mnai_snapshot_ex(&cf, &wcnt, &scnt, cp_ws_hx, cp_st_hx, "", NULL, false, &osym1, NULL, sfd, true);
        if (c1 != 0) { rc = MNAI_CKPT_ERR; }
        else {
            int c2 = mnai_snapshot_ex(&confirm, &wcnt, &scnt, cp_ws_hx, cp_st_hx, "", NULL, false, &osym2, NULL, sfd, true);
            if (c2 != 0) { mnai_buf_free(&cf); rc = MNAI_CKPT_ERR; }
            else {
                bool stable = cf.n == confirm.n && osym1 == osym2 && memcmp(cf.d, confirm.d, cf.n) == 0;
                mnai_buf_free(&confirm);
                int wrc = -1;
                if (stable) {
#ifdef _WIN32
                    wrc = mnai_publish(".mnai-stage/checkpoint.json", (const uint8_t *)cf.d, cf.n, true);
                    if (wrc == 0) { published_cp = true; }
#else
                    bool cp_vis = false;
                    wrc = mnai_stage_dir_same(lock) ? mnai_stage_publish_at(lock, "checkpoint.json", (const uint8_t *)cf.d, cf.n, true, &cp_vis) : -1;
                    if (cp_vis) { published_cp = true; }
                    if (wrc == 0 && !mnai_stage_dir_same(lock)) { wrc = -1; }
#endif
                }
                if (wrc != 0) { mnai_buf_free(&cf); rc = (wrc == MNAI_CLEANUP_ERR) ? MNAI_CLEANUP_ERR : MNAI_CKPT_ERR; }
                else {
                    mnai_sha256_hex((const uint8_t *)cf.d, cf.n, cp_hx);
                    mnai_buf_free(&cf);
                    if (cp_wcnt != NULL) { *cp_wcnt = wcnt; }
                    if (cp_scnt != NULL) { *cp_scnt = scnt; }
                    if (cp_osym != NULL) { *cp_osym = osym1; }
                    if (cp_done != NULL) { *cp_done = true; }
                }
            }
        }
    }
    if (rc != 0) {
        bool rb_ok = (rc != MNAI_CLEANUP_ERR);
        if (published_cp) {
#ifdef _WIN32
            if (prev_cp_present && saved_prev_cp_disk) {
                if (!mnai_win_restore_prev("checkpoint.json", ".mnai-stage/checkpoint.json", prev_cp_sha, prev_cp_len)) { rb_ok = false; }
            } else {
                if (!DeleteFileW(L".mnai-stage\\checkpoint.json") && GetLastError() != ERROR_FILE_NOT_FOUND) { rb_ok = false; }
            }
#else
            if (prev_cp_present && saved_prev_cp_disk) {
                if (!mnai_stage_restore_prev_at(lock, prev_dirfd, "checkpoint.json", prev_cp_sha, prev_cp_len)) { rb_ok = false; }
            } else {
                if (unlinkat(lock, "checkpoint.json", 0) != 0 && errno != ENOENT) { rb_ok = false; }
            }
#endif
        } else if (saved_prev_cp_disk) {
#ifdef _WIN32
            if (!mnai_win_unlink_prev("checkpoint.json")) { rb_ok = false; }
#else
            if (!mnai_stage_unlink_prev_at(prev_dirfd, "checkpoint.json")) { rb_ok = false; }
#endif
        }
        if (published_stage) {
#ifdef _WIN32
            if (previous->present && saved_prev_disk) {
                if (!mnai_win_restore_prev(sp_leaf, sp, previous->sha, prev_len)) { rb_ok = false; }
            } else {
                wchar_t wsp[1024];
                if (!mnai_u8_to_w(sp, wsp, 1024U) || (!DeleteFileW(wsp) && GetLastError() != ERROR_FILE_NOT_FOUND)) { rb_ok = false; }
            }
#else
            if (previous->present && saved_prev_disk) {
                if (!mnai_stage_restore_prev_at(lock, prev_dirfd, sp_leaf, previous->sha, prev_len)) { rb_ok = false; }
            } else {
                if (unlinkat(lock, sp_leaf, 0) != 0 && errno != ENOENT) { rb_ok = false; }
            }
#endif
        } else if (saved_prev_disk) {
#ifdef _WIN32
            if (!mnai_win_unlink_prev(sp_leaf)) { rb_ok = false; }
#else
            if (!mnai_stage_unlink_prev_at(prev_dirfd, sp_leaf)) { rb_ok = false; }
#endif
        }
        if (wrote_meta) {
#ifdef _WIN32
            wchar_t wmp[1024]; if (!mnai_u8_to_w(metadata, wmp, 1024U) || (!DeleteFileW(wmp) && GetLastError() != ERROR_FILE_NOT_FOUND)) { rb_ok = false; }
#else
            if (unlinkat(lock, meta_leaf, 0) != 0 && errno != ENOENT) { rb_ok = false; }
#endif
        }
        if (rb_ok && wrote_stx) {
#ifdef _WIN32
            if (!DeleteFileW(L".mnai-stage\\.mnai-stage-tx") && GetLastError() != ERROR_FILE_NOT_FOUND) { rb_ok = false; }
#else
            if (unlinkat(lock, ".mnai-stage-tx", 0) != 0 && errno != ENOENT) { rb_ok = false; }
#endif
        }
#ifndef _WIN32
        if (published_cp || published_stage || wrote_meta || wrote_stx) {
            if (fsync(lock) != 0 && errno != EINVAL) { rb_ok = false; }
        }
#endif
        if (!rb_ok) { rc = MNAI_CLEANUP_ERR; }
    } else {
        bool clean_ok = true;
        if (saved_prev_cp_disk) {
#ifdef _WIN32
            if (!mnai_win_unlink_prev("checkpoint.json")) { clean_ok = false; }
#else
            if (!mnai_stage_unlink_prev_at(prev_dirfd, "checkpoint.json")) { clean_ok = false; }
#endif
        }
        if (saved_prev_disk) {
#ifdef _WIN32
            if (!mnai_win_unlink_prev(sp_leaf)) { clean_ok = false; }
#else
            if (!mnai_stage_unlink_prev_at(prev_dirfd, sp_leaf)) { clean_ok = false; }
#endif
        }
        if (clean_ok && wrote_stx) {
#ifdef _WIN32
            if (!DeleteFileW(L".mnai-stage\\.mnai-stage-tx")) { clean_ok = false; }
#else
            if (unlinkat(lock, ".mnai-stage-tx", 0) != 0 || (fsync(lock) != 0 && errno != EINVAL)) { clean_ok = false; }
#endif
        }
        if (!clean_ok) { rc = MNAI_CLEANUP_ERR; }
    }
    free(prev_cp);
    free(prev_raw);
#ifdef _WIN32
    (void)CloseHandle(lock);
    (void)CloseHandle(dirh);
#else
    if (prev_dirfd >= 0) { (void)close(prev_dirfd); }
    (void)close(lock);
#endif
    return rc;
}

typedef struct { const char *p; size_t n; uint64_t hash; } mnai_slice_t;
static mnai_slice_t *mnai_split_lines_ex(const char *s, size_t n, bool keep_eol, size_t *out_cnt) {
    size_t cap = 16U, cnt = 0U;
    mnai_slice_t *v = (mnai_slice_t *)malloc(cap * sizeof(mnai_slice_t));
    if (v == NULL) { *out_cnt = 0U; return NULL; }
    for (size_t pos = 0U; pos < n;) {
        size_t e = pos;
        while (e < n && s[e] != '\n') { ++e; }
        size_t le;
        if (keep_eol) {
            le = (e < n && s[e] == '\n') ? (e + 1U) : e;
        } else {
            le = (e > pos && s[e - 1U] == '\r') ? (e - 1U) : e;
        }
        if (cnt == cap) {
            cap *= 2U; mnai_slice_t *nv = (mnai_slice_t *)realloc(v, cap * sizeof(mnai_slice_t));
            if (nv == NULL) { free(v); *out_cnt = 0U; return NULL; }
            v = nv;
        }
        v[cnt].p = s + pos; v[cnt].n = le - pos; v[cnt].hash = mnai_fnv1a(s + pos, le - pos); ++cnt;
        pos = (e < n) ? (e + 1U) : e;
    }
    *out_cnt = cnt; return v;
}
static bool mnai_slice_eq(mnai_slice_t a, mnai_slice_t b) {
    return a.hash == b.hash && a.n == b.n && (a.n == 0U || memcmp(a.p, b.p, a.n) == 0);
}
static int mnai_next_eol(const uint8_t *s, size_t n, size_t *pos) {
    if (*pos == n) { return 0; }
    size_t start = *pos;
    while (*pos < n && s[*pos] != '\n') { ++*pos; }
    bool cr = *pos > start && s[*pos - 1U] == '\r';
    if (*pos == n) { return cr ? 3 : 4; }
    ++*pos;
    return cr ? 2 : 1;
}
static bool mnai_eol_changed(const uint8_t *a, size_t an, const uint8_t *b, size_t bn) {
    size_t ai = 0U, bi = 0U;
    while (ai < an || bi < bn) {
        if (mnai_next_eol(a, an, &ai) != mnai_next_eol(b, bn, &bi)) { return true; }
    }
    return false;
}

typedef struct { size_t b_start; size_t b_cnt; size_t t_start; size_t t_cnt; } mnai_span_t;
typedef struct { mnai_span_t *v; size_t n; size_t cap; bool bad; } mnai_spanv_t;
static void mnai_spanv_push(mnai_spanv_t *sv, size_t bs, size_t bc, size_t ts, size_t tc) {
    if (sv->bad || (bc == 0U && tc == 0U)) { return; }
    if (sv->n > 0U) {
        mnai_span_t *last = &sv->v[sv->n - 1U];
        if (last->b_start + last->b_cnt == bs && last->t_start + last->t_cnt == ts) {
            last->b_cnt += bc; last->t_cnt += tc; return;
        }
    }
    if (sv->n == sv->cap) {
        size_t nc = (sv->cap == 0U) ? 16U : sv->cap * 2U;
        mnai_span_t *nv = (mnai_span_t *)realloc(sv->v, nc * sizeof(mnai_span_t));
        if (nv == NULL) { sv->bad = true; return; }
        sv->v = nv; sv->cap = nc;
    }
    sv->v[sv->n].b_start = bs; sv->v[sv->n].b_cnt = bc;
    sv->v[sv->n].t_start = ts; sv->v[sv->n].t_cnt = tc;
    ++sv->n;
}

/* Myers O((m+n)D) exact shortest-edit-script up to max_d = 512 */
static bool mnai_myers_diff(size_t boff, size_t toff, const mnai_slice_t *b, size_t m, const mnai_slice_t *t, size_t n, size_t max_d, mnai_spanv_t *out) {
    size_t lim = m + n;
    if (lim > max_d) { lim = max_d; }
    size_t v_len = 2U * lim + 1U;
    ptrdiff_t off = (ptrdiff_t)lim;
    ptrdiff_t *v = (ptrdiff_t *)calloc(v_len, sizeof(ptrdiff_t));
    if (v == NULL) { return false; }
    ptrdiff_t **trace = (ptrdiff_t **)calloc(lim + 1U, sizeof(ptrdiff_t *));
    if (trace == NULL) { free(v); return false; }
    size_t found_d = lim + 1U;
    for (size_t d = 0U; d <= lim; ++d) {
        ptrdiff_t di = (ptrdiff_t)d;
        for (ptrdiff_t k = -di; k <= di; k += 2) {
            ptrdiff_t x;
            if (k == -di || (k != di && v[k - 1 + off] < v[k + 1 + off])) {
                x = v[k + 1 + off];
            } else {
                x = v[k - 1 + off] + 1;
            }
            ptrdiff_t y = x - k;
            while (x >= 0 && y >= 0 && (size_t)x < m && (size_t)y < n && mnai_slice_eq(b[(size_t)x], t[(size_t)y])) {
                ++x; ++y;
            }
            v[k + off] = x;
            if ((size_t)x >= m && (size_t)y >= n) {
                found_d = d;
                break;
            }
        }
        if (found_d <= lim) { break; }
        size_t snap_len = 2U * d + 1U;
        trace[d] = (ptrdiff_t *)malloc(snap_len * sizeof(ptrdiff_t));
        if (trace[d] == NULL) {
            for (size_t j = 0U; j < d; ++j) { free(trace[j]); }
            free(trace); free(v); return false;
        }
        memcpy(trace[d], v + (off - di), snap_len * sizeof(ptrdiff_t));
    }
    free(v);
    if (found_d > lim) {
        for (size_t j = 0U; j <= lim; ++j) { free(trace[j]); }
        free(trace); return false;
    }
    typedef struct { size_t px; size_t py; bool is_del; } mop_t;
    mop_t *ops = (found_d > 0U) ? (mop_t *)malloc(found_d * sizeof(mop_t)) : NULL;
    if (found_d > 0U && ops == NULL) {
        for (size_t j = 0U; j <= lim; ++j) { free(trace[j]); }
        free(trace); return false;
    }
    size_t x = m, y = n;
    for (size_t d = found_d; d > 0U; --d) {
        const ptrdiff_t *prev = trace[d - 1U];
        ptrdiff_t di = (ptrdiff_t)d;
        ptrdiff_t pdi = (ptrdiff_t)(d - 1U);
        ptrdiff_t k = (ptrdiff_t)x - (ptrdiff_t)y;
        bool was_ins;
        if (k == -di) { was_ins = true; }
        else if (k == di) { was_ins = false; }
        else { was_ins = prev[k - 1 + pdi] < prev[k + 1 + pdi]; }
        ptrdiff_t pk = was_ins ? (k + 1) : (k - 1);
        size_t px = (size_t)prev[pk + pdi];
        size_t py = (size_t)((ptrdiff_t)px - pk);
        ops[d - 1U].px = px; ops[d - 1U].py = py; ops[d - 1U].is_del = !was_ins;
        x = px; y = py;
    }
    for (size_t j = 0U; j <= lim; ++j) { free(trace[j]); }
    free(trace);
    for (size_t oi = 0U; oi < found_d; ++oi) {
        if (ops[oi].is_del) { mnai_spanv_push(out, boff + ops[oi].px, 1U, toff + ops[oi].py, 0U); }
        else { mnai_spanv_push(out, boff + ops[oi].px, 0U, toff + ops[oi].py, 1U); }
    }
    free(ops);
    return !out->bad;
}

static void mnai_diff_interval(size_t boff, size_t toff, const mnai_slice_t *b, size_t m, const mnai_slice_t *t, size_t n, mnai_spanv_t *out) {
    size_t pre = 0U;
    while (pre < m && pre < n && mnai_slice_eq(b[pre], t[pre])) { ++pre; }
    size_t be = m, te = n;
    while (be > pre && te > pre && mnai_slice_eq(b[be - 1U], t[te - 1U])) { --be; --te; }
    boff += pre; toff += pre;
    b += pre; m = be - pre;
    t += pre; n = te - pre;
    if (m == 0U && n == 0U) { return; }
    if (m == 0U || n == 0U) { mnai_spanv_push(out, boff, m, toff, n); return; }
    if (mnai_myers_diff(boff, toff, b, m, t, n, 512U, out)) { return; }
    size_t cells = (m + 1U) * (n + 1U);
    if (m > 512U || n > 512U || cells > 262144U) {
        mnai_spanv_push(out, boff, m, toff, n);
        return;
    }
    size_t stride = n + 1U;
    uint32_t *dp = (uint32_t *)calloc(cells, sizeof(uint32_t));
    if (dp == NULL) { mnai_spanv_push(out, boff, m, toff, n); return; }
    for (size_t i = m; i > 0U; --i) {
        for (size_t j = n; j > 0U; --j) {
            if (mnai_slice_eq(b[i - 1U], t[j - 1U])) { dp[(i - 1U) * stride + (j - 1U)] = dp[i * stride + j] + 1U; }
            else {
                uint32_t u = dp[i * stride + (j - 1U)], w = dp[(i - 1U) * stride + j];
                dp[(i - 1U) * stride + (j - 1U)] = (u >= w) ? u : w;
            }
        }
    }
    size_t i = 0U, j = 0U;
    while (i < m || j < n) {
        if (i < m && j < n && mnai_slice_eq(b[i], t[j])) { ++i; ++j; continue; }
        size_t bs = i, ts = j;
        while ((i < m || j < n) && !(i < m && j < n && mnai_slice_eq(b[i], t[j]))) {
            if (i < m && (j == n || dp[(i + 1U) * stride + j] >= dp[i * stride + (j + 1U)])) { ++i; }
            else { ++j; }
        }
        mnai_spanv_push(out, boff + bs, i - bs, toff + ts, j - ts);
    }
    free(dp);
}

/* Patience unique-line anchors for O(N log N) multi-hunk splitting on large files */
typedef struct { size_t b_idx; size_t t_idx; } mnai_anchor_t;
static size_t mnai_patience_anchors(const mnai_slice_t *b, size_t m, const mnai_slice_t *t, size_t n, mnai_anchor_t **out_anc) {
    *out_anc = NULL;
    if (m == 0U || n == 0U) { return 0U; }
    size_t cap = 64U;
    size_t need = (m + n) * 2U + 16U;
    while (cap < need) { cap *= 2U; }
    typedef struct { size_t b_pos; size_t b_cnt; size_t t_pos; size_t t_cnt; const mnai_slice_t *rep; } hslot_t;
    hslot_t *ht = (hslot_t *)calloc(cap, sizeof(hslot_t));
    if (ht == NULL) { return 0U; }
    size_t mask = cap - 1U;
    for (size_t i = 0U; i < m; ++i) {
        size_t p = (size_t)(b[i].hash & (uint64_t)mask);
        while (ht[p].rep != NULL && !mnai_slice_eq(*ht[p].rep, b[i])) { p = (p + 1U) & mask; }
        if (ht[p].rep == NULL) { ht[p].rep = &b[i]; ht[p].b_pos = i; ht[p].b_cnt = 1U; }
        else { ++ht[p].b_cnt; }
    }
    for (size_t j = 0U; j < n; ++j) {
        size_t p = (size_t)(t[j].hash & (uint64_t)mask);
        while (ht[p].rep != NULL && !mnai_slice_eq(*ht[p].rep, t[j])) { p = (p + 1U) & mask; }
        if (ht[p].rep != NULL && ht[p].b_cnt == 1U) {
            if (ht[p].t_cnt == 0U) { ht[p].t_pos = j; ht[p].t_cnt = 1U; }
            else { ++ht[p].t_cnt; }
        }
    }
    mnai_anchor_t *cand = (mnai_anchor_t *)malloc(m * sizeof(mnai_anchor_t));
    size_t cn = 0U;
    if (cand != NULL) {
        for (size_t i = 0U; i < m; ++i) {
            size_t p = (size_t)(b[i].hash & (uint64_t)mask);
            while (ht[p].rep != NULL && !mnai_slice_eq(*ht[p].rep, b[i])) { p = (p + 1U) & mask; }
            if (ht[p].rep != NULL && ht[p].b_cnt == 1U && ht[p].t_cnt == 1U) {
                cand[cn].b_idx = ht[p].b_pos; cand[cn].t_idx = ht[p].t_pos; ++cn;
            }
        }
    }
    free(ht);
    if (cn == 0U) { free(cand); return 0U; }
    /* LIS on cand[0..cn-1].t_idx */
    size_t *tails = (size_t *)malloc(cn * sizeof(size_t));
    size_t *prev = (size_t *)malloc(cn * sizeof(size_t));
    if (tails == NULL || prev == NULL) { free(cand); free(tails); free(prev); return 0U; }
    size_t tlen = 0U;
    for (size_t i = 0U; i < cn; ++i) {
        size_t lo = 0U, hi = tlen;
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2U;
            if (cand[tails[mid]].t_idx < cand[i].t_idx) { lo = mid + 1U; } else { hi = mid; }
        }
        prev[i] = (lo > 0U) ? tails[lo - 1U] : SIZE_MAX;
        tails[lo] = i;
        if (lo == tlen) { ++tlen; }
    }
    mnai_anchor_t *res = (mnai_anchor_t *)malloc(tlen * sizeof(mnai_anchor_t));
    if (res != NULL) {
        size_t cur = tails[tlen - 1U];
        for (size_t k = tlen; k > 0U; --k) {
            res[k - 1U] = cand[cur];
            cur = prev[cur];
        }
    } else { tlen = 0U; }
    free(cand); free(tails); free(prev);
    *out_anc = res;
    return tlen;
}
static void mnai_compute_spans(const mnai_slice_t *b, size_t m, const mnai_slice_t *t, size_t n, mnai_spanv_t *out) {
    size_t pre = 0U;
    while (pre < m && pre < n && mnai_slice_eq(b[pre], t[pre])) { ++pre; }
    size_t be = m, te = n;
    while (be > pre && te > pre && mnai_slice_eq(b[be - 1U], t[te - 1U])) { --be; --te; }
    const mnai_slice_t *bm = b + pre, *tm = t + pre;
    size_t mn = be - pre, nn = te - pre;
    if (mn == 0U && nn == 0U) { return; }
    if (mn == 0U || nn == 0U) { mnai_spanv_push(out, pre, mn, pre, nn); return; }
    mnai_anchor_t *anc = NULL;
    size_t an = mnai_patience_anchors(bm, mn, tm, nn, &anc);
    if (an == 0U) {
        mnai_diff_interval(pre, pre, bm, mn, tm, nn, out);
        return;
    }
    size_t pb = 0U, pt = 0U;
    for (size_t k = 0U; k < an; ++k) {
        if (anc[k].b_idx > pb || anc[k].t_idx > pt) {
            mnai_diff_interval(pre + pb, pre + pt, bm + pb, anc[k].b_idx - pb, tm + pt, anc[k].t_idx - pt, out);
        }
        pb = anc[k].b_idx + 1U;
        pt = anc[k].t_idx + 1U;
    }
    if (pb < mn || pt < nn) {
        mnai_diff_interval(pre + pb, pre + pt, bm + pb, mn - pb, tm + pt, nn - pt, out);
    }
    free(anc);
}
static bool mnai_replay_verify_spans(const mnai_slice_t *bl, size_t nb, const mnai_slice_t *tl, size_t nt, const mnai_spanv_t *sv, const uint8_t *expected, size_t exp_n, const char *exp_sha) {
    (void)nt;
    mnai_buf_t out; mnai_buf_init(&out);
    size_t cur = 0U;
    for (size_t i = 0U; i < sv->n; ++i) {
        const mnai_span_t *sp = &sv->v[i];
        if (sp->b_start < cur || sp->b_start + sp->b_cnt > nb || sp->t_start + sp->t_cnt > nt) { mnai_buf_free(&out); return false; }
        for (size_t k = cur; k < sp->b_start; ++k) { mnai_buf_put(&out, bl[k].p, bl[k].n); }
        for (size_t k = 0U; k < sp->t_cnt; ++k) { mnai_buf_put(&out, tl[sp->t_start + k].p, tl[sp->t_start + k].n); }
        cur = sp->b_start + sp->b_cnt;
    }
    for (size_t k = cur; k < nb; ++k) { mnai_buf_put(&out, bl[k].p, bl[k].n); }
    if (out.bad || out.n != exp_n || (exp_n > 0U && memcmp(out.d, expected, exp_n) != 0)) { mnai_buf_free(&out); return false; }
    char got_sha[65]; mnai_sha256_hex((const uint8_t *)(out.d != NULL ? out.d : ""), out.n, got_sha);
    mnai_buf_free(&out);
    return strcmp(got_sha, exp_sha) == 0;
}
/* Emit unified diff splitting hunks whenever separated by > 6 unchanged lines. */
static size_t mnai_emit_unified_hunks(const char *rel, const mnai_slice_t *al, size_t nl, const mnai_slice_t *as, size_t ns, const mnai_spanv_t *sv, mnai_buf_t *df) {
    if (sv->n == 0U) { return 0U; }
    mnai_buf_puts(df, "--- a/"); mnai_buf_puts(df, rel);
    mnai_buf_puts(df, "\n+++ b/"); mnai_buf_puts(df, rel);
    mnai_buf_putc(df, '\n');
    size_t hunk_cnt = 0U;
    size_t idx = 0U;
    while (idx < sv->n) {
        size_t g_end = idx;
        while (g_end + 1U < sv->n) {
            size_t gap = sv->v[g_end + 1U].b_start - (sv->v[g_end].b_start + sv->v[g_end].b_cnt);
            if (gap > 6U) { break; }
            ++g_end;
        }
        size_t b0 = (sv->v[idx].b_start > 3U) ? (sv->v[idx].b_start - 3U) : 0U;
        size_t t0 = (sv->v[idx].t_start > 3U) ? (sv->v[idx].t_start - 3U) : 0U;
        size_t b1 = sv->v[g_end].b_start + sv->v[g_end].b_cnt + 3U;
        if (b1 > nl) { b1 = nl; }
        size_t t1 = sv->v[g_end].t_start + sv->v[g_end].t_cnt + 3U;
        if (t1 > ns) { t1 = ns; }
        mnai_buf_puts(df, "@@ -"); mnai_buf_u64(df, (uint64_t)(b0 + 1U));
        mnai_buf_putc(df, ','); mnai_buf_u64(df, (uint64_t)(b1 - b0));
        mnai_buf_puts(df, " +"); mnai_buf_u64(df, (uint64_t)(t0 + 1U));
        mnai_buf_putc(df, ','); mnai_buf_u64(df, (uint64_t)(t1 - t0));
        mnai_buf_puts(df, " @@\n");
        size_t cur_b = b0;
        for (size_t s = idx; s <= g_end; ++s) {
            const mnai_span_t *sp = &sv->v[s];
            while (cur_b < sp->b_start) {
                mnai_buf_putc(df, ' '); mnai_buf_put(df, al[cur_b].p, al[cur_b].n); mnai_buf_putc(df, '\n');
                ++cur_b;
            }
            for (size_t k = 0U; k < sp->b_cnt; ++k) {
                mnai_buf_putc(df, '-'); mnai_buf_put(df, al[sp->b_start + k].p, al[sp->b_start + k].n); mnai_buf_putc(df, '\n');
            }
            for (size_t k = 0U; k < sp->t_cnt; ++k) {
                mnai_buf_putc(df, '+'); mnai_buf_put(df, as[sp->t_start + k].p, as[sp->t_start + k].n); mnai_buf_putc(df, '\n');
            }
            cur_b = sp->b_start + sp->b_cnt;
        }
        while (cur_b < b1) {
            mnai_buf_putc(df, ' '); mnai_buf_put(df, al[cur_b].p, al[cur_b].n); mnai_buf_putc(df, '\n');
            ++cur_b;
        }
        ++hunk_cnt;
        idx = g_end + 1U;
    }
    return hunk_cnt;
}

#define MNAI_MIN_MAX_BYTES 256U

static int mnai_op_compact_edit_review_inner(const char *path, const char *base, size_t blen, const char *target, size_t tlen, size_t max_bytes, mnai_buf_t *jb) {
    if (mnai_is_path_denied(path) || mnai_is_internal_rel(path) || mnai_has_secret_prefix(path, strlen(path))) { mnai_qabstain(jb, "unsafe or denied relative path"); return 0; }
    if (max_bytes == 0U) { mnai_qabstain(jb, "max_bytes must be >= 256"); return 0; }
    if (memchr(base, 0, blen) != NULL || memchr(target, 0, tlen) != NULL ||
        !mnai_utf8_ok((const uint8_t *)base, blen) || !mnai_utf8_ok((const uint8_t *)target, tlen)) {
        mnai_qabstain(jb, "binary, NUL, or invalid UTF-8 content is not supported"); return 0;
    }
    if (blen > MNAI_MAX_REVIEW_BYTES || tlen > MNAI_MAX_REVIEW_BYTES) {
        mnai_buf_puts(jb, "{\"status\":\"abstain\",\"reason\":\"target exceeds maximum review size\",\"baseBytes\":");
        mnai_buf_u64(jb, (uint64_t)blen); mnai_buf_puts(jb, ",\"targetBytes\":"); mnai_buf_u64(jb, (uint64_t)tlen);
        mnai_buf_puts(jb, ",\"maxReviewTargetBytes\":"); mnai_buf_u64(jb, (uint64_t)MNAI_MAX_REVIEW_BYTES);
        mnai_buf_puts(jb, ",\"doNotRetryShell\":true}"); return 0;
    }
    if (mnai_has_secret_prefix(base, blen) || mnai_has_secret_prefix(target, tlen)) {
        mnai_qabstain(jb, "secret token detected in compact review payload"); return 0;
    }
    char bsha[65], tsha[65];
    mnai_sha256_hex((const uint8_t *)base, blen, bsha);
    mnai_sha256_hex((const uint8_t *)target, tlen, tsha);
    size_t nb = 0U, nt = 0U;
    mnai_slice_t *bl = mnai_split_lines_ex(base, blen, true, &nb);
    mnai_slice_t *tl = mnai_split_lines_ex(target, tlen, true, &nt);
    if (bl == NULL || tl == NULL) { free(bl); free(tl); return -1; }
    mnai_spanv_t sv = {0};
    mnai_compute_spans(bl, nb, tl, nt, &sv);
    if (sv.bad || !mnai_replay_verify_spans(bl, nb, tl, nt, &sv, (const uint8_t *)target, tlen, tsha)) {
        free(sv.v); free(bl); free(tl); mnai_qabstain(jb, "compact edit replay verification failed"); return 0;
    }
    mnai_buf_t wire; mnai_buf_init(&wire);
    mnai_buf_puts(&wire, "{\"status\":\"verified\",\"path\":\""); mnai_buf_json_esc(&wire, path, strlen(path));
    mnai_buf_puts(&wire, "\",\"base_sha256\":\""); mnai_buf_puts(&wire, bsha);
    mnai_buf_puts(&wire, "\",\"staged_sha256\":\""); mnai_buf_puts(&wire, tsha);
    mnai_buf_puts(&wire, "\",\"hunk_count\":"); mnai_buf_u64(&wire, (uint64_t)sv.n);
    mnai_buf_puts(&wire, ",\"edits\":[");
    for (size_t i = 0U; i < sv.n; ++i) {
        if (i > 0U) { mnai_buf_putc(&wire, ','); }
        mnai_buf_puts(&wire, "{\"line\":"); mnai_buf_u64(&wire, (uint64_t)(sv.v[i].b_start + 1U));
        mnai_buf_puts(&wire, ",\"remove\":[");
        for (size_t k = 0U; k < sv.v[i].b_cnt; ++k) {
            if (k > 0U) { mnai_buf_putc(&wire, ','); }
            mnai_buf_putc(&wire, '"'); mnai_buf_json_esc(&wire, bl[sv.v[i].b_start + k].p, bl[sv.v[i].b_start + k].n); mnai_buf_putc(&wire, '"');
        }
        mnai_buf_puts(&wire, "],\"insert\":[");
        for (size_t k = 0U; k < sv.v[i].t_cnt; ++k) {
            if (k > 0U) { mnai_buf_putc(&wire, ','); }
            mnai_buf_putc(&wire, '"'); mnai_buf_json_esc(&wire, tl[sv.v[i].t_start + k].p, tl[sv.v[i].t_start + k].n); mnai_buf_putc(&wire, '"');
        }
        mnai_buf_puts(&wire, "]}");
    }
    mnai_buf_puts(&wire, "]}");
    free(sv.v); free(bl); free(tl);
    if (wire.bad) { mnai_buf_free(&wire); return -1; }
    if (wire.n > max_bytes) {
        size_t ab_cap = (max_bytes < MNAI_MIN_MAX_BYTES) ? max_bytes : MNAI_MIN_MAX_BYTES;
        mnai_buf_t ab; mnai_buf_init(&ab);
        mnai_buf_puts(&ab, "{\"status\":\"abstain\",\"reason\":\"compact edit review exceeds max_bytes budget\",\"path\":\"");
        mnai_buf_json_esc(&ab, path, strlen(path));
        mnai_buf_puts(&ab, "\",\"truncated\":true,\"outputBytes\":"); mnai_buf_u64(&ab, (uint64_t)wire.n);
        mnai_buf_puts(&ab, ",\"maxBytes\":"); mnai_buf_u64(&ab, (uint64_t)max_bytes);
        mnai_buf_puts(&ab, ",\"doNotRetryShell\":true}");
        if (ab.bad) { mnai_buf_free(&ab); mnai_buf_free(&wire); return -1; }
        if (ab.n <= ab_cap) {
            mnai_buf_put(jb, ab.d, ab.n);
        } else {
            mnai_buf_puts(jb, "{\"status\":\"abstain\",\"reason\":\"compact edit review exceeds max_bytes budget\",\"truncated\":true,\"doNotRetryShell\":true}");
        }
        mnai_buf_free(&ab);
    } else {
        mnai_buf_put(jb, wire.d, wire.n);
    }
    mnai_buf_free(&wire);
    return jb->bad ? -1 : 0;
}

static int mnai_op_compact_edit_review(const char *path, const char *base, size_t blen, const char *target, size_t tlen, size_t max_bytes, mnai_buf_t *jb) {
    if (max_bytes < MNAI_MIN_MAX_BYTES) { return -2; }
    return mnai_op_compact_edit_review_inner(path, base, blen, target, tlen, max_bytes, jb);
}

#ifndef _WIN32
static int mnai_stage_proposal_read_at(int dirfd, const char *sp_leaf, mnai_revision_t *rev, uint8_t **out_data) {
    memset(rev, 0, sizeof(*rev));
    if (out_data != NULL) { *out_data = NULL; }
    struct stat st;
    if (fstatat(dirfd, sp_leaf, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        return (errno == ENOENT) ? 0 : MNAI_BAD_PROPOSAL;
    }
    if (!S_ISREG(st.st_mode)) { return MNAI_BAD_PROPOSAL; }
    mnai_slist_t leaves = {0};
    if (!mnai_stage_list_fd(dirfd, &leaves)) { mnai_slist_free(&leaves); return MNAI_BAD_PROPOSAL; }
    bool exact = false;
    for (size_t i = 0U; i < leaves.n; ++i) {
        if (strcmp(leaves.v[i], sp_leaf) == 0) { exact = true; break; }
    }
    mnai_slist_free(&leaves);
    if (!exact) { return MNAI_BAD_PROPOSAL; }
    uint8_t *buf = mnai_stage_read_at(dirfd, sp_leaf, MNAI_MAX_REVIEW_BYTES, &rev->bytes);
    if (buf == NULL || !mnai_utf8_ok(buf, rev->bytes) || memchr(buf, 0, rev->bytes) != NULL ||
        mnai_has_secret_prefix((const char *)buf, rev->bytes)) {
        free(buf); return MNAI_BAD_PROPOSAL;
    }
    mnai_sha256_hex(buf, rev->bytes, rev->sha);
    rev->present = true;
    if (out_data != NULL) { *out_data = buf; } else { free(buf); }
    return 0;
}
#endif

static int mnai_op_diff_locked(const char *rel, size_t max_bytes, bool compact_review, int stage_dirfd, bool stage_absent, mnai_buf_t *jb) {
    char sp[512], metadata[160], binding[160];
    int rc = mnai_edit_path(rel, sp);
    if (rc != 0) { return rc; }
    if (stage_absent) {
        mnai_buf_t uout; mnai_buf_init(&uout);
        mnai_buf_puts(&uout, "{\"status\":\"ALLOW\",\"path\":\""); mnai_buf_json_esc(&uout, rel, strlen(rel));
        mnai_buf_puts(&uout, "\",\"has_staged\":false,\"changed\":false,\"hunk_count\":0,\"diff\":\"\"}");
        if (uout.bad) { mnai_buf_free(&uout); return -1; }
        if (max_bytes > 0U && uout.n > max_bytes) {
            mnai_buf_puts(jb, "{\"status\":\"abstain\",\"reason\":\"diff exceeds max_bytes budget\",\"truncated\":true,\"doNotRetryShell\":true}");
        } else {
            mnai_buf_put(jb, uout.d, uout.n);
        }
        mnai_buf_free(&uout);
        return jb->bad ? -1 : 0;
    }
    mnai_revision_t base = {0}, proposal = {0};
    uint8_t *stg = NULL, *live_raw = NULL;
#ifdef _WIN32
    (void)stage_dirfd;
    if (mnai_pal_is_dir(".mnai-stage") && mnai_win_stage_has_active_tx()) { return MNAI_STALE; }
    rc = mnai_revision_read(sp, true, &proposal, &stg);
#else
    if (stage_dirfd >= 0) {
        if (mnai_stage_has_active_tx_at(stage_dirfd)) { return MNAI_STALE; }
        rc = mnai_stage_proposal_read_at(stage_dirfd, sp + 12U, &proposal, &stg);
    } else {
        rc = mnai_revision_read(sp, true, &proposal, &stg);
    }
#endif
    if (rc != 0) { return rc; }
    if (!proposal.present) {
        mnai_buf_t uout; mnai_buf_init(&uout);
        mnai_buf_puts(&uout, "{\"status\":\"ALLOW\",\"path\":\""); mnai_buf_json_esc(&uout, rel, strlen(rel));
        mnai_buf_puts(&uout, "\",\"has_staged\":false,\"changed\":false,\"hunk_count\":0,\"diff\":\"\"}");
        if (uout.bad) { mnai_buf_free(&uout); return -1; }
        if (max_bytes > 0U && uout.n > max_bytes) {
            mnai_buf_puts(jb, "{\"status\":\"abstain\",\"reason\":\"diff exceeds max_bytes budget\",\"truncated\":true,\"doNotRetryShell\":true}");
        } else {
            mnai_buf_put(jb, uout.d, uout.n);
        }
        mnai_buf_free(&uout);
        return jb->bad ? -1 : 0;
    }
    rc = mnai_revision_read(rel, false, &base, &live_raw);
    if (rc != 0) { free(stg); return rc; }
#ifdef _WIN32
    if (base.present && !mnai_unique_target(rel)) { free(stg); free(live_raw); return MNAI_STALE; }
#else
    if (base.present && !(stage_dirfd >= 0 ? mnai_unique_target_at(stage_dirfd, rel) : mnai_unique_target(rel))) {
        free(stg); free(live_raw); return MNAI_STALE;
    }
#endif
    mnai_revision_path(rel, proposal.sha, metadata);
    mnai_revision_text(&base, proposal.sha, binding);
#ifdef _WIN32
    rc = mnai_revision_binding(metadata, binding);
#else
    rc = (stage_dirfd >= 0) ? mnai_stage_binding_check_at(stage_dirfd, metadata + 12U, binding) : mnai_revision_binding(metadata, binding);
#endif
    if (rc != 0) { free(stg); free(live_raw); return rc == 1 ? MNAI_BAD_PROPOSAL : rc; }
    size_t sn = proposal.bytes, ln = base.bytes;
    if (compact_review) {
        size_t mb = (max_bytes > 0U) ? max_bytes : MNAI_MAX_READ_BYTES;
        int crc = mnai_op_compact_edit_review_inner(rel, base.present ? (const char *)live_raw : "", ln, (const char *)stg, sn, mb, jb);
        free(stg); free(live_raw);
        if (crc != 0) { return crc; }
#ifdef _WIN32
        rc = mnai_revision_check(sp, true, &proposal);
        if (rc == 0) { rc = mnai_revision_check(rel, false, &base); }
        if (rc == 0 && mnai_revision_binding(metadata, binding) != 0) { rc = MNAI_STALE; }
#else
        rc = (stage_dirfd >= 0) ? mnai_stage_revision_check_at(stage_dirfd, sp + 12U, &proposal) : mnai_revision_check(sp, true, &proposal);
        if (rc == 0) { rc = mnai_revision_check(rel, false, &base); }
        if (rc == 0 && ((stage_dirfd >= 0) ? mnai_stage_binding_check_at(stage_dirfd, metadata + 12U, binding) : mnai_revision_binding(metadata, binding)) != 0) { rc = MNAI_STALE; }
#endif
        return rc;
    }
    bool same = base.present && ln == sn && (sn == 0U || memcmp(live_raw, stg, sn) == 0);
    bool eol_changed = base.present && mnai_eol_changed(live_raw, ln, stg, sn);
    mnai_buf_t live_red; mnai_buf_init(&live_red); bool lwas = false; size_t lcnt_tmp = 0U;
    mnai_sec_info_t sinfo; memset(&sinfo, 0, sizeof(sinfo));
    if (base.present) { mnai_redact_bytes_ex((const char *)live_raw, ln, &lwas, &lcnt_tmp, &sinfo, &live_red); }
    if (live_red.bad) { free(stg); free(live_raw); mnai_buf_free(&live_red); return -1; }
    const char *lp = (live_red.d != NULL) ? live_red.d : "";
    size_t lsz = live_red.n;
    bool hidden = lwas && !same && lsz == sn && (sn == 0U || memcmp(lp, stg, sn) == 0);
    mnai_buf_t df; mnai_buf_init(&df);
    size_t hunk_cnt = 0U;
    bool verified_replay = same;
    if (!same) {
        size_t nl = 0U, ns = 0U;
        mnai_slice_t *al = mnai_split_lines_ex(lp, lsz, false, &nl);
        mnai_slice_t *as = mnai_split_lines_ex((const char *)stg, sn, false, &ns);
        if (al == NULL || as == NULL) { free(al); free(as); free(stg); free(live_raw); mnai_buf_free(&live_red); mnai_buf_free(&df); return -1; }
        mnai_spanv_t sv = {0};
        mnai_compute_spans(al, nl, as, ns, &sv);
        if (sv.bad) { free(sv.v); free(al); free(as); free(stg); free(live_raw); mnai_buf_free(&live_red); mnai_buf_free(&df); return -1; }
        if (sv.n == 0U && eol_changed) {
            /* EOL-only change: emit whole span or minimal header so diff isn't blank. */
            mnai_spanv_push(&sv, 0U, nl, 0U, ns);
            if (sv.bad) { free(sv.v); free(al); free(as); free(stg); free(live_raw); mnai_buf_free(&live_red); mnai_buf_free(&df); return -1; }
        }
        hunk_cnt = mnai_emit_unified_hunks(rel, al, nl, as, ns, &sv, &df);
        free(sv.v); free(al); free(as);
        if (!lwas) {
            size_t rnb = 0U, rnt = 0U;
            const char *rbp = base.present ? (const char *)live_raw : "";
            size_t rblen = base.present ? ln : 0U;
            mnai_slice_t *rbl = mnai_split_lines_ex(rbp, rblen, true, &rnb);
            mnai_slice_t *rtl = mnai_split_lines_ex((const char *)stg, sn, true, &rnt);
            if (rbl == NULL || rtl == NULL) {
                free(rbl); free(rtl); free(stg); free(live_raw); mnai_buf_free(&live_red); mnai_buf_free(&df);
                return -1;
            }
            mnai_spanv_t rsv = {0};
            mnai_compute_spans(rbl, rnb, rtl, rnt, &rsv);
            if (rsv.bad) {
                free(rsv.v); free(rbl); free(rtl); free(stg); free(live_raw); mnai_buf_free(&live_red); mnai_buf_free(&df);
                return -1;
            }
            verified_replay = mnai_replay_verify_spans(rbl, rnb, rtl, rnt, &rsv, stg, sn, proposal.sha);
            free(rsv.v);
            free(rbl); free(rtl);
        }
    }
    free(stg); free(live_raw); mnai_buf_free(&live_red);
    if (df.bad) { mnai_buf_free(&df); return -1; }
    mnai_buf_t out; mnai_buf_init(&out);
    mnai_buf_puts(&out, "{\"status\":\"ALLOW\",\"path\":\""); mnai_buf_json_esc(&out, rel, strlen(rel));
    mnai_buf_puts(&out, same ? "\",\"has_staged\":true,\"changed\":false" : "\",\"has_staged\":true,\"changed\":true");
    mnai_buf_puts(&out, !base.present ? ",\"change\":\"create\"" : same ? ",\"change\":\"none\"" : ",\"change\":\"modify\"");
    mnai_revision_fields(&out, &base, proposal.sha);
    mnai_buf_puts(&out, lwas ? ",\"redacted\":true" : ",\"redacted\":false");
    if (lwas) { mnai_append_sec_meta(&out, &sinfo); }
    mnai_buf_puts(&out, hidden ? ",\"masked_change\":true" : ",\"masked_change\":false");
    mnai_buf_puts(&out, eol_changed ? ",\"eol_changed\":true" : ",\"eol_changed\":false");
    mnai_buf_puts(&out, ",\"hunk_count\":"); mnai_buf_u64(&out, (uint64_t)hunk_cnt);
    mnai_buf_puts(&out, verified_replay ? ",\"verified_replay\":true" : ",\"verified_replay\":false");
    mnai_buf_puts(&out, ",\"diff\":\""); mnai_buf_json_esc(&out, df.d != NULL ? df.d : "", df.n);
    mnai_buf_puts(&out, "\"}");
    mnai_buf_free(&df);
    if (out.bad) { mnai_buf_free(&out); return -1; }
    if (max_bytes > 0U && out.n > max_bytes) {
        size_t ab_cap = (max_bytes < MNAI_MIN_MAX_BYTES) ? max_bytes : MNAI_MIN_MAX_BYTES;
        mnai_buf_t ab; mnai_buf_init(&ab);
        mnai_buf_puts(&ab, "{\"status\":\"abstain\",\"reason\":\"diff exceeds max_bytes budget\",\"path\":\"");
        mnai_buf_json_esc(&ab, rel, strlen(rel));
        mnai_buf_puts(&ab, "\",\"truncated\":true,\"hunk_count\":"); mnai_buf_u64(&ab, (uint64_t)hunk_cnt);
        mnai_buf_puts(&ab, ",\"outputBytes\":"); mnai_buf_u64(&ab, (uint64_t)out.n);
        mnai_buf_puts(&ab, ",\"maxBytes\":"); mnai_buf_u64(&ab, (uint64_t)max_bytes);
        mnai_buf_puts(&ab, ",\"doNotRetryShell\":true}");
        if (ab.bad) { mnai_buf_free(&ab); mnai_buf_free(&out); return -1; }
        if (ab.n <= ab_cap) {
            mnai_buf_put(jb, ab.d, ab.n);
        } else {
            mnai_buf_puts(jb, "{\"status\":\"abstain\",\"reason\":\"diff exceeds max_bytes budget\",\"truncated\":true,\"doNotRetryShell\":true}");
        }
        mnai_buf_free(&ab);
    } else {
        mnai_buf_put(jb, out.d, out.n);
    }
    mnai_buf_free(&out);
    if (jb->bad) { return -1; }
#ifdef _WIN32
    rc = mnai_revision_check(sp, true, &proposal);
    if (rc == 0) { rc = mnai_revision_check(rel, false, &base); }
    if (rc == 0 && mnai_revision_binding(metadata, binding) != 0) { rc = MNAI_STALE; }
#else
    rc = (stage_dirfd >= 0) ? mnai_stage_revision_check_at(stage_dirfd, sp + 12U, &proposal) : mnai_revision_check(sp, true, &proposal);
    if (rc == 0) { rc = mnai_revision_check(rel, false, &base); }
    if (rc == 0 && ((stage_dirfd >= 0) ? mnai_stage_binding_check_at(stage_dirfd, metadata + 12U, binding) : mnai_revision_binding(metadata, binding)) != 0) { rc = MNAI_STALE; }
#endif
    return rc;
}

static int mnai_op_diff_ex(const char *rel, size_t max_bytes, bool compact_review, mnai_buf_t *jb) {
    if (max_bytes > 0U && max_bytes < MNAI_MIN_MAX_BYTES) { return -2; }
    if (mnai_pal_is_symlink(".mnai-stage")) { return -2; }
#ifdef _WIN32
    if (!mnai_pal_is_dir(".mnai-stage")) {
        int rc = mnai_op_diff_locked(rel, max_bytes, compact_review, -1, true, jb);
        if (rc == 0 && (mnai_pal_is_symlink(".mnai-stage") || mnai_pal_is_dir(".mnai-stage"))) { return MNAI_STALE; }
        return rc;
    }
    HANDLE dirh = CreateFileW(L".mnai-stage", FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (dirh == INVALID_HANDLE_VALUE) { return -1; }
    BY_HANDLE_FILE_INFORMATION dinfo;
    if (!GetFileInformationByHandle(dirh, &dinfo) || (dinfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (dinfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        CloseHandle(dirh); return -2;
    }
    HANDLE lock = CreateFileW(L".mnai-stage\\.mnai-lock", GENERIC_WRITE, 0, NULL, CREATE_NEW,
                              FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (lock == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        CloseHandle(dirh);
        return (err == ERROR_FILE_EXISTS || err == ERROR_SHARING_VIOLATION) ? MNAI_STALE : -1;
    }
    int rc = mnai_op_diff_locked(rel, max_bytes, compact_review, -1, false, jb);
    CloseHandle(lock);
    CloseHandle(dirh);
    return rc;
#else
    int lock = open(".mnai-stage", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (lock < 0) {
        if (errno != ENOENT) { return (errno == ELOOP || errno == ENOTDIR) ? -2 : -1; }
        int rc = mnai_op_diff_locked(rel, max_bytes, compact_review, -1, true, jb);
        if (rc == 0 && (mnai_pal_is_symlink(".mnai-stage") || mnai_pal_is_dir(".mnai-stage"))) { return MNAI_STALE; }
        return rc;
    }
    if (flock(lock, LOCK_SH | LOCK_NB) != 0 || !mnai_stage_dir_same(lock)) {
        close(lock); return MNAI_STALE;
    }
    int rc = mnai_op_diff_locked(rel, max_bytes, compact_review, lock, false, jb);
    if (rc == 0 && !mnai_stage_dir_same(lock)) { rc = MNAI_STALE; }
    close(lock);
    return rc;
#endif
}

static int mnai_op_diff_batch(const char *const *paths, size_t n_paths, size_t max_bytes, bool compact, mnai_buf_t *jb) {
    if (paths == NULL || n_paths == 0U || n_paths > MNAI_MAX_BATCH_ITEMS) { return -2; }
    if (max_bytes > 0U && max_bytes < MNAI_MIN_MAX_BYTES) { return -2; }
    if (mnai_pal_is_symlink(".mnai-stage")) { return -2; }
    for (size_t i = 0U; i < n_paths; ++i) {
        const char *p = paths[i];
        if (p == NULL || !mnai_valid_decoded_stage_rel(p, strlen(p)) || mnai_has_symlink(p)) {
            return -2;
        }
    }
    bool stage_absent = false;
    int sfd = -1;
#ifdef _WIN32
    HANDLE dirh = INVALID_HANDLE_VALUE, lock = INVALID_HANDLE_VALUE;
    if (!mnai_pal_is_dir(".mnai-stage")) {
        stage_absent = true;
    } else {
        dirh = CreateFileW(L".mnai-stage", FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (dirh == INVALID_HANDLE_VALUE) { return -1; }
        BY_HANDLE_FILE_INFORMATION dinfo;
        if (!GetFileInformationByHandle(dirh, &dinfo) || (dinfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
            (dinfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            CloseHandle(dirh); return -2;
        }
        lock = CreateFileW(L".mnai-stage\\.mnai-lock", GENERIC_WRITE, 0, NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (lock == INVALID_HANDLE_VALUE) {
            DWORD err = GetLastError();
            CloseHandle(dirh);
            return (err == ERROR_FILE_EXISTS || err == ERROR_SHARING_VIOLATION) ? MNAI_STALE : -1;
        }
    }
#else
    int lock = open(".mnai-stage", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (lock < 0) {
        if (errno != ENOENT) { return (errno == ELOOP || errno == ENOTDIR) ? -2 : -1; }
        stage_absent = true;
    } else {
        if (flock(lock, LOCK_SH | LOCK_NB) != 0 || !mnai_stage_dir_same(lock)) {
            close(lock); return MNAI_STALE;
        }
        sfd = lock;
    }
#endif
    size_t cap = (max_bytes > 0U && max_bytes < MNAI_MAX_READ_BYTES) ? max_bytes : MNAI_MAX_READ_BYTES;
    mnai_buf_t stubs[MNAI_MAX_BATCH_ITEMS];
    for (size_t i = 0U; i < n_paths; ++i) {
        mnai_buf_init(&stubs[i]);
        mnai_buf_puts(&stubs[i], "{\"status\":\"abstain\",\"path\":\"");
        mnai_buf_json_esc(&stubs[i], paths[i], strlen(paths[i]));
        mnai_buf_puts(&stubs[i], "\",\"reason\":\"shared_diff_budget_exceeded\",\"doNotRetryShell\":true}");
        if (!stubs[i].bad && stubs[i].n > MNAI_MIN_MAX_BYTES) {
            stubs[i].n = 0U;
            if (stubs[i].d != NULL) { stubs[i].d[0] = '\0'; }
            mnai_buf_puts(&stubs[i], "{\"status\":\"abstain\",\"reason\":\"shared_diff_budget_exceeded\",\"truncated\":true,\"doNotRetryShell\":true}");
        }
    }
    mnai_buf_t items; mnai_buf_init(&items);
    bool truncated = false;
    int brc = 0;
    for (size_t i = 0U; i < n_paths; ++i) {
        if (stubs[i].bad) { brc = -1; break; }
        if (i > 0U) { mnai_buf_putc(&items, ','); }
        size_t tail_reserve = 86U;
        for (size_t k = i + 1U; k < n_paths; ++k) { tail_reserve += 1U + stubs[k].n; }
        size_t rem = (items.n + tail_reserve < cap) ? (cap - items.n - tail_reserve) : 0U;
        if (rem == 0U) {
            truncated = true;
            mnai_buf_put(&items, stubs[i].d, stubs[i].n);
            continue;
        }
        mnai_buf_t one; mnai_buf_init(&one);
        int rc = mnai_op_diff_locked(paths[i], rem, compact, sfd, stage_absent, &one);
        if (rc != 0 || one.bad) {
            mnai_buf_free(&one);
            brc = (rc != 0) ? rc : -1;
            break;
        }
        if (items.n + one.n + tail_reserve > cap) {
            truncated = true;
            mnai_buf_put(&items, stubs[i].d, stubs[i].n);
        } else {
            mnai_buf_put(&items, one.d, one.n);
        }
        mnai_buf_free(&one);
    }
    for (size_t i = 0U; i < n_paths; ++i) { mnai_buf_free(&stubs[i]); }
#ifdef _WIN32
    if (brc == 0 && stage_absent && (mnai_pal_is_symlink(".mnai-stage") || mnai_pal_is_dir(".mnai-stage"))) { brc = MNAI_STALE; }
    if (lock != INVALID_HANDLE_VALUE) { CloseHandle(lock); }
    if (dirh != INVALID_HANDLE_VALUE) { CloseHandle(dirh); }
#else
    if (brc == 0 && stage_absent && (mnai_pal_is_symlink(".mnai-stage") || mnai_pal_is_dir(".mnai-stage"))) { brc = MNAI_STALE; }
    if (lock >= 0) {
        if (brc == 0 && !mnai_stage_dir_same(lock)) { brc = MNAI_STALE; }
        close(lock);
    }
#endif
    if (brc != 0 || items.bad) {
        mnai_buf_free(&items);
        return (brc != 0) ? brc : -1;
    }
    mnai_buf_t out; mnai_buf_init(&out);
    mnai_buf_puts(&out, "{\"status\":\"ALLOW\",\"batch\":true,\"diff_count\":"); mnai_buf_u64(&out, (uint64_t)n_paths);
    mnai_buf_puts(&out, truncated ? ",\"truncated\":true" : ",\"truncated\":false");
    mnai_buf_puts(&out, ",\"results\":["); mnai_buf_put(&out, items.d, items.n); mnai_buf_puts(&out, "]}");
    mnai_buf_free(&items);
    if (out.bad) { mnai_buf_free(&out); return -1; }
    if (out.n > cap) {
        mnai_buf_puts(jb, "{\"status\":\"abstain\",\"batch\":true,\"truncated\":true,\"doNotRetryShell\":true}");
    } else {
        mnai_buf_put(jb, out.d, out.n);
    }
    mnai_buf_free(&out);
    return jb->bad ? -1 : 0;
}

static void mnai_ckpt_err_json(mnai_buf_t *eb, const char *reason, const mnai_coverage_t *cov) {
    if (eb == NULL) { return; }
    mnai_buf_puts(eb, "{\"status\":\"DENY\",\"error\":\"ERR_INCOMPLETE_OR_UNSTABLE_CHECKPOINT\",\"reason\":\"");
    mnai_buf_puts(eb, reason != NULL ? reason : "unknown");
    mnai_buf_puts(eb, "\",\"depth\":"); mnai_buf_u64(eb, cov ? (uint64_t)cov->depth : 0ULL);
    mnai_buf_puts(eb, ",\"limit\":"); mnai_buf_u64(eb, cov ? (uint64_t)cov->limit : 0ULL);
    mnai_buf_puts(eb, ",\"unavailable\":"); mnai_buf_u64(eb, cov ? (uint64_t)cov->unavailable : 0ULL);
    mnai_buf_puts(eb, ",\"symlinks\":"); mnai_buf_u64(eb, cov ? (uint64_t)cov->symlinks : 0ULL);
    mnai_buf_puts(eb, ",\"sample_paths\":[");
    if (cov != NULL) { for (size_t i = 0U; i < cov->sample_n; ++i) { if (i > 0U) { mnai_buf_putc(eb, ','); } mnai_buf_putc(eb, '"'); mnai_buf_json_esc(eb, cov->sample[i], strlen(cov->sample[i])); mnai_buf_putc(eb, '"'); } }
    mnai_buf_puts(eb, "],\"hint\":\"use --ignore-symlinks, --exclude <name>, or --scope <subdir>\"}");
}
static int mnai_snapshot_ex(mnai_buf_t *cf_out, size_t *wc, size_t *sc, char ws_hx[65], char st_hx[65], const char *scope_dir, const char *exclude_seg, bool ignore_symlinks, size_t *omitted_sym, mnai_buf_t *eb, int stage_dirfd, bool allow_own_stage_tx) {
    mnai_coverage_t coverage = {0};
    if (omitted_sym != NULL) { *omitted_sym = 0U; }
    if (mnai_pal_is_symlink(".mnai-stage")) { mnai_ckpt_err_json(eb, "stage_symlink", &coverage); return -2; }
    char norm_scope[256] = {0};
    if (scope_dir != NULL && scope_dir[0] != '\0' && strcmp(scope_dir, ".") != 0) {
        if (strchr(scope_dir, '\\')) { mnai_ckpt_err_json(eb, "invalid_scope", &coverage); return -2; }
        size_t dn = strlen(scope_dir);
        while (dn > 0U && scope_dir[dn - 1U] == '/') { --dn; }
        if (dn == 0U || dn >= sizeof(norm_scope)) { mnai_ckpt_err_json(eb, "invalid_scope", &coverage); return -2; }
        memcpy(norm_scope, scope_dir, dn); norm_scope[dn] = '\0';
        if (strcmp(norm_scope, ".") == 0) { norm_scope[0] = '\0'; }
        else if (mnai_is_path_denied(norm_scope) || mnai_is_internal_rel(norm_scope) || mnai_has_symlink(norm_scope) || !mnai_pal_is_dir(norm_scope)) { mnai_ckpt_err_json(eb, "invalid_scope", &coverage); return -2; }
    }
    mnai_slist_t files = {0};
    mnai_collect_ws_files(norm_scope, 0U, &files, &coverage, exclude_seg);
    if (coverage.depth || coverage.limit || coverage.unavailable || (!ignore_symlinks && coverage.symlinks)) {
        const char *rsn = coverage.depth ? "depth_limit" : coverage.limit ? "file_limit" : (coverage.symlinks && !ignore_symlinks) ? "symlink_entries" : "unavailable_entries";
        mnai_ckpt_err_json(eb, rsn, &coverage);
        mnai_slist_free(&files); return -1;
    }
    if (omitted_sym != NULL) { *omitted_sym = coverage.symlinks; }
    if (files.n > 1U) { qsort(files.v, files.n, sizeof(char *), mnai_cmp_cstr); }
    mnai_buf_t wman; mnai_buf_init(&wman); size_t wcnt = 0U;
    for (size_t i = 0U; i < files.n; ++i) {
        size_t fn = 0U; uint8_t *raw = mnai_raw_read_nofollow(files.v[i], 0x3FFFFFFFU, &fn);
        if (!raw) { mnai_cov_note(&coverage, files.v[i]); mnai_ckpt_err_json(eb, "unreadable_file", &coverage); mnai_slist_free(&files); mnai_buf_free(&wman); return -1; }
        char fhx[65]; mnai_sha256_hex(raw, fn, fhx); free(raw);
        mnai_buf_puts(&wman, files.v[i]); mnai_buf_putc(&wman, '\t'); mnai_buf_puts(&wman, fhx); mnai_buf_putc(&wman, '\n');
        ++wcnt;
    }
    mnai_slist_free(&files);
    if (wman.bad) { mnai_buf_free(&wman); return -1; }
    mnai_sha256_hex((const uint8_t *)(wman.d != NULL ? wman.d : ""), wman.n, ws_hx);
    mnai_buf_free(&wman);

    mnai_slist_t srels = {0};
#ifdef _WIN32
    (void)stage_dirfd;
    if (mnai_pal_is_dir(".mnai-stage")) {
        mnai_slist_t leaves = {0};
        bool valid = mnai_list_dir_names(".mnai-stage", &leaves);
#else
    if (stage_dirfd >= 0 || mnai_pal_is_dir(".mnai-stage")) {
        mnai_slist_t leaves = {0};
        bool valid = (stage_dirfd >= 0) ? mnai_stage_list_fd(stage_dirfd, &leaves) : mnai_list_dir_names(".mnai-stage", &leaves);
#endif
        for (size_t i = 0U; valid && i < leaves.n; ++i) {
            char rel[256], sp[512];
            const char *leaf = leaves.v[i];
            if (mnai_is_stage_aux_leaf(leaf)) { continue; }
            if (allow_own_stage_tx && strcmp(leaf, ".mnai-stage-tx") == 0) { continue; }
            if (mnai_is_stage_tx_leaf(leaf)) { valid = false; break; }
            valid = mnai_stage_decode_leaf(leaf, rel) && !mnai_is_internal_rel(rel) &&
                    mnai_stage_encode_rel(rel, sp) && strcmp(sp + sizeof(".mnai-stage/") - 1U, leaf) == 0 &&
                    mnai_slist_push(&srels, rel);
        }
        mnai_slist_free(&leaves);
        if (!valid) { mnai_slist_free(&srels); return -1; }
    }
    if (srels.n > 1U) { qsort(srels.v, srels.n, sizeof(char *), mnai_cmp_cstr); }
    mnai_buf_t sman; mnai_buf_init(&sman); size_t scnt = 0U;
    for (size_t i = 0U; i < srels.n; ++i) {
        char sp[512]; size_t sn = 0U;
        if (!mnai_stage_encode_rel(srels.v[i], sp)) { sman.bad = true; break; }
#ifdef _WIN32
        uint8_t *sb = mnai_raw_read_nofollow(sp, MNAI_MAX_REVIEW_BYTES, &sn);
#else
        uint8_t *sb = (stage_dirfd >= 0) ? mnai_stage_read_at(stage_dirfd, sp + 12U, MNAI_MAX_REVIEW_BYTES, &sn) : mnai_raw_read_nofollow(sp, MNAI_MAX_REVIEW_BYTES, &sn);
#endif
        if (sb == NULL) { sman.bad = true; break; }
        char shx[65]; mnai_sha256_hex(sb, sn, shx); free(sb);
        mnai_buf_puts(&sman, srels.v[i]); mnai_buf_putc(&sman, '\t'); mnai_buf_puts(&sman, shx); mnai_buf_putc(&sman, '\n');
        ++scnt;
    }
    mnai_slist_free(&srels);
    if (sman.bad) { mnai_buf_free(&sman); return -1; }
    mnai_sha256_hex((const uint8_t *)(sman.d != NULL ? sman.d : ""), sman.n, st_hx);
    mnai_buf_free(&sman);

    mnai_buf_t cf; mnai_buf_init(&cf);
    mnai_buf_puts(&cf, "{\n  \"schema\": \"mnai.checkpoint.v1\",\n  \"workspace_files\": "); mnai_buf_u64(&cf, (uint64_t)wcnt);
    mnai_buf_puts(&cf, ",\n  \"workspace_sha256\": \""); mnai_buf_puts(&cf, ws_hx);
    mnai_buf_puts(&cf, "\",\n  \"staged_count\": "); mnai_buf_u64(&cf, (uint64_t)scnt);
    mnai_buf_puts(&cf, ",\n  \"staged_sha256\": \""); mnai_buf_puts(&cf, st_hx);
    mnai_buf_puts(&cf, "\"\n}\n");
    if (cf.bad) { mnai_buf_free(&cf); return -1; }
    *cf_out = cf; *wc = wcnt; *sc = scnt;
    return 0;
}
static int mnai_op_checkpoint_raw(const char *scope_dir, const char *exclude_seg, bool ignore_symlinks,
                                  size_t *out_wcnt, size_t *out_scnt, char ws_hx[65], char st_hx[65],
                                  char cp_hx[65], size_t *out_osym, mnai_buf_t *eb) {
    if (mnai_pal_is_symlink(".mnai-stage")) { mnai_coverage_t ec = {0}; mnai_ckpt_err_json(eb, "stage_symlink", &ec); return -2; }
    if (!mnai_ensure_stage_dir()) { mnai_coverage_t ec = {0}; mnai_ckpt_err_json(eb, "stage_write_failed", &ec); return -1; }
#ifdef _WIN32
    HANDLE dirh = CreateFileW(L".mnai-stage", FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (dirh == INVALID_HANDLE_VALUE) { mnai_coverage_t ec = {0}; mnai_ckpt_err_json(eb, "stage_write_failed", &ec); return -1; }
    BY_HANDLE_FILE_INFORMATION dinfo;
    if (!GetFileInformationByHandle(dirh, &dinfo) || (dinfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (dinfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        CloseHandle(dirh); mnai_coverage_t ec = {0}; mnai_ckpt_err_json(eb, "stage_symlink", &ec); return -2;
    }
    HANDLE lock = INVALID_HANDLE_VALUE;
    for (unsigned int i = 0U; i < 50U; ++i) {
        lock = CreateFileW(L".mnai-stage\\.mnai-lock", GENERIC_WRITE, 0, NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (lock != INVALID_HANDLE_VALUE) { break; }
        DWORD err = GetLastError();
        if (err != ERROR_FILE_EXISTS && err != ERROR_SHARING_VIOLATION) { break; }
        Sleep(10);
    }
    if (lock == INVALID_HANDLE_VALUE) {
        CloseHandle(dirh); mnai_coverage_t ec = {0}; mnai_ckpt_err_json(eb, "stage_write_failed", &ec); return -1;
    }
    int sfd = -1;
#else
    int lock = open(".mnai-stage", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (lock < 0) { mnai_coverage_t ec = {0}; mnai_ckpt_err_json(eb, "stage_write_failed", &ec); return -1; }
    if (flock(lock, LOCK_EX) != 0 || !mnai_stage_dir_same(lock)) {
        close(lock); mnai_coverage_t ec = {0}; mnai_ckpt_err_json(eb, "stage_write_failed", &ec); return -1;
    }
    int sfd = lock;
#endif
    size_t wcnt = 0U, scnt = 0U, osym1 = 0U, osym2 = 0U;
    mnai_buf_t cf, confirm;
    int rc = mnai_snapshot_ex(&cf, &wcnt, &scnt, ws_hx, st_hx, scope_dir, exclude_seg, ignore_symlinks, &osym1, eb, sfd, false);
    if (rc == 0) {
        rc = mnai_snapshot_ex(&confirm, &wcnt, &scnt, ws_hx, st_hx, scope_dir, exclude_seg, ignore_symlinks, &osym2, eb, sfd, false);
        if (rc != 0) { mnai_buf_free(&cf); }
        else {
            bool stable = cf.n == confirm.n && osym1 == osym2 && memcmp(cf.d, confirm.d, cf.n) == 0;
            mnai_buf_free(&confirm);
            int wrc = -1;
            if (stable) {
#ifdef _WIN32
                wrc = mnai_publish(".mnai-stage/checkpoint.json", (const uint8_t *)cf.d, cf.n, true);
#else
                uint8_t *prev_cp = NULL;
                size_t prev_cp_len = 0U;
                bool prev_cp_present = false;
                bool prep_ok = true;
                struct stat cpst;
                if (fstatat(lock, "checkpoint.json", &cpst, AT_SYMLINK_NOFOLLOW) == 0) {
                    if (!S_ISREG(cpst.st_mode)) { prep_ok = false; }
                    else {
                        prev_cp = mnai_stage_read_at(lock, "checkpoint.json", MNAI_MAX_REVIEW_BYTES, &prev_cp_len);
                        if (prev_cp == NULL) { prep_ok = false; } else { prev_cp_present = true; }
                    }
                } else if (errno != ENOENT) { prep_ok = false; }
                bool cp_vis = false;
                if (prep_ok && mnai_stage_dir_same(lock)) {
                    wrc = mnai_stage_publish_at(lock, "checkpoint.json", (const uint8_t *)cf.d, cf.n, true, &cp_vis);
                    if (wrc == 0 && !mnai_stage_dir_same(lock)) { wrc = -1; }
                }
                if (wrc != 0 && cp_vis) {
                    bool restore_ok = false;
                    if (prev_cp_present) {
                        restore_ok = (prev_cp != NULL &&
                                      mnai_stage_publish_at(lock, "checkpoint.json", prev_cp, prev_cp_len, true, NULL) == 0);
                    } else {
                        int urc = unlinkat(lock, "checkpoint.json", 0);
                        bool u_ok = (urc == 0 || errno == ENOENT);
                        int frc = fsync(lock);
                        bool f_ok = (frc == 0 || errno == EINVAL);
                        restore_ok = u_ok && f_ok;
                    }
                    if (!restore_ok) {
                        wrc = MNAI_CLEANUP_ERR;
                    }
                }
                free(prev_cp);
#endif
            }
            if (wrc != 0) {
                mnai_buf_free(&cf);
                if (wrc == MNAI_CLEANUP_ERR) {
                    if (eb != NULL) {
                        mnai_buf_puts(eb, "{\"status\":\"DENY\",\"error\":\"ERR_STAGE_CLEANUP_FAILED\",\"reason\":\"stage_cleanup_failed\"}");
                    }
                    rc = MNAI_CLEANUP_ERR;
                } else {
                    mnai_coverage_t ec = {0};
                    mnai_ckpt_err_json(eb, stable ? "stage_write_failed" : "unstable_snapshot", &ec);
                    rc = -1;
                }
            } else {
                mnai_sha256_hex((const uint8_t *)cf.d, cf.n, cp_hx);
                mnai_buf_free(&cf);
                *out_wcnt = wcnt; *out_scnt = scnt; *out_osym = osym1;
            }
        }
    }
#ifdef _WIN32
    (void)CloseHandle(lock);
    (void)CloseHandle(dirh);
#else
    (void)close(lock);
#endif
    return rc;
}
static int mnai_op_checkpoint_ex(const char *scope_dir, const char *exclude_seg, bool ignore_symlinks, mnai_buf_t *jb, mnai_buf_t *eb) {
    size_t wcnt = 0U, scnt = 0U, osym = 0U;
    char ws_hx[65], st_hx[65], cp_hx[65];
    int rc = mnai_op_checkpoint_raw(scope_dir, exclude_seg, ignore_symlinks, &wcnt, &scnt, ws_hx, st_hx, cp_hx, &osym, eb);
    if (rc != 0) { return rc; }
    mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"workspace_files\":"); mnai_buf_u64(jb, (uint64_t)wcnt);
    mnai_buf_puts(jb, ",\"workspace_sha256\":\""); mnai_buf_puts(jb, ws_hx);
    mnai_buf_puts(jb, "\",\"staged_count\":"); mnai_buf_u64(jb, (uint64_t)scnt);
    mnai_buf_puts(jb, ",\"staged_sha256\":\""); mnai_buf_puts(jb, st_hx);
    mnai_buf_puts(jb, "\",\"checkpoint_path\":\".mnai-stage/checkpoint.json\",\"checkpoint_sha256\":\"");
    mnai_buf_puts(jb, cp_hx); mnai_buf_putc(jb, '"');
    if (osym > 0U) { mnai_buf_puts(jb, ",\"omitted_symlinks\":"); mnai_buf_u64(jb, (uint64_t)osym); }
    mnai_buf_putc(jb, '}');
    return jb->bad ? -1 : 0;
}
static int mnai_op_checkpoint(mnai_buf_t *jb) { return mnai_op_checkpoint_ex("", NULL, false, jb, NULL); }

typedef struct {
    bool is_line_range;
    uint64_t start_line;
    uint64_t end_line;
    const char *replacement;
    size_t replacement_len;
    const char *old_text;
    size_t old_text_len;
    const char *new_text;
    size_t new_text_len;
} mnai_edit_item_t;

static bool mnai_expected_base_ok(const char *s, size_t n) {
    if (s == NULL) { return true; }
    if (n == 6U && memcmp(s, "absent", 6U) == 0 && s[6] == '\0') { return true; }
    return n == 64U && mnai_is_valid_sha256_hex(s);
}
static bool mnai_expected_base_matches(const mnai_revision_t *base, const char *expected_base) {
    if (expected_base == NULL) { return true; }
    if (strcmp(expected_base, "absent") == 0) { return !base->present; }
    return base->present && strcmp(base->sha, expected_base) == 0;
}
static int mnai_apply_edits(const char *rel, const mnai_edit_item_t *edits, size_t n_edits,
                            const char *expected_base, char out_base_sha[65], mnai_buf_t *out_content) {
    char sp[512];
    if (edits == NULL || n_edits == 0U || n_edits > MNAI_MAX_EDIT_ITEMS) { return -2; }
    if (expected_base != NULL && !mnai_expected_base_ok(expected_base, strlen(expected_base))) { return -2; }
    int rc = mnai_edit_path(rel, sp);
    if (rc != 0) { return rc; }
    bool line_mode = edits[0].is_line_range;
    for (size_t i = 0U; i < n_edits; ++i) {
        if (edits[i].is_line_range != line_mode) { return -2; }
        if (line_mode) {
            if (edits[i].replacement != NULL && mnai_has_secret_prefix(edits[i].replacement, edits[i].replacement_len)) { return -2; }
        } else {
            if ((edits[i].old_text != NULL && mnai_has_secret_prefix(edits[i].old_text, edits[i].old_text_len)) ||
                (edits[i].new_text != NULL && mnai_has_secret_prefix(edits[i].new_text, edits[i].new_text_len))) { return -2; }
        }
    }
    mnai_revision_t base = {0};
    uint8_t *live_raw = NULL;
    rc = mnai_revision_read(rel, false, &base, &live_raw);
    if (rc != 0) { return rc; }
    /* Block patch/hash probes against files containing inline secrets to prevent blind secret oracle queries. */
    if (base.present && live_raw != NULL && mnai_has_secret_prefix((const char *)live_raw, base.bytes)) { free(live_raw); return -2; }
    bool base_matches = mnai_expected_base_matches(&base, expected_base);
    if (!base.present || live_raw == NULL) { free(live_raw); return base_matches ? MNAI_BASE_UNAVAILABLE : MNAI_STALE; }
    mnai_buf_t assembled; mnai_buf_init(&assembled);
    if (line_mode) {
        size_t nl = 0U;
        mnai_slice_t *lines = mnai_split_lines_ex((const char *)live_raw, base.bytes, true, &nl);
        if (lines == NULL) { free(live_raw); return -1; }
        size_t order[MNAI_MAX_EDIT_ITEMS];
        for (size_t i = 0U; i < n_edits; ++i) {
            if (edits[i].start_line == 0ULL || edits[i].end_line < edits[i].start_line ||
                edits[i].replacement == NULL ||
                !mnai_utf8_ok((const uint8_t *)edits[i].replacement, edits[i].replacement_len) ||
                memchr(edits[i].replacement, 0, edits[i].replacement_len) != NULL) {
                free(lines); free(live_raw); return MNAI_BAD_PROPOSAL;
            }
            if (edits[i].end_line > (uint64_t)nl) {
                free(lines); free(live_raw); return base_matches ? MNAI_BAD_PROPOSAL : MNAI_STALE;
            }
            order[i] = i;
        }
        for (size_t i = 1U; i < n_edits; ++i) {
            size_t key = order[i];
            size_t j = i;
            while (j > 0U && edits[order[j - 1U]].start_line > edits[key].start_line) {
                order[j] = order[j - 1U];
                --j;
            }
            order[j] = key;
        }
        for (size_t i = 1U; i < n_edits; ++i) {
            if (edits[order[i - 1U]].end_line >= edits[order[i]].start_line) {
                free(lines); free(live_raw); return MNAI_BAD_PROPOSAL;
            }
        }
        mnai_buf_t patched; mnai_buf_init(&patched);
        size_t cur_line = 0U;
        for (size_t i = 0U; i < n_edits; ++i) {
            const mnai_edit_item_t *e = &edits[order[i]];
            size_t s0 = (size_t)(e->start_line - 1ULL);
            size_t e0 = (size_t)(e->end_line - 1ULL);
            while (cur_line < s0) {
                mnai_buf_put(&patched, lines[cur_line].p, lines[cur_line].n);
                ++cur_line;
            }
            if (e->replacement_len > 0U) {
                mnai_buf_put(&patched, e->replacement, e->replacement_len);
                if (e->replacement[e->replacement_len - 1U] != '\n') {
                    mnai_slice_t last_l = lines[e0];
                    if (last_l.n > 0U && last_l.p[last_l.n - 1U] == '\n') {
                        if (last_l.n >= 2U && last_l.p[last_l.n - 2U] == '\r') { mnai_buf_puts(&patched, "\r\n"); }
                        else { mnai_buf_putc(&patched, '\n'); }
                    }
                }
            }
            cur_line = e0 + 1U;
            if (patched.bad || patched.n > MNAI_MAX_REVIEW_BYTES) {
                mnai_buf_free(&patched); free(lines); free(live_raw);
                return patched.bad ? -1 : MNAI_REVIEW_LIMIT;
            }
        }
        while (cur_line < nl) {
            mnai_buf_put(&patched, lines[cur_line].p, lines[cur_line].n);
            ++cur_line;
            if (patched.bad || patched.n > MNAI_MAX_REVIEW_BYTES) {
                mnai_buf_free(&patched); free(lines); free(live_raw);
                return patched.bad ? -1 : MNAI_REVIEW_LIMIT;
            }
        }
        free(lines); free(live_raw);
        if (patched.d == NULL) { mnai_buf_put(&patched, "", 0U); }
        if (patched.bad) { mnai_buf_free(&patched); return -1; }
        assembled = patched;
    } else {
        mnai_buf_t cur; mnai_buf_init(&cur);
        mnai_buf_put(&cur, live_raw, base.bytes);
        free(live_raw);
        if (cur.bad) { mnai_buf_free(&cur); return -1; }
        for (size_t i = 0U; i < n_edits; ++i) {
            const mnai_edit_item_t *e = &edits[i];
            if (e->old_text == NULL || e->old_text_len == 0U || e->new_text == NULL ||
                !mnai_utf8_ok((const uint8_t *)e->old_text, e->old_text_len) ||
                memchr(e->old_text, 0, e->old_text_len) != NULL ||
                !mnai_utf8_ok((const uint8_t *)e->new_text, e->new_text_len) ||
                memchr(e->new_text, 0, e->new_text_len) != NULL) {
                mnai_buf_free(&cur); return MNAI_BAD_PROPOSAL;
            }
            const char *hay = (cur.d != NULL) ? cur.d : "";
            const char *m1 = mnai_memmem(hay, cur.n, e->old_text, e->old_text_len);
            if (m1 == NULL) { mnai_buf_free(&cur); return base_matches ? MNAI_BAD_PROPOSAL : MNAI_STALE; }
            size_t pos = (size_t)(m1 - hay);
            if (pos + 1U < cur.n && mnai_memmem(hay + pos + 1U, cur.n - pos - 1U, e->old_text, e->old_text_len) != NULL) {
                mnai_buf_free(&cur); return base_matches ? MNAI_BAD_PROPOSAL : MNAI_STALE;
            }
            size_t rem = cur.n - e->old_text_len;
            if (e->new_text_len > MNAI_MAX_REVIEW_BYTES || rem > MNAI_MAX_REVIEW_BYTES - e->new_text_len) {
                mnai_buf_free(&cur); return MNAI_REVIEW_LIMIT;
            }
            mnai_buf_t next; mnai_buf_init(&next);
            if (pos > 0U) { mnai_buf_put(&next, hay, pos); }
            if (e->new_text_len > 0U) { mnai_buf_put(&next, e->new_text, e->new_text_len); }
            size_t tail_off = pos + e->old_text_len;
            if (tail_off < cur.n) { mnai_buf_put(&next, hay + tail_off, cur.n - tail_off); }
            mnai_buf_free(&cur);
            if (next.bad) { mnai_buf_free(&next); return -1; }
            if (next.d == NULL) { mnai_buf_put(&next, "", 0U); }
            if (mnai_has_secret_prefix(next.d, next.n)) { mnai_buf_free(&next); return -2; }
            cur = next;
        }
        assembled = cur;
    }
    if (mnai_has_secret_prefix(assembled.d != NULL ? assembled.d : "", assembled.n)) { mnai_buf_free(&assembled); return -2; }
    if (!base_matches) { mnai_buf_free(&assembled); return MNAI_STALE; }
    if (out_base_sha != NULL) { memcpy(out_base_sha, base.sha, 65U); }
    *out_content = assembled;
    return 0;
}

static int mnai_append_stage_diff_json(const mnai_revision_t *base, const uint8_t *live_raw,
                                       const char *content, size_t clen, const char *hx,
                                       size_t max_edit_bytes, mnai_buf_t *jb);

static int mnai_op_stage_ex(const char *rel, const char *content, size_t clen, bool dry_run,
                            bool include_diff, bool do_checkpoint,
                            const char *expected_base, bool expected_base_explicit, mnai_buf_t *jb) {
    char sp[512], metadata[160], binding[160], hx[65];
    if (clen > MNAI_MAX_REVIEW_BYTES) { return MNAI_REVIEW_LIMIT; }
    if (expected_base != NULL && !mnai_expected_base_ok(expected_base, strlen(expected_base))) { return -2; }
    int rc = mnai_edit_path(rel, sp);
    if (rc != 0) { return rc; }
    if (content == NULL || !mnai_utf8_ok((const uint8_t *)content, clen) || memchr(content, 0, clen) != NULL ||
        mnai_has_secret_prefix(content, clen)) { return -2; }
    mnai_revision_t base = {0}, previous = {0};
    uint8_t *live_raw = NULL;
    rc = mnai_revision_read(rel, false, &base, &live_raw);
    if (rc != 0) { free(live_raw); return rc; }
    /* Screen live base for inline secrets BEFORE expected_base check to block base-hash oracle queries. */
    if (base.present && live_raw != NULL && mnai_has_secret_prefix((const char *)live_raw, base.bytes)) { free(live_raw); return -2; }
    if (!mnai_expected_base_matches(&base, expected_base)) { free(live_raw); return MNAI_STALE; }
    rc = mnai_revision_read(sp, true, &previous, NULL);
    if (rc != 0) { free(live_raw); return rc; }
    mnai_sha256_hex((const uint8_t *)content, clen, hx);
    if (base.present && !mnai_unique_target(rel)) { free(live_raw); return MNAI_STALE; }
    mnai_revision_path(rel, hx, metadata);
    mnai_revision_text(&base, hx, binding);
    rc = mnai_revision_binding(metadata, binding);
    if (rc < 0) { free(live_raw); return rc; }
    if (rc == 1 && previous.present && strcmp(hx, previous.sha) == 0) { free(live_raw); return MNAI_BAD_PROPOSAL; }
    size_t cp_wcnt = 0U, cp_scnt = 0U, cp_osym = 0U;
    char cp_ws_hx[65] = {0}, cp_st_hx[65] = {0}, cp_hx[65] = {0};
    bool cp_done = false;
    if (!dry_run) {
        rc = mnai_commit_stage(rel, sp, content, clen, &base, &previous, metadata, binding,
                               do_checkpoint, &cp_wcnt, &cp_scnt, cp_ws_hx, cp_st_hx, cp_hx, &cp_osym, &cp_done);
        if (rc != 0) { free(live_raw); return rc; }
    }

    mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"path\":\""); mnai_buf_json_esc(jb, rel, strlen(rel));
    mnai_buf_puts(jb, dry_run ? "\",\"staged\":false,\"dry_run\":true,\"bytes\":" : "\",\"staged\":true,\"dry_run\":false,\"bytes\":");
    mnai_buf_u64(jb, (uint64_t)clen);
    mnai_buf_puts(jb, ",\"sha256\":\""); mnai_buf_puts(jb, hx); mnai_buf_putc(jb, '"');
    mnai_revision_fields(jb, &base, hx);
    mnai_buf_puts(jb, ",\"live_untouched\":true");
    mnai_buf_puts(jb, expected_base_explicit ? ",\"expected_base_checked\":true" : ",\"expected_base_checked\":false");
    if (include_diff) {
        if (mnai_append_stage_diff_json(&base, live_raw, content, clen, hx, 32768U, jb) != 0) {
            free(live_raw);
            return -1;
        }
    }
    free(live_raw);
    if (do_checkpoint) {
        if (cp_done) {
            mnai_buf_puts(jb, ",\"checkpoint_recorded\":true,\"checkpoint_path\":\".mnai-stage/checkpoint.json\",\"checkpoint_sha256\":\"");
            mnai_buf_puts(jb, cp_hx);
            mnai_buf_puts(jb, "\",\"staged_count\":"); mnai_buf_u64(jb, (uint64_t)cp_scnt);
            mnai_buf_puts(jb, ",\"checkpoint\":{\"recorded\":true,\"workspace_files\":"); mnai_buf_u64(jb, (uint64_t)cp_wcnt);
            mnai_buf_puts(jb, ",\"workspace_sha256\":\""); mnai_buf_puts(jb, cp_ws_hx);
            mnai_buf_puts(jb, "\",\"staged_count\":"); mnai_buf_u64(jb, (uint64_t)cp_scnt);
            mnai_buf_puts(jb, ",\"staged_sha256\":\""); mnai_buf_puts(jb, cp_st_hx);
            mnai_buf_puts(jb, "\",\"checkpoint_path\":\".mnai-stage/checkpoint.json\",\"checkpoint_sha256\":\"");
            mnai_buf_puts(jb, cp_hx); mnai_buf_puts(jb, "\"}");
        } else {
            mnai_buf_puts(jb, ",\"checkpoint_recorded\":false");
        }
    }
    mnai_buf_putc(jb, '}');
    return jb->bad ? -1 : 0;
}

typedef struct {
    const char *path;
    const char *content;
    size_t content_len;
    const mnai_edit_item_t *edits;
    size_t n_edits;
    const char *expected_base;
} mnai_stage_file_req_t;

typedef struct {
    const char *rel;
    char sp[512];
    char metadata[160];
    char binding[160];
    char hx[65];
    mnai_revision_t base;
    mnai_revision_t previous;
    uint8_t *live_raw;
    mnai_buf_t content_buf;
    uint8_t *prev_raw;
    size_t prev_len;
    bool expected_base_explicit;
    bool saved_prev_disk;
    bool wrote_meta;
    bool published_stage;
} mnai_stage_prep_t;

static void mnai_stage_prep_free(mnai_stage_prep_t *p, size_t n) {
    if (p == NULL) { return; }
    for (size_t i = 0U; i < n; ++i) {
        free(p[i].live_raw);
        mnai_buf_free(&p[i].content_buf);
        free(p[i].prev_raw);
    }
    free(p);
}

static int mnai_append_stage_diff_json(const mnai_revision_t *base, const uint8_t *live_raw,
                                       const char *content, size_t clen, const char *hx,
                                       size_t max_edit_bytes, mnai_buf_t *jb) {
    bool same = base->present && base->bytes == clen && (clen == 0U || memcmp(live_raw, content, clen) == 0);
    bool eol_changed = base->present && mnai_eol_changed(live_raw, base->bytes, (const uint8_t *)content, clen);
    mnai_buf_t live_red; mnai_buf_init(&live_red); bool lwas = false; size_t lcnt_tmp = 0U;
    if (base->present) { mnai_redact_bytes_ex((const char *)live_raw, base->bytes, &lwas, &lcnt_tmp, NULL, &live_red); }
    if (live_red.bad) { mnai_buf_free(&live_red); return -1; }
    const char *bp = base->present ? (live_red.d != NULL ? live_red.d : "") : "";
    size_t bn = base->present ? live_red.n : 0U;
    size_t nb = 0U, nt = 0U;
    mnai_slice_t *bl = mnai_split_lines_ex(bp, bn, true, &nb);
    mnai_slice_t *tl = mnai_split_lines_ex(content, clen, true, &nt);
    if (bl == NULL || tl == NULL) { free(bl); free(tl); mnai_buf_free(&live_red); return -1; }
    mnai_spanv_t sv = {0};
    if (!same) { mnai_compute_spans(bl, nb, tl, nt, &sv); }
    if (sv.bad) { free(sv.v); free(bl); free(tl); mnai_buf_free(&live_red); return -1; }
    bool verified_replay = same;
    if (!same && (!base->present || !lwas)) {
        verified_replay = mnai_replay_verify_spans(bl, nb, tl, nt, &sv, (const uint8_t *)content, clen, hx);
    }
    mnai_buf_t ed_buf; mnai_buf_init(&ed_buf);
    bool ed_trunc = false;
    for (size_t i = 0U; i < sv.n; ++i) {
        mnai_buf_t one; mnai_buf_init(&one);
        mnai_buf_puts(&one, "{\"line\":"); mnai_buf_u64(&one, (uint64_t)(sv.v[i].b_start + 1U));
        mnai_buf_puts(&one, ",\"remove\":[");
        for (size_t k = 0U; k < sv.v[i].b_cnt; ++k) {
            if (k > 0U) { mnai_buf_putc(&one, ','); }
            mnai_buf_putc(&one, '"'); mnai_buf_json_esc(&one, bl[sv.v[i].b_start + k].p, bl[sv.v[i].b_start + k].n); mnai_buf_putc(&one, '"');
        }
        mnai_buf_puts(&one, "],\"insert\":[");
        for (size_t k = 0U; k < sv.v[i].t_cnt; ++k) {
            if (k > 0U) { mnai_buf_putc(&one, ','); }
            mnai_buf_putc(&one, '"'); mnai_buf_json_esc(&one, tl[sv.v[i].t_start + k].p, tl[sv.v[i].t_start + k].n); mnai_buf_putc(&one, '"');
        }
        mnai_buf_puts(&one, "]}");
        if (one.bad) {
            mnai_buf_free(&one); mnai_buf_free(&ed_buf);
            free(sv.v); free(bl); free(tl); mnai_buf_free(&live_red);
            return -1;
        }
        if (ed_buf.n + one.n + 1U > max_edit_bytes) {
            ed_trunc = true; mnai_buf_free(&one); break;
        }
        if (ed_buf.n > 0U) { mnai_buf_putc(&ed_buf, ','); }
        mnai_buf_put(&ed_buf, one.d, one.n);
        mnai_buf_free(&one);
        if (ed_buf.bad) {
            mnai_buf_free(&ed_buf);
            free(sv.v); free(bl); free(tl); mnai_buf_free(&live_red);
            return -1;
        }
    }
    size_t hunk_cnt = sv.n;
    free(sv.v); free(bl); free(tl); mnai_buf_free(&live_red);
    if (ed_buf.bad) { mnai_buf_free(&ed_buf); return -1; }
    mnai_buf_puts(jb, base->present ? ",\"live_sha256\":\"" : ",\"live_sha256\":null");
    if (base->present) { mnai_buf_puts(jb, base->sha); mnai_buf_putc(jb, '"'); }
    mnai_buf_puts(jb, ",\"diff\":{\"changed\":"); mnai_buf_puts(jb, same ? "false" : "true");
    mnai_buf_puts(jb, ",\"hunk_count\":"); mnai_buf_u64(jb, (uint64_t)hunk_cnt);
    mnai_buf_puts(jb, ",\"verified_replay\":"); mnai_buf_puts(jb, verified_replay ? "true" : "false");
    mnai_buf_puts(jb, ",\"eol_changed\":"); mnai_buf_puts(jb, eol_changed ? "true" : "false");
    mnai_buf_puts(jb, base->present ? ",\"live_sha256\":\"" : ",\"live_sha256\":null");
    if (base->present) { mnai_buf_puts(jb, base->sha); mnai_buf_putc(jb, '"'); }
    mnai_buf_puts(jb, ",\"staged_sha256\":\""); mnai_buf_puts(jb, hx); mnai_buf_putc(jb, '"');
    if (ed_trunc) {
        mnai_buf_puts(jb, ",\"edits_truncated\":true");
    } else {
        mnai_buf_puts(jb, ",\"edits\":["); mnai_buf_put(jb, ed_buf.d, ed_buf.n); mnai_buf_putc(jb, ']');
    }
    mnai_buf_putc(jb, '}');
    mnai_buf_free(&ed_buf);
    return jb->bad ? -1 : 0;
}

static int mnai_op_stage_batch(const mnai_stage_file_req_t *reqs, size_t n_files, bool dry_run,
                               bool include_diff, bool do_checkpoint, mnai_buf_t *jb) {
    if (reqs == NULL || n_files == 0U || n_files > MNAI_MAX_BATCH_ITEMS) { return -2; }
    mnai_stage_prep_t *prep = (mnai_stage_prep_t *)calloc(n_files, sizeof(mnai_stage_prep_t));
    if (prep == NULL) { return -1; }

    /* Phase 1: Validate and prepare all files in memory with zero disk writes */
    for (size_t i = 0U; i < n_files; ++i) {
        const mnai_stage_file_req_t *r = &reqs[i];
        prep[i].rel = r->path;
        prep[i].expected_base_explicit = (r->expected_base != NULL);
        if (r->expected_base != NULL && !mnai_expected_base_ok(r->expected_base, strlen(r->expected_base))) {
            mnai_stage_prep_free(prep, n_files); return -2;
        }
        int rc = mnai_edit_path(r->path, prep[i].sp);
        if (rc != 0) { mnai_stage_prep_free(prep, n_files); return rc; }
        for (size_t k = 0U; k < i; ++k) {
            if (strcmp(prep[k].rel, prep[i].rel) == 0 || strcmp(prep[k].sp, prep[i].sp) == 0) {
                mnai_stage_prep_free(prep, n_files); return MNAI_BAD_PROPOSAL;
            }
        }
        rc = mnai_revision_read(r->path, false, &prep[i].base, &prep[i].live_raw);
        if (rc != 0) { mnai_stage_prep_free(prep, n_files); return rc; }
        /* Screen live base for inline secrets BEFORE expected_base or edit checks to prevent secret oracles */
        if (prep[i].base.present && prep[i].live_raw != NULL &&
            mnai_has_secret_prefix((const char *)prep[i].live_raw, prep[i].base.bytes)) {
            mnai_stage_prep_free(prep, n_files); return -2;
        }
        if (prep[i].base.present) {
            mnai_file_id self_id;
            if (!mnai_file_identity(r->path, &self_id)) { mnai_stage_prep_free(prep, n_files); return MNAI_STALE; }
            for (size_t k = 0U; k < i; ++k) {
                mnai_file_id prev_id;
                if (prep[k].base.present && mnai_file_identity(prep[k].rel, &prev_id) && mnai_same_id(self_id, prev_id)) {
                    mnai_stage_prep_free(prep, n_files); return MNAI_STALE;
                }
            }
            if (!mnai_unique_target(r->path)) { mnai_stage_prep_free(prep, n_files); return MNAI_STALE; }
        }
        if (r->n_edits > 0U) {
            char applied_base[65] = {0};
            rc = mnai_apply_edits(r->path, r->edits, r->n_edits, r->expected_base, applied_base, &prep[i].content_buf);
            if (rc != 0) { mnai_stage_prep_free(prep, n_files); return rc; }
            if (!prep[i].base.present || strcmp(prep[i].base.sha, applied_base) != 0) {
                mnai_stage_prep_free(prep, n_files); return MNAI_STALE;
            }
        } else {
            if (r->content_len > MNAI_MAX_REVIEW_BYTES) { mnai_stage_prep_free(prep, n_files); return MNAI_REVIEW_LIMIT; }
            if (r->content == NULL || !mnai_utf8_ok((const uint8_t *)r->content, r->content_len) ||
                memchr(r->content, 0, r->content_len) != NULL || mnai_has_secret_prefix(r->content, r->content_len)) {
                mnai_stage_prep_free(prep, n_files); return -2;
            }
            if (!mnai_expected_base_matches(&prep[i].base, r->expected_base)) {
                mnai_stage_prep_free(prep, n_files); return MNAI_STALE;
            }
            mnai_buf_put(&prep[i].content_buf, r->content, r->content_len);
            if (prep[i].content_buf.bad) { mnai_stage_prep_free(prep, n_files); return -1; }
            if (prep[i].content_buf.d == NULL) { mnai_buf_put(&prep[i].content_buf, "", 0U); }
        }
        const char *cp = (prep[i].content_buf.d != NULL) ? prep[i].content_buf.d : "";
        size_t cn = prep[i].content_buf.n;
        mnai_sha256_hex((const uint8_t *)cp, cn, prep[i].hx);
        rc = mnai_revision_read(prep[i].sp, true, &prep[i].previous, NULL);
        if (rc != 0) { mnai_stage_prep_free(prep, n_files); return rc; }
        mnai_revision_path(r->path, prep[i].hx, prep[i].metadata);
        mnai_revision_text(&prep[i].base, prep[i].hx, prep[i].binding);
        rc = mnai_revision_binding(prep[i].metadata, prep[i].binding);
        if (rc < 0) { mnai_stage_prep_free(prep, n_files); return rc; }
        if (rc == 1 && prep[i].previous.present && strcmp(prep[i].hx, prep[i].previous.sha) == 0) {
            mnai_stage_prep_free(prep, n_files); return MNAI_BAD_PROPOSAL;
        }
    }

    size_t cp_wcnt = 0U, cp_scnt = 0U, cp_osym = 0U;
    char cp_ws_hx[65] = {0}, cp_st_hx[65] = {0}, cp_hx[65] = {0};
    bool cp_done = false;

    /* Pre-format files[] JSON (including optional diffs) and canonical decoded-path stage_receipt BEFORE publishing to disk */
    mnai_buf_t files_json, rcpt_raw;
    mnai_buf_init(&files_json); mnai_buf_init(&rcpt_raw);
    mnai_buf_puts(&rcpt_raw, "mnai.stage.receipt.v1\n");
    size_t rcpt_ord[MNAI_MAX_BATCH_ITEMS];
    for (size_t i = 0U; i < n_files; ++i) { rcpt_ord[i] = i; }
    for (size_t i = 1U; i < n_files; ++i) {
        size_t key = rcpt_ord[i], j = i;
        while (j > 0U && strcmp(prep[rcpt_ord[j - 1U]].rel, prep[key].rel) > 0) {
            rcpt_ord[j] = rcpt_ord[j - 1U];
            --j;
        }
        rcpt_ord[j] = key;
    }
    for (size_t i = 0U; i < n_files; ++i) {
        const mnai_stage_prep_t *pr = &prep[rcpt_ord[i]];
        mnai_buf_puts(&rcpt_raw, pr->rel); mnai_buf_putc(&rcpt_raw, '\t');
        mnai_buf_puts(&rcpt_raw, pr->base.present ? pr->base.sha : "absent"); mnai_buf_putc(&rcpt_raw, '\t');
        mnai_buf_puts(&rcpt_raw, pr->hx); mnai_buf_putc(&rcpt_raw, '\n');
    }
    size_t diff_rem = 32768U;
    for (size_t i = 0U; i < n_files; ++i) {
        if (i > 0U) { mnai_buf_putc(&files_json, ','); }
        const char *cp = (prep[i].content_buf.d != NULL) ? prep[i].content_buf.d : "";
        size_t cn = prep[i].content_buf.n;
        mnai_buf_puts(&files_json, "{\"status\":\"ALLOW\",\"path\":\""); mnai_buf_json_esc(&files_json, prep[i].rel, strlen(prep[i].rel));
        mnai_buf_puts(&files_json, dry_run ? "\",\"staged\":false,\"dry_run\":true,\"bytes\":" : "\",\"staged\":true,\"dry_run\":false,\"bytes\":");
        mnai_buf_u64(&files_json, (uint64_t)cn);
        mnai_buf_puts(&files_json, ",\"sha256\":\""); mnai_buf_puts(&files_json, prep[i].hx); mnai_buf_putc(&files_json, '"');
        mnai_revision_fields(&files_json, &prep[i].base, prep[i].hx);
        mnai_buf_puts(&files_json, ",\"live_untouched\":true");
        mnai_buf_puts(&files_json, prep[i].expected_base_explicit ? ",\"expected_base_checked\":true" : ",\"expected_base_checked\":false");
        if (include_diff) {
            size_t before = files_json.n;
            size_t per_budget = diff_rem / (n_files - i);
            if (mnai_append_stage_diff_json(&prep[i].base, prep[i].live_raw, cp, cn, prep[i].hx, per_budget, &files_json) != 0) {
                mnai_buf_free(&files_json); mnai_buf_free(&rcpt_raw);
                mnai_stage_prep_free(prep, n_files); return -1;
            }
            size_t spent = (files_json.n > before) ? (files_json.n - before) : 0U;
            diff_rem = (spent < diff_rem) ? (diff_rem - spent) : 0U;
        }
        mnai_buf_putc(&files_json, '}');
    }
    if (files_json.bad || rcpt_raw.bad) {
        mnai_buf_free(&files_json); mnai_buf_free(&rcpt_raw);
        mnai_stage_prep_free(prep, n_files); return -1;
    }
    char receipt_hx[65];
    mnai_sha256_hex((const uint8_t *)rcpt_raw.d, rcpt_raw.n, receipt_hx);
    mnai_buf_free(&rcpt_raw);

    /* Phase 2: Acquire stage lock once, commit all files atomically + optional single checkpoint, rollback all on failure */
    if (!dry_run) {
        if (!mnai_ensure_stage_dir()) { mnai_buf_free(&files_json); mnai_stage_prep_free(prep, n_files); return -1; }
#ifdef _WIN32
        HANDLE dirh = CreateFileW(L".mnai-stage", FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                  OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (dirh == INVALID_HANDLE_VALUE) { mnai_buf_free(&files_json); mnai_stage_prep_free(prep, n_files); return -1; }
        BY_HANDLE_FILE_INFORMATION dinfo;
        if (!GetFileInformationByHandle(dirh, &dinfo) || (dinfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
            (dinfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            CloseHandle(dirh); mnai_buf_free(&files_json); mnai_stage_prep_free(prep, n_files); return -1;
        }
        HANDLE lock = CreateFileW(L".mnai-stage\\.mnai-lock", GENERIC_WRITE, 0, NULL, CREATE_NEW,
                                  FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (lock == INVALID_HANDLE_VALUE) {
            DWORD err = GetLastError(); CloseHandle(dirh); mnai_buf_free(&files_json); mnai_stage_prep_free(prep, n_files);
            return (err == ERROR_FILE_EXISTS || err == ERROR_SHARING_VIOLATION) ? MNAI_STALE : -1;
        }
        int sfd = -1;
#else
        int lock = open(".mnai-stage", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        if (lock < 0) { mnai_buf_free(&files_json); mnai_stage_prep_free(prep, n_files); return -1; }
        if (flock(lock, LOCK_EX | LOCK_NB) != 0) { close(lock); mnai_buf_free(&files_json); mnai_stage_prep_free(prep, n_files); return MNAI_STALE; }
        if (!mnai_stage_dir_same(lock)) { close(lock); mnai_buf_free(&files_json); mnai_stage_prep_free(prep, n_files); return MNAI_STALE; }
        int sfd = lock;
        int prev_dirfd = -1;
#endif
        int rc = 0;
        uint8_t *prev_cp = NULL;
        size_t prev_cp_len = 0U;
        char prev_cp_sha[65] = {0};
        bool prev_cp_present = false, saved_prev_cp = false, published_cp = false, wrote_stx = false;
        bool any_prev = false;
#ifdef _WIN32
        if (mnai_win_stage_has_active_tx()) { rc = MNAI_STALE; }
#else
        if (mnai_stage_has_active_tx_at(lock)) { rc = MNAI_STALE; }
#endif

        /* Pre-verify every target under lock and snapshot previous staged bytes for rollback */
        for (size_t i = 0U; rc == 0 && i < n_files; ++i) {
            if (strncmp(prep[i].sp, ".mnai-stage/", 12U) != 0 || strncmp(prep[i].metadata, ".mnai-stage/", 12U) != 0) { rc = -1; break; }
#ifdef _WIN32
            rc = (prep[i].base.present && !mnai_unique_target(prep[i].rel)) ? MNAI_STALE : mnai_revision_check(prep[i].sp, true, &prep[i].previous);
#else
            const char *sp_leaf = prep[i].sp + 12U;
            rc = (prep[i].base.present && !mnai_unique_target_at(lock, prep[i].rel)) ? MNAI_STALE : mnai_stage_revision_check_at(lock, sp_leaf, &prep[i].previous);
#endif
            if (rc == 0 && prep[i].previous.present) {
#ifdef _WIN32
                prep[i].prev_raw = mnai_raw_read_nofollow(prep[i].sp, MNAI_MAX_REVIEW_BYTES, &prep[i].prev_len);
#else
                prep[i].prev_raw = mnai_stage_read_at(lock, prep[i].sp + 12U, MNAI_MAX_REVIEW_BYTES, &prep[i].prev_len);
#endif
                if (prep[i].prev_raw == NULL || prep[i].prev_len != prep[i].previous.bytes) { rc = MNAI_STALE; }
                else {
                    char phx[65]; mnai_sha256_hex(prep[i].prev_raw, prep[i].prev_len, phx);
                    if (strcmp(phx, prep[i].previous.sha) != 0) { rc = MNAI_STALE; }
                    else { any_prev = true; }
                }
            }
            if (rc == 0) { rc = mnai_revision_check(prep[i].rel, false, &prep[i].base); }
            if (rc == 0) {
#ifdef _WIN32
                int brc = mnai_revision_binding(prep[i].metadata, prep[i].binding);
#else
                int brc = mnai_stage_binding_check_at(lock, prep[i].metadata + 12U, prep[i].binding);
#endif
                if (brc < 0) { rc = brc; }
            }
        }
        if (rc == 0 && do_checkpoint) {
#ifdef _WIN32
            DWORD cpa = GetFileAttributesW(L".mnai-stage\\checkpoint.json");
            if (cpa != INVALID_FILE_ATTRIBUTES) {
                if ((cpa & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0) { rc = MNAI_CKPT_ERR; }
                else {
                    prev_cp = mnai_raw_read_nofollow(".mnai-stage/checkpoint.json", MNAI_MAX_REVIEW_BYTES, &prev_cp_len);
                    if (prev_cp == NULL) { rc = MNAI_CKPT_ERR; }
                    else { mnai_sha256_hex(prev_cp, prev_cp_len, prev_cp_sha); prev_cp_present = true; }
                }
            } else {
                DWORD cpe = GetLastError();
                if (cpe != ERROR_FILE_NOT_FOUND && cpe != ERROR_PATH_NOT_FOUND) { rc = MNAI_CKPT_ERR; }
            }
#else
            struct stat cpst;
            if (fstatat(lock, "checkpoint.json", &cpst, AT_SYMLINK_NOFOLLOW) == 0) {
                if (!S_ISREG(cpst.st_mode)) { rc = MNAI_CKPT_ERR; }
                else {
                    prev_cp = mnai_stage_read_at(lock, "checkpoint.json", MNAI_MAX_REVIEW_BYTES, &prev_cp_len);
                    if (prev_cp == NULL) { rc = MNAI_CKPT_ERR; }
                    else { mnai_sha256_hex(prev_cp, prev_cp_len, prev_cp_sha); prev_cp_present = true; }
                }
            } else if (errno != ENOENT) { rc = MNAI_CKPT_ERR; }
#endif
        }

        /* Persist previous proposals under .mnai-stage/.prev/ and write fsynced .mnai-stage-tx BEFORE modifying proposals */
        if (rc == 0 && (n_files > 1U || any_prev || prev_cp_present || do_checkpoint)) {
#ifndef _WIN32
            if (any_prev || prev_cp_present) {
                prev_dirfd = mnai_stage_open_prev_dir_at(lock);
                if (prev_dirfd < 0) { rc = -1; }
            }
#endif
            for (size_t i = 0U; rc == 0 && i < n_files; ++i) {
                if (!prep[i].previous.present) { continue; }
#ifdef _WIN32
                int sprc = mnai_win_save_prev(prep[i].sp + 12U, prep[i].prev_raw, prep[i].prev_len, dinfo.dwVolumeSerialNumber);
                if (sprc != 0) { rc = sprc; }
                else { prep[i].saved_prev_disk = true; }
#else
                int sprc = mnai_stage_publish_at(prev_dirfd, prep[i].sp + 12U, prep[i].prev_raw, prep[i].prev_len, true, NULL);
                if (sprc != 0) { rc = sprc; }
                else { prep[i].saved_prev_disk = true; }
#endif
            }
            if (rc == 0 && prev_cp_present) {
#ifdef _WIN32
                int cprc = mnai_win_save_prev("checkpoint.json", prev_cp, prev_cp_len, dinfo.dwVolumeSerialNumber);
                if (cprc != 0) { rc = cprc; }
                else { saved_prev_cp = true; }
#else
                int cprc = mnai_stage_publish_at(prev_dirfd, "checkpoint.json", prev_cp, prev_cp_len, true, NULL);
                if (cprc != 0) { rc = cprc; }
                else { saved_prev_cp = true; }
#endif
            }
            if (rc == 0) {
                mnai_buf_t stx; mnai_buf_init(&stx);
                mnai_buf_puts(&stx, "mnai.stage.tx.v1 ");
                mnai_buf_puts(&stx, receipt_hx);
                mnai_buf_putc(&stx, '\n');
                for (size_t i = 0U; i < n_files; ++i) {
                    mnai_buf_puts(&stx, prep[i].sp + 12U); mnai_buf_putc(&stx, '\t');
                    mnai_buf_puts(&stx, prep[i].metadata + 12U); mnai_buf_putc(&stx, '\t');
                    if (prep[i].previous.present) {
                        mnai_buf_puts(&stx, ".prev/"); mnai_buf_puts(&stx, prep[i].sp + 12U);
                        mnai_buf_putc(&stx, '\t'); mnai_buf_puts(&stx, prep[i].previous.sha);
                    } else {
                        mnai_buf_puts(&stx, "absent\tabsent");
                    }
                    mnai_buf_putc(&stx, '\n');
                }
                if (prev_cp_present) {
                    mnai_buf_puts(&stx, "checkpoint.json\t-\t.prev/checkpoint.json\t");
                    mnai_buf_puts(&stx, prev_cp_sha);
                    mnai_buf_putc(&stx, '\n');
                }
                if (stx.bad) { rc = -1; }
                else {
#ifdef _WIN32
                    int stx_rc = mnai_publish(".mnai-stage/.mnai-stage-tx", (const uint8_t *)stx.d, stx.n, false);
                    if (stx_rc == 0) { wrote_stx = true; }
                    else { rc = stx_rc; }
#else
                    bool stx_vis = false;
                    int stx_rc = mnai_stage_dir_same(lock) ? mnai_stage_publish_at(lock, ".mnai-stage-tx", (const uint8_t *)stx.d, stx.n, false, &stx_vis) : MNAI_STALE;
                    if (stx_rc == 0) {
                        wrote_stx = true;
                    } else {
                        if (stx_vis) { wrote_stx = true; }
                        rc = stx_rc;
                    }
#endif
                }
                mnai_buf_free(&stx);
            }
        }

        /* Publish all metadata bindings and staged proposals */
        for (size_t i = 0U; rc == 0 && i < n_files; ++i) {
#ifdef _WIN32
            int brc = mnai_revision_binding(prep[i].metadata, prep[i].binding);
            if (brc == 1) {
                rc = mnai_publish(prep[i].metadata, (const uint8_t *)prep[i].binding, strlen(prep[i].binding), false);
                if (rc == 0) { prep[i].wrote_meta = true; }
            } else if (brc != 0) { rc = brc; }
            if (rc == 0) {
                const char *cp = (prep[i].content_buf.d != NULL) ? prep[i].content_buf.d : "";
                rc = mnai_publish(prep[i].sp, (const uint8_t *)cp, prep[i].content_buf.n, prep[i].previous.present);
                if (rc == 0) { prep[i].published_stage = true; }
            }
#else
            const char *sp_leaf = prep[i].sp + 12U;
            const char *meta_leaf = prep[i].metadata + 12U;
            int brc = mnai_stage_binding_check_at(lock, meta_leaf, prep[i].binding);
            if (brc == 1) {
                bool mvis = false;
                rc = mnai_stage_dir_same(lock) ? mnai_stage_publish_at(lock, meta_leaf, (const uint8_t *)prep[i].binding, strlen(prep[i].binding), false, &mvis) : MNAI_STALE;
                if (mvis) { prep[i].wrote_meta = true; }
            } else if (brc != 0) { rc = brc; }
            if (rc == 0) {
                bool svis = false;
                const char *cp = (prep[i].content_buf.d != NULL) ? prep[i].content_buf.d : "";
                rc = mnai_stage_dir_same(lock) ? mnai_stage_publish_at(lock, sp_leaf, (const uint8_t *)cp, prep[i].content_buf.n, prep[i].previous.present, &svis) : MNAI_STALE;
                if (svis) { prep[i].published_stage = true; }
            }
#endif
        }

        /* Re-verify all live files and stage dir identity under lock */
        for (size_t i = 0U; rc == 0 && i < n_files; ++i) {
            mnai_revision_t live_after = {0};
            int arc = mnai_revision_read(prep[i].rel, false, &live_after, NULL);
            if (arc != 0 || live_after.present != prep[i].base.present ||
                (prep[i].base.present && (live_after.bytes != prep[i].base.bytes || strcmp(live_after.sha, prep[i].base.sha) != 0))) {
                rc = MNAI_STALE;
            }
        }
#ifndef _WIN32
        if (rc == 0 && !mnai_stage_dir_same(lock)) { rc = MNAI_STALE; }
#endif

        /* Optional single atomic checkpoint covering all staged files */
        if (rc == 0 && do_checkpoint) {
            size_t wcnt = 0U, scnt = 0U, osym1 = 0U, osym2 = 0U;
            mnai_buf_t cf, confirm;
            int c1 = mnai_snapshot_ex(&cf, &wcnt, &scnt, cp_ws_hx, cp_st_hx, "", NULL, false, &osym1, NULL, sfd, true);
            if (c1 != 0) { rc = MNAI_CKPT_ERR; }
            else {
                int c2 = mnai_snapshot_ex(&confirm, &wcnt, &scnt, cp_ws_hx, cp_st_hx, "", NULL, false, &osym2, NULL, sfd, true);
                if (c2 != 0) { mnai_buf_free(&cf); rc = MNAI_CKPT_ERR; }
                else {
                    bool stable = cf.n == confirm.n && osym1 == osym2 && memcmp(cf.d, confirm.d, cf.n) == 0;
                    mnai_buf_free(&confirm);
                    int wrc = -1;
                    if (stable) {
#ifdef _WIN32
                        wrc = mnai_publish(".mnai-stage/checkpoint.json", (const uint8_t *)cf.d, cf.n, true);
                        if (wrc == 0) { published_cp = true; }
#else
                        bool cp_vis = false;
                        wrc = mnai_stage_dir_same(lock) ? mnai_stage_publish_at(lock, "checkpoint.json", (const uint8_t *)cf.d, cf.n, true, &cp_vis) : -1;
                        if (cp_vis) { published_cp = true; }
                        if (wrc == 0 && !mnai_stage_dir_same(lock)) { wrc = -1; }
#endif
                    }
                    if (wrc != 0) { mnai_buf_free(&cf); rc = (wrc == MNAI_CLEANUP_ERR) ? MNAI_CLEANUP_ERR : MNAI_CKPT_ERR; }
                    else {
                        mnai_sha256_hex((const uint8_t *)cf.d, cf.n, cp_hx);
                        mnai_buf_free(&cf);
                        cp_wcnt = wcnt; cp_scnt = scnt; cp_osym = osym1; cp_done = true;
                    }
                }
            }
        }

        if (rc != 0) {
            bool rb_ok = (rc != MNAI_CLEANUP_ERR);
            if (published_cp) {
#ifdef _WIN32
                if (prev_cp_present && saved_prev_cp) {
                    if (!mnai_win_restore_prev("checkpoint.json", ".mnai-stage/checkpoint.json", prev_cp_sha, prev_cp_len)) { rb_ok = false; }
                } else {
                    if (!DeleteFileW(L".mnai-stage\\checkpoint.json") && GetLastError() != ERROR_FILE_NOT_FOUND) { rb_ok = false; }
                }
#else
                if (prev_cp_present && saved_prev_cp) {
                    if (!mnai_stage_restore_prev_at(lock, prev_dirfd, "checkpoint.json", prev_cp_sha, prev_cp_len)) { rb_ok = false; }
                } else {
                    if (unlinkat(lock, "checkpoint.json", 0) != 0 && errno != ENOENT) { rb_ok = false; }
                }
#endif
            } else if (saved_prev_cp) {
#ifdef _WIN32
                if (!mnai_win_unlink_prev("checkpoint.json")) { rb_ok = false; }
#else
                if (!mnai_stage_unlink_prev_at(prev_dirfd, "checkpoint.json")) { rb_ok = false; }
#endif
            }
            for (size_t i = n_files; i > 0U; --i) {
                size_t k = i - 1U;
                if (prep[k].published_stage) {
#ifdef _WIN32
                    if (prep[k].previous.present && prep[k].saved_prev_disk) {
                        if (!mnai_win_restore_prev(prep[k].sp + 12U, prep[k].sp, prep[k].previous.sha, prep[k].prev_len)) { rb_ok = false; }
                    } else {
                        wchar_t wsp[1024];
                        if (!mnai_u8_to_w(prep[k].sp, wsp, 1024U) || (!DeleteFileW(wsp) && GetLastError() != ERROR_FILE_NOT_FOUND)) { rb_ok = false; }
                    }
#else
                    if (prep[k].previous.present && prep[k].saved_prev_disk) {
                        if (!mnai_stage_restore_prev_at(lock, prev_dirfd, prep[k].sp + 12U, prep[k].previous.sha, prep[k].prev_len)) { rb_ok = false; }
                    } else {
                        if (unlinkat(lock, prep[k].sp + 12U, 0) != 0 && errno != ENOENT) { rb_ok = false; }
                    }
#endif
                } else if (prep[k].saved_prev_disk) {
#ifdef _WIN32
                    if (!mnai_win_unlink_prev(prep[k].sp + 12U)) { rb_ok = false; }
#else
                    if (!mnai_stage_unlink_prev_at(prev_dirfd, prep[k].sp + 12U)) { rb_ok = false; }
#endif
                }
                if (prep[k].wrote_meta) {
#ifdef _WIN32
                    wchar_t wmp[1024];
                    if (!mnai_u8_to_w(prep[k].metadata, wmp, 1024U) || (!DeleteFileW(wmp) && GetLastError() != ERROR_FILE_NOT_FOUND)) { rb_ok = false; }
#else
                    if (unlinkat(lock, prep[k].metadata + 12U, 0) != 0 && errno != ENOENT) { rb_ok = false; }
#endif
                }
            }
            if (rb_ok && wrote_stx) {
#ifdef _WIN32
                if (!DeleteFileW(L".mnai-stage\\.mnai-stage-tx") && GetLastError() != ERROR_FILE_NOT_FOUND) { rb_ok = false; }
#else
                if (unlinkat(lock, ".mnai-stage-tx", 0) != 0 && errno != ENOENT) { rb_ok = false; }
#endif
            }
#ifndef _WIN32
            if (fsync(lock) != 0 && errno != EINVAL) { rb_ok = false; }
#endif
            if (!rb_ok) { rc = MNAI_CLEANUP_ERR; }
        } else {
            bool clean_ok = true;
            if (saved_prev_cp) {
#ifdef _WIN32
                if (!mnai_win_unlink_prev("checkpoint.json")) { clean_ok = false; }
#else
                if (!mnai_stage_unlink_prev_at(prev_dirfd, "checkpoint.json")) { clean_ok = false; }
#endif
            }
            for (size_t i = 0U; i < n_files; ++i) {
                if (!prep[i].saved_prev_disk) { continue; }
#ifdef _WIN32
                if (!mnai_win_unlink_prev(prep[i].sp + 12U)) { clean_ok = false; }
#else
                if (!mnai_stage_unlink_prev_at(prev_dirfd, prep[i].sp + 12U)) { clean_ok = false; }
#endif
            }
            if (clean_ok && wrote_stx) {
#ifdef _WIN32
                if (!DeleteFileW(L".mnai-stage\\.mnai-stage-tx")) { clean_ok = false; }
#else
                if (unlinkat(lock, ".mnai-stage-tx", 0) != 0 || (fsync(lock) != 0 && errno != EINVAL)) { clean_ok = false; }
#endif
            }
            if (!clean_ok) { rc = MNAI_CLEANUP_ERR; }
        }
        free(prev_cp);
#ifdef _WIN32
        (void)CloseHandle(lock);
        (void)CloseHandle(dirh);
#else
        if (prev_dirfd >= 0) { (void)close(prev_dirfd); }
        (void)close(lock);
#endif
        if (rc != 0) { mnai_buf_free(&files_json); mnai_stage_prep_free(prep, n_files); return rc; }
    }

    (void)cp_osym;
    mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"batch\":true,\"file_count\":"); mnai_buf_u64(jb, (uint64_t)n_files);
    mnai_buf_puts(jb, dry_run ? ",\"staged\":false,\"dry_run\":true" : ",\"staged\":true,\"dry_run\":false");
    mnai_buf_puts(jb, ",\"live_untouched\":true,\"stage_receipt\":\""); mnai_buf_puts(jb, receipt_hx);
    mnai_buf_puts(jb, "\",\"files\":[");
    mnai_buf_put(jb, files_json.d, files_json.n);
    mnai_buf_free(&files_json);
    mnai_buf_putc(jb, ']');
    if (do_checkpoint) {
        if (cp_done) {
            mnai_buf_puts(jb, ",\"checkpoint_recorded\":true,\"checkpoint_path\":\".mnai-stage/checkpoint.json\",\"checkpoint_sha256\":\"");
            mnai_buf_puts(jb, cp_hx);
            mnai_buf_puts(jb, "\",\"staged_count\":"); mnai_buf_u64(jb, (uint64_t)cp_scnt);
            mnai_buf_puts(jb, ",\"checkpoint\":{\"recorded\":true,\"workspace_files\":"); mnai_buf_u64(jb, (uint64_t)cp_wcnt);
            mnai_buf_puts(jb, ",\"workspace_sha256\":\""); mnai_buf_puts(jb, cp_ws_hx);
            mnai_buf_puts(jb, "\",\"staged_count\":"); mnai_buf_u64(jb, (uint64_t)cp_scnt);
            mnai_buf_puts(jb, ",\"staged_sha256\":\""); mnai_buf_puts(jb, cp_st_hx);
            mnai_buf_puts(jb, "\",\"checkpoint_path\":\".mnai-stage/checkpoint.json\",\"checkpoint_sha256\":\"");
            mnai_buf_puts(jb, cp_hx); mnai_buf_puts(jb, "\"}");
        } else {
            mnai_buf_puts(jb, ",\"checkpoint_recorded\":false");
        }
    }
    mnai_buf_putc(jb, '}');
    mnai_stage_prep_free(prep, n_files);
    return jb->bad ? -1 : 0;
}

static int mnai_op_guard(const char *rel, mnai_buf_t *jb, int *out_exit) {
    if (mnai_is_escape_only(rel) || mnai_is_internal_rel(rel) || mnai_has_symlink(rel)) { *out_exit = 2; return -2; }
    bool sec_rel = mnai_has_secret_prefix(rel, strlen(rel));
    if (mnai_is_path_denied(rel) || sec_rel) {
        *out_exit = 2;
        if (jb != NULL) {
            const char *out_rel = sec_rel ? "[REDACTED]" : rel;
            mnai_buf_puts(jb, "{\"status\":\"BLOCKED\",\"verdict\":\"BLOCKED\",\"clean\":false,\"reason\":\"denied_path\",\"path\":\"");
            mnai_buf_json_esc(jb, out_rel, strlen(out_rel)); mnai_buf_puts(jb, "\"}");
        }
        return 0;
    }
    mnai_sfile_t sf;
    if (mnai_sopen(rel, MNAI_PAYLOAD_MAX, &sf) != 0) { *out_exit = 1; return -1; }
    uint8_t *chunk = (uint8_t *)malloc(65536U);
    if (chunk == NULL) { (void)mnai_sclose_ok(&sf); *out_exit = 1; return -1; }
    mnai_sha_ctx_t sha; mnai_sha_init(&sha);
    mnai_buf_t lbuf; mnai_buf_init(&lbuf);
    bool dirty = false, in_pem = false, ok = true;
    uint64_t line_no = 0ULL;
    mnai_sec_info_t sinfo; memset(&sinfo, 0, sizeof(sinfo));
    for (;;) {
        size_t rd = 0U;
        if (mnai_sread(&sf, chunk, 65536U, &rd) != 0) { ok = false; break; }
        if (rd == 0U) { break; }
        mnai_sha_update(&sha, chunk, rd);
        size_t pos = 0U;
        while (pos < rd) {
            uint8_t *nl = (uint8_t *)memchr(chunk + pos, '\n', rd - pos);
            size_t e = (nl != NULL) ? (size_t)(nl - chunk) : rd;
            size_t seg = e - pos;
            if (lbuf.n == 0U && nl != NULL) {
                ++line_no;
                mnai_redact_line_ex((const char *)(chunk + pos), seg + 1U, line_no, &in_pem, &dirty, &sinfo, NULL);
                pos = e + 1U;
            } else {
                if (seg > 0U) { mnai_buf_put(&lbuf, chunk + pos, seg); }
                if (lbuf.bad) { ok = false; break; }
                if (nl != NULL) {
                    mnai_buf_putc(&lbuf, '\n');
                    if (lbuf.bad) { ok = false; break; }
                    ++line_no;
                    mnai_redact_line_ex(lbuf.d, lbuf.n, line_no, &in_pem, &dirty, &sinfo, NULL);
                    lbuf.n = 0U; lbuf.d[0] = '\0';
                    pos = e + 1U;
                } else {
                    if (lbuf.n >= 65536U) {
                        uint64_t cur_ln = line_no + 1ULL;
                        mnai_redact_line_ex(lbuf.d, lbuf.n, cur_ln, &in_pem, &dirty, &sinfo, NULL);
                        memmove(lbuf.d, lbuf.d + (lbuf.n - 32U), 32U);
                        lbuf.n = 32U; lbuf.d[32] = '\0';
                    }
                    pos = e;
                }
            }
        }
        if (!ok) { break; }
    }
    if (ok && lbuf.n > 0U) {
        ++line_no;
        mnai_redact_line_ex(lbuf.d, lbuf.n, line_no, &in_pem, &dirty, &sinfo, NULL);
    }
    bool closed_ok = mnai_sclose_ok(&sf);
    free(chunk); mnai_buf_free(&lbuf);
    if (!ok || !closed_ok) { *out_exit = 1; return -1; }
    char hx[65]; mnai_sha_final_hex(&sha, hx);
    *out_exit = dirty ? 2 : 0;
    if (jb != NULL) {
        mnai_buf_puts(jb, dirty ? "{\"status\":\"BLOCKED\",\"verdict\":\"BLOCKED\",\"clean\":false,\"reason\":\"secret_detected\",\"path\":\"" : "{\"status\":\"ALLOW\",\"verdict\":\"CLEAN\",\"clean\":true,\"path\":\"");
        mnai_buf_json_esc(jb, rel, strlen(rel));
        mnai_buf_puts(jb, "\",\"sha256\":\""); mnai_buf_puts(jb, hx); mnai_buf_putc(jb, '"');
        if (dirty) { mnai_append_sec_meta(jb, &sinfo); }
        mnai_buf_putc(jb, '}');
    }
    return 0;
}

static int mnai_op_guard_batch(const char *const *paths, size_t n_paths, mnai_buf_t *jb, int *out_exit) {
    if (paths == NULL || n_paths == 0U || n_paths > MNAI_MAX_BATCH_ITEMS) { *out_exit = 2; return -2; }
    mnai_buf_t results; mnai_buf_init(&results);
    size_t clean_cnt = 0U, blocked_cnt = 0U, err_cnt = 0U;
    for (size_t i = 0U; i < n_paths; ++i) {
        const char *p = paths[i];
        mnai_buf_t one; mnai_buf_init(&one);
        int gex = 2;
        int rc = mnai_op_guard(p, &one, &gex);
        if (i > 0U) { mnai_buf_putc(&results, ','); }
        if (rc == 0 && one.d != NULL && !one.bad) {
            mnai_buf_put(&results, one.d, one.n);
            if (gex == 0) { ++clean_cnt; } else { ++blocked_cnt; }
        } else if (rc == -2) {
            bool sec_rel = mnai_has_secret_prefix(p, strlen(p));
            const char *out_rel = sec_rel ? "[REDACTED]" : p;
            mnai_buf_puts(&results, "{\"status\":\"BLOCKED\",\"verdict\":\"BLOCKED\",\"clean\":false,\"reason\":\"denied_path\",\"path\":\"");
            mnai_buf_json_esc(&results, out_rel, strlen(out_rel));
            mnai_buf_puts(&results, "\"}");
            ++blocked_cnt;
        } else {
            mnai_buf_puts(&results, "{\"status\":\"ERROR\",\"verdict\":\"ERROR\",\"clean\":false,\"reason\":\"IO_OR_NOT_FOUND\",\"path\":\"");
            mnai_buf_json_esc(&results, p, strlen(p));
            mnai_buf_puts(&results, "\"}");
            ++err_cnt;
        }
        mnai_buf_free(&one);
    }
    if (results.bad) { mnai_buf_free(&results); *out_exit = 1; return -1; }
    *out_exit = (blocked_cnt > 0U) ? 2 : (err_cnt > 0U ? 1 : 0);
    if (jb != NULL) {
        mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"batch\":true,\"count\":"); mnai_buf_u64(jb, (uint64_t)n_paths);
        mnai_buf_puts(jb, ",\"clean_count\":"); mnai_buf_u64(jb, (uint64_t)clean_cnt);
        mnai_buf_puts(jb, ",\"blocked_count\":"); mnai_buf_u64(jb, (uint64_t)blocked_cnt);
        mnai_buf_puts(jb, ",\"error_count\":"); mnai_buf_u64(jb, (uint64_t)err_cnt);
        mnai_buf_puts(jb, ",\"results\":["); mnai_buf_put(jb, results.d, results.n); mnai_buf_puts(jb, "]}");
    }
    mnai_buf_free(&results);
    return (jb != NULL && jb->bad) ? -1 : 0;
}

/* =========================================================================
 * Lossless diagnostic-lines-v1 & Bounded ASan/UBSan Trace Reducer
 * ========================================================================= */
typedef struct {
    const char *raw;
    size_t rlen;
    uint64_t hash;
    size_t *lines;
    size_t line_n;
    size_t line_cap;
    int severity; /* 2=error, 1=warning, 0=other */
} mnai_dgrp_t;

static int mnai_diag_classify_jval(const mnai_jval_t *v) {
    if (v == NULL || v->type != MNAI_JOBJ) { return 0; }
    const mnai_jval_t *lvl = mnai_jobj_get(v, "level");
    if (lvl == NULL) {
        const mnai_jval_t *msg = mnai_jobj_get(v, "message");
        if (msg != NULL && msg->type == MNAI_JOBJ) { lvl = mnai_jobj_get(msg, "level"); }
    }
    if (lvl == NULL) { lvl = mnai_jobj_get(v, "severity"); }
    if (lvl != NULL && lvl->type == MNAI_JSTR && lvl->s != NULL) {
        if (mnai_contains_ci(lvl->s, lvl->n, "error", 5U) || mnai_contains_ci(lvl->s, lvl->n, "fatal", 5U)) { return 2; }
        if (mnai_contains_ci(lvl->s, lvl->n, "warn", 4U)) { return 1; }
    }
    return 0;
}
static int mnai_diag_build_packet(const char *src, size_t slen, mnai_buf_t *out_after, char out_sha[65], size_t *out_cnt, size_t *out_uniq, size_t *out_err_g, size_t *out_warn_g, bool *out_grouped) {
    if (src == NULL || slen == 0U || slen > MNAI_MAX_DIAG_BYTES || memchr(src, 0, slen) != NULL || !mnai_utf8_ok((const uint8_t *)src, slen)) { return -2; }
    if (mnai_has_secret_prefix(src, slen)) { return -2; }
    bool has_crlf = false;
    for (size_t i = 0U; i + 1U < slen; ++i) { if (src[i] == '\r' && src[i + 1U] == '\n') { has_crlf = true; break; } }
    const char *eol = has_crlf ? "\r\n" : "\n";
    size_t eol_n = has_crlf ? 2U : 1U;
    bool final_eol = (slen >= eol_n && memcmp(src + slen - eol_n, eol, eol_n) == 0);
    size_t body_n = final_eol ? (slen - eol_n) : slen;
    if (body_n == 0U) { return -2; }

    mnai_dgrp_t *grps = NULL;
    size_t gn = 0U, gcap = 0U;
    size_t *slots = NULL, scap = 0U;
    size_t line_cnt = 0U, err_g = 0U, warn_g = 0U;
    bool ok = true;

    size_t pos = 0U;
    for (;;) {
        size_t e = pos;
        if (has_crlf) {
            while (e + 1U < body_n && !(src[e] == '\r' && src[e + 1U] == '\n')) { ++e; }
            if (!(e + 1U < body_n && src[e] == '\r' && src[e + 1U] == '\n')) { e = body_n; }
        } else {
            while (e < body_n && src[e] != '\n') { ++e; }
        }
        size_t lln = e - pos;
        ++line_cnt;
        if (line_cnt > MNAI_MAX_DIAG_LINES) { ok = false; break; }
        const char *lptr = src + pos;
        uint64_t h = mnai_fnv1a(lptr, lln);

        if (scap == 0U || (gn + 1U) * 2U > scap) {
            size_t nsc = (scap == 0U) ? 256U : (scap * 2U);
            size_t *ns = (size_t *)calloc(nsc, sizeof(size_t));
            if (ns == NULL) { ok = false; break; }
            size_t mk = nsc - 1U;
            for (size_t gi = 0U; gi < gn; ++gi) {
                size_t p = (size_t)(grps[gi].hash & (uint64_t)mk);
                while (ns[p] != 0U) { p = (p + 1U) & mk; }
                ns[p] = gi + 1U;
            }
            free(slots); slots = ns; scap = nsc;
        }
        size_t mk = scap - 1U;
        size_t sp = (size_t)(h & (uint64_t)mk);
        size_t found = SIZE_MAX;
        while (slots[sp] != 0U) {
            size_t idx = slots[sp] - 1U;
            if (grps[idx].hash == h && grps[idx].rlen == lln && (lln == 0U || memcmp(grps[idx].raw, lptr, lln) == 0)) {
                found = idx; break;
            }
            sp = (sp + 1U) & mk;
        }
        if (found == SIZE_MAX) {
            mnai_jval_t *jv = mnai_json_parse_ex(lptr, lln, false, true, 32U);
            if (jv == NULL || mnai_jval_has_secret(jv)) { mnai_jval_free(jv); ok = false; break; }
            int sev = mnai_diag_classify_jval(jv);
            mnai_jval_free(jv);
            if (gn == gcap) {
                size_t ngc = (gcap == 0U) ? 64U : (gcap * 2U);
                mnai_dgrp_t *ng = (mnai_dgrp_t *)realloc(grps, ngc * sizeof(mnai_dgrp_t));
                if (ng == NULL) { ok = false; break; }
                grps = ng; gcap = ngc;
            }
            grps[gn].raw = lptr; grps[gn].rlen = lln; grps[gn].hash = h;
            grps[gn].lines = (size_t *)malloc(4U * sizeof(size_t));
            if (grps[gn].lines == NULL) { ok = false; break; }
            grps[gn].lines[0] = line_cnt; grps[gn].line_n = 1U; grps[gn].line_cap = 4U;
            grps[gn].severity = sev;
            if (sev == 2) { ++err_g; } else if (sev == 1) { ++warn_g; }
            slots[sp] = gn + 1U;
            ++gn;
        } else {
            mnai_dgrp_t *g = &grps[found];
            if (g->line_n == g->line_cap) {
                size_t nlc = g->line_cap * 2U;
                size_t *nl = (size_t *)realloc(g->lines, nlc * sizeof(size_t));
                if (nl == NULL) { ok = false; break; }
                g->lines = nl; g->line_cap = nlc;
            }
            g->lines[g->line_n++] = line_cnt;
        }
        if (e >= body_n) { break; }
        pos = e + eol_n;
    }
    free(slots);
    if (!ok || line_cnt == 0U) {
        for (size_t i = 0U; i < gn; ++i) { free(grps[i].lines); }
        free(grps); return -2;
    }
    mnai_sha256_hex((const uint8_t *)src, slen, out_sha);
    mnai_buf_t packed; mnai_buf_init(&packed);
    mnai_buf_puts(&packed, "{\"format\":\"diagnostic-lines-v1\",\"count\":"); mnai_buf_u64(&packed, (uint64_t)line_cnt);
    mnai_buf_puts(&packed, ",\"eol\":\""); mnai_buf_json_esc(&packed, eol, eol_n);
    mnai_buf_puts(&packed, final_eol ? "\",\"final_eol\":true,\"groups\":[" : "\",\"final_eol\":false,\"groups\":[");
    for (size_t i = 0U; i < gn; ++i) {
        if (i > 0U) { mnai_buf_putc(&packed, ','); }
        mnai_buf_puts(&packed, "{\"lines\":[");
        for (size_t k = 0U; k < grps[i].line_n; ++k) {
            if (k > 0U) { mnai_buf_putc(&packed, ','); }
            mnai_buf_u64(&packed, (uint64_t)grps[i].lines[k]);
        }
        mnai_buf_puts(&packed, "],\"json\":\"");
        mnai_buf_json_esc(&packed, grps[i].raw, grps[i].rlen);
        mnai_buf_puts(&packed, "\"}");
    }
    mnai_buf_puts(&packed, "]}");
    for (size_t i = 0U; i < gn; ++i) { free(grps[i].lines); }
    free(grps);
    if (packed.bad) { mnai_buf_free(&packed); return -1; }
    *out_cnt = line_cnt; *out_uniq = gn; *out_err_g = err_g; *out_warn_g = warn_g;
    if (packed.n >= slen) {
        mnai_buf_free(&packed);
        *out_grouped = false;
        mnai_buf_put(out_after, src, slen);
    } else {
        *out_grouped = true;
        mnai_buf_put(out_after, packed.d, packed.n);
        mnai_buf_free(&packed);
    }
    return out_after->bad ? -1 : 0;
}
static int mnai_op_diag_summarize(const char *src, size_t slen, mnai_buf_t *jb) {
    mnai_buf_t after; mnai_buf_init(&after);
    char hx[65]; size_t cnt = 0U, uniq = 0U, err_g = 0U, warn_g = 0U; bool grouped = false;
    int rc = mnai_diag_build_packet(src, slen, &after, hx, &cnt, &uniq, &err_g, &warn_g, &grouped);
    if (rc != 0) { mnai_buf_free(&after); return rc; }
    mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"format\":\"diagnostic-lines-v1\",\"sha256\":\""); mnai_buf_puts(jb, hx);
    mnai_buf_puts(jb, "\",\"count\":"); mnai_buf_u64(jb, (uint64_t)cnt);
    mnai_buf_puts(jb, ",\"unique\":"); mnai_buf_u64(jb, (uint64_t)uniq);
    mnai_buf_puts(jb, ",\"error_groups\":"); mnai_buf_u64(jb, (uint64_t)err_g);
    mnai_buf_puts(jb, ",\"warning_groups\":"); mnai_buf_u64(jb, (uint64_t)warn_g);
    mnai_buf_puts(jb, ",\"raw_bytes\":"); mnai_buf_u64(jb, (uint64_t)slen);
    mnai_buf_puts(jb, ",\"reduced_bytes\":"); mnai_buf_u64(jb, (uint64_t)after.n);
    mnai_buf_puts(jb, grouped ? ",\"mode\":\"grouped\",\"after\":\"" : ",\"mode\":\"raw\",\"after\":\"");
    mnai_buf_json_esc(jb, after.d != NULL ? after.d : "", after.n);
    mnai_buf_puts(jb, "\"}");
    mnai_buf_free(&after);
    return jb->bad ? -1 : 0;
}

/* Forward declaration for host-path scrubber shared with sanitizer */
static bool mnai_tok_is_abs_path(const char *t, size_t n);
static char *mnai_strip_abs_paths_str(const char *s, size_t n);

typedef struct {
    char *code;
    uint64_t total;
    uint64_t errors;
    uint64_t warnings;
    uint64_t notes;
    uint64_t files;
} mnai_cd_code_t;
typedef struct {
    char *path;
    uint64_t total;
    uint64_t errors;
    uint64_t warnings;
    uint64_t notes;
} mnai_cd_file_t;
typedef struct {
    int sev; /* 2=error, 1=warning, 0=note */
    char *code;
    char *msg;
    uint64_t count;
    uint64_t files;
    char *samples[4];
    size_t sample_n;
} mnai_cd_grp_t;

static int mnai_cmp_cd_code(const void *a, const void *b) {
    const mnai_cd_code_t *ca = (const mnai_cd_code_t *)a, *cb = (const mnai_cd_code_t *)b;
    if (ca->total != cb->total) { return (ca->total > cb->total) ? -1 : 1; }
    return strcmp(ca->code, cb->code);
}
static int mnai_cmp_cd_file(const void *a, const void *b) {
    const mnai_cd_file_t *fa = (const mnai_cd_file_t *)a, *fb = (const mnai_cd_file_t *)b;
    if (fa->total != fb->total) { return (fa->total > fb->total) ? -1 : 1; }
    return strcmp(fa->path, fb->path);
}
static int mnai_cmp_cd_grp(const void *a, const void *b) {
    const mnai_cd_grp_t *ga = (const mnai_cd_grp_t *)a, *gb = (const mnai_cd_grp_t *)b;
    if (ga->sev != gb->sev) { return (ga->sev > gb->sev) ? -1 : 1; }
    if (ga->count != gb->count) { return (ga->count > gb->count) ? -1 : 1; }
    int cc = strcmp(ga->code, gb->code);
    if (cc != 0) { return cc; }
    return strcmp(ga->msg, gb->msg);
}
static void mnai_strip_ansi(const char *s, size_t n, mnai_buf_t *out) {
    out->n = 0U;
    if (out->d != NULL) { out->d[0] = '\0'; }
    for (size_t i = 0U; i < n;) {
        if ((unsigned char)s[i] == 0x1BU && i + 1U < n && s[i + 1U] == '[') {
            i += 2U;
            while (i < n && !((s[i] >= '@' && s[i] <= '~'))) { ++i; }
            if (i < n) { ++i; }
        } else {
            mnai_buf_putc(out, s[i++]);
        }
    }
    if (out->d == NULL && !out->bad) { mnai_buf_put(out, "", 0U); }
}
static void mnai_diag_norm_path(const char *raw, size_t rlen, char out[256]) {
    while (rlen > 0U && (raw[0] == ' ' || raw[0] == '\t' || raw[0] == '"' || raw[0] == '\'')) { ++raw; --rlen; }
    while (rlen > 0U && (raw[rlen - 1U] == ' ' || raw[rlen - 1U] == '\t' || raw[rlen - 1U] == '"' || raw[rlen - 1U] == '\'')) { --rlen; }
    char tmp[512];
    size_t tn = (rlen < sizeof(tmp) - 1U) ? rlen : (sizeof(tmp) - 1U);
    while (tn > 0U && tn < rlen && ((unsigned char)raw[tn] & 0xC0U) == 0x80U) { --tn; }
    for (size_t i = 0U; i < tn; ++i) { tmp[i] = (raw[i] == '\\') ? '/' : raw[i]; }
    tmp[tn] = '\0';
    const char *p = tmp;
    size_t pn = tn;
    while (pn >= 2U && p[0] == '.' && p[1] == '/') { p += 2; pn -= 2U; }
    if (mnai_tok_is_abs_path(p, pn)) {
        static const char *const roots[] = {
            "/src/", "/include/", "/lib/", "/tests/", "/test/", "/pkg/", "/cmd/", "/crates/", "/app/", "/internal/", "/modules/"
        };
        const char *best = NULL;
        for (size_t ri = 0U; ri < sizeof(roots) / sizeof(roots[0]); ++ri) {
            size_t rl = strlen(roots[ri]);
            const char *scan = p;
            const char *pend = p + pn;
            while ((size_t)(pend - scan) >= rl) {
                const char *hit = mnai_memmem(scan, (size_t)(pend - scan), roots[ri], rl);
                if (hit == NULL) { break; }
                if (best == NULL || hit > best) { best = hit; }
                scan = hit + 1;
            }
        }
        if (best != NULL) {
            size_t off = (size_t)((best + 1) - p);
            p += off; pn -= off;
        } else {
            const char *sl = strrchr(p, '/');
            if (sl != NULL && sl[1] != '\0') { pn = strlen(sl + 1); p = sl + 1; }
        }
    }
    if (pn > 255U) {
        p += (pn - 255U);
        pn = 255U;
        while (pn > 0U && ((unsigned char)p[0] & 0xC0U) == 0x80U) { ++p; --pn; }
    }
    memcpy(out, p, pn); out[pn] = '\0';
}
static bool mnai_parse_sev_after_loc(const char *s, size_t n, int *out_sev, char out_code[96], const char **out_msg, size_t *out_mlen) {
    while (n > 0U && (*s == ' ' || *s == '\t')) { ++s; --n; }
    out_code[0] = '\0';
    int sev = -1;
    size_t adv = 0U;
    if (n >= 11U && mnai_seg_eq_ci(s, 11U, "fatal error")) { sev = 2; adv = 11U; }
    else if (n >= 5U && mnai_seg_eq_ci(s, 5U, "error")) { sev = 2; adv = 5U; }
    else if (n >= 7U && mnai_seg_eq_ci(s, 7U, "warning")) { sev = 1; adv = 7U; }
    else if (n >= 4U && mnai_seg_eq_ci(s, 4U, "note")) { sev = 0; adv = 4U; }
    else if (n >= 4U && mnai_seg_eq_ci(s, 4U, "help")) { sev = 0; adv = 4U; }
    if (sev >= 0) {
        s += adv; n -= adv;
        if (n > 0U && s[0] == '[') {
            const char *rb = (const char *)memchr(s + 1, ']', n - 1U);
            if (rb != NULL && rb > s + 1 && (size_t)(rb - (s + 1)) < 95U) {
                size_t cl = (size_t)(rb - (s + 1));
                memcpy(out_code, s + 1, cl); out_code[cl] = '\0';
                n -= (size_t)((rb + 1) - s); s = rb + 1;
            }
        }
        while (n > 0U && (*s == ' ' || *s == '\t')) { ++s; --n; }
        /* Optional MSVC / tsc code token right before ':' (e.g., error TS2322:, warning C4100:) */
        if (out_code[0] == '\0' && n > 2U && s[0] != ':') {
            size_t ce = 0U;
            while (ce < n && s[ce] != ':' && s[ce] != ' ' && s[ce] != '\t' && ce < 32U) { ++ce; }
            if (ce >= 2U && ce < n && s[ce] == ':') {
                bool code_ok = true;
                for (size_t k = 0U; k < ce; ++k) {
                    unsigned char uc = (unsigned char)s[k];
                    if (!mnai_is_word_ch((char)uc) && uc != '-') { code_ok = false; break; }
                }
                if (code_ok) {
                    memcpy(out_code, s, ce); out_code[ce] = '\0';
                    s += ce; n -= ce;
                }
            }
        }
        if (n == 0U || s[0] != ':') { return false; }
        ++s; --n;
        while (n > 0U && (*s == ' ' || *s == '\t')) { ++s; --n; }
        *out_sev = sev; *out_msg = s; *out_mlen = n;
        return true;
    }
    /* Ruff / flake8 style: "F401 ..." or "E501 ..." or "W291 ..." */
    if (n >= 5U && (s[0] == 'E' || s[0] == 'F' || s[0] == 'W') &&
        s[1] >= '0' && s[1] <= '9' && s[2] >= '0' && s[2] <= '9' && s[3] >= '0' && s[3] <= '9') {
        size_t ce = 4U;
        while (ce < n && s[ce] >= '0' && s[ce] <= '9' && ce < 8U) { ++ce; }
        if (ce < n && (s[ce] == ' ' || s[ce] == '\t' || s[ce] == ':')) {
            memcpy(out_code, s, ce); out_code[ce] = '\0';
            s += ce; n -= ce;
            if (n > 0U && s[0] == ':') { ++s; --n; }
            while (n > 0U && (*s == ' ' || *s == '\t')) { ++s; --n; }
            *out_sev = (out_code[0] == 'W') ? 1 : 2;
            *out_msg = s; *out_mlen = n;
            return true;
        }
    }
    return false;
}
static bool mnai_parse_compiler_line(const char *s, size_t n, char out_path[256], uint64_t *out_line,
                                     uint64_t *out_col, int *out_sev, char out_code[96], char out_msg[512], bool *out_oom) {
    if (out_oom != NULL) { *out_oom = false; }
    while (n > 0U && (s[0] == ' ' || s[0] == '\t')) { ++s; --n; }
    while (n > 0U && (s[n - 1U] == '\r' || s[n - 1U] == '\n' || s[n - 1U] == ' ' || s[n - 1U] == '\t')) { --n; }
    if (n < 6U) { return false; }
    *out_line = 0ULL; *out_col = 0ULL; *out_sev = 0; out_code[0] = '\0'; out_path[0] = '\0'; out_msg[0] = '\0';
    const char *msg_p = NULL; size_t msg_n = 0U;
    const char *raw_path = NULL; size_t raw_plen = 0U;
    bool parsed = false;

    /* Style 1: path:line[:col]: severity: message */
    size_t scan_start = (n >= 3U && mnai_is_alpha_ch(s[0]) && s[1] == ':' && (s[2] == '/' || s[2] == '\\')) ? 2U : 0U;
    for (size_t i = scan_start; i < n && !parsed; ++i) {
        if (s[i] != ':') { continue; }
        if (i == 0U || i + 2U >= n || s[i + 1U] < '0' || s[i + 1U] > '9') { continue; }
        size_t j = i + 1U; uint64_t ln = 0ULL;
        while (j < n && s[j] >= '0' && s[j] <= '9' && j - (i + 1U) < 10U) { ln = ln * 10ULL + (uint64_t)(s[j++] - '0'); }
        if (j >= n || s[j] != ':') { continue; }
        size_t after = j + 1U;
        uint64_t col = 0ULL;
        if (after < n && s[after] >= '0' && s[after] <= '9') {
            size_t k = after; uint64_t cv = 0ULL;
            while (k < n && s[k] >= '0' && s[k] <= '9' && k - after < 10U) { cv = cv * 10ULL + (uint64_t)(s[k++] - '0'); }
            if (k < n && s[k] == ':') { col = cv; after = k + 1U; }
        }
        if (after < n && mnai_parse_sev_after_loc(s + after, n - after, out_sev, out_code, &msg_p, &msg_n)) {
            raw_path = s; raw_plen = i; *out_line = ln; *out_col = col; parsed = true;
        }
    }
    /* Style 2: MSVC / tsc parenthesis: path(line[,col]): severity [CODE]: message */
    if (!parsed) {
        for (size_t i = 1U; i < n && !parsed; ++i) {
            if (s[i] != '(' || i + 2U >= n || s[i + 1U] < '0' || s[i + 1U] > '9') { continue; }
            size_t j = i + 1U; uint64_t ln = 0ULL, col = 0ULL;
            while (j < n && s[j] >= '0' && s[j] <= '9' && j - (i + 1U) < 10U) { ln = ln * 10ULL + (uint64_t)(s[j++] - '0'); }
            if (j < n && s[j] == ',') {
                ++j; size_t cs = j;
                while (j < n && s[j] >= '0' && s[j] <= '9' && j - cs < 10U) { col = col * 10ULL + (uint64_t)(s[j++] - '0'); }
            }
            if (j + 1U < n && s[j] == ')' && s[j + 1U] == ':') {
                size_t after = j + 2U;
                if (after < n && mnai_parse_sev_after_loc(s + after, n - after, out_sev, out_code, &msg_p, &msg_n)) {
                    raw_path = s; raw_plen = i; *out_line = ln; *out_col = col; parsed = true;
                }
            }
        }
    }
    /* Style 3: Standalone rustc / linker header: error[E0308]: msg */
    if (!parsed) {
        if ((n >= 7U && (mnai_seg_eq_ci(s, 6U, "error[") || mnai_seg_eq_ci(s, 8U, "warning["))) &&
            mnai_parse_sev_after_loc(s, n, out_sev, out_code, &msg_p, &msg_n)) {
            raw_path = "(build)"; raw_plen = 7U; parsed = true;
        }
    }
    if (!parsed || raw_plen == 0U) { return false; }

    /* Extract trailing bracket diagnostic code like [-Wunused-parameter] or [-Werror=foo] */
    if (out_code[0] == '\0' && msg_n >= 3U && msg_p[msg_n - 1U] == ']') {
        size_t lb = msg_n - 1U;
        while (lb > 0U && msg_p[lb] != '[' && (msg_n - lb) <= 80U) { --lb; }
        if (msg_p[lb] == '[' && lb + 2U < msg_n) {
            size_t cl = (msg_n - 1U) - (lb + 1U);
            bool valid_code = (cl >= 1U && cl < 95U);
            for (size_t k = 0U; valid_code && k < cl; ++k) {
                char ch = msg_p[lb + 1U + k];
                if (ch == ' ' || ch == '\t' || ch == '[') { valid_code = false; }
            }
            if (valid_code) {
                memcpy(out_code, msg_p + lb + 1U, cl); out_code[cl] = '\0';
                msg_n = lb;
                while (msg_n > 0U && (msg_p[msg_n - 1U] == ' ' || msg_p[msg_n - 1U] == '\t')) { --msg_n; }
            }
        }
    }
    if (out_code[0] == '\0') { (void)snprintf(out_code, 96U, "(none)"); }
    mnai_diag_norm_path(raw_path, raw_plen, out_path);
    if (out_path[0] == '\0') { (void)snprintf(out_path, 256U, "(build)"); }
    char *scrubbed = mnai_strip_abs_paths_str(msg_p, msg_n);
    if (scrubbed == NULL) {
        if (out_oom != NULL) { *out_oom = true; }
        return false;
    }
    size_t full_sl = strlen(scrubbed);
    size_t sl = (full_sl > 511U) ? 511U : full_sl;
    while (sl > 0U && sl < full_sl && ((unsigned char)scrubbed[sl] & 0xC0U) == 0x80U) { --sl; }
    memcpy(out_msg, scrubbed, sl); out_msg[sl] = '\0';
    free(scrubbed);
    return true;
}

static bool mnai_diag_code_matches(const char *actual, const char *filter) {
    if (filter == NULL || filter[0] == '\0') { return true; }
    size_t al = strlen(actual), fl = strlen(filter);
    if (mnai_seg_eq_ci(actual, al, filter)) { return true; }
    if (al > 1U && actual[0] == '-' && mnai_seg_eq_ci(actual + 1, al - 1U, filter)) { return true; }
    if (fl > 1U && filter[0] == '-' && mnai_seg_eq_ci(actual, al, filter + 1)) { return true; }
    return false;
}

static int mnai_op_diag_compiler_text(const char *src, size_t slen, const char *sev_filter,
                                      const char *code_filter, const char *file_glob,
                                      uint64_t limit_in, mnai_buf_t *jb) {
    if (src == NULL || slen == 0U || slen > MNAI_MAX_DIAG_BYTES || memchr(src, 0, slen) != NULL || !mnai_utf8_ok((const uint8_t *)src, slen)) { return -2; }
    int want_sev = -1; /* -1 = all */
    if (sev_filter != NULL && sev_filter[0] != '\0' && !mnai_seg_eq_ci(sev_filter, strlen(sev_filter), "all")) {
        size_t sfl = strlen(sev_filter);
        if (mnai_seg_eq_ci(sev_filter, sfl, "error") || mnai_seg_eq_ci(sev_filter, sfl, "errors")) { want_sev = 2; }
        else if (mnai_seg_eq_ci(sev_filter, sfl, "warning") || mnai_seg_eq_ci(sev_filter, sfl, "warnings")) { want_sev = 1; }
        else if (mnai_seg_eq_ci(sev_filter, sfl, "note") || mnai_seg_eq_ci(sev_filter, sfl, "notes")) { want_sev = 0; }
        else { return -2; }
    }
    if (!mnai_glob_valid(file_glob)) { return -2; }
    uint64_t limit = (limit_in == 0ULL) ? 64ULL : (limit_in > 200ULL ? 200ULL : limit_in);

    char hx[65]; mnai_sha256_hex((const uint8_t *)src, slen, hx);
    bool sec_oom = false;
    bool file_red = mnai_raw_buf_has_secret_ex(src, slen, true, &sec_oom);
    if (sec_oom) { return -1; }
    mnai_cd_code_t *codes = NULL; size_t code_n = 0U, code_cap = 0U;
    mnai_cd_file_t *files = NULL; size_t file_n = 0U, file_cap = 0U;
    mnai_cd_grp_t *grps = NULL; size_t grp_n = 0U, grp_cap = 0U;
    mnai_hist_t code_idx_map, file_idx_map, grp_idx_map, code_file_seen, grp_file_seen, ext_files;
    memset(&code_idx_map, 0, sizeof(code_idx_map));
    memset(&file_idx_map, 0, sizeof(file_idx_map));
    memset(&grp_idx_map, 0, sizeof(grp_idx_map));
    memset(&code_file_seen, 0, sizeof(code_file_seen));
    memset(&grp_file_seen, 0, sizeof(grp_file_seen));
    memset(&ext_files, 0, sizeof(ext_files));

    bool in_pem = false, redacted = false, ok = true;
    mnai_sec_info_t sinfo; memset(&sinfo, 0, sizeof(sinfo));
    mnai_buf_t rline, clean_line, key_buf;
    mnai_buf_init(&rline); mnai_buf_init(&clean_line); mnai_buf_init(&key_buf);

    uint64_t total_lines = 0ULL, diag_lines = 0ULL, matched_diags = 0ULL;
    uint64_t err_cnt = 0ULL, warn_cnt = 0ULL, note_cnt = 0ULL;
    bool truncated_lines = false, groups_capped = false;
    size_t pos = 0U;
    if (slen >= 3U && (unsigned char)src[0] == 0xEFU && (unsigned char)src[1] == 0xBBU && (unsigned char)src[2] == 0xBFU) { pos = 3U; }
    while (pos < slen && ok) {
        if (total_lines >= MNAI_MAX_DIAG_LINES) { truncated_lines = true; break; }
        size_t e = pos;
        while (e < slen && src[e] != '\n') { ++e; }
        size_t ll = e - pos;
        pos = (e < slen) ? (e + 1U) : e;
        ++total_lines;
        /* Strip ANSI BEFORE redaction so escape sequences cannot split a secret prefix */
        mnai_strip_ansi(src + (e - ll), ll, &clean_line);
        if (clean_line.bad) { ok = false; break; }
        rline.n = 0U; if (rline.d != NULL) { rline.d[0] = '\0'; }
        mnai_redact_line_ex(clean_line.d != NULL ? clean_line.d : "", clean_line.n, total_lines, &in_pem, &redacted, &sinfo, &rline);
        if (rline.bad) { ok = false; break; }

        char fpath[256], dcode[96], dmsg[512];
        uint64_t dln = 0ULL, dcol = 0ULL; int dsev = 0; bool parse_oom = false;
        if (!mnai_parse_compiler_line(rline.d != NULL ? rline.d : "", rline.n, fpath, &dln, &dcol, &dsev, dcode, dmsg, &parse_oom)) {
            if (parse_oom) { ok = false; break; }
            continue;
        }
        ++diag_lines;
        if (want_sev >= 0 && dsev != want_sev) { continue; }
        if (!mnai_diag_code_matches(dcode, code_filter)) { continue; }
        if (file_glob != NULL && file_glob[0] != '\0' && !mnai_glob_match(file_glob, fpath)) { continue; }
        ++matched_diags;
        if (dsev == 2) { ++err_cnt; } else if (dsev == 1) { ++warn_cnt; } else { ++note_cnt; }

        /* Upsert file entry */
        size_t fidx = SIZE_MAX;
        if (file_idx_map.slot_cap > 0U) {
            size_t mk = file_idx_map.slot_cap - 1U;
            size_t flen = strlen(fpath);
            size_t sp = (size_t)(mnai_fnv1a(fpath, flen) & (uint64_t)mk);
            while (file_idx_map.slots[sp] != 0U) {
                size_t ei = file_idx_map.slots[sp] - 1U;
                if (strcmp(file_idx_map.entries[ei].key, fpath) == 0) { fidx = (size_t)file_idx_map.entries[ei].count; break; }
                sp = (sp + 1U) & mk;
            }
        }
        if (fidx == SIZE_MAX) {
            if (file_n == file_cap) {
                size_t nc = (file_cap == 0U) ? 32U : (file_cap * 2U);
                mnai_cd_file_t *nf = (mnai_cd_file_t *)realloc(files, nc * sizeof(mnai_cd_file_t));
                if (nf == NULL) { ok = false; break; }
                files = nf; file_cap = nc;
            }
            fidx = file_n;
            files[fidx].path = mnai_strdup(fpath);
            if (files[fidx].path == NULL) { ok = false; break; }
            files[fidx].total = 0ULL; files[fidx].errors = 0ULL; files[fidx].warnings = 0ULL; files[fidx].notes = 0ULL;
            ++file_n;
            if (!mnai_hist_inc(&file_idx_map, fpath, strlen(fpath))) { ok = false; break; }
            file_idx_map.entries[file_idx_map.n - 1U].count = (uint64_t)fidx;
            char ek[32]; mnai_path_ext_key(fpath, ek);
            if (!mnai_hist_inc(&ext_files, ek, strlen(ek))) { ok = false; break; }
        }
        ++files[fidx].total;
        if (dsev == 2) { ++files[fidx].errors; } else if (dsev == 1) { ++files[fidx].warnings; } else { ++files[fidx].notes; }

        /* Upsert code entry */
        size_t cidx = SIZE_MAX;
        if (code_idx_map.slot_cap > 0U) {
            size_t mk = code_idx_map.slot_cap - 1U;
            size_t clen = strlen(dcode);
            size_t sp = (size_t)(mnai_fnv1a(dcode, clen) & (uint64_t)mk);
            while (code_idx_map.slots[sp] != 0U) {
                size_t ei = code_idx_map.slots[sp] - 1U;
                if (strcmp(code_idx_map.entries[ei].key, dcode) == 0) { cidx = (size_t)code_idx_map.entries[ei].count; break; }
                sp = (sp + 1U) & mk;
            }
        }
        if (cidx == SIZE_MAX) {
            if (code_n == code_cap) {
                size_t nc = (code_cap == 0U) ? 32U : (code_cap * 2U);
                mnai_cd_code_t *nc_arr = (mnai_cd_code_t *)realloc(codes, nc * sizeof(mnai_cd_code_t));
                if (nc_arr == NULL) { ok = false; break; }
                codes = nc_arr; code_cap = nc;
            }
            cidx = code_n;
            codes[cidx].code = mnai_strdup(dcode);
            if (codes[cidx].code == NULL) { ok = false; break; }
            codes[cidx].total = 0ULL; codes[cidx].errors = 0ULL; codes[cidx].warnings = 0ULL; codes[cidx].notes = 0ULL; codes[cidx].files = 0ULL;
            ++code_n;
            if (!mnai_hist_inc(&code_idx_map, dcode, strlen(dcode))) { ok = false; break; }
            code_idx_map.entries[code_idx_map.n - 1U].count = (uint64_t)cidx;
        }
        ++codes[cidx].total;
        if (dsev == 2) { ++codes[cidx].errors; } else if (dsev == 1) { ++codes[cidx].warnings; } else { ++codes[cidx].notes; }
        key_buf.n = 0U;
        mnai_buf_u64(&key_buf, (uint64_t)cidx); mnai_buf_putc(&key_buf, ':'); mnai_buf_u64(&key_buf, (uint64_t)fidx);
        if (key_buf.bad) { ok = false; break; }
        if (code_file_seen.n < 65536U) {
            size_t prev_cfn = code_file_seen.n;
            if (!mnai_hist_inc(&code_file_seen, key_buf.d, key_buf.n)) { ok = false; break; }
            if (code_file_seen.n > prev_cfn) { ++codes[cidx].files; }
        }

        /* Upsert deduplicated group by (sev, code, msg) */
        key_buf.n = 0U;
        mnai_buf_putc(&key_buf, (char)('0' + dsev)); mnai_buf_putc(&key_buf, '\x1f');
        mnai_buf_puts(&key_buf, dcode); mnai_buf_putc(&key_buf, '\x1f');
        mnai_buf_puts(&key_buf, dmsg);
        if (key_buf.bad) { ok = false; break; }
        size_t gidx = SIZE_MAX;
        if (grp_idx_map.slot_cap > 0U) {
            size_t mk = grp_idx_map.slot_cap - 1U;
            size_t sp = (size_t)(mnai_fnv1a(key_buf.d, key_buf.n) & (uint64_t)mk);
            while (grp_idx_map.slots[sp] != 0U) {
                size_t ei = grp_idx_map.slots[sp] - 1U;
                if (strlen(grp_idx_map.entries[ei].key) == key_buf.n && memcmp(grp_idx_map.entries[ei].key, key_buf.d, key_buf.n) == 0) {
                    gidx = (size_t)grp_idx_map.entries[ei].count; break;
                }
                sp = (sp + 1U) & mk;
            }
        }
        if (gidx == SIZE_MAX && grp_n >= 4096U) { groups_capped = true; }
        if (gidx == SIZE_MAX && grp_n < 4096U) {
            if (grp_n == grp_cap) {
                size_t nc = (grp_cap == 0U) ? 64U : (grp_cap * 2U);
                mnai_cd_grp_t *ng = (mnai_cd_grp_t *)realloc(grps, nc * sizeof(mnai_cd_grp_t));
                if (ng == NULL) { ok = false; break; }
                grps = ng; grp_cap = nc;
            }
            gidx = grp_n;
            memset(&grps[gidx], 0, sizeof(grps[gidx]));
            grps[gidx].sev = dsev;
            grps[gidx].code = mnai_strdup(dcode);
            grps[gidx].msg = mnai_strdup(dmsg);
            if (grps[gidx].code == NULL || grps[gidx].msg == NULL) {
                free(grps[gidx].code);
                free(grps[gidx].msg);
                grps[gidx].code = NULL;
                grps[gidx].msg = NULL;
                ok = false;
                break;
            }
            ++grp_n;
            if (!mnai_hist_inc(&grp_idx_map, key_buf.d, key_buf.n)) { ok = false; break; }
            grp_idx_map.entries[grp_idx_map.n - 1U].count = (uint64_t)gidx;
        }
        if (gidx != SIZE_MAX) {
            ++grps[gidx].count;
            key_buf.n = 0U;
            mnai_buf_u64(&key_buf, (uint64_t)gidx); mnai_buf_putc(&key_buf, ':'); mnai_buf_u64(&key_buf, (uint64_t)fidx);
            if (key_buf.bad) { ok = false; break; }
            if (grp_file_seen.n < 65536U) {
                size_t prev_gfn = grp_file_seen.n;
                if (!mnai_hist_inc(&grp_file_seen, key_buf.d, key_buf.n)) { ok = false; break; }
                if (grp_file_seen.n > prev_gfn) { ++grps[gidx].files; }
            }
            if (grps[gidx].sample_n < 4U) {
                char loc[320];
                if (dln > 0ULL && dcol > 0ULL) { (void)snprintf(loc, sizeof(loc), "%s:%llu:%llu", fpath, (unsigned long long)dln, (unsigned long long)dcol); }
                else if (dln > 0ULL) { (void)snprintf(loc, sizeof(loc), "%s:%llu", fpath, (unsigned long long)dln); }
                else { (void)snprintf(loc, sizeof(loc), "%s", fpath); }
                bool dup_loc = false;
                for (size_t si = 0U; si < grps[gidx].sample_n; ++si) {
                    if (strcmp(grps[gidx].samples[si], loc) == 0) { dup_loc = true; break; }
                }
                if (!dup_loc) {
                    char *smp = mnai_strdup(loc);
                    if (smp == NULL) { ok = false; break; }
                    grps[gidx].samples[grps[gidx].sample_n++] = smp;
                }
            }
        }
    }
    mnai_buf_free(&rline); mnai_buf_free(&clean_line); mnai_buf_free(&key_buf);
    mnai_hist_free(&code_idx_map); mnai_hist_free(&file_idx_map); mnai_hist_free(&grp_idx_map);
    mnai_hist_free(&code_file_seen); mnai_hist_free(&grp_file_seen);

    if (!ok) {
        for (size_t i = 0U; i < code_n; ++i) { free(codes[i].code); }
        for (size_t i = 0U; i < file_n; ++i) { free(files[i].path); }
        for (size_t i = 0U; i < grp_n; ++i) {
            free(grps[i].code); free(grps[i].msg);
            for (size_t k = 0U; k < grps[i].sample_n; ++k) { free(grps[i].samples[k]); }
        }
        free(codes); free(files); free(grps); mnai_hist_free(&ext_files);
        return -1;
    }

    uint64_t f_with_err = 0ULL, f_with_warn = 0ULL;
    for (size_t i = 0U; i < file_n; ++i) {
        if (files[i].errors > 0ULL) { ++f_with_err; }
        if (files[i].warnings > 0ULL) { ++f_with_warn; }
    }
    if (code_n > 1U) { qsort(codes, code_n, sizeof(mnai_cd_code_t), mnai_cmp_cd_code); }
    if (file_n > 1U) { qsort(files, file_n, sizeof(mnai_cd_file_t), mnai_cmp_cd_file); }
    if (grp_n > 1U) { qsort(grps, grp_n, sizeof(mnai_cd_grp_t), mnai_cmp_cd_grp); }
    if (ext_files.n > 1U) { qsort(ext_files.entries, ext_files.n, sizeof(mnai_hkv_t), mnai_cmp_hkv); }

    mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"format\":\"compiler-text-v1\",\"sha256\":\"");
    mnai_buf_puts(jb, (redacted || file_red) ? "[REDACTED]" : hx);
    mnai_buf_puts(jb, "\",\"total_lines\":"); mnai_buf_u64(jb, total_lines);
    mnai_buf_puts(jb, ",\"diagnostic_lines\":"); mnai_buf_u64(jb, diag_lines);
    mnai_buf_puts(jb, ",\"matched_diagnostics\":"); mnai_buf_u64(jb, matched_diags);
    mnai_buf_puts(jb, ",\"error_count\":"); mnai_buf_u64(jb, err_cnt);
    mnai_buf_puts(jb, ",\"warning_count\":"); mnai_buf_u64(jb, warn_cnt);
    mnai_buf_puts(jb, ",\"note_count\":"); mnai_buf_u64(jb, note_cnt);
    mnai_buf_puts(jb, redacted ? ",\"redacted\":true" : ",\"redacted\":false");
    if (redacted) { mnai_append_sec_meta(jb, &sinfo); }
    mnai_buf_puts(jb, ",\"distinct_files\":"); mnai_buf_u64(jb, (uint64_t)file_n);
    mnai_buf_puts(jb, ",\"files_with_errors\":"); mnai_buf_u64(jb, f_with_err);
    mnai_buf_puts(jb, ",\"files_with_warnings\":"); mnai_buf_u64(jb, f_with_warn);
    mnai_buf_puts(jb, ",\"distinct_files_by_extension\":{");
    for (size_t i = 0U; i < ext_files.n; ++i) {
        if (i > 0U) { mnai_buf_putc(jb, ','); }
        mnai_buf_putc(jb, '"'); mnai_buf_json_esc(jb, ext_files.entries[i].key, strlen(ext_files.entries[i].key));
        mnai_buf_puts(jb, "\":"); mnai_buf_u64(jb, ext_files.entries[i].count);
    }
    mnai_buf_puts(jb, "},\"by_code\":[");
    for (size_t i = 0U; i < code_n && i < 128U; ++i) {
        if (jb->n > 24576U) { break; }
        if (i > 0U) { mnai_buf_putc(jb, ','); }
        mnai_buf_puts(jb, "{\"code\":\""); mnai_buf_json_esc(jb, codes[i].code, strlen(codes[i].code));
        mnai_buf_puts(jb, "\",\"total\":"); mnai_buf_u64(jb, codes[i].total);
        mnai_buf_puts(jb, ",\"errors\":"); mnai_buf_u64(jb, codes[i].errors);
        mnai_buf_puts(jb, ",\"warnings\":"); mnai_buf_u64(jb, codes[i].warnings);
        mnai_buf_puts(jb, ",\"notes\":"); mnai_buf_u64(jb, codes[i].notes);
        mnai_buf_puts(jb, ",\"files\":"); mnai_buf_u64(jb, codes[i].files);
        mnai_buf_putc(jb, '}');
    }
    mnai_buf_puts(jb, "],\"by_file\":[");
    for (size_t i = 0U; i < file_n && i < 128U; ++i) {
        if (jb->n > 40960U) { break; }
        if (i > 0U) { mnai_buf_putc(jb, ','); }
        mnai_buf_puts(jb, "{\"path\":\""); mnai_buf_json_esc(jb, files[i].path, strlen(files[i].path));
        mnai_buf_puts(jb, "\",\"total\":"); mnai_buf_u64(jb, files[i].total);
        mnai_buf_puts(jb, ",\"errors\":"); mnai_buf_u64(jb, files[i].errors);
        mnai_buf_puts(jb, ",\"warnings\":"); mnai_buf_u64(jb, files[i].warnings);
        mnai_buf_puts(jb, ",\"notes\":"); mnai_buf_u64(jb, files[i].notes);
        mnai_buf_putc(jb, '}');
    }
    mnai_buf_puts(jb, "],\"unique_groups\":"); mnai_buf_u64(jb, (uint64_t)grp_n);
    mnai_buf_puts(jb, ",\"groups\":[");
    size_t g_emitted = 0U;
    bool grp_byte_capped = false;
    for (size_t i = 0U; i < grp_n && (uint64_t)i < limit; ++i) {
        mnai_buf_t one; mnai_buf_init(&one);
        const char *sname = (grps[i].sev == 2) ? "error" : (grps[i].sev == 1 ? "warning" : "note");
        mnai_buf_puts(&one, "{\"severity\":\""); mnai_buf_puts(&one, sname);
        mnai_buf_puts(&one, "\",\"code\":\""); mnai_buf_json_esc(&one, grps[i].code, strlen(grps[i].code));
        mnai_buf_puts(&one, "\",\"message\":\""); mnai_buf_json_esc(&one, grps[i].msg, strlen(grps[i].msg));
        mnai_buf_puts(&one, "\",\"count\":"); mnai_buf_u64(&one, grps[i].count);
        mnai_buf_puts(&one, ",\"files\":"); mnai_buf_u64(&one, grps[i].files);
        mnai_buf_puts(&one, ",\"sample_locations\":[");
        for (size_t k = 0U; k < grps[i].sample_n; ++k) {
            if (k > 0U) { mnai_buf_putc(&one, ','); }
            mnai_buf_putc(&one, '"'); mnai_buf_json_esc(&one, grps[i].samples[k], strlen(grps[i].samples[k])); mnai_buf_putc(&one, '"');
        }
        mnai_buf_puts(&one, "]}");
        if (!one.bad && jb->n + one.n + 512U <= MNAI_MAX_READ_BYTES) {
            if (g_emitted++) { mnai_buf_putc(jb, ','); }
            mnai_buf_put(jb, one.d, one.n);
            mnai_buf_free(&one);
        } else {
            grp_byte_capped = true;
            mnai_buf_free(&one); break;
        }
    }
    mnai_buf_putc(jb, ']');
    if (grp_n > g_emitted) { mnai_buf_puts(jb, ",\"groups_truncated\":true"); }
    if (truncated_lines) { mnai_buf_puts(jb, ",\"truncated_lines\":true"); }
    if (groups_capped) { mnai_buf_puts(jb, ",\"groups_capped\":true"); }
    mnai_buf_puts(jb, (truncated_lines || groups_capped || grp_byte_capped) ? ",\"complete\":false" : ",\"complete\":true");
    mnai_buf_putc(jb, '}');

    for (size_t i = 0U; i < code_n; ++i) { free(codes[i].code); }
    for (size_t i = 0U; i < file_n; ++i) { free(files[i].path); }
    for (size_t i = 0U; i < grp_n; ++i) {
        free(grps[i].code); free(grps[i].msg);
        for (size_t k = 0U; k < grps[i].sample_n; ++k) { free(grps[i].samples[k]); }
    }
    free(codes); free(files); free(grps); mnai_hist_free(&ext_files);
    return jb->bad ? -1 : 0;
}

static bool mnai_diag_stream_has_compiler_line(const char *src, size_t slen) {
    size_t pos = 0U;
    if (slen >= 3U && (unsigned char)src[0] == 0xEFU && (unsigned char)src[1] == 0xBBU && (unsigned char)src[2] == 0xBFU) { pos = 3U; }
    mnai_buf_t clean; mnai_buf_init(&clean);
    bool found = false;
    while (pos < slen) {
        size_t e = pos;
        while (e < slen && src[e] != '\n') { ++e; }
        size_t ll = e - pos;
        pos = (e < slen) ? (e + 1U) : e;
        if (ll == 0U) { continue; }
        mnai_strip_ansi(src + (e - ll), ll, &clean);
        if (clean.bad) { break; }
        char fp[256], dc[96], dm[512];
        uint64_t dln = 0ULL, dcol = 0ULL; int dsev = 0; bool poom = false;
        if (mnai_parse_compiler_line(clean.d != NULL ? clean.d : "", clean.n, fp, &dln, &dcol, &dsev, dc, dm, &poom)) {
            found = true;
            break;
        }
        if (poom) { break; }
    }
    mnai_buf_free(&clean);
    return found;
}

static bool mnai_diag_auto_is_jsonl(const char *src, size_t slen) {
    if (slen >= 3U && (unsigned char)src[0] == 0xEFU && (unsigned char)src[1] == 0xBBU && (unsigned char)src[2] == 0xBFU) {
        return false;
    }
    bool has_crlf = false;
    for (size_t i = 0U; i + 1U < slen; ++i) {
        if (src[i] == '\r' && src[i + 1U] == '\n') { has_crlf = true; break; }
    }
    size_t eol_n = has_crlf ? 2U : 1U;
    bool final_eol = (slen >= eol_n && memcmp(src + slen - eol_n, has_crlf ? "\r\n" : "\n", eol_n) == 0);
    size_t body_n = final_eol ? (slen - eol_n) : slen;
    if (body_n == 0U) { return false; }

    size_t p = 0U;
    uint64_t line_idx = 0ULL;
    bool first_is_obj = false;
    for (;;) {
        size_t e = p;
        if (has_crlf) {
            while (e + 1U < body_n && !(src[e] == '\r' && src[e + 1U] == '\n')) { ++e; }
            if (!(e + 1U < body_n && src[e] == '\r' && src[e + 1U] == '\n')) { e = body_n; }
        } else {
            while (e < body_n && src[e] != '\n') { ++e; }
        }
        size_t a = p, b = e;
        while (a < b && (src[a] == ' ' || src[a] == '\t')) { ++a; }
        while (b > a && (src[b - 1U] == ' ' || src[b - 1U] == '\t')) { --b; }
        ++line_idx;
        if (b == a) {
            if (line_idx == 1ULL || !first_is_obj) { return false; }
            if (mnai_diag_stream_has_compiler_line(src, slen)) { return false; }
            return true;
        }
        mnai_jval_t *probe = mnai_json_parse_ex(src + a, b - a, false, true, 32U);
        if (probe == NULL) {
            if (line_idx == 1ULL || !first_is_obj) { return false; }
            return !mnai_diag_stream_has_compiler_line(src, slen);
        }
        if (line_idx == 1ULL) { first_is_obj = (probe->type == MNAI_JOBJ); }
        mnai_jval_free(probe);
        if (e >= body_n) { break; }
        p = e + eol_n;
    }
    return true;
}

static int mnai_op_diag_summarize_ex(const char *src, size_t slen, const char *format,
                                     const char *sev_filter, const char *code_filter,
                                     const char *file_glob, uint64_t limit, mnai_buf_t *jb) {
    if (src == NULL || slen == 0U || slen > MNAI_MAX_DIAG_BYTES || memchr(src, 0, slen) != NULL || !mnai_utf8_ok((const uint8_t *)src, slen)) { return -2; }
    if (!mnai_glob_valid(file_glob)) { return -2; }
    bool force_jsonl = (format != NULL && strcmp(format, "jsonl") == 0);
    bool force_text = (format != NULL && strcmp(format, "compiler_text") == 0);
    if (format != NULL && format[0] != '\0' && strcmp(format, "auto") != 0 && !force_jsonl && !force_text) { return -2; }
    bool has_text_filters = (sev_filter != NULL && sev_filter[0] != '\0' && !mnai_seg_eq_ci(sev_filter, strlen(sev_filter), "all")) ||
                            (code_filter != NULL && code_filter[0] != '\0') ||
                            (file_glob != NULL && file_glob[0] != '\0');
    if (force_jsonl) {
        if (has_text_filters) {
            mnai_buf_puts(jb, "{\"status\":\"abstain\",\"format\":\"jsonl\",\"reason\":\"severity/code/glob filters apply to compiler_text diagnostics; use workspace_query for filtered JSONL or omit filters for lossless jsonl\",\"doNotRetryShell\":true}");
            return jb->bad ? -1 : 0;
        }
        return mnai_op_diag_summarize(src, slen, jb);
    }
    if (force_text) { return mnai_op_diag_compiler_text(src, slen, sev_filter, code_filter, file_glob, limit, jb); }
    if (mnai_diag_auto_is_jsonl(src, slen)) {
        if (has_text_filters) {
            mnai_buf_puts(jb, "{\"status\":\"abstain\",\"format\":\"jsonl\",\"reason\":\"severity/code/glob filters apply to compiler_text diagnostics; use workspace_query for filtered JSONL or omit filters for lossless jsonl\",\"doNotRetryShell\":true}");
            return jb->bad ? -1 : 0;
        }
        return mnai_op_diag_summarize(src, slen, jb);
    }
    return mnai_op_diag_compiler_text(src, slen, sev_filter, code_filter, file_glob, limit, jb);
}
static int mnai_op_diag_expand_raw(const char *after, size_t alen, const char *expected_sha, mnai_buf_t *out_rec) {
    if (!mnai_is_valid_sha256_hex(expected_sha) || after == NULL || alen == 0U || alen > MNAI_MAX_DIAG_BYTES ||
        memchr(after, 0, alen) != NULL || !mnai_utf8_ok((const uint8_t *)after, alen)) { return -2; }
    mnai_jval_t *env = mnai_json_parse_ex(after, alen, true, true, 32U);
    const mnai_jval_t *vfmt = (env != NULL && env->type == MNAI_JOBJ) ? mnai_jobj_get(env, "format") : NULL;
    const mnai_jval_t *vcnt = (env != NULL && env->type == MNAI_JOBJ) ? mnai_jobj_get(env, "count") : NULL;
    const mnai_jval_t *veol = (env != NULL && env->type == MNAI_JOBJ) ? mnai_jobj_get(env, "eol") : NULL;
    const mnai_jval_t *vfeol = (env != NULL && env->type == MNAI_JOBJ) ? mnai_jobj_get(env, "final_eol") : NULL;
    const mnai_jval_t *vgrps = (env != NULL && env->type == MNAI_JOBJ) ? mnai_jobj_get(env, "groups") : NULL;
    if (vfmt != NULL && vfmt->type == MNAI_JSTR && strcmp(vfmt->s, "diagnostic-lines-v1") == 0 &&
        vcnt != NULL && veol != NULL && vfeol != NULL && vgrps != NULL) {
        uint64_t cnt64 = 0ULL;
        bool eol_ok = (veol->type == MNAI_JSTR) &&
            ((veol->n == 1U && veol->s[0] == '\n') || (veol->n == 2U && veol->s[0] == '\r' && veol->s[1] == '\n'));
        if (!mnai_jval_to_u64(vcnt, &cnt64) || cnt64 == 0ULL || cnt64 > MNAI_MAX_DIAG_LINES ||
            !eol_ok || vfeol->type != MNAI_JBOOL ||
            vgrps->type != MNAI_JARR || vgrps->n == 0U || vgrps->n > (size_t)cnt64) {
            mnai_jval_free(env); return -2;
        }
        size_t count = (size_t)cnt64;
        const mnai_jval_t **slots = (const mnai_jval_t **)calloc(count, sizeof(const mnai_jval_t *));
        if (slots == NULL) { mnai_jval_free(env); return -1; }
        size_t pay_bytes = 0U;
        bool ok = true;
        /* Check duplicate group JSON via hash table */
        size_t hcap = 64U;
        while (hcap < vgrps->n * 2U + 8U) { hcap *= 2U; }
        const mnai_jval_t **seen = (const mnai_jval_t **)calloc(hcap, sizeof(const mnai_jval_t *));
        if (seen == NULL) { free(slots); mnai_jval_free(env); return -1; }
        size_t hmask = hcap - 1U;
        for (size_t gi = 0U; ok && gi < vgrps->n; ++gi) {
            const mnai_jval_t *g = vgrps->items[gi];
            const mnai_jval_t *gl = mnai_jobj_get(g, "lines");
            const mnai_jval_t *gj = mnai_jobj_get(g, "json");
            if (g == NULL || g->type != MNAI_JOBJ || gl == NULL || gl->type != MNAI_JARR || gl->n == 0U || gj == NULL || gj->type != MNAI_JSTR) { ok = false; break; }
            size_t sp = (size_t)(mnai_fnv1a(gj->s, gj->n) & (uint64_t)hmask);
            while (seen[sp] != NULL) {
                if (seen[sp]->n == gj->n && (gj->n == 0U || memcmp(seen[sp]->s, gj->s, gj->n) == 0)) { ok = false; break; }
                sp = (sp + 1U) & hmask;
            }
            if (!ok) { break; }
            seen[sp] = gj;
            mnai_jval_t *chk = mnai_json_parse_ex(gj->s, gj->n, false, true, 32U);
            if (chk == NULL || mnai_jval_has_secret(chk)) { mnai_jval_free(chk); ok = false; break; }
            mnai_jval_free(chk);
            for (size_t li = 0U; li < gl->n; ++li) {
                uint64_t lno = 0ULL;
                if (!mnai_jval_to_u64(gl->items[li], &lno) || lno == 0ULL || lno > (uint64_t)count || slots[(size_t)(lno - 1ULL)] != NULL) { ok = false; break; }
                slots[(size_t)(lno - 1ULL)] = gj;
                if (pay_bytes + gj->n > MNAI_MAX_DIAG_BYTES) { ok = false; break; }
                pay_bytes += gj->n;
            }
        }
        free(seen);
        size_t sep_cnt = (count - 1U) + (vfeol->b ? 1U : 0U);
        if (ok && pay_bytes + sep_cnt * veol->n <= MNAI_MAX_DIAG_BYTES) {
            for (size_t i = 0U; i < count; ++i) {
                if (slots[i] == NULL) { ok = false; break; }
                if (i > 0U) { mnai_buf_put(out_rec, veol->s, veol->n); }
                mnai_buf_put(out_rec, slots[i]->s, slots[i]->n);
            }
            if (ok && vfeol->b) { mnai_buf_put(out_rec, veol->s, veol->n); }
        } else { ok = false; }
        free(slots);
        mnai_jval_free(env);
        if (!ok || out_rec->bad) { return -2; }
    } else {
        mnai_jval_free(env);
        mnai_buf_put(out_rec, after, alen);
        if (out_rec->bad) { return -1; }
    }
    char got_sha[65];
    mnai_sha256_hex((const uint8_t *)(out_rec->d != NULL ? out_rec->d : ""), out_rec->n, got_sha);
    if (strcmp(got_sha, expected_sha) != 0) { return -2; }
    mnai_buf_t rt; mnai_buf_init(&rt);
    char rt_sha[65]; size_t c1 = 0U, u1 = 0U, e1 = 0U, w1 = 0U; bool g1 = false;
    int rrc = mnai_diag_build_packet(out_rec->d, out_rec->n, &rt, rt_sha, &c1, &u1, &e1, &w1, &g1);
    bool canon_ok = (rrc == 0 && rt.n == alen && memcmp(rt.d, after, alen) == 0);
    mnai_buf_free(&rt);
    return canon_ok ? 0 : -2;
}

/* Bounded ASan/UBSan/TSan/LSan Stack-Frame Reducer */
static bool mnai_san_is_banner(const char *t, size_t n) {
    if (mnai_has_pair(t, n, "ERROR: ", "AddressSanitizer:") ||
        mnai_has_pair(t, n, "ERROR: ", "LeakSanitizer:") ||
        mnai_has_pair(t, n, "ERROR: ", "ThreadSanitizer:") ||
        mnai_has_pair(t, n, "ERROR: ", "MemorySanitizer:") ||
        mnai_has_pair(t, n, "SUMMARY: ", "AddressSanitizer:") ||
        mnai_has_pair(t, n, "SUMMARY: ", "UndefinedBehaviorSanitizer:")) { return true; }
    if (mnai_has_pair(t, n, ": runtime ", "error:") && !(n >= 2U && t[0] == '/' && t[1] == '/') && !(n >= 1U && t[0] == '#')) { return true; }
    return false;
}
static bool mnai_san_is_frame(const char *t, size_t n) {
    if (n < 4U || t[0] != '#' || t[1] < '0' || t[1] > '9') { return false; }
    return mnai_has_pair(t, n, " 0", "x") || mnai_has_pair(t, n, " i", "n ");
}
static bool mnai_san_is_noise(const char *t, size_t n) {
    if (n == 0U) { return true; }
    static const char *const pfxs[] = {
        "=========", "Shadow bytes around", "Shadow byte legend", "=>0x", "0x",
        "Addressable:", "Partially addressable:", "Heap left redzone:", "Freed heap region:",
        "Stack left redzone:", "Stack mid redzone:", "Stack right redzone:", "Stack after return:",
        "Stack use after scope:", "Global redzone:", "Global init order:", "Poisoned by user:",
        "Container overflow:", "Array cookie:", "Intra object redzone:", "ASan internal:",
        "Left alloca redzone:", "Right alloca redzone:"
    };
    for (size_t i = 0U; i < sizeof(pfxs) / sizeof(pfxs[0]); ++i) {
        size_t pl = strlen(pfxs[i]);
        if (n >= pl && memcmp(t, pfxs[i], pl) == 0) { return true; }
    }
    return mnai_has_pair(t, n, "ABOR", "TING");
}
static bool mnai_tok_is_abs_path(const char *s, size_t n) {
    if (n < 2U) { return false; }
    if (s[0] == '/') {
        for (size_t i = 1U; i < n; ++i) { if (s[i] == '/') { return true; } }
        return false;
    }
    if (n >= 3U && mnai_is_alpha_ch(s[0]) && s[1] == ':' && (s[2] == '\\' || s[2] == '/')) { return true; }
    if (n >= 4U && s[0] == '\\' && s[1] == '\\') { return true; }
    return false;
}
static void mnai_append_stripped_tok(mnai_buf_t *out, const char *tok, size_t tn, bool strip_parens) {
    size_t pre = 0U, suf = tn;
    if (tok[0] == '(' || tok[0] == '\'' || tok[0] == '"') { pre = 1U; }
    if (suf > pre && (tok[suf - 1U] == ')' || tok[suf - 1U] == '\'' || tok[suf - 1U] == '"')) { --suf; }
    const char *cl = tok + pre; size_t cn = suf - pre;
    if (mnai_tok_is_abs_path(cl, cn)) {
        size_t last_sep = SIZE_MAX;
        for (size_t k = 0U; k < cn; ++k) { if (cl[k] == '/' || cl[k] == '\\') { last_sep = k; } }
        if (last_sep != SIZE_MAX && last_sep + 1U < cn) {
            if (!strip_parens && pre > 0U) { mnai_buf_put(out, tok, pre); }
            mnai_buf_put(out, cl + last_sep + 1U, cn - (last_sep + 1U));
            if (!strip_parens && suf < tn) { mnai_buf_put(out, tok + suf, tn - suf); }
            return;
        }
    }
    mnai_buf_put(out, tok, tn);
}
static char *mnai_strip_abs_paths_str(const char *s, size_t n) {
    mnai_buf_t out; mnai_buf_init(&out);
    size_t pos = 0U;
    while (pos < n) {
        size_t ws_start = pos;
        while (pos < n && (s[pos] == ' ' || s[pos] == '\t')) { ++pos; }
        if (pos > ws_start) { mnai_buf_put(&out, s + ws_start, pos - ws_start); }
        if (pos >= n) { break; }
        size_t e = pos;
        while (e < n && s[e] != ' ' && s[e] != '\t') { ++e; }
        mnai_append_stripped_tok(&out, s + pos, e - pos, false);
        pos = e;
    }
    if (out.bad) { mnai_buf_free(&out); return NULL; }
    if (out.d == NULL) { mnai_buf_put(&out, "", 0U); }
    return out.d;
}
static char *mnai_compact_san_frame(const char *t, size_t n) {
    mnai_buf_t out; mnai_buf_init(&out);
    size_t pos = 0U, tok_idx = 0U;
    while (pos < n) {
        while (pos < n && (t[pos] == ' ' || t[pos] == '\t')) { ++pos; }
        if (pos >= n) { break; }
        size_t e = pos;
        while (e < n && t[e] != ' ' && t[e] != '\t') { ++e; }
        size_t tn = e - pos;
        const char *tok = t + pos;
        pos = e;
        if (tok_idx == 0U) {
            mnai_buf_put(&out, tok, tn);
            ++tok_idx; continue;
        }
        ++tok_idx;
        if ((tn >= 2U && tok[0] == '0' && tok[1] == 'x') || (tn == 2U && tok[0] == 'i' && tok[1] == 'n')) { continue; }
        mnai_buf_putc(&out, ' ');
        mnai_append_stripped_tok(&out, tok, tn, true);
    }
    if (out.bad) { mnai_buf_free(&out); return NULL; }
    if (out.n > 160U) {
        size_t cut = 157U;
        while (cut > 0U && ((unsigned char)out.d[cut] & 0xC0U) == 0x80U) { --cut; }
        out.n = cut;
        mnai_buf_puts(&out, "...");
    }
    if (out.d == NULL) { mnai_buf_put(&out, "", 0U); }
    return out.d;
}
static int mnai_op_sanitizer_summarize(const char *src, size_t slen, mnai_buf_t *jb) {
    if (src == NULL || slen == 0U || slen > MNAI_MAX_DIAG_BYTES || memchr(src, 0, slen) != NULL || !mnai_utf8_ok((const uint8_t *)src, slen)) { return -2; }
    size_t nl = 0U;
    mnai_slice_t *lines = mnai_split_lines_ex(src, slen, false, &nl);
    if (lines == NULL) { return -1; }
    bool has_banner = false, has_fs = false;
    for (size_t i = 0U; i < nl; ++i) {
        size_t a = 0U, b = lines[i].n;
        while (a < b && (lines[i].p[a] == ' ' || lines[i].p[a] == '\t')) { ++a; }
        while (b > a && (lines[i].p[b - 1U] == ' ' || lines[i].p[b - 1U] == '\t')) { --b; }
        const char *t = lines[i].p + a; size_t tn = b - a;
        if (mnai_san_is_banner(t, tn)) { has_banner = true; }
        if (mnai_san_is_frame(t, tn) ||
            (tn >= 26U && memcmp(t, "SUMMARY: AddressSanitizer:", 26U) == 0) ||
            (tn >= 36U && memcmp(t, "SUMMARY: UndefinedBehaviorSanitizer:", 36U) == 0) ||
            (tn >= 19U && memcmp(t, "Shadow bytes around", 19U) == 0)) { has_fs = true; }
    }
    if (!has_banner || !has_fs) { free(lines); return -2; }

    char *sanitizer = NULL, *error_kind = NULL, *fault_op = NULL, *summary_line = NULL;
    mnai_slist_t pframes = {0}, fframes = {0}, aframes = {0};
    unsigned int section = 0U;
    size_t stripped = 0U;
    bool san_oom = false;

    for (size_t i = 0U; i < nl && !san_oom; ++i) {
        size_t a = 0U, b = lines[i].n;
        while (a < b && (lines[i].p[a] == ' ' || lines[i].p[a] == '\t')) { ++a; }
        while (b > a && (lines[i].p[b - 1U] == ' ' || lines[i].p[b - 1U] == '\t')) { --b; }
        const char *t = lines[i].p + a; size_t tn = b - a;
        if (mnai_san_is_noise(t, tn)) {
            if ((tn >= 19U && memcmp(t, "Shadow bytes around", 19U) == 0) || (tn >= 18U && memcmp(t, "Shadow byte legend", 18U) == 0)) { section = 3U; }
            ++stripped; continue;
        }
        const char *epos = NULL;
        for (size_t k = 0U; k + 7U <= tn; ++k) { if (memcmp(t + k, "ERROR: ", 7U) == 0) { epos = t + k + 7U; break; } }
        if (epos != NULL) {
            size_t rem = tn - (size_t)(epos - t);
            const char *col = (const char *)memchr(epos, ':', rem);
            if (col != NULL) {
                if (sanitizer == NULL) {
                    size_t sn = (size_t)(col - epos);
                    while (sn > 0U && epos[sn - 1U] == ' ') { --sn; }
                    sanitizer = mnai_strndup(epos, sn);
                    if (sanitizer == NULL) { san_oom = true; break; }
                }
                if (error_kind == NULL) {
                    const char *rp = col + 1; size_t rn = rem - (size_t)(rp - epos);
                    while (rn > 0U && (*rp == ' ' || *rp == '\t')) { ++rp; --rn; }
                    size_t wlen = 0U;
                    while (wlen < rn && rp[wlen] != ' ' && rp[wlen] != '\t') { ++wlen; }
                    error_kind = mnai_strip_abs_paths_str(rp, wlen);
                    if (error_kind == NULL) { san_oom = true; break; }
                }
            }
            section = 0U; continue;
        }
        if (mnai_has_pair(t, tn, ": runtime ", "error:")) {
            if (sanitizer == NULL) {
                sanitizer = mnai_strdup("UndefinedBehaviorSanitizer");
                if (sanitizer == NULL) { san_oom = true; break; }
            }
            if (error_kind == NULL) {
                error_kind = mnai_strip_abs_paths_str(t, tn);
                if (error_kind == NULL) { san_oom = true; break; }
            }
            section = 0U; continue;
        }
        if (tn >= 8U && memcmp(t, "SUMMARY:", 8U) == 0) {
            if (summary_line == NULL) {
                summary_line = mnai_strip_abs_paths_str(t, tn);
                if (summary_line == NULL) { san_oom = true; break; }
            }
            if (sanitizer == NULL && mnai_has_pair(t, tn, "Address", "Sanitizer")) {
                sanitizer = mnai_strdup("AddressSanitizer");
                if (sanitizer == NULL) { san_oom = true; break; }
            }
            section = 3U; continue;
        }
        if (fault_op == NULL && (
            (tn >= 13U && memcmp(t, "READ of size ", 13U) == 0) ||
            (tn >= 14U && memcmp(t, "WRITE of size ", 14U) == 0) ||
            (tn >= 8U && memcmp(t, "SEGV on ", 8U) == 0))) {
            fault_op = mnai_strip_abs_paths_str(t, tn);
            if (fault_op == NULL) { san_oom = true; break; }
            section = 0U; continue;
        }
        if (tn >= 16U && memcmp(t, "freed by thread ", 16U) == 0) { section = 1U; continue; }
        if (tn >= 31U && memcmp(t, "previously allocated by thread ", 31U) == 0) { section = 2U; continue; }
        if (mnai_san_is_frame(t, tn)) {
            char *cf = mnai_compact_san_frame(t, tn);
            if (cf == NULL) { san_oom = true; break; }
            bool pushed = true;
            if (section == 0U && pframes.n < 6U) { pushed = mnai_slist_push(&pframes, cf); }
            else if (section == 1U && fframes.n < 5U) { pushed = mnai_slist_push(&fframes, cf); }
            else if (section == 2U && aframes.n < 5U) { pushed = mnai_slist_push(&aframes, cf); }
            else { ++stripped; }
            free(cf);
            if (!pushed) { san_oom = true; break; }
            continue;
        }
        ++stripped;
    }
    free(lines);
    if (!san_oom && sanitizer == NULL) { sanitizer = mnai_strdup("AddressSanitizer"); }
    if (!san_oom && error_kind == NULL) { error_kind = mnai_strdup(summary_line != NULL ? summary_line : "sanitizer_error"); }
    if (san_oom || sanitizer == NULL || error_kind == NULL) {
        free(sanitizer); free(error_kind); free(fault_op); free(summary_line);
        mnai_slist_free(&pframes); mnai_slist_free(&fframes); mnai_slist_free(&aframes);
        return -1;
    }
    char hx[65]; mnai_sha256_hex((const uint8_t *)src, slen, hx);
    bool sec_oom = false;
    bool file_red = mnai_raw_buf_has_secret_ex(src, slen, true, &sec_oom);
    if (sec_oom) {
        free(sanitizer); free(error_kind); free(fault_op); free(summary_line);
        mnai_slist_free(&pframes); mnai_slist_free(&fframes); mnai_slist_free(&aframes);
        return -1;
    }
    bool redacted = false; mnai_sec_info_t sinfo; memset(&sinfo, 0, sizeof(sinfo));

    mnai_buf_t body; mnai_buf_init(&body);
    mnai_buf_puts(&body, ",\"sanitizer\":"); mnai_qemit_str_redacted(&body, sanitizer, strlen(sanitizer), &redacted, &sinfo);
    mnai_buf_puts(&body, ",\"error_kind\":"); mnai_qemit_str_redacted(&body, error_kind, strlen(error_kind), &redacted, &sinfo);
    mnai_buf_puts(&body, ",\"fault_operation\":");
    if (fault_op != NULL) { mnai_qemit_str_redacted(&body, fault_op, strlen(fault_op), &redacted, &sinfo); } else { mnai_buf_puts(&body, "null"); }
    mnai_buf_puts(&body, ",\"primary_frames\":[");
    for (size_t i = 0U; i < pframes.n; ++i) { if (i > 0U) { mnai_buf_putc(&body, ','); } mnai_qemit_str_redacted(&body, pframes.v[i], strlen(pframes.v[i]), &redacted, &sinfo); }
    mnai_buf_puts(&body, "],\"freed_by_frames\":[");
    for (size_t i = 0U; i < fframes.n; ++i) { if (i > 0U) { mnai_buf_putc(&body, ','); } mnai_qemit_str_redacted(&body, fframes.v[i], strlen(fframes.v[i]), &redacted, &sinfo); }
    mnai_buf_puts(&body, "],\"allocated_by_frames\":[");
    for (size_t i = 0U; i < aframes.n; ++i) { if (i > 0U) { mnai_buf_putc(&body, ','); } mnai_qemit_str_redacted(&body, aframes.v[i], strlen(aframes.v[i]), &redacted, &sinfo); }
    mnai_buf_puts(&body, "],\"summary_line\":");
    if (summary_line != NULL) { mnai_qemit_str_redacted(&body, summary_line, strlen(summary_line), &redacted, &sinfo); } else { mnai_buf_puts(&body, "null"); }
    mnai_buf_puts(&body, ",\"stripped_lines\":"); mnai_buf_u64(&body, (uint64_t)stripped);
    mnai_buf_puts(&body, ",\"raw_bytes\":"); mnai_buf_u64(&body, (uint64_t)slen);

    free(sanitizer); free(error_kind); free(fault_op); free(summary_line);
    mnai_slist_free(&pframes); mnai_slist_free(&fframes); mnai_slist_free(&aframes);
    if (body.bad) { mnai_buf_free(&body); return -1; }

    mnai_buf_t out; mnai_buf_init(&out);
    mnai_buf_puts(&out, "{\"status\":\"ALLOW\",\"sha256\":\"");
    mnai_buf_puts(&out, (redacted || file_red) ? "[REDACTED]" : hx);
    mnai_buf_putc(&out, '"');
    mnai_buf_put(&out, body.d, body.n);
    mnai_buf_free(&body);
    mnai_buf_puts(&out, redacted ? ",\"redacted\":true" : ",\"redacted\":false");
    if (redacted) { mnai_append_sec_meta(&out, &sinfo); }
    mnai_buf_putc(&out, '}');

    if (out.bad) { mnai_buf_free(&out); return -1; }
    mnai_buf_put(jb, out.d, out.n);
    mnai_buf_free(&out);
    return jb->bad ? -1 : 0;
}

/* =========================================================================
 * CLI-Only Operator Staging Lifecycle: stage-status, apply, discard
 * (STRICTLY outside MCP surface: never registered in mnai_is_allowed_mcp_tool)
 * ========================================================================= */
static bool mnai_parse_rev_binding(const uint8_t *raw, size_t len, const char *exp_prop_sha,
                                   bool *out_base_present, char out_base_sha[65]) {
    *out_base_present = false;
    out_base_sha[0] = '\0';
    if (raw == NULL || len < 82U || len > 160U || raw[len - 1U] != '\n') { return false; }
    const char *s = (const char *)raw;
    const char *pfx = "mnai.revision.v1 ";
    size_t pl = strlen(pfx);
    if (len <= pl + 66U || memcmp(s, pfx, pl) != 0) { return false; }
    const char *b_start = s + pl;
    const char *sp = (const char *)memchr(b_start, ' ', (len - 1U) - pl);
    if (sp == NULL) { return false; }
    size_t bl = (size_t)(sp - b_start);
    const char *p_start = sp + 1;
    size_t p_rem = (size_t)((s + len - 1U) - p_start);
    if (p_rem != 64U || memcmp(p_start, exp_prop_sha, 64U) != 0) { return false; }
    if (bl == 6U && memcmp(b_start, "absent", 6U) == 0) {
        *out_base_present = false;
        return true;
    }
    if (bl == 64U) {
        memcpy(out_base_sha, b_start, 64U);
        out_base_sha[64] = '\0';
        if (mnai_is_valid_sha256_hex(out_base_sha)) {
            *out_base_present = true;
            return true;
        }
        out_base_sha[0] = '\0';
    }
    return false;
}

#ifndef _WIN32
static int mnai_open_parent_dir_nofollow_ex(const char *rel, bool create_missing, char out_leaf[256], bool *out_missing_parent) {
    if (out_missing_parent != NULL) { *out_missing_parent = false; }
    if (rel == NULL || rel[0] == '\0' || strlen(rel) >= 256U) { return -2; }
    int dflags = O_RDONLY | O_DIRECTORY;
#ifdef O_CLOEXEC
    dflags |= O_CLOEXEC;
#endif
    int dfd = open(".", dflags);
    if (dfd < 0) { return -1; }
    const char *p = rel;
    for (;;) {
        const char *sl = strchr(p, '/');
        if (sl == NULL) {
            size_t ll = strlen(p);
            if (ll == 0U || ll >= 256U || strcmp(p, ".") == 0 || strcmp(p, "..") == 0) { close(dfd); return -2; }
            memcpy(out_leaf, p, ll + 1U);
            return dfd;
        }
        size_t slen = (size_t)(sl - p);
        if (slen == 0U || slen >= 256U || (slen == 1U && p[0] == '.') || (slen == 2U && p[0] == '.' && p[1] == '.')) {
            close(dfd); return -2;
        }
        char seg[256];
        memcpy(seg, p, slen); seg[slen] = '\0';
        int nfd = openat(dfd, seg, dflags | O_NOFOLLOW);
        if (nfd < 0) {
            struct stat sst;
            if (fstatat(dfd, seg, &sst, AT_SYMLINK_NOFOLLOW) == 0) {
                close(dfd);
                return S_ISLNK(sst.st_mode) ? -2 : MNAI_BASE_UNAVAILABLE;
            }
            if (errno != ENOENT) {
                int e = errno;
                close(dfd);
                return (e == ELOOP) ? -2 : MNAI_BASE_UNAVAILABLE;
            }
            if (!create_missing) {
                const char *q = sl + 1;
                for (;;) {
                    const char *nsl = strchr(q, '/');
                    if (nsl == NULL) {
                        size_t ll = strlen(q);
                        if (ll == 0U || ll >= 256U || strcmp(q, ".") == 0 || strcmp(q, "..") == 0) { close(dfd); return -2; }
                        memcpy(out_leaf, q, ll + 1U);
                        close(dfd);
                        if (out_missing_parent != NULL) { *out_missing_parent = true; }
                        errno = ENOENT;
                        return -1;
                    }
                    size_t qlen = (size_t)(nsl - q);
                    if (qlen == 0U || qlen >= 256U || (qlen == 1U && q[0] == '.') || (qlen == 2U && q[0] == '.' && q[1] == '.')) {
                        close(dfd); return -2;
                    }
                    q = nsl + 1;
                }
            }
            if (mkdirat(dfd, seg, 0777) == 0 || errno == EEXIST) {
                (void)fsync(dfd);
                nfd = openat(dfd, seg, dflags | O_NOFOLLOW);
            }
        }
        close(dfd);
        if (nfd < 0) { return (errno == ELOOP) ? -2 : -1; }
        dfd = nfd;
        p = sl + 1;
    }
}

static int mnai_posix_read_live_at(int pfd, const char *leaf, bool *out_present, bool *out_hardlink,
                                   mode_t *out_mode, dev_t *out_dev, ino_t *out_ino,
                                   uint8_t **out_buf, size_t *out_len, char out_sha[65]) {
    *out_present = false;
    if (out_hardlink != NULL) { *out_hardlink = false; }
    if (out_mode != NULL) { *out_mode = 0; }
    if (out_dev != NULL) { *out_dev = 0; }
    if (out_ino != NULL) { *out_ino = 0; }
    if (out_buf != NULL) { *out_buf = NULL; }
    if (out_len != NULL) { *out_len = 0U; }
    out_sha[0] = '\0';
    int oflags = O_RDONLY | O_NOFOLLOW | O_NONBLOCK;
#ifdef O_CLOEXEC
    oflags |= O_CLOEXEC;
#endif
    int lfd = openat(pfd, leaf, oflags);
    if (lfd < 0) {
        int oerr = errno;
        struct stat xst;
        if (fstatat(pfd, leaf, &xst, AT_SYMLINK_NOFOLLOW) != 0) {
            if (errno == ENOENT && oerr == ENOENT) { return 0; }
            return (errno == ELOOP || oerr == ELOOP) ? -2 : MNAI_BASE_UNAVAILABLE;
        }
        if (S_ISLNK(xst.st_mode)) { return -2; }
        return MNAI_BASE_UNAVAILABLE;
    }
    struct stat st;
    if (fstat(lfd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
        close(lfd);
        return MNAI_BASE_UNAVAILABLE;
    }
    if ((uint64_t)st.st_size > (uint64_t)MNAI_MAX_REVIEW_BYTES) {
        close(lfd);
        return MNAI_BASE_UNAVAILABLE;
    }
    size_t sz = (size_t)st.st_size;
    uint8_t *buf = (uint8_t *)malloc(sz + 1U);
    if (buf == NULL) { close(lfd); return -1; }
    size_t off = 0U;
    while (off < sz) {
        ssize_t r = read(lfd, buf + off, sz - off);
        if (r < 0 && errno == EINTR) { continue; }
        if (r <= 0) { free(buf); close(lfd); return MNAI_STALE; }
        off += (size_t)r;
    }
    uint8_t extra = 0U;
    ssize_t er;
    do { er = read(lfd, &extra, 1U); } while (er < 0 && errno == EINTR);
    close(lfd);
    if (er != 0) { free(buf); return MNAI_STALE; }
    buf[sz] = 0U;
    if (memchr(buf, 0, sz) != NULL || !mnai_utf8_ok(buf, sz)) {
        free(buf);
        return MNAI_BASE_UNAVAILABLE;
    }
    *out_present = true;
    if (out_hardlink != NULL) { *out_hardlink = (st.st_nlink != 1); }
    if (out_mode != NULL) { *out_mode = st.st_mode & (mode_t)07777; }
    if (out_dev != NULL) { *out_dev = st.st_dev; }
    if (out_ino != NULL) { *out_ino = st.st_ino; }
    mnai_sha256_hex(buf, sz, out_sha);
    if (out_len != NULL) { *out_len = sz; }
    if (out_buf != NULL) { *out_buf = buf; } else { free(buf); }
    return 0;
}

static int mnai_posix_stage_temp_at(int pfd, const char *leaf, size_t idx, const uint8_t *d, size_t n,
                                    bool preserve_mode, mode_t live_mode,
                                    char out_tmp[64], dev_t *out_dev, ino_t *out_ino) {
    out_tmp[0] = '\0';
    int fd = -1;
    unsigned long pid = (unsigned long)getpid();
    mode_t init_mode = preserve_mode ? (mode_t)0600 : (mode_t)0666;
    for (unsigned int t = 0U; t < 128U && fd < 0; ++t) {
        (void)snprintf(out_tmp, 64U, ".mnai-apply-%lu-%zu-%u", pid, idx, t);
        if (strcmp(out_tmp, leaf) == 0) { continue; }
        int oflags = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW;
#ifdef O_CLOEXEC
        oflags |= O_CLOEXEC;
#endif
        fd = openat(pfd, out_tmp, oflags, init_mode);
        if (fd < 0 && errno != EEXIST) { break; }
    }
    if (fd < 0) { out_tmp[0] = '\0'; return -1; }
    size_t off = 0U;
    while (off < n) {
        ssize_t w = write(fd, d + off, n - off);
        if (w < 0 && errno == EINTR) { continue; }
        if (w <= 0) { break; }
        off += (size_t)w;
    }
    bool ok = (off == n);
    if (ok && preserve_mode) {
        if (fchmod(fd, live_mode & (mode_t)07777) != 0) { ok = false; }
    }
    struct stat nst;
    if (ok) {
        if (fstat(fd, &nst) != 0) { ok = false; }
        else {
            if (out_dev != NULL) { *out_dev = nst.st_dev; }
            if (out_ino != NULL) { *out_ino = nst.st_ino; }
        }
    }
    if (ok && fsync(fd) != 0) { ok = false; }
    if (close(fd) != 0) { ok = false; }
    if (!ok) {
        if (unlinkat(pfd, out_tmp, 0) == 0 || errno == ENOENT) {
            out_tmp[0] = '\0';
            return -1;
        }
        return MNAI_CLEANUP_ERR;
    }
    return 0;
}

static int mnai_posix_swap_at(int pfd, const char *tmp_leaf, const char *leaf, size_t idx) {
    (void)idx;
#ifdef __APPLE__
    if (renameatx_np(pfd, tmp_leaf, pfd, leaf, RENAME_SWAP) == 0) { return 0; }
    if (errno == ENOENT) { return MNAI_STALE; }
    return -1;
#elif defined(__linux__) && defined(SYS_renameat2)
#ifndef RENAME_EXCHANGE
#define RENAME_EXCHANGE (1U << 1)
#endif
    if (syscall(SYS_renameat2, pfd, tmp_leaf, pfd, leaf, (unsigned int)RENAME_EXCHANGE) == 0) { return 0; }
    if (errno == ENOENT) { return MNAI_STALE; }
    return -1;
#else
    (void)pfd; (void)tmp_leaf; (void)leaf;
    return -1;
#endif
}

static int mnai_posix_publish_excl_at(int pfd, const char *tmp_leaf, const char *leaf) {
#ifdef __APPLE__
    if (renameatx_np(pfd, tmp_leaf, pfd, leaf, RENAME_EXCL) == 0) { return 0; }
    if (errno == EEXIST) { return MNAI_STALE; }
    if (errno != ENOSYS && errno != ENOTSUP && errno != EINVAL) { return -1; }
#elif defined(__linux__) && defined(SYS_renameat2)
#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE (1U << 0)
#endif
    if (syscall(SYS_renameat2, pfd, tmp_leaf, pfd, leaf, (unsigned int)RENAME_NOREPLACE) == 0) { return 0; }
    if (errno == EEXIST) { return MNAI_STALE; }
    if (errno != ENOSYS && errno != EINVAL) { return -1; }
#endif
    if (linkat(pfd, tmp_leaf, pfd, leaf, 0) == 0) {
        if (unlinkat(pfd, tmp_leaf, 0) != 0) { return MNAI_CLEANUP_ERR; }
        return 0;
    }
    return (errno == EEXIST) ? MNAI_STALE : -1;
}

static bool mnai_posix_preserve_recovery_at(int stage_dirfd, int pfd, const char *src_leaf, size_t idx, const char *sp_leaf) {
    if (src_leaf == NULL || src_leaf[0] == '\0') { return false; }
    if (mkdirat(stage_dirfd, ".recovery", 0700) != 0 && errno != EEXIST) { return false; }
    int dflags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW;
#ifdef O_CLOEXEC
    dflags |= O_CLOEXEC;
#endif
    int rfd = openat(stage_dirfd, ".recovery", dflags);
    if (rfd < 0) { return false; }
    char rname[320];
    unsigned long pid = (unsigned long)getpid();
    bool saved = false;
    for (unsigned int t = 0U; t < 64U && !saved; ++t) {
        int w = snprintf(rname, sizeof(rname), "bak_%lu_%zu_%u_%s", pid, idx, t, sp_leaf);
        if (w <= 0 || (size_t)w >= sizeof(rname) || (size_t)w > 250U) {
            (void)snprintf(rname, sizeof(rname), "bak_%lu_%zu_%u.bak", pid, idx, t);
        }
        struct stat est;
        if (fstatat(rfd, rname, &est, AT_SYMLINK_NOFOLLOW) == 0) { continue; }
        if (errno != ENOENT) { break; }
        if (renameat(pfd, src_leaf, rfd, rname) == 0) {
            saved = (fsync(rfd) == 0 || errno == EINVAL) && (fsync(pfd) == 0 || errno == EINVAL);
            break;
        }
        if (errno == EXDEV) {
            size_t bn = 0U;
            uint8_t *b = mnai_stage_read_at(pfd, src_leaf, MNAI_MAX_REVIEW_BYTES, &bn);
            if (b != NULL) {
                if (mnai_stage_publish_at(rfd, rname, b, bn, false, NULL) == 0) {
                    if (unlinkat(pfd, src_leaf, 0) == 0 && (fsync(pfd) == 0 || errno == EINVAL)) { saved = true; }
                }
                free(b);
            }
            break;
        }
        break;
    }
    close(rfd);
    if (saved) { (void)fsync(stage_dirfd); }
    return saved;
}
#else
static bool mnai_win_ensure_parent_dirs(const char *rel) {
    if (rel == NULL || rel[0] == '\0' || strlen(rel) >= 256U) { return false; }
    char buf[256];
    for (size_t i = 0U; rel[i] != '\0'; ++i) {
        if (rel[i] == '/') {
            if (i == 0U) { return false; }
            memcpy(buf, rel, i);
            buf[i] = '\0';
            if (mnai_pal_is_symlink(buf)) { return false; }
            if (!mnai_pal_is_dir(buf)) {
                wchar_t wbuf[1024];
                if (!mnai_u8_to_w(buf, wbuf, 1024U)) { return false; }
                if (_wmkdir(wbuf) != 0 && errno != EEXIST) { return false; }
                if (!mnai_pal_is_dir(buf) || mnai_pal_is_symlink(buf)) { return false; }
            }
        }
    }
    return true;
}

static int mnai_win_read_handle_verified(HANDLE h, BY_HANDLE_FILE_INFORMATION *out_fi,
                                         uint8_t **out_buf, size_t *out_len, char out_sha[65]) {
    if (out_buf != NULL) { *out_buf = NULL; }
    if (out_len != NULL) { *out_len = 0U; }
    out_sha[0] = '\0';
    if (GetFileType(h) != FILE_TYPE_DISK) { return MNAI_BASE_UNAVAILABLE; }
    BY_HANDLE_FILE_INFORMATION fi;
    if (!GetFileInformationByHandle(h, &fi) ||
        (fi.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) != 0) {
        return MNAI_BASE_UNAVAILABLE;
    }
    LARGE_INTEGER li;
    if (!GetFileSizeEx(h, &li) || li.QuadPart < 0 || (uint64_t)li.QuadPart > (uint64_t)MNAI_MAX_REVIEW_BYTES) {
        return MNAI_BASE_UNAVAILABLE;
    }
    LARGE_INTEGER zero_off; zero_off.QuadPart = 0;
    if (!SetFilePointerEx(h, zero_off, NULL, FILE_BEGIN)) { return MNAI_BASE_UNAVAILABLE; }
    size_t sz = (size_t)li.QuadPart;
    uint8_t *b = (uint8_t *)malloc(sz + 1U);
    if (b == NULL) { return -1; }
    size_t off = 0U;
    while (off < sz) {
        DWORD want = (DWORD)(sz - off);
        DWORD got = 0U;
        if (!ReadFile(h, b + off, want, &got, NULL) || got == 0U) { free(b); return MNAI_STALE; }
        off += (size_t)got;
    }
    uint8_t extra = 0U; DWORD got2 = 0U;
    if (!ReadFile(h, &extra, 1U, &got2, NULL) || got2 != 0U) { free(b); return MNAI_STALE; }
    b[sz] = 0U;
    if (memchr(b, 0, sz) != NULL || !mnai_utf8_ok(b, sz)) { free(b); return MNAI_BASE_UNAVAILABLE; }
    mnai_sha256_hex(b, sz, out_sha);
    if (out_fi != NULL) { *out_fi = fi; }
    if (out_len != NULL) { *out_len = sz; }
    if (out_buf != NULL) { *out_buf = b; } else { free(b); }
    return 0;
}

static bool mnai_win_preserve_recovery(const char *bak_path, size_t idx, const char *sp_leaf) {
    if (bak_path == NULL || bak_path[0] == '\0') { return false; }
    if (mnai_pal_is_symlink(".mnai-stage/.recovery")) { return false; }
    if (!mnai_pal_is_dir(".mnai-stage/.recovery")) {
        if (mnai_pal_mkdir_0700(".mnai-stage/.recovery") != 0 && !mnai_pal_is_dir(".mnai-stage/.recovery")) { return false; }
    }
    wchar_t wsrc[1024], wdst[1024];
    if (!mnai_u8_to_w(bak_path, wsrc, 1024U)) { return false; }
    unsigned long pid = (unsigned long)GetCurrentProcessId();
    for (unsigned int t = 0U; t < 64U; ++t) {
        char dst[512];
        int w = snprintf(dst, sizeof(dst), ".mnai-stage/.recovery/bak_%lu_%zu_%u_%s", pid, idx, t, sp_leaf);
        if (w <= 0 || (size_t)w >= sizeof(dst)) {
            (void)snprintf(dst, sizeof(dst), ".mnai-stage/.recovery/bak_%lu_%zu_%u.bak", pid, idx, t);
        }
        if (!mnai_u8_to_w(dst, wdst, 1024U)) { continue; }
        if (MoveFileExW(wsrc, wdst, 0)) { return true; }
        if (GetLastError() != ERROR_ALREADY_EXISTS && GetLastError() != ERROR_FILE_EXISTS) { break; }
    }
    return false;
}

static uint64_t g_mnai_win_bak_seq = 0ULL;

static bool mnai_win_delete_open_handle(HANDLE h) {
    FILE_DISPOSITION_INFO disp;
    disp.DeleteFile = TRUE;
    bool ok = (SetFileInformationByHandle(h, FileDispositionInfo, &disp, (DWORD)sizeof(disp)) != 0);
    if (!CloseHandle(h)) { ok = false; }
    return ok;
}

static int mnai_win_reserve_bak_file(size_t idx, const char *rel, const char *prop_sha,
                                     DWORD exp_vol, char out_bak[360],
                                     BY_HANDLE_FILE_INFORMATION *out_res_id, bool *out_has_res_id) {
    out_bak[0] = '\0';
    if (out_has_res_id != NULL) { *out_has_res_id = false; }
    if (out_res_id != NULL) { memset(out_res_id, 0, sizeof(*out_res_id)); }
    if (!mnai_win_ensure_stage_subdir(".mnai-stage/.bak", exp_vol)) { return -1; }
    unsigned long pid = (unsigned long)GetCurrentProcessId();
    for (unsigned int t = 0U; t < 64U; ++t) {
        uint64_t seq = ++g_mnai_win_bak_seq;
        uint64_t tick = (uint64_t)GetTickCount64();
        char seed[640], shx[65];
        int sw = snprintf(seed, sizeof(seed), "%lu:%llu:%llu:%zu:%u:%s:%s",
                          pid, (unsigned long long)(tick ^ ((uint64_t)pid << 16)),
                          (unsigned long long)seq, idx, t,
                          rel != NULL ? rel : "", prop_sha != NULL ? prop_sha : "");
        if (sw <= 0) { return -1; }
        size_t slen = ((size_t)sw < sizeof(seed)) ? (size_t)sw : (sizeof(seed) - 1U);
        mnai_sha256_hex((const uint8_t *)seed, slen, shx);
        (void)snprintf(out_bak, 360U, ".mnai-stage/.bak/b_%.32s.bak", shx);
        wchar_t wbak[1024];
        if (!mnai_u8_to_w(out_bak, wbak, 1024U)) { out_bak[0] = '\0'; return -1; }
        HANDLE bh = CreateFileW(wbak, GENERIC_WRITE | DELETE | FILE_READ_ATTRIBUTES, 0, NULL,
                                CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (bh == INVALID_HANDLE_VALUE) {
            DWORD e = GetLastError();
            if (e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS) { out_bak[0] = '\0'; continue; }
            out_bak[0] = '\0';
            return -1;
        }
        BY_HANDLE_FILE_INFORMATION bfi;
        bool ok = GetFileInformationByHandle(bh, &bfi) != 0 &&
                  (bfi.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) == 0 &&
                  bfi.dwVolumeSerialNumber == exp_vol &&
                  bfi.nFileSizeHigh == 0U && bfi.nFileSizeLow == 0U;
        if (!ok) {
            if (mnai_win_delete_open_handle(bh)) {
                out_bak[0] = '\0';
                return -1;
            }
            return MNAI_CLEANUP_ERR;
        }
        if (!CloseHandle(bh)) {
            return MNAI_CLEANUP_ERR;
        }
        if (out_res_id != NULL) { *out_res_id = bfi; }
        if (out_has_res_id != NULL) { *out_has_res_id = true; }
        return 0;
    }
    out_bak[0] = '\0';
    return -1;
}

static bool mnai_win_rename_handle_aside(HANDLE h, size_t idx, const char *rel, const char *prop_sha,
                                         DWORD exp_vol) {
    if (!mnai_win_ensure_stage_subdir(".mnai-stage/.bak", exp_vol)) { return false; }
    unsigned long pid = (unsigned long)GetCurrentProcessId();
    for (unsigned int t = 0U; t < 64U; ++t) {
        uint64_t seq = ++g_mnai_win_bak_seq;
        uint64_t tick = (uint64_t)GetTickCount64();
        char seed[640], shx[65], rel_aside[128];
        int sw = snprintf(seed, sizeof(seed), "rb:%lu:%llu:%llu:%zu:%u:%s:%s",
                          pid, (unsigned long long)(tick ^ ((uint64_t)pid << 16)),
                          (unsigned long long)seq, idx, t,
                          rel != NULL ? rel : "", prop_sha != NULL ? prop_sha : "");
        if (sw <= 0) { return false; }
        size_t slen = ((size_t)sw < sizeof(seed)) ? (size_t)sw : (sizeof(seed) - 1U);
        mnai_sha256_hex((const uint8_t *)seed, slen, shx);
        (void)snprintf(rel_aside, sizeof(rel_aside), ".mnai-stage/.bak/rb_%.32s.tmp", shx);
        wchar_t wrel_aside[1024], wfull[1024];
        if (!mnai_u8_to_w(rel_aside, wrel_aside, 1024U)) { return false; }
        DWORD fn = GetFullPathNameW(wrel_aside, 1024U, wfull, NULL);
        if (fn == 0U || fn >= 1020U) { return false; }
        union {
            FILE_RENAME_INFO fri;
            uint8_t raw[sizeof(FILE_RENAME_INFO) + 1026U * sizeof(WCHAR)];
        } rbuf;
        memset(&rbuf, 0, sizeof(rbuf));
        rbuf.fri.ReplaceIfExists = FALSE;
        rbuf.fri.RootDirectory = NULL;
        rbuf.fri.FileNameLength = (DWORD)((size_t)fn * sizeof(WCHAR));
        memcpy(rbuf.fri.FileName, wfull, ((size_t)fn + 1U) * sizeof(WCHAR));
        DWORD rsz = (DWORD)(offsetof(FILE_RENAME_INFO, FileName) + ((size_t)fn + 1U) * sizeof(WCHAR));
        if (SetFileInformationByHandle(h, FileRenameInfo, &rbuf.fri, rsz) != 0) {
            return true;
        }
        DWORD e = GetLastError();
        if (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS) { continue; }
        return false;
    }
    return false;
}
#endif

typedef struct {
    char rel[256];
    char leaf[256];
} mnai_status_pair_t;

static int mnai_cmp_status_pair(const void *a, const void *b) {
    const mnai_status_pair_t *pa = (const mnai_status_pair_t *)a;
    const mnai_status_pair_t *pb = (const mnai_status_pair_t *)b;
    return strcmp(pa->rel, pb->rel);
}

static int mnai_op_stage_status(mnai_buf_t *jb) {
    if (mnai_pal_is_symlink(".mnai-stage")) { return -2; }
    if (!mnai_pal_is_dir(".mnai-stage")) {
        mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"staged_count\":0,\"clean_count\":0,\"conflict_count\":0,\"files\":[]}");
        return jb->bad ? -1 : 0;
    }
    mnai_slist_t leaves = {0};
#ifdef _WIN32
    HANDLE dirh = CreateFileW(L".mnai-stage", FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (dirh == INVALID_HANDLE_VALUE) { return -1; }
    BY_HANDLE_FILE_INFORMATION dinfo;
    if (!GetFileInformationByHandle(dirh, &dinfo) || (dinfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (dinfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        CloseHandle(dirh); return -2;
    }
    HANDLE lock = CreateFileW(L".mnai-stage\\.mnai-lock", GENERIC_WRITE, 0, NULL, CREATE_NEW,
                              FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (lock == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        CloseHandle(dirh);
        return (err == ERROR_FILE_EXISTS || err == ERROR_SHARING_VIOLATION) ? MNAI_STALE : -1;
    }
    if (!mnai_list_dir_names(".mnai-stage", &leaves)) { CloseHandle(lock); CloseHandle(dirh); mnai_slist_free(&leaves); return -1; }
#else
    int lock = open(".mnai-stage", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (lock < 0) { return -1; }
    if (flock(lock, LOCK_SH | LOCK_NB) != 0 || !mnai_stage_dir_same(lock) || !mnai_stage_list_fd(lock, &leaves)) {
        close(lock); mnai_slist_free(&leaves); return MNAI_STALE;
    }
#endif
    mnai_status_pair_t *pairs = (leaves.n > 0U) ? (mnai_status_pair_t *)calloc(leaves.n, sizeof(mnai_status_pair_t)) : NULL;
    if (leaves.n > 0U && pairs == NULL) {
#ifdef _WIN32
        CloseHandle(lock); CloseHandle(dirh);
#else
        close(lock);
#endif
        mnai_slist_free(&leaves);
        return -1;
    }
    size_t n_pairs = 0U, corrupt_cnt = 0U, tx_cnt = 0U;
    for (size_t i = 0U; i < leaves.n; ++i) {
        const char *lf = leaves.v[i];
        if (mnai_is_stage_aux_leaf(lf)) { continue; }
        if (mnai_is_stage_tx_leaf(lf)) { ++tx_cnt; continue; }
        char rel[256];
        if (!mnai_stage_decode_leaf(lf, rel)) {
            ++corrupt_cnt;
            continue;
        }
        memcpy(pairs[n_pairs].rel, rel, strlen(rel) + 1U);
        (void)snprintf(pairs[n_pairs].leaf, sizeof(pairs[n_pairs].leaf), "%s", lf);
        ++n_pairs;
    }
    if (n_pairs > 1U) {
        qsort(pairs, n_pairs, sizeof(mnai_status_pair_t), mnai_cmp_status_pair);
    }

    mnai_buf_t items, rcpt_raw;
    mnai_buf_init(&items); mnai_buf_init(&rcpt_raw);
    mnai_buf_puts(&rcpt_raw, "mnai.stage.receipt.v1\n");
    size_t stg_cnt = 0U, clean_cnt = 0U, conf_cnt = 0U;
    for (size_t i = 0U; i < n_pairs; ++i) {
        const char *rel = pairs[i].rel;
        const char *lf = pairs[i].leaf;
        size_t pn = 0U;
#ifdef _WIN32
        char sp[512]; (void)snprintf(sp, sizeof(sp), ".mnai-stage/%s", lf);
        uint8_t *prop = mnai_raw_read_nofollow(sp, MNAI_MAX_REVIEW_BYTES, &pn);
#else
        uint8_t *prop = mnai_stage_read_at(lock, lf, MNAI_MAX_REVIEW_BYTES, &pn);
#endif
        const char *state = "CORRUPT_PROPOSAL";
        char prop_sha[65] = {0}, base_sha[65] = {0}, live_sha[65] = {0};
        bool base_pres = false, have_prop = false, live_pres = false;
        if (prop != NULL && memchr(prop, 0, pn) == NULL && mnai_utf8_ok(prop, pn) && !mnai_has_secret_prefix((const char *)prop, pn)) {
            mnai_sha256_hex(prop, pn, prop_sha);
            have_prop = true;
            char mpath[160]; mnai_revision_path(rel, prop_sha, mpath);
            size_t mn = 0U;
#ifdef _WIN32
            uint8_t *mraw = mnai_raw_read_nofollow(mpath, 160U, &mn);
#else
            uint8_t *mraw = mnai_stage_read_at(lock, mpath + 12U, 160U, &mn);
#endif
            if (mraw != NULL && mnai_parse_rev_binding(mraw, mn, prop_sha, &base_pres, base_sha)) {
                bool live_hardlink = false;
                int lrc = 0;
#ifdef _WIN32
                if (mnai_has_symlink(rel)) { lrc = -2; }
                else {
                    wchar_t wrel[1024];
                    if (!mnai_u8_to_w(rel, wrel, 1024U)) { lrc = -2; }
                    else {
                        HANDLE lh = CreateFileW(wrel, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                                NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
                        if (lh == INVALID_HANDLE_VALUE) {
                            DWORD le = GetLastError();
                            if (le != ERROR_FILE_NOT_FOUND && le != ERROR_PATH_NOT_FOUND) { lrc = MNAI_BASE_UNAVAILABLE; }
                        } else {
                            BY_HANDLE_FILE_INFORMATION lfi;
                            lrc = mnai_win_read_handle_verified(lh, &lfi, NULL, NULL, live_sha);
                            CloseHandle(lh);
                            if (lrc == 0) {
                                live_pres = true;
                                live_hardlink = (lfi.nNumberOfLinks != 1) || !mnai_unique_target(rel);
                            }
                        }
                    }
                }
#else
                if (mnai_has_symlink(rel)) { lrc = -2; }
                else {
                    char lleaf[256];
                    bool missing_par = false;
                    int pfd = mnai_open_parent_dir_nofollow_ex(rel, false, lleaf, &missing_par);
                    if (pfd < 0) {
                        lrc = missing_par ? 0 : pfd;
                    } else {
                        lrc = mnai_posix_read_live_at(pfd, lleaf, &live_pres, &live_hardlink,
                                                      NULL, NULL, NULL, NULL, NULL, live_sha);
                        close(pfd);
                        if (lrc == 0 && live_pres && !live_hardlink && !mnai_unique_target_at(lock, rel)) {
                            live_hardlink = true;
                        }
                    }
                }
#endif
                if (lrc != 0) { state = "LIVE_UNAVAILABLE"; }
                else if (live_pres && live_hardlink) { state = "CONFLICT_HARDLINK"; }
                else if (!base_pres && !live_pres) { state = "CREATE_NEW"; }
                else if (!base_pres && live_pres) { state = "CONFLICT_LIVE_EXISTS"; }
                else if (base_pres && !live_pres) { state = "STALE_LIVE_DELETED"; }
                else if (strcmp(live_sha, base_sha) == 0) { state = "CLEAN"; }
                else { state = "STALE_LIVE_DRIFT"; }
            } else {
                state = "CORRUPT_BINDING";
            }
            free(mraw);
        }
        free(prop);
        bool is_clean = (strcmp(state, "CLEAN") == 0 || strcmp(state, "CREATE_NEW") == 0);
        if (is_clean) {
            ++clean_cnt;
            mnai_buf_puts(&rcpt_raw, rel); mnai_buf_putc(&rcpt_raw, '\t');
            mnai_buf_puts(&rcpt_raw, base_pres ? base_sha : "absent"); mnai_buf_putc(&rcpt_raw, '\t');
            mnai_buf_puts(&rcpt_raw, prop_sha); mnai_buf_putc(&rcpt_raw, '\n');
        } else { ++conf_cnt; }
        if (stg_cnt++) { mnai_buf_putc(&items, ','); }
        mnai_buf_puts(&items, "{\"path\":\""); mnai_buf_json_esc(&items, rel, strlen(rel));
        mnai_buf_puts(&items, "\",\"state\":\""); mnai_buf_puts(&items, state);
        mnai_buf_puts(&items, "\",\"staged_bytes\":"); mnai_buf_u64(&items, (uint64_t)pn);
        if (have_prop) { mnai_buf_puts(&items, ",\"proposal_sha256\":\""); mnai_buf_puts(&items, prop_sha); mnai_buf_putc(&items, '"'); }
        if (base_pres) { mnai_buf_puts(&items, ",\"base_sha256\":\""); mnai_buf_puts(&items, base_sha); mnai_buf_putc(&items, '"'); }
        else { mnai_buf_puts(&items, ",\"base_sha256\":null"); }
        if (live_pres) { mnai_buf_puts(&items, ",\"live_sha256\":\""); mnai_buf_puts(&items, live_sha); mnai_buf_putc(&items, '"'); }
        else { mnai_buf_puts(&items, ",\"live_sha256\":null"); }
        mnai_buf_putc(&items, '}');
    }
    for (size_t i = 0U; i < tx_cnt; ++i) {
        ++conf_cnt;
        if (stg_cnt++) { mnai_buf_putc(&items, ','); }
        mnai_buf_puts(&items, "{\"path\":\"[INCOMPLETE_TRANSACTION]\",\"state\":\"INCOMPLETE_APPLY_TX\",\"staged_bytes\":0,\"base_sha256\":null,\"live_sha256\":null}");
    }
    for (size_t i = 0U; i < corrupt_cnt; ++i) {
        ++conf_cnt;
        if (stg_cnt++) { mnai_buf_putc(&items, ','); }
        mnai_buf_puts(&items, "{\"path\":\"[CORRUPT_STAGE_ENTRY]\",\"state\":\"CORRUPT_LEAF\",\"corrupt_leaf\":true,\"staged_bytes\":0,\"base_sha256\":null,\"live_sha256\":null}");
    }
    free(pairs);
#ifdef _WIN32
    CloseHandle(lock);
    CloseHandle(dirh);
#else
    bool dir_ok = mnai_stage_dir_same(lock);
    close(lock);
    if (!dir_ok) { mnai_slist_free(&leaves); mnai_buf_free(&rcpt_raw); mnai_buf_free(&items); return MNAI_STALE; }
#endif
    mnai_slist_free(&leaves);
    if (items.bad || rcpt_raw.bad) {
        mnai_buf_free(&rcpt_raw);
        mnai_buf_free(&items);
        return -1;
    }
    char rcpt_hx[65];
    mnai_sha256_hex((const uint8_t *)(rcpt_raw.d ? rcpt_raw.d : ""), rcpt_raw.n, rcpt_hx);
    mnai_buf_free(&rcpt_raw);
    mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"staged_count\":"); mnai_buf_u64(jb, (uint64_t)stg_cnt);
    mnai_buf_puts(jb, ",\"clean_count\":"); mnai_buf_u64(jb, (uint64_t)clean_cnt);
    mnai_buf_puts(jb, ",\"conflict_count\":"); mnai_buf_u64(jb, (uint64_t)conf_cnt);
    if (corrupt_cnt > 0U) {
        mnai_buf_puts(jb, ",\"corrupt_count\":"); mnai_buf_u64(jb, (uint64_t)corrupt_cnt);
    }
    if (clean_cnt > 0U && conf_cnt == 0U) {
        mnai_buf_puts(jb, ",\"stage_receipt\":\""); mnai_buf_puts(jb, rcpt_hx); mnai_buf_putc(jb, '"');
    }
    mnai_buf_puts(jb, ",\"files\":[");
    if (items.n > 0U) { mnai_buf_put(jb, items.d, items.n); }
    mnai_buf_puts(jb, "]}");
    mnai_buf_free(&items);
    return jb->bad ? -1 : 0;
}

typedef struct {
    char rel[256];
    char sp_leaf[512];
    char rev_leaf[160];
    uint8_t *prop;
    size_t prop_len;
    char prop_sha[65];
    bool base_pres;
    char base_sha[65];
    bool live_pres;
    uint8_t *live_backup;
    size_t live_backup_len;
    char live_sha[65];
    bool applied;
    bool has_displaced_tmp;
#ifdef _WIN32
    HANDLE win_live_h;
    BY_HANDLE_FILE_INFORMATION win_id;
    BY_HANDLE_FILE_INFORMATION win_new_id;
    BY_HANDLE_FILE_INFORMATION win_bak_res_id;
    BY_HANDLE_FILE_INFORMATION win_displaced_id;
    bool win_has_new_id;
    bool win_has_bak_res_id;
    bool win_has_displaced_id;
    bool win_tmp_cleanup_failed;
    bool win_bak_cleanup_failed;
    bool win_replace_attempted;
    char win_tmp_path[360];
    char win_bak_path[360];
#else
    int pfd;
    char leaf_name[256];
    char tmp_leaf[64];
    mode_t live_mode;
    dev_t live_dev;
    ino_t live_ino;
    dev_t new_dev;
    ino_t new_ino;
#endif
} mnai_apply_item_t;

static void mnai_apply_items_free(mnai_apply_item_t *it, size_t n) {
    if (it == NULL) { return; }
    for (size_t i = 0U; i < n; ++i) {
        free(it[i].prop);
        free(it[i].live_backup);
#ifdef _WIN32
        if (it[i].win_live_h != INVALID_HANDLE_VALUE && it[i].win_live_h != NULL) {
            CloseHandle(it[i].win_live_h);
        }
#else
        if (it[i].pfd >= 0) { close(it[i].pfd); }
#endif
    }
    free(it);
}

static int mnai_op_apply(const char *const *paths, size_t n_paths, bool apply_all,
                         bool dry_run, bool force, const char *expect_receipt, mnai_buf_t *jb) {
    if (expect_receipt != NULL && !mnai_is_valid_sha256_hex(expect_receipt)) { return -2; }
    if (!apply_all && (paths == NULL || n_paths == 0U || n_paths > MNAI_MAX_BATCH_ITEMS)) { return -2; }
    if (mnai_pal_is_symlink(".mnai-stage")) { return -2; }
#ifdef _WIN32
    DWORD stg_attr = GetFileAttributesW(L".mnai-stage");
    if (stg_attr == INVALID_FILE_ATTRIBUTES) {
        DWORD serr = GetLastError();
        if (serr == ERROR_FILE_NOT_FOUND || serr == ERROR_PATH_NOT_FOUND) {
            if (apply_all) {
                char empty_rcpt[65];
                const char *eraw = "mnai.stage.receipt.v1\n";
                mnai_sha256_hex((const uint8_t *)eraw, strlen(eraw), empty_rcpt);
                if (expect_receipt != NULL && strcmp(expect_receipt, empty_rcpt) != 0) { return MNAI_STALE; }
                DWORD stg_after = GetFileAttributesW(L".mnai-stage");
                if (stg_after != INVALID_FILE_ATTRIBUTES) { return MNAI_STALE; }
                DWORD gle = GetLastError();
                if (gle != ERROR_FILE_NOT_FOUND && gle != ERROR_PATH_NOT_FOUND) { return -1; }
                mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"applied_count\":0,\"dry_run\":");
                mnai_buf_puts(jb, dry_run ? "true,\"applied\":false" : "false,\"applied\":true");
                mnai_buf_puts(jb, ",\"stage_receipt\":\""); mnai_buf_puts(jb, empty_rcpt);
                mnai_buf_puts(jb, "\",\"files\":[]}");
                return jb->bad ? -1 : 0;
            }
            return -1;
        }
        return -1;
    }
    if ((stg_attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0 || (stg_attr & FILE_ATTRIBUTE_DIRECTORY) == 0) { return -2; }
#else
    struct stat stg_st;
    if (lstat(".mnai-stage", &stg_st) != 0) {
        if (errno == ENOENT) {
            if (apply_all) {
                char empty_rcpt[65];
                const char *eraw = "mnai.stage.receipt.v1\n";
                mnai_sha256_hex((const uint8_t *)eraw, strlen(eraw), empty_rcpt);
                if (expect_receipt != NULL && strcmp(expect_receipt, empty_rcpt) != 0) { return MNAI_STALE; }
                if (lstat(".mnai-stage", &stg_st) == 0 || errno != ENOENT) { return MNAI_STALE; }
                mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"applied_count\":0,\"dry_run\":");
                mnai_buf_puts(jb, dry_run ? "true,\"applied\":false" : "false,\"applied\":true");
                mnai_buf_puts(jb, ",\"stage_receipt\":\""); mnai_buf_puts(jb, empty_rcpt);
                mnai_buf_puts(jb, "\",\"files\":[]}");
                return jb->bad ? -1 : 0;
            }
            return -1;
        }
        return -1;
    }
    if (!S_ISDIR(stg_st.st_mode)) { return -2; }
#endif
#ifdef _WIN32
    HANDLE dirh = CreateFileW(L".mnai-stage", FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (dirh == INVALID_HANDLE_VALUE) { return -1; }
    BY_HANDLE_FILE_INFORMATION dinfo;
    if (!GetFileInformationByHandle(dirh, &dinfo) || (dinfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (dinfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        CloseHandle(dirh); return -2;
    }
    HANDLE lock = CreateFileW(L".mnai-stage\\.mnai-lock", GENERIC_WRITE, 0, NULL, CREATE_NEW,
                              FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (lock == INVALID_HANDLE_VALUE) { CloseHandle(dirh); return MNAI_STALE; }
    if (mnai_win_stage_has_active_tx()) { CloseHandle(lock); CloseHandle(dirh); return MNAI_STALE; }
#else
    int lock = open(".mnai-stage", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (lock < 0) { return -1; }
    if (flock(lock, LOCK_EX | LOCK_NB) != 0 || !mnai_stage_dir_same(lock) || mnai_stage_has_active_tx_at(lock)) {
        close(lock); return MNAI_STALE;
    }
#endif
    mnai_slist_t stage_leaves = {0};
#ifdef _WIN32
    bool lok = mnai_list_dir_names(".mnai-stage", &stage_leaves);
#else
    bool lok = mnai_stage_list_fd(lock, &stage_leaves);
#endif
    mnai_slist_t targets = {0};
    int rc = lok ? 0 : -1;
    if (rc == 0) {
        if (apply_all) {
            for (size_t i = 0U; i < stage_leaves.n; ++i) {
                const char *lf = stage_leaves.v[i];
                if (mnai_is_stage_aux_leaf(lf)) { continue; }
                if (mnai_is_stage_tx_leaf(lf)) { rc = MNAI_STALE; break; }
                char rel[256];
                if (!mnai_stage_decode_leaf(lf, rel)) { rc = MNAI_BAD_PROPOSAL; break; }
                if (!mnai_slist_push(&targets, rel)) { rc = -1; break; }
            }
            if (rc == 0 && targets.n > MNAI_MAX_BATCH_ITEMS) { rc = -2; }
        } else {
            for (size_t i = 0U; i < n_paths; ++i) {
                if (paths[i] == NULL || !mnai_valid_decoded_stage_rel(paths[i], strlen(paths[i]))) { rc = -2; break; }
                for (size_t j = 0U; j < i; ++j) { if (strcmp(paths[i], paths[j]) == 0) { rc = -2; break; } }
                if (rc != 0 || !mnai_slist_push(&targets, paths[i])) { if (rc == 0) { rc = -1; } break; }
            }
        }
        if (rc == 0 && targets.n > 1U) {
            qsort(targets.v, targets.n, sizeof(char *), mnai_cmp_cstr);
        }
    }
    if (rc == 0 && targets.n == 0U) {
        char empty_rcpt[65];
        const char *eraw = "mnai.stage.receipt.v1\n";
        mnai_sha256_hex((const uint8_t *)eraw, strlen(eraw), empty_rcpt);
        if (expect_receipt != NULL && strcmp(expect_receipt, empty_rcpt) != 0) {
            rc = MNAI_STALE;
        } else {
#ifdef _WIN32
            CloseHandle(lock); CloseHandle(dirh);
#else
            close(lock);
#endif
            mnai_slist_free(&stage_leaves);
            mnai_slist_free(&targets);
            mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"applied_count\":0,\"dry_run\":");
            mnai_buf_puts(jb, dry_run ? "true,\"applied\":false" : "false,\"applied\":true");
            mnai_buf_puts(jb, ",\"stage_receipt\":\""); mnai_buf_puts(jb, empty_rcpt);
            mnai_buf_puts(jb, "\",\"files\":[]}");
            return jb->bad ? -1 : 0;
        }
    }

    mnai_apply_item_t *items = (rc == 0) ? (mnai_apply_item_t *)calloc(targets.n, sizeof(mnai_apply_item_t)) : NULL;
    if (rc == 0 && items == NULL) { rc = -1; }
    if (items != NULL) {
        for (size_t i = 0U; i < targets.n; ++i) {
#ifdef _WIN32
            items[i].win_live_h = INVALID_HANDLE_VALUE;
#else
            items[i].pfd = -1;
#endif
        }
    }
    mnai_buf_t rcpt_raw; mnai_buf_init(&rcpt_raw);
    mnai_buf_puts(&rcpt_raw, "mnai.stage.receipt.v1\n");

    /* Phase 1: Preflight every target from a single opened handle/fd before modifying ANY live file */
    for (size_t i = 0U; rc == 0 && i < targets.n; ++i) {
        const char *rel = targets.v[i];
        size_t rl = strlen(rel);
        if (rl >= sizeof(items[i].rel) || !mnai_valid_decoded_stage_rel(rel, rl) || mnai_has_symlink(rel)) {
            rc = -2; break;
        }
        memcpy(items[i].rel, rel, rl + 1U);
        char sp_full[512];
        if (!mnai_stage_encode_rel(rel, sp_full) || strncmp(sp_full, ".mnai-stage/", 12U) != 0) { rc = -2; break; }
        (void)snprintf(items[i].sp_leaf, sizeof(items[i].sp_leaf), "%s", sp_full + 12U);
        bool exact_sp = false;
        for (size_t j = 0U; j < stage_leaves.n; ++j) {
            if (strcmp(stage_leaves.v[j], items[i].sp_leaf) == 0) { exact_sp = true; break; }
        }
        if (!exact_sp) { rc = MNAI_BAD_PROPOSAL; break; }
#ifdef _WIN32
        items[i].prop = mnai_raw_read_nofollow(sp_full, MNAI_MAX_REVIEW_BYTES, &items[i].prop_len);
#else
        items[i].prop = mnai_stage_read_at(lock, items[i].sp_leaf, MNAI_MAX_REVIEW_BYTES, &items[i].prop_len);
#endif
        if (items[i].prop == NULL || memchr(items[i].prop, 0, items[i].prop_len) != NULL ||
            !mnai_utf8_ok(items[i].prop, items[i].prop_len) ||
            mnai_has_secret_prefix((const char *)items[i].prop, items[i].prop_len)) {
            rc = MNAI_BAD_PROPOSAL; break;
        }
        mnai_sha256_hex(items[i].prop, items[i].prop_len, items[i].prop_sha);
        char mpath[160]; mnai_revision_path(rel, items[i].prop_sha, mpath);
        (void)snprintf(items[i].rev_leaf, sizeof(items[i].rev_leaf), "%s", mpath + 12U);
        size_t mn = 0U;
#ifdef _WIN32
        uint8_t *mraw = mnai_raw_read_nofollow(mpath, 160U, &mn);
#else
        uint8_t *mraw = mnai_stage_read_at(lock, items[i].rev_leaf, 160U, &mn);
#endif
        if (mraw == NULL || !mnai_parse_rev_binding(mraw, mn, items[i].prop_sha, &items[i].base_pres, items[i].base_sha)) {
            free(mraw); rc = MNAI_BAD_PROPOSAL; break;
        }
        free(mraw);
        mnai_buf_puts(&rcpt_raw, rel); mnai_buf_putc(&rcpt_raw, '\t');
        mnai_buf_puts(&rcpt_raw, items[i].base_pres ? items[i].base_sha : "absent"); mnai_buf_putc(&rcpt_raw, '\t');
        mnai_buf_puts(&rcpt_raw, items[i].prop_sha); mnai_buf_putc(&rcpt_raw, '\n');

        /* Open live file ONCE and read identity, link count, bytes, backup, and SHA-256 from that same fd/handle */
#ifdef _WIN32
        wchar_t wrel[1024];
        if (!mnai_u8_to_w(rel, wrel, 1024U)) { rc = -2; break; }
        HANDLE lh = CreateFileW(wrel, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (lh == INVALID_HANDLE_VALUE) {
            DWORD lerr = GetLastError();
            if (lerr == ERROR_SHARING_VIOLATION || lerr == ERROR_LOCK_VIOLATION) { rc = MNAI_STALE; break; }
            if (lerr != ERROR_FILE_NOT_FOUND && lerr != ERROR_PATH_NOT_FOUND) { rc = MNAI_BASE_UNAVAILABLE; break; }
            items[i].live_pres = false;
        } else {
            rc = mnai_win_read_handle_verified(lh, &items[i].win_id, &items[i].live_backup, &items[i].live_backup_len, items[i].live_sha);
            if (rc != 0) { CloseHandle(lh); break; }
            if (items[i].win_id.nNumberOfLinks != 1) { CloseHandle(lh); rc = MNAI_STALE; break; }
            for (size_t j = 0U; j < i; ++j) {
                if (items[j].live_pres && mnai_same_id(items[i].win_id, items[j].win_id)) {
                    CloseHandle(lh); rc = MNAI_STALE; break;
                }
            }
            if (rc != 0) { break; }
            items[i].live_pres = true;
            if (dry_run) { CloseHandle(lh); }
            else { items[i].win_live_h = lh; }
        }
#else
        bool missing_par = false;
        int pfd = mnai_open_parent_dir_nofollow_ex(rel, false, items[i].leaf_name, &missing_par);
        if (pfd < 0) {
            if (!missing_par) { rc = pfd; break; }
            items[i].live_pres = false;
        } else {
            bool is_hl = false;
            rc = mnai_posix_read_live_at(pfd, items[i].leaf_name, &items[i].live_pres, &is_hl,
                                         &items[i].live_mode, &items[i].live_dev, &items[i].live_ino,
                                         &items[i].live_backup, &items[i].live_backup_len, items[i].live_sha);
            if (rc == 0 && items[i].live_pres) {
                if (is_hl || !mnai_unique_target_at(lock, rel)) { rc = MNAI_STALE; }
                for (size_t j = 0U; rc == 0 && j < i; ++j) {
                    if (items[j].live_pres && items[j].live_dev == items[i].live_dev && items[j].live_ino == items[i].live_ino) {
                        rc = MNAI_STALE;
                    }
                }
            }
            if (dry_run || rc != 0) { close(pfd); }
            else { items[i].pfd = pfd; }
        }
#endif
        if (rc != 0) { break; }
        if (!force) {
            if (items[i].base_pres != items[i].live_pres) { rc = MNAI_STALE; break; }
            if (items[i].base_pres && strcmp(items[i].base_sha, items[i].live_sha) != 0) { rc = MNAI_STALE; break; }
        }
    }

    char calc_rcpt[65] = {0};
    if (rc == 0) {
        if (rcpt_raw.bad) { rc = -1; }
        else {
            mnai_sha256_hex((const uint8_t *)rcpt_raw.d, rcpt_raw.n, calc_rcpt);
            if (expect_receipt != NULL && strcmp(expect_receipt, calc_rcpt) != 0) { rc = MNAI_STALE; }
        }
    }
    mnai_buf_free(&rcpt_raw);

    /* Phase 2: Stage temp files, persist .mnai-tx journal, atomically swap/publish, and safely rollback on conflict */
    if (rc == 0 && !dry_run) {
        /* Step 2a: Ensure parent dirs and write + fsync all staged temp files BEFORE touching any live target */
        for (size_t i = 0U; rc == 0 && i < targets.n; ++i) {
#ifdef _WIN32
            if (!mnai_win_ensure_parent_dirs(items[i].rel)) { rc = -1; break; }
            size_t pfx = 0U;
            for (size_t k = 0U; items[i].rel[k] != '\0'; ++k) {
                if (items[i].rel[k] == '/') { pfx = k + 1U; }
            }
            char dir_pfx[256];
            memcpy(dir_pfx, items[i].rel, pfx); dir_pfx[pfx] = '\0';
            unsigned long pid = (unsigned long)GetCurrentProcessId();
            HANDLE th = INVALID_HANDLE_VALUE;
            wchar_t wtmp[1024];
            for (unsigned int t = 0U; t < 64U && th == INVALID_HANDLE_VALUE; ++t) {
                (void)snprintf(items[i].win_tmp_path, sizeof(items[i].win_tmp_path), "%s.mnai-apply-%lu-%zu-%u", dir_pfx, pid, i, t);
                if (strcmp(items[i].win_tmp_path, items[i].rel) == 0 || !mnai_u8_to_w(items[i].win_tmp_path, wtmp, 1024U)) { continue; }
                th = CreateFileW(wtmp, GENERIC_WRITE | GENERIC_READ | DELETE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
            }
            if (th == INVALID_HANDLE_VALUE) { items[i].win_tmp_path[0] = '\0'; rc = -1; break; }
            DWORD wr = 0U;
            const uint8_t *wd = (items[i].prop_len == 0U) ? (const uint8_t *)"" : items[i].prop;
            bool tok = (uint64_t)items[i].prop_len <= (uint64_t)UINT32_MAX &&
                       WriteFile(th, wd, (DWORD)items[i].prop_len, &wr, NULL) &&
                       (size_t)wr == items[i].prop_len &&
                       FlushFileBuffers(th) &&
                       GetFileInformationByHandle(th, &items[i].win_new_id) != 0 &&
                       items[i].win_new_id.dwVolumeSerialNumber == dinfo.dwVolumeSerialNumber;
            if (!tok) {
                if (mnai_win_delete_open_handle(th)) {
                    items[i].win_tmp_path[0] = '\0';
                    rc = -1;
                } else {
                    items[i].win_tmp_cleanup_failed = true;
                    rc = MNAI_CLEANUP_ERR;
                }
                break;
            }
            if (!CloseHandle(th)) {
                items[i].win_tmp_cleanup_failed = true;
                rc = MNAI_CLEANUP_ERR;
                break;
            }
            items[i].win_has_new_id = true;
            if (items[i].live_pres || force) {
                int brc = mnai_win_reserve_bak_file(i, items[i].rel, items[i].prop_sha,
                                                    dinfo.dwVolumeSerialNumber, items[i].win_bak_path,
                                                    &items[i].win_bak_res_id, &items[i].win_has_bak_res_id);
                if (brc != 0) {
                    if (brc == MNAI_CLEANUP_ERR) { items[i].win_bak_cleanup_failed = true; }
                    rc = brc;
                    break;
                }
            }
#else
            if (items[i].pfd < 0) {
                items[i].pfd = mnai_open_parent_dir_nofollow_ex(items[i].rel, true, items[i].leaf_name, NULL);
                if (items[i].pfd < 0) { rc = (items[i].pfd == -2) ? -2 : -1; break; }
            }
            rc = mnai_posix_stage_temp_at(items[i].pfd, items[i].leaf_name, i, items[i].prop, items[i].prop_len,
                                          items[i].live_pres, items[i].live_mode,
                                          items[i].tmp_leaf, &items[i].new_dev, &items[i].new_ino);
#endif
        }

        /* Step 2b: Persist + fsync .mnai-stage/.mnai-tx recovery journal before the first live target modification */
        bool wrote_tx = false;
        if (rc == 0) {
            mnai_buf_t tx; mnai_buf_init(&tx);
            mnai_buf_puts(&tx, "mnai.apply.tx.v1 ");
            mnai_buf_puts(&tx, calc_rcpt);
            mnai_buf_putc(&tx, ' ');
            mnai_buf_u64(&tx, (uint64_t)targets.n);
            mnai_buf_putc(&tx, '\n');
            for (size_t i = 0U; i < targets.n; ++i) {
                mnai_buf_puts(&tx, items[i].rel); mnai_buf_putc(&tx, '\t');
                mnai_buf_puts(&tx, items[i].sp_leaf); mnai_buf_putc(&tx, '\t');
                mnai_buf_puts(&tx, items[i].rev_leaf); mnai_buf_putc(&tx, '\t');
#ifdef _WIN32
                mnai_buf_puts(&tx, items[i].win_bak_path[0] != '\0' ? items[i].win_bak_path : items[i].win_tmp_path);
#else
                mnai_buf_puts(&tx, items[i].tmp_leaf);
#endif
                mnai_buf_putc(&tx, '\t');
                mnai_buf_puts(&tx, items[i].live_pres ? items[i].live_sha : "absent");
                mnai_buf_putc(&tx, '\t');
                mnai_buf_puts(&tx, items[i].prop_sha);
                mnai_buf_putc(&tx, '\n');
            }
            if (tx.bad) { rc = -1; }
            else {
#ifdef _WIN32
                int tx_rc = mnai_publish(".mnai-stage/.mnai-tx", (const uint8_t *)tx.d, tx.n, false);
                if (tx_rc == 0) { wrote_tx = true; }
                else { rc = tx_rc; }
#else
                bool tx_vis = false;
                int tx_rc = mnai_stage_dir_same(lock) ? mnai_stage_publish_at(lock, ".mnai-tx", (const uint8_t *)tx.d, tx.n, false, &tx_vis) : MNAI_STALE;
                if (tx_rc == 0) {
                    wrote_tx = true;
                } else {
                    if (tx_vis) { wrote_tx = true; }
                    rc = tx_rc;
                }
#endif
            }
            mnai_buf_free(&tx);
        }

        /* Step 2c: Atomically publish each target and verify displaced live version immediately after swap */
        for (size_t i = 0U; rc == 0 && i < targets.n; ++i) {
#ifdef _WIN32
            wchar_t wrel[1024], wtmp[1024], wbak[1024];
            if (!mnai_u8_to_w(items[i].rel, wrel, 1024U) || !mnai_u8_to_w(items[i].win_tmp_path, wtmp, 1024U)) {
                rc = -1; break;
            }
            if (items[i].live_pres) {
                if (items[i].win_bak_path[0] == '\0' || !mnai_u8_to_w(items[i].win_bak_path, wbak, 1024U)) { rc = -1; break; }
                if (items[i].win_live_h != INVALID_HANDLE_VALUE) {
                    CloseHandle(items[i].win_live_h);
                    items[i].win_live_h = INVALID_HANDLE_VALUE;
                }
                if (!ReplaceFileW(wrel, wtmp, wbak, REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS, NULL, NULL)) {
                    items[i].win_replace_attempted = true;
                    rc = MNAI_STALE; break;
                }
                items[i].win_tmp_path[0] = '\0';
                items[i].applied = true;
                items[i].has_displaced_tmp = true;
                HANDLE bh = CreateFileW(wbak, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
                if (bh == INVALID_HANDLE_VALUE) { rc = MNAI_STALE; break; }
                BY_HANDLE_FILE_INFORMATION bfi;
                char disp_sha[65];
                size_t disp_len = 0U;
                int vrc = mnai_win_read_handle_verified(bh, &bfi, NULL, &disp_len, disp_sha);
                CloseHandle(bh);
                const char *exp_sha = force ? items[i].live_sha : items[i].base_sha;
                if (vrc != 0 || bfi.nNumberOfLinks != 1 || !mnai_same_id(bfi, items[i].win_id) ||
                    disp_len != items[i].live_backup_len || strcmp(disp_sha, exp_sha) != 0) {
                    rc = MNAI_STALE; break;
                }
            } else {
                if (MoveFileExW(wtmp, wrel, 0)) {
                    items[i].win_tmp_path[0] = '\0';
                    items[i].applied = true;
                    items[i].has_displaced_tmp = false;
                } else {
                    DWORD merr = GetLastError();
                    if (force && (merr == ERROR_ALREADY_EXISTS || merr == ERROR_FILE_EXISTS) &&
                        !mnai_pal_is_symlink(items[i].rel) && items[i].win_bak_path[0] != '\0' &&
                        mnai_u8_to_w(items[i].win_bak_path, wbak, 1024U)) {
                        HANDLE dh = CreateFileW(wrel, FILE_READ_ATTRIBUTES,
                                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                                NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
                        BY_HANDLE_FILE_INFORMATION dfi; memset(&dfi, 0, sizeof(dfi));
                        bool dok = (dh != INVALID_HANDLE_VALUE) &&
                                   GetFileType(dh) == FILE_TYPE_DISK &&
                                   GetFileInformationByHandle(dh, &dfi) != 0 &&
                                   (dfi.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) == 0 &&
                                   dfi.nNumberOfLinks == 1 &&
                                   dfi.dwVolumeSerialNumber == dinfo.dwVolumeSerialNumber;
                        if (dh != INVALID_HANDLE_VALUE) {
                            (void)CloseHandle(dh);
                        }
                        if (!dok) {
                            rc = MNAI_STALE;
                            break;
                        }
                        items[i].win_displaced_id = dfi;
                        items[i].win_has_displaced_id = true;
                        if (ReplaceFileW(wrel, wtmp, wbak, REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS, NULL, NULL)) {
                            items[i].win_tmp_path[0] = '\0';
                            items[i].applied = true;
                            items[i].has_displaced_tmp = true;
                        } else {
                            items[i].win_has_displaced_id = false;
                            items[i].win_replace_attempted = true;
                            rc = MNAI_STALE;
                            break;
                        }
                    } else {
                        rc = (merr == ERROR_ALREADY_EXISTS || merr == ERROR_FILE_EXISTS) ? MNAI_STALE : -1;
                        break;
                    }
                }
            }
#else
            if (items[i].live_pres) {
                int src = mnai_posix_swap_at(items[i].pfd, items[i].tmp_leaf, items[i].leaf_name, i);
                if (src != 0) { rc = src; break; }
                items[i].applied = true;
                items[i].has_displaced_tmp = true;
                bool d_pres = false, d_hl = false;
                dev_t d_dev = 0; ino_t d_ino = 0;
                size_t d_len = 0U; char d_sha[65];
                int drc = mnai_posix_read_live_at(items[i].pfd, items[i].tmp_leaf, &d_pres, &d_hl,
                                                  NULL, &d_dev, &d_ino, NULL, &d_len, d_sha);
                const char *exp_sha = force ? items[i].live_sha : items[i].base_sha;
                if (drc != 0 || !d_pres || d_hl || d_dev != items[i].live_dev || d_ino != items[i].live_ino ||
                    d_len != items[i].live_backup_len || strcmp(d_sha, exp_sha) != 0) {
                    rc = MNAI_STALE;
                    break;
                }
            } else {
                int prc = mnai_posix_publish_excl_at(items[i].pfd, items[i].tmp_leaf, items[i].leaf_name);
                if (prc == 0) {
                    items[i].tmp_leaf[0] = '\0';
                    items[i].applied = true;
                    items[i].has_displaced_tmp = false;
                } else if (force && prc == MNAI_STALE) {
                    /* Under --force, if a regular non-hardlinked file appeared concurrently, swap atomically so its backup is preserved on rollback */
                    bool c_pres = false, c_hl = false;
                    mode_t c_mode = 0; dev_t c_dev = 0; ino_t c_ino = 0;
                    size_t c_len = 0U; char c_sha[65];
                    int crc = mnai_posix_read_live_at(items[i].pfd, items[i].leaf_name, &c_pres, &c_hl,
                                                      &c_mode, &c_dev, &c_ino, NULL, &c_len, c_sha);
                    if (crc != 0 || !c_pres || c_hl) { rc = MNAI_STALE; break; }
                    int tf = openat(items[i].pfd, items[i].tmp_leaf, O_RDWR | O_NOFOLLOW);
                    bool mode_ok = (tf >= 0 && fchmod(tf, c_mode & (mode_t)07777) == 0 && fsync(tf) == 0);
                    if (tf >= 0 && close(tf) != 0) { mode_ok = false; }
                    if (!mode_ok) { rc = -1; break; }
                    int src = mnai_posix_swap_at(items[i].pfd, items[i].tmp_leaf, items[i].leaf_name, i);
                    if (src != 0) { rc = src; break; }
                    items[i].applied = true;
                    items[i].has_displaced_tmp = true;
                } else {
                    rc = prc;
                    break;
                }
            }
#endif
        }

        if (rc != 0) {
            bool clean_err = (rc == MNAI_CLEANUP_ERR);
            bool rb_conflict = false, rb_err = false;
            /* Clean up un-applied staged temp files and verify/preserve backups with checked status */
            for (size_t i = 0U; i < targets.n; ++i) {
#ifdef _WIN32
                if (!items[i].applied && items[i].win_tmp_path[0] != '\0') {
                    wchar_t wtmp[1024];
                    if (items[i].win_tmp_cleanup_failed || !items[i].win_has_new_id ||
                        !mnai_u8_to_w(items[i].win_tmp_path, wtmp, 1024U)) {
                        clean_err = true;
                    } else {
                        HANDLE th = CreateFileW(wtmp, DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
                                                NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
                        if (th == INVALID_HANDLE_VALUE) {
                            DWORD te = GetLastError();
                            if (te == ERROR_FILE_NOT_FOUND && items[i].win_replace_attempted) {
                                items[i].win_tmp_path[0] = '\0';
                            } else {
                                clean_err = true;
                            }
                        } else {
                            BY_HANDLE_FILE_INFORMATION tfi;
                            bool same_tmp = GetFileInformationByHandle(th, &tfi) != 0 &&
                                            (tfi.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) == 0 &&
                                            tfi.nNumberOfLinks == 1 &&
                                            mnai_same_id(tfi, items[i].win_new_id);
                            if (same_tmp && mnai_win_delete_open_handle(th)) {
                                items[i].win_tmp_path[0] = '\0';
                            } else {
                                if (!same_tmp) { (void)CloseHandle(th); }
                                clean_err = true;
                            }
                        }
                    }
                }
                if ((!items[i].applied || !items[i].has_displaced_tmp) && items[i].win_bak_path[0] != '\0') {
                    wchar_t wbak_chk[1024];
                    if (items[i].win_bak_cleanup_failed || !items[i].win_has_bak_res_id ||
                        !mnai_u8_to_w(items[i].win_bak_path, wbak_chk, 1024U)) {
                        clean_err = true;
                        if (items[i].win_replace_attempted) {
                            rb_err = true;
                            if (mnai_win_preserve_recovery(items[i].win_bak_path, i, items[i].sp_leaf)) {
                                items[i].win_bak_path[0] = '\0';
                            }
                        }
                    } else {
                        HANDLE bh = CreateFileW(wbak_chk, DELETE | FILE_READ_DATA | FILE_READ_ATTRIBUTES,
                                                FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                                FILE_FLAG_OPEN_REPARSE_POINT, NULL);
                        BY_HANDLE_FILE_INFORMATION bfi;
                        bool still_empty_res = (bh != INVALID_HANDLE_VALUE) &&
                                               GetFileInformationByHandle(bh, &bfi) != 0 &&
                                               (bfi.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) == 0 &&
                                               bfi.nNumberOfLinks == 1 &&
                                               mnai_same_id(bfi, items[i].win_bak_res_id) &&
                                               bfi.nFileSizeHigh == 0U && bfi.nFileSizeLow == 0U;
                        if (still_empty_res) {
                            if (mnai_win_delete_open_handle(bh)) {
                                items[i].win_bak_path[0] = '\0';
                            } else {
                                clean_err = true;
                            }
                        } else {
                            if (bh != INVALID_HANDLE_VALUE) { (void)CloseHandle(bh); }
                            clean_err = true;
                            if (items[i].win_replace_attempted) {
                                rb_err = true;
                                if (mnai_win_preserve_recovery(items[i].win_bak_path, i, items[i].sp_leaf)) {
                                    items[i].win_bak_path[0] = '\0';
                                }
                            }
                        }
                    }
                }
#else
                if (!items[i].applied && items[i].pfd >= 0 && items[i].tmp_leaf[0] != '\0') {
                    if (unlinkat(items[i].pfd, items[i].tmp_leaf, 0) == 0 || errno == ENOENT) {
                        items[i].tmp_leaf[0] = '\0';
                        if (fsync(items[i].pfd) != 0 && errno != EINVAL) { clean_err = true; }
                    } else {
                        clean_err = true;
                    }
                }
#endif
            }
            /* Verified safe rollback of published items 0..k-1: NEVER clobber concurrent user edits */
            for (size_t k = targets.n; k > 0U; --k) {
                size_t i = k - 1U;
                if (!items[i].applied) { continue; }
#ifdef _WIN32
                wchar_t wrel[1024];
                if (!mnai_u8_to_w(items[i].rel, wrel, 1024U)) { rb_err = true; continue; }
                HANDLE ch = CreateFileW(wrel, DELETE | FILE_READ_DATA | FILE_READ_ATTRIBUTES,
                                        FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
                bool still_ours = false;
                if (ch != INVALID_HANDLE_VALUE) {
                    BY_HANDLE_FILE_INFORMATION cfi;
                    size_t clen = 0U; char csha[65];
                    if (mnai_win_read_handle_verified(ch, &cfi, NULL, &clen, csha) == 0 &&
                        cfi.nNumberOfLinks == 1 && items[i].win_has_new_id &&
                        mnai_same_id(cfi, items[i].win_new_id) &&
                        clen == items[i].prop_len && strcmp(csha, items[i].prop_sha) == 0) {
                        still_ours = true;
                    }
                }
                if (!still_ours) {
                    if (ch != INVALID_HANDLE_VALUE) { (void)CloseHandle(ch); }
                    rb_conflict = true;
                    if (items[i].has_displaced_tmp) {
                        if (mnai_win_preserve_recovery(items[i].win_bak_path, i, items[i].sp_leaf)) {
                            items[i].win_bak_path[0] = '\0';
                        } else {
                            rb_err = true;
                        }
                    }
                    continue;
                }
                if (items[i].has_displaced_tmp) {
                    wchar_t wbak[1024];
                    if (!mnai_u8_to_w(items[i].win_bak_path, wbak, 1024U) ||
                        !mnai_win_rename_handle_aside(ch, i, items[i].rel, items[i].prop_sha,
                                                      dinfo.dwVolumeSerialNumber)) {
                        (void)CloseHandle(ch);
                        rb_err = true;
                        if (mnai_win_preserve_recovery(items[i].win_bak_path, i, items[i].sp_leaf)) {
                            items[i].win_bak_path[0] = '\0';
                        }
                        continue;
                    }
                    if (MoveFileExW(wbak, wrel, 0)) {
                        items[i].win_bak_path[0] = '\0';
                        if (!mnai_win_delete_open_handle(ch)) {
                            clean_err = true;
                        }
                    } else {
                        DWORD merr = GetLastError();
                        if (merr == ERROR_ALREADY_EXISTS || merr == ERROR_FILE_EXISTS) { rb_conflict = true; }
                        else { rb_err = true; }
                        if (!mnai_win_delete_open_handle(ch)) {
                            clean_err = true;
                        }
                        if (mnai_win_preserve_recovery(items[i].win_bak_path, i, items[i].sp_leaf)) {
                            items[i].win_bak_path[0] = '\0';
                        } else {
                            rb_err = true;
                        }
                    }
                } else {
                    if (!mnai_win_delete_open_handle(ch)) {
                        clean_err = true;
                    }
                }
#else
                bool c_pres = false, c_hl = false;
                dev_t c_dev = 0; ino_t c_ino = 0;
                size_t c_len = 0U; char c_sha[65];
                int crc = mnai_posix_read_live_at(items[i].pfd, items[i].leaf_name, &c_pres, &c_hl,
                                                  NULL, &c_dev, &c_ino, NULL, &c_len, c_sha);
                bool still_ours = (crc == 0 && c_pres && !c_hl &&
                                   c_dev == items[i].new_dev && c_ino == items[i].new_ino &&
                                   c_len == items[i].prop_len && strcmp(c_sha, items[i].prop_sha) == 0);
                if (!still_ours) {
                    rb_conflict = true;
                    if (items[i].has_displaced_tmp) {
                        if (mnai_posix_preserve_recovery_at(lock, items[i].pfd, items[i].tmp_leaf, i, items[i].sp_leaf)) {
                            items[i].tmp_leaf[0] = '\0';
                        } else {
                            rb_err = true;
                        }
                    }
                    continue;
                }
                if (items[i].has_displaced_tmp) {
                    if (mnai_posix_swap_at(items[i].pfd, items[i].tmp_leaf, items[i].leaf_name, i) != 0) {
                        rb_err = true;
                        if (mnai_posix_preserve_recovery_at(lock, items[i].pfd, items[i].tmp_leaf, i, items[i].sp_leaf)) {
                            items[i].tmp_leaf[0] = '\0';
                        }
                        continue;
                    }
                    /* Verify what we displaced during rollback swap WAS still our exact published version */
                    bool r_pres = false, r_hl = false;
                    dev_t r_dev = 0; ino_t r_ino = 0;
                    size_t r_len = 0U; char r_sha[65];
                    int rrc = mnai_posix_read_live_at(items[i].pfd, items[i].tmp_leaf, &r_pres, &r_hl,
                                                      NULL, &r_dev, &r_ino, NULL, &r_len, r_sha);
                    if (rrc == 0 && r_pres && !r_hl && r_dev == items[i].new_dev && r_ino == items[i].new_ino &&
                        r_len == items[i].prop_len && strcmp(r_sha, items[i].prop_sha) == 0) {
                        if (unlinkat(items[i].pfd, items[i].tmp_leaf, 0) == 0 || errno == ENOENT) {
                            items[i].tmp_leaf[0] = '\0';
                        } else {
                            clean_err = true;
                        }
                        if (fsync(items[i].pfd) != 0 && errno != EINVAL) { clean_err = true; }
                    } else {
                        /* Microsecond concurrent edit hit leaf right before rollback swap: swap user's file back to leaf and save backup */
                        rb_conflict = true;
                        if (mnai_posix_swap_at(items[i].pfd, items[i].tmp_leaf, items[i].leaf_name, i) == 0) {
                            if (mnai_posix_preserve_recovery_at(lock, items[i].pfd, items[i].tmp_leaf, i, items[i].sp_leaf)) {
                                items[i].tmp_leaf[0] = '\0';
                            } else {
                                rb_err = true;
                            }
                        } else {
                            (void)mnai_posix_preserve_recovery_at(lock, items[i].pfd, items[i].tmp_leaf, i, items[i].sp_leaf);
                            rb_err = true;
                        }
                    }
                } else {
                    /* Newly created file: move aside to verify ownership before unlinking so concurrent edits are never unlinked */
                    char rbtmp[64];
                    unsigned long pid = (unsigned long)getpid();
                    bool moved = false;
                    for (unsigned int t = 0U; t < 64U && !moved; ++t) {
                        (void)snprintf(rbtmp, sizeof(rbtmp), ".mnai-rb-%lu-%zu-%u", pid, i, t);
                        if (strcmp(rbtmp, items[i].leaf_name) == 0) { continue; }
                        struct stat est;
                        if (fstatat(items[i].pfd, rbtmp, &est, AT_SYMLINK_NOFOLLOW) == 0) { continue; }
                        if (errno != ENOENT) { break; }
                        if (renameat(items[i].pfd, items[i].leaf_name, items[i].pfd, rbtmp) == 0) { moved = true; }
                        break;
                    }
                    if (!moved) {
                        rb_err = true;
                        continue;
                    }
                    bool r_pres = false, r_hl = false;
                    dev_t r_dev = 0; ino_t r_ino = 0;
                    size_t r_len = 0U; char r_sha[65];
                    int rrc = mnai_posix_read_live_at(items[i].pfd, rbtmp, &r_pres, &r_hl,
                                                      NULL, &r_dev, &r_ino, NULL, &r_len, r_sha);
                    if (rrc == 0 && r_pres && !r_hl && r_dev == items[i].new_dev && r_ino == items[i].new_ino &&
                        r_len == items[i].prop_len && strcmp(r_sha, items[i].prop_sha) == 0) {
                        if (unlinkat(items[i].pfd, rbtmp, 0) != 0 && errno != ENOENT) { clean_err = true; }
                        if (fsync(items[i].pfd) != 0 && errno != EINVAL) { clean_err = true; }
                    } else {
                        rb_conflict = true;
                        if (mnai_posix_publish_excl_at(items[i].pfd, rbtmp, items[i].leaf_name) != 0) {
                            if (!mnai_posix_preserve_recovery_at(lock, items[i].pfd, rbtmp, i, items[i].sp_leaf)) {
                                rb_err = true;
                            }
                        }
                    }
                }
#endif
            }
            if (!rb_conflict && !rb_err && !clean_err && wrote_tx) {
#ifdef _WIN32
                if (!DeleteFileW(L".mnai-stage\\.mnai-tx") && GetLastError() != ERROR_FILE_NOT_FOUND) { clean_err = true; }
#else
                if (unlinkat(lock, ".mnai-tx", 0) != 0 && errno != ENOENT) { clean_err = true; }
                if (fsync(lock) != 0 && errno != EINVAL) { clean_err = true; }
#endif
            }
            if (rb_conflict || rb_err) {
                mnai_buf_puts(jb, "{\"status\":\"DENY\",\"error\":\"ERR_APPLY_ROLLBACK_CONFLICT\",\"recovery_dir\":\".mnai-stage/.recovery\"}");
                rc = MNAI_ROLLBACK_ERR;
            } else if (clean_err) {
                rc = MNAI_CLEANUP_ERR;
            }
        } else {
            /* Full batch succeeded: unlink displaced/reserved backup temp files, fsync parent dirs, retire bindings & proposals, unlink .mnai-tx */
            bool clean_ok = true;
            for (size_t i = 0U; i < targets.n; ++i) {
#ifdef _WIN32
                if (items[i].win_bak_path[0] != '\0') {
                    wchar_t wbak[1024];
                    bool del_ok = false;
                    bool id_ok = false;
                    if (mnai_u8_to_w(items[i].win_bak_path, wbak, 1024U)) {
                        HANDLE bh = CreateFileW(wbak, DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
                                                NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
                        if (bh != INVALID_HANDLE_VALUE) {
                            BY_HANDLE_FILE_INFORMATION bfi; memset(&bfi, 0, sizeof(bfi));
                            bool attr_ok = GetFileType(bh) == FILE_TYPE_DISK &&
                                           GetFileInformationByHandle(bh, &bfi) != 0 &&
                                           (bfi.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) == 0 &&
                                           bfi.nNumberOfLinks == 1 &&
                                           bfi.dwVolumeSerialNumber == dinfo.dwVolumeSerialNumber;
                            if (attr_ok) {
                                if (items[i].has_displaced_tmp) {
                                    if (items[i].live_pres) {
                                        id_ok = mnai_same_id(bfi, items[i].win_id);
                                    } else if (items[i].win_has_displaced_id) {
                                        id_ok = mnai_same_id(bfi, items[i].win_displaced_id);
                                    }
                                } else {
                                    id_ok = items[i].win_has_bak_res_id &&
                                            mnai_same_id(bfi, items[i].win_bak_res_id) &&
                                            bfi.nFileSizeHigh == 0U && bfi.nFileSizeLow == 0U;
                                }
                            }
                            if (id_ok) {
                                del_ok = mnai_win_delete_open_handle(bh);
                            } else {
                                (void)CloseHandle(bh);
                            }
                        }
                    }
                    if (del_ok) {
                        items[i].win_bak_path[0] = '\0';
                    } else {
                        if (!id_ok) {
                            if (mnai_win_preserve_recovery(items[i].win_bak_path, i, items[i].sp_leaf)) {
                                items[i].win_bak_path[0] = '\0';
                            }
                        }
                        clean_ok = false;
                    }
                }
#else
                if (items[i].has_displaced_tmp && items[i].tmp_leaf[0] != '\0') {
                    if (unlinkat(items[i].pfd, items[i].tmp_leaf, 0) == 0 || errno == ENOENT) {
                        items[i].tmp_leaf[0] = '\0';
                    } else {
                        clean_ok = false;
                    }
                }
                if (fsync(items[i].pfd) != 0 && errno != EINVAL) { clean_ok = false; }
#endif
            }
            mnai_slist_t cur_leaves = {0};
#ifdef _WIN32
            if (!mnai_list_dir_names(".mnai-stage", &cur_leaves)) { clean_ok = false; }
#else
            if (!mnai_stage_list_fd(lock, &cur_leaves)) { clean_ok = false; }
#endif
            for (size_t i = 0U; i < targets.n; ++i) {
                char rkey[65], rpfx[70];
                mnai_sha256_hex((const uint8_t *)items[i].rel, strlen(items[i].rel), rkey);
                (void)snprintf(rpfx, sizeof(rpfx), "r_%s_", rkey);
                size_t rpl = strlen(rpfx);
#ifdef _WIN32
                char spf[540], rpf[200];
                (void)snprintf(spf, sizeof(spf), ".mnai-stage/%s", items[i].sp_leaf);
                (void)snprintf(rpf, sizeof(rpf), ".mnai-stage/%s", items[i].rev_leaf);
                wchar_t w1[1024], w2[1024];
                if (!mnai_u8_to_w(spf, w1, 1024U) || !DeleteFileW(w1)) { clean_ok = false; }
                if (!mnai_u8_to_w(rpf, w2, 1024U) || (!DeleteFileW(w2) && GetLastError() != ERROR_FILE_NOT_FOUND)) { clean_ok = false; }
                for (size_t j = 0U; j < cur_leaves.n; ++j) {
                    if (strncmp(cur_leaves.v[j], rpfx, rpl) == 0 && mnai_is_valid_rev_leaf(cur_leaves.v[j])) {
                        char hpf[256]; (void)snprintf(hpf, sizeof(hpf), ".mnai-stage/%s", cur_leaves.v[j]);
                        wchar_t wh[1024];
                        if (!mnai_u8_to_w(hpf, wh, 1024U) || (!DeleteFileW(wh) && GetLastError() != ERROR_FILE_NOT_FOUND)) {
                            clean_ok = false;
                        }
                    }
                }
#else
                if (unlinkat(lock, items[i].sp_leaf, 0) != 0) { clean_ok = false; }
                if (unlinkat(lock, items[i].rev_leaf, 0) != 0 && errno != ENOENT) { clean_ok = false; }
                for (size_t j = 0U; j < cur_leaves.n; ++j) {
                    if (strncmp(cur_leaves.v[j], rpfx, rpl) == 0 && mnai_is_valid_rev_leaf(cur_leaves.v[j])) {
                        if (unlinkat(lock, cur_leaves.v[j], 0) != 0 && errno != ENOENT) { clean_ok = false; }
                    }
                }
#endif
            }
            mnai_slist_free(&cur_leaves);
#ifdef _WIN32
            if (clean_ok && wrote_tx) {
                if (!DeleteFileW(L".mnai-stage\\.mnai-tx")) { clean_ok = false; }
            }
#else
            if (fsync(lock) != 0 && errno != EINVAL) { clean_ok = false; }
            if (clean_ok && wrote_tx) {
                if (unlinkat(lock, ".mnai-tx", 0) != 0 || (fsync(lock) != 0 && errno != EINVAL)) { clean_ok = false; }
            }
#endif
            if (!clean_ok) { rc = MNAI_CLEANUP_ERR; }
        }
    }

    if (rc == 0) {
        mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"applied_count\":"); mnai_buf_u64(jb, (uint64_t)targets.n);
        mnai_buf_puts(jb, dry_run ? ",\"dry_run\":true,\"applied\":false" : ",\"dry_run\":false,\"applied\":true");
        mnai_buf_puts(jb, ",\"stage_receipt\":\""); mnai_buf_puts(jb, calc_rcpt);
        mnai_buf_puts(jb, "\",\"files\":[");
        for (size_t i = 0U; i < targets.n; ++i) {
            if (i > 0U) { mnai_buf_putc(jb, ','); }
            mnai_buf_puts(jb, "{\"path\":\""); mnai_buf_json_esc(jb, items[i].rel, strlen(items[i].rel));
            mnai_buf_puts(jb, "\",\"bytes\":"); mnai_buf_u64(jb, (uint64_t)items[i].prop_len);
            mnai_buf_puts(jb, ",\"sha256\":\""); mnai_buf_puts(jb, items[i].prop_sha);
            mnai_buf_puts(jb, "\",\"created\":"); mnai_buf_puts(jb, items[i].live_pres ? "false}" : "true}");
        }
        mnai_buf_puts(jb, "]}");
    }

#ifdef _WIN32
    CloseHandle(lock); CloseHandle(dirh);
#else
    close(lock);
#endif
    mnai_apply_items_free(items, targets.n);
    mnai_slist_free(&stage_leaves);
    mnai_slist_free(&targets);
    return (rc != 0) ? rc : (jb->bad ? -1 : 0);
}

static int mnai_op_discard(const char *const *paths, size_t n_paths, bool discard_all, mnai_buf_t *jb) {
    if (mnai_pal_is_symlink(".mnai-stage")) { return -2; }
    if (!discard_all) {
        if (paths == NULL || n_paths == 0U || n_paths > MNAI_MAX_BATCH_ITEMS) { return -2; }
        for (size_t k = 0U; k < n_paths; ++k) {
            if (paths[k] == NULL || !mnai_valid_decoded_stage_rel(paths[k], strlen(paths[k]))) { return -2; }
        }
    }
    if (!mnai_pal_is_dir(".mnai-stage")) {
        mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"discarded_count\":0,\"live_untouched\":true,\"files\":[]}");
        return jb->bad ? -1 : 0;
    }
#ifdef _WIN32
    HANDLE dirh = CreateFileW(L".mnai-stage", FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (dirh == INVALID_HANDLE_VALUE) { return -1; }
    BY_HANDLE_FILE_INFORMATION dinfo;
    if (!GetFileInformationByHandle(dirh, &dinfo) || (dinfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (dinfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        CloseHandle(dirh); return -2;
    }
    HANDLE lock = CreateFileW(L".mnai-stage\\.mnai-lock", GENERIC_WRITE, 0, NULL, CREATE_NEW,
                              FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (lock == INVALID_HANDLE_VALUE) { CloseHandle(dirh); return MNAI_STALE; }
    if (mnai_win_stage_has_active_tx()) { CloseHandle(lock); CloseHandle(dirh); return MNAI_STALE; }
#else
    int lock = open(".mnai-stage", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (lock < 0) { return -1; }
    if (flock(lock, LOCK_EX | LOCK_NB) != 0 || !mnai_stage_dir_same(lock) || mnai_stage_has_active_tx_at(lock)) {
        close(lock); return MNAI_STALE;
    }
#endif
    mnai_slist_t leaves = {0};
#ifdef _WIN32
    bool lok = mnai_list_dir_names(".mnai-stage", &leaves);
#else
    bool lok = mnai_stage_list_fd(lock, &leaves);
#endif
    int rc = lok ? 0 : -1;
    mnai_slist_t removed = {0};
    if (rc == 0) {
        if (leaves.n > 1U) { qsort(leaves.v, leaves.n, sizeof(char *), mnai_cmp_cstr); }
        bool clean_ok = true;
        for (size_t i = 0U; i < leaves.n; ++i) {
            const char *lf = leaves.v[i];
            if (mnai_is_stage_aux_leaf(lf) || mnai_is_stage_tx_leaf(lf)) { continue; }
            char rel[256];
            bool dec_ok = mnai_stage_decode_leaf(lf, rel);
            if (!dec_ok) {
                if (!discard_all) { continue; }
#ifdef _WIN32
                char csp[540]; (void)snprintf(csp, sizeof(csp), ".mnai-stage/%s", lf);
                wchar_t wcs[1024];
                if (!mnai_u8_to_w(csp, wcs, 1024U) || !DeleteFileW(wcs)) { clean_ok = false; }
                else if (!mnai_slist_push(&removed, "[CORRUPT_STAGE_ENTRY]")) { rc = -1; break; }
#else
                if (unlinkat(lock, lf, 0) != 0) { clean_ok = false; }
                else if (!mnai_slist_push(&removed, "[CORRUPT_STAGE_ENTRY]")) { rc = -1; break; }
#endif
                continue;
            }
            bool match = discard_all;
            for (size_t k = 0U; !match && k < n_paths; ++k) {
                if (strcmp(paths[k], rel) == 0) { match = true; }
            }
            if (!match) { continue; }
            char rkey[65], rpfx[70];
            mnai_sha256_hex((const uint8_t *)rel, strlen(rel), rkey);
            (void)snprintf(rpfx, sizeof(rpfx), "r_%s_", rkey);
            size_t rpl = strlen(rpfx);
            for (size_t j = 0U; j < leaves.n; ++j) {
                if (strncmp(leaves.v[j], rpfx, rpl) == 0 && mnai_is_valid_rev_leaf(leaves.v[j])) {
#ifdef _WIN32
                    char rp[256]; (void)snprintf(rp, sizeof(rp), ".mnai-stage/%s", leaves.v[j]);
                    wchar_t wr[1024];
                    if (!mnai_u8_to_w(rp, wr, 1024U) || (!DeleteFileW(wr) && GetLastError() != ERROR_FILE_NOT_FOUND)) {
                        clean_ok = false;
                    }
#else
                    if (unlinkat(lock, leaves.v[j], 0) != 0 && errno != ENOENT) { clean_ok = false; }
#endif
                }
            }
            bool unlinked_prop = false;
#ifdef _WIN32
            char sp[540]; (void)snprintf(sp, sizeof(sp), ".mnai-stage/%s", lf);
            wchar_t ws[1024];
            if (mnai_u8_to_w(sp, ws, 1024U) && DeleteFileW(ws)) { unlinked_prop = true; }
            else { clean_ok = false; }
#else
            if (unlinkat(lock, lf, 0) == 0) { unlinked_prop = true; }
            else { clean_ok = false; }
#endif
            if (unlinked_prop) {
                if (!mnai_slist_push(&removed, rel)) { rc = -1; break; }
            }
        }
        if (rc == 0 && !discard_all) {
            /* Also retire any orphan historical bindings for requested paths whose s_*.stg was already absent */
            for (size_t k = 0U; k < n_paths; ++k) {
                char rkey[65], rpfx[70];
                mnai_sha256_hex((const uint8_t *)paths[k], strlen(paths[k]), rkey);
                (void)snprintf(rpfx, sizeof(rpfx), "r_%s_", rkey);
                size_t rpl = strlen(rpfx);
                for (size_t j = 0U; j < leaves.n; ++j) {
                    if (strncmp(leaves.v[j], rpfx, rpl) == 0 && mnai_is_valid_rev_leaf(leaves.v[j])) {
#ifdef _WIN32
                        char rp[256]; (void)snprintf(rp, sizeof(rp), ".mnai-stage/%s", leaves.v[j]);
                        wchar_t wr[1024];
                        if (!mnai_u8_to_w(rp, wr, 1024U) || (!DeleteFileW(wr) && GetLastError() != ERROR_FILE_NOT_FOUND)) {
                            clean_ok = false;
                        }
#else
                        if (unlinkat(lock, leaves.v[j], 0) != 0 && errno != ENOENT) { clean_ok = false; }
#endif
                    }
                }
            }
        }
        if (rc == 0 && discard_all) {
            for (size_t j = 0U; j < leaves.n; ++j) {
                if (mnai_is_valid_rev_leaf(leaves.v[j])) {
#ifdef _WIN32
                    char rp[256]; (void)snprintf(rp, sizeof(rp), ".mnai-stage/%s", leaves.v[j]);
                    wchar_t wr[1024];
                    if (!mnai_u8_to_w(rp, wr, 1024U) || (!DeleteFileW(wr) && GetLastError() != ERROR_FILE_NOT_FOUND)) {
                        clean_ok = false;
                    }
#else
                    if (unlinkat(lock, leaves.v[j], 0) != 0 && errno != ENOENT) { clean_ok = false; }
#endif
                }
            }
#ifdef _WIN32
            if (!DeleteFileW(L".mnai-stage\\checkpoint.json")) {
                DWORD ce = GetLastError();
                if (ce != ERROR_FILE_NOT_FOUND && ce != ERROR_PATH_NOT_FOUND) { clean_ok = false; }
            }
#else
            if (unlinkat(lock, "checkpoint.json", 0) != 0 && errno != ENOENT) { clean_ok = false; }
#endif
        }
#ifndef _WIN32
        if (fsync(lock) != 0 && errno != EINVAL) { clean_ok = false; }
#endif
        if (rc == 0 && !clean_ok) { rc = MNAI_CLEANUP_ERR; }
    }
#ifdef _WIN32
    CloseHandle(lock); CloseHandle(dirh);
#else
    close(lock);
#endif
    mnai_slist_free(&leaves);
    if (rc == 0) {
        if (removed.n > 1U) { qsort(removed.v, removed.n, sizeof(char *), mnai_cmp_cstr); }
        mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"discarded_count\":"); mnai_buf_u64(jb, (uint64_t)removed.n);
        mnai_buf_puts(jb, ",\"live_untouched\":true,\"files\":[");
        for (size_t i = 0U; i < removed.n; ++i) {
            if (i > 0U) { mnai_buf_putc(jb, ','); }
            mnai_buf_putc(jb, '"'); mnai_buf_json_esc(jb, removed.v[i], strlen(removed.v[i])); mnai_buf_putc(jb, '"');
        }
        mnai_buf_puts(jb, "]}");
    }
    mnai_slist_free(&removed);
    return (rc != 0) ? rc : (jb->bad ? -1 : 0);
}

/* =========================================================================
 * CLI-Only Fast PreToolUse Hook Handler (Claude Code & Antigravity CLI)
 * ========================================================================= */
static bool mnai_norm_abs_lexical(const char *in, char out[1024]) {
    if (in == NULL || in[0] == '\0' || strlen(in) >= 1000U) { return false; }
    char tmp[1024];
    size_t n = strlen(in);
    for (size_t i = 0U; i < n; ++i) { tmp[i] = (in[i] == '\\') ? '/' : in[i]; }
    tmp[n] = '\0';
    bool has_drive = (n >= 2U && mnai_is_alpha_ch(tmp[0]) && tmp[1] == ':');
    const char *p = tmp;
    char prefix[4] = {0};
    if (has_drive) {
        prefix[0] = (char)mnai_lower_ch((unsigned char)tmp[0]);
        prefix[1] = ':'; prefix[2] = '\0';
        p += 2;
    } else if (tmp[0] != '/') { return false; }
    const char *segs[128]; size_t slens[128]; size_t ns = 0U;
    while (*p != '\0') {
        while (*p == '/') { ++p; }
        if (*p == '\0') { break; }
        const char *e = p;
        while (*e != '\0' && *e != '/') { ++e; }
        size_t sl = (size_t)(e - p);
        if (sl == 1U && p[0] == '.') { /* skip */ }
        else if (sl == 2U && p[0] == '.' && p[1] == '.') { if (ns > 0U) { --ns; } }
        else if (ns < 128U) { segs[ns] = p; slens[ns] = sl; ++ns; }
        else { return false; }
        p = e;
    }
    size_t o = 0U;
    if (has_drive) { out[o++] = prefix[0]; out[o++] = ':'; }
    if (ns == 0U) { out[o++] = '/'; out[o] = '\0'; return true; }
    for (size_t i = 0U; i < ns; ++i) {
        if (o + 1U + slens[i] >= 1024U) { return false; }
        out[o++] = '/';
        memcpy(out + o, segs[i], slens[i]);
        o += slens[i];
    }
    out[o] = '\0';
    return true;
}
static bool mnai_hook_is_mnai_tool(const char *tname, const mnai_jval_t *targs) {
    if (tname == NULL) { return false; }
    if (strncmp(tname, "workspace_", 10U) == 0) { return true; }
    if (strstr(tname, "__workspace_") != NULL) { return true; }
    if (strncmp(tname, "mnai_workspace_", 15U) == 0) { return true; }
    if (strncmp(tname, "mnai_mnai_workspace_", 20U) == 0) { return true; }
    if (strncmp(tname, "mcp_mnai_workspace_", 19U) == 0) { return true; }
    if (strncmp(tname, "mcp_mnai_mnai_workspace_", 24U) == 0) { return true; }
    if (strcmp(tname, "call_mcp_tool") == 0 && targs != NULL && targs->type == MNAI_JOBJ) {
        static const char *const skeys[3] = {"ServerName", "server_name", "server"};
        bool matched = false;
        for (size_t i = 0U; i < 3U; ++i) {
            const mnai_jval_t *vs = mnai_jobj_get(targs, skeys[i]);
            if (vs == NULL) { continue; }
            if (vs->type != MNAI_JSTR) { return false; }
            if (strcmp(vs->s, "mnai") == 0 || strcmp(vs->s, "mnai_mnai") == 0) { matched = true; }
            else { return false; }
        }
        return matched;
    }
    return false;
}

static bool mnai_hook_has_stage_seg(const char *p) {
    if (p == NULL) { return false; }
    for (size_t pos = 0U; p[pos] != '\0';) {
        size_t e = pos;
        while (p[e] != '\0' && p[e] != '/' && p[e] != '\\') { ++e; }
        if (mnai_seg_eq_ci(p + pos, e - pos, ".mnai-stage")) { return true; }
        if (p[e] == '\0') { break; }
        pos = e + 1U;
    }
    return false;
}

static bool mnai_hook_has_dotdot_seg(const char *p) {
    if (p == NULL) { return false; }
    for (size_t pos = 0U; p[pos] != '\0';) {
        size_t e = pos;
        while (p[e] != '\0' && p[e] != '/' && p[e] != '\\') { ++e; }
        if (e - pos == 2U && p[pos] == '.' && p[pos + 1U] == '.') { return true; }
        if (p[e] == '\0') { break; }
        pos = e + 1U;
    }
    return false;
}

static bool mnai_hook_check_agy_schema_under_home(const char *raw_p, const char *base_home) {
    if (raw_p == NULL || base_home == NULL || base_home[0] == '\0') { return false; }
    size_t hl = strlen(base_home);
    while (hl > 1U && (base_home[hl - 1U] == '/' || base_home[hl - 1U] == '\\')) { --hl; }
    size_t rl = strlen(raw_p);
    const char *sub = NULL;
#ifdef _WIN32
    char nh[1024], np[1024];
    if (hl >= sizeof(nh) || rl >= sizeof(np)) { return false; }
    for (size_t i = 0U; i < hl; ++i) { nh[i] = (base_home[i] == '\\') ? '/' : (char)mnai_lower_ch((unsigned char)base_home[i]); }
    nh[hl] = '\0';
    for (size_t i = 0U; i < rl; ++i) { np[i] = (raw_p[i] == '\\') ? '/' : (char)mnai_lower_ch((unsigned char)raw_p[i]); }
    np[rl] = '\0';
    if (rl <= hl + 1U || memcmp(np, nh, hl) != 0 || (raw_p[hl] != '/' && raw_p[hl] != '\\')) { return false; }
    sub = raw_p + hl + 1U;
#else
    if (memchr(raw_p, '\\', rl) != NULL) { return false; }
    if (hl == 1U && base_home[0] == '/') {
        if (raw_p[0] != '/' || raw_p[1] == '\0') { return false; }
        sub = raw_p + 1U;
    } else {
        if (rl <= hl + 1U || memcmp(raw_p, base_home, hl) != 0 || raw_p[hl] != '/') { return false; }
        sub = raw_p + hl + 1U;
    }
#endif
    char segs[5][132];
    const char *p = sub;
    for (size_t idx = 0U; idx < 5U; ++idx) {
        const char *e = p;
        while (*e != '\0' && *e != '/' && *e != '\\') { ++e; }
        size_t sl = (size_t)(e - p);
        if (sl == 0U || sl >= sizeof(segs[idx])) { return false; }
        if ((idx < 4U && *e == '\0') || (idx == 4U && *e != '\0')) { return false; }
        memcpy(segs[idx], p, sl);
        segs[idx][sl] = '\0';
        p = (*e != '\0') ? (e + 1U) : e;
    }
    if (strcmp(segs[0], ".gemini") != 0) { return false; }
    if (strcmp(segs[1], "antigravity") != 0 && strcmp(segs[1], "antigravity-cli") != 0 &&
        strcmp(segs[1], "antigravity-ide") != 0) { return false; }
    if (strcmp(segs[2], "mcp") != 0) { return false; }
    if (strcmp(segs[3], "mnai") != 0 && strcmp(segs[3], "mnai_mnai") != 0) { return false; }
    size_t fl = strlen(segs[4]);
    if (strcmp(segs[4], ".") == 0 || strcmp(segs[4], "..") == 0 ||
        mnai_is_secret_seg(segs[4], fl) || mnai_has_secret_prefix(segs[4], fl)) { return false; }
    for (size_t i = 0U; i < fl; ++i) {
        unsigned char uc = (unsigned char)segs[4][i];
        if (uc < 32U || uc == 127U) { return false; }
    }
    bool ext_ok = (fl > 5U && strcmp(segs[4] + fl - 5U, ".json") == 0) ||
                  (fl > 3U && strcmp(segs[4] + fl - 3U, ".md") == 0);
    if (!ext_ok) { return false; }

#ifdef _WIN32
    char cur[1024];
    if (hl >= sizeof(cur)) { return false; }
    memcpy(cur, base_home, hl); cur[hl] = '\0';
    if (mnai_pal_is_symlink(cur) || !mnai_pal_is_dir(cur)) { return false; }
    for (size_t idx = 0U; idx < 5U; ++idx) {
        size_t cl = strlen(cur), sl = strlen(segs[idx]);
        if (cl + 1U + sl >= sizeof(cur)) { return false; }
        cur[cl] = '\\';
        memcpy(cur + cl + 1U, segs[idx], sl + 1U);
        if (mnai_pal_is_symlink(cur)) { return false; }
        if (idx < 4U) {
            wchar_t wc[1024];
            if (!mnai_u8_to_w(cur, wc, 1024U)) { return false; }
            DWORD a = GetFileAttributesW(wc);
            if (a == INVALID_FILE_ATTRIBUTES) {
                DWORD ge = GetLastError();
                return (ge == ERROR_FILE_NOT_FOUND || ge == ERROR_PATH_NOT_FOUND);
            }
            if ((a & FILE_ATTRIBUTE_REPARSE_POINT) != 0 || (a & FILE_ATTRIBUTE_DIRECTORY) == 0) { return false; }
        } else {
            wchar_t wc[1024];
            if (!mnai_u8_to_w(cur, wc, 1024U)) { return false; }
            DWORD a = GetFileAttributesW(wc);
            if (a == INVALID_FILE_ATTRIBUTES) {
                DWORD ge = GetLastError();
                return (ge == ERROR_FILE_NOT_FOUND || ge == ERROR_PATH_NOT_FOUND);
            }
            if ((a & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) != 0) { return false; }
        }
    }
    return true;
#else
    char hroot[1024];
    if (hl >= sizeof(hroot)) { return false; }
    memcpy(hroot, base_home, hl); hroot[hl] = '\0';
    int dflags = O_RDONLY | O_DIRECTORY;
#ifdef O_CLOEXEC
    dflags |= O_CLOEXEC;
#endif
    int dfd = open(hroot, dflags);
    if (dfd < 0) { return false; }
    for (size_t idx = 0U; idx < 4U; ++idx) {
        int nfd = openat(dfd, segs[idx], dflags | O_NOFOLLOW);
        if (nfd < 0) {
            struct stat dst;
            bool absent = (errno == ENOENT && fstatat(dfd, segs[idx], &dst, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT);
            close(dfd);
            return absent;
        }
        close(dfd);
        dfd = nfd;
    }
    int fflags = O_RDONLY | O_NOFOLLOW | O_NONBLOCK;
#ifdef O_CLOEXEC
    fflags |= O_CLOEXEC;
#endif
    int ffd = openat(dfd, segs[4], fflags);
    if (ffd >= 0) {
        struct stat fst;
        bool ok = (fstat(ffd, &fst) == 0 && S_ISREG(fst.st_mode));
        close(ffd);
        close(dfd);
        return ok;
    }
    struct stat xst;
    bool absent = (errno == ENOENT && fstatat(dfd, segs[4], &xst, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT);
    close(dfd);
    return absent;
#endif
}

static bool mnai_hook_is_agy_schema_path(const char *raw_p) {
    if (raw_p == NULL || raw_p[0] == '\0') { return false; }
    size_t rl = strlen(raw_p);
    if (rl >= 1000U || !mnai_utf8_ok((const uint8_t *)raw_p, rl) || mnai_has_secret_prefix(raw_p, rl)) { return false; }
#ifdef _WIN32
    const char *home = getenv("USERPROFILE");
    if (home == NULL || home[0] == '\0') { home = getenv("HOME"); }
    if (home == NULL || home[0] == '\0') { return false; }
    return mnai_hook_check_agy_schema_under_home(raw_p, home);
#else
    const char *home = getenv("HOME");
    if (home == NULL || home[0] != '/') { return false; }
    if (mnai_hook_check_agy_schema_under_home(raw_p, home)) { return true; }
    char real_home[PATH_MAX];
    if (realpath(home, real_home) != NULL && strcmp(real_home, home) != 0) {
        if (mnai_hook_check_agy_schema_under_home(raw_p, real_home)) { return true; }
    }
    return false;
#endif
}

static const char *mnai_hook_check_cwd(const char *cwd, bool require_on_disk) {
    if (cwd == NULL || cwd[0] == '\0') { return "missing workspace root"; }
    size_t cl = strlen(cwd);
    if (cl >= 1000U || !mnai_utf8_ok((const uint8_t *)cwd, cl)) { return "invalid workspace root"; }
    for (size_t i = 0U; i < cl; ++i) {
        unsigned char uc = (unsigned char)cwd[i];
        if (uc < 32U || uc == 127U) { return "invalid workspace root"; }
    }
    if (mnai_is_secret_path(cwd) || mnai_has_secret_prefix(cwd, cl) || mnai_hook_has_stage_seg(cwd)) {
        return "secret workspace root denied";
    }
    char nc[1024];
    if (!mnai_norm_abs_lexical(cwd, nc)) { return "invalid workspace root"; }
    if (!require_on_disk) { return NULL; }
#ifdef _WIN32
    if (mnai_pal_is_symlink(cwd) || !mnai_pal_is_dir(cwd)) { return "workspace root unavailable"; }
#else
    if (mnai_pal_is_symlink(cwd)) { return "symlink workspace root denied"; }
    int dflags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW;
#ifdef O_CLOEXEC
    dflags |= O_CLOEXEC;
#endif
    int cfd = open(cwd, dflags);
    if (cfd < 0) { return "workspace root unavailable"; }
    close(cfd);
#endif
    return NULL;
}

static const char *mnai_hook_extract_rel_under_root(const char *raw_p, const char *root_dir, const char **out_rel) {
    size_t rl = strlen(root_dir), pl = strlen(raw_p);
    while (rl > 1U && (root_dir[rl - 1U] == '/' || root_dir[rl - 1U] == '\\')) { --rl; }
#ifdef _WIN32
    if (rl == 3U && mnai_is_alpha_ch(root_dir[0]) && root_dir[1] == ':' && (root_dir[2] == '/' || root_dir[2] == '\\')) {
        rl = 2U;
    }
    if (pl < rl) { return "mismatch"; }
    for (size_t i = 0U; i < rl; ++i) {
        char a = (raw_p[i] == '\\') ? '/' : (char)mnai_lower_ch((unsigned char)raw_p[i]);
        char b = (root_dir[i] == '\\') ? '/' : (char)mnai_lower_ch((unsigned char)root_dir[i]);
        if (a != b) { return "mismatch"; }
    }
    if (pl == rl) { *out_rel = ""; return NULL; }
    if (raw_p[rl] != '/' && raw_p[rl] != '\\') { return "mismatch"; }
    *out_rel = raw_p + rl + 1U;
    return NULL;
#else
    if (rl == 1U && root_dir[0] == '/') {
        if (raw_p[0] != '/') { return "mismatch"; }
        *out_rel = raw_p + 1U;
        return NULL;
    }
    if (pl < rl || memcmp(raw_p, root_dir, rl) != 0) { return "mismatch"; }
    if (pl == rl) { *out_rel = ""; return NULL; }
    if (raw_p[rl] != '/') { return "mismatch"; }
    *out_rel = raw_p + rl + 1U;
    return NULL;
#endif
}

static const char *mnai_hook_walk_rel_nofollow(const char *rel_in, const char *cwd, bool check_escape_rules, bool require_on_disk) {
    const char *segs[64];
    size_t slens[64];
    size_t depth = 0U;
    bool missing_anc = !require_on_disk;
#ifdef _WIN32
    char cur_fs[1024];
    size_t base_len = 0U;
    if (require_on_disk) {
        size_t cl = strlen(cwd);
        while (cl > 1U && (cwd[cl - 1U] == '/' || cwd[cl - 1U] == '\\')) { --cl; }
        if (cl >= sizeof(cur_fs)) { return "invalid workspace root"; }
        memcpy(cur_fs, cwd, cl);
        cur_fs[cl] = '\0';
        base_len = cl;
    }
    size_t prefix_ends[64];
#else
    int fds[65];
    for (size_t i = 0U; i < 65U; ++i) { fds[i] = -1; }
    if (require_on_disk) {
        int dflags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW;
#ifdef O_CLOEXEC
        dflags |= O_CLOEXEC;
#endif
        fds[0] = open(cwd, dflags);
        if (fds[0] < 0) { return "workspace root unavailable"; }
    }
#endif
    const char *err = NULL;
    const char *p = rel_in;
    while (*p != '\0') {
        while (*p == '/'
#ifdef _WIN32
               || *p == '\\'
#endif
        ) { ++p; }
        if (*p == '\0') { break; }
        const char *e = p;
        while (*e != '\0' && *e != '/'
#ifdef _WIN32
               && *e != '\\'
#endif
        ) { ++e; }
        size_t sl = (size_t)(e - p);
        if (sl >= 256U) { err = "invalid path"; break; }
        const char *nx = e;
        while (*nx == '/'
#ifdef _WIN32
               || *nx == '\\'
#endif
        ) { ++nx; }
        bool has_more = (*nx != '\0');
        if (sl == 1U && p[0] == '.') { p = e; continue; }
        if (sl == 2U && p[0] == '.' && p[1] == '.') {
            if (depth == 0U || (require_on_disk && missing_anc)) {
                err = "path outside workspace root";
                break;
            }
#ifdef _WIN32
            --depth;
            if (require_on_disk) {
                size_t restore = (depth == 0U) ? base_len : prefix_ends[depth - 1U];
                cur_fs[restore] = '\0';
            }
#else
            if (require_on_disk) {
                if (fds[depth] >= 0) { close(fds[depth]); fds[depth] = -1; }
            }
            --depth;
#endif
            p = e;
            continue;
        }
        if (depth >= 64U) { err = "invalid path"; break; }
        if (mnai_is_secret_seg(p, sl)) { err = "secret path denied"; break; }
        if (mnai_internal_segment(p, sl)) { err = "denied workspace path"; break; }
        if (check_escape_rules) {
            if (p[sl - 1U] == '.' || p[sl - 1U] == ' ' || mnai_is_dos_device_seg(p, sl)) {
                err = "denied workspace path";
                break;
            }
        }
        char seg_c[256];
        memcpy(seg_c, p, sl);
        seg_c[sl] = '\0';
#ifdef _WIN32
        if (!missing_anc) {
            size_t cl = strlen(cur_fs);
            if (cl + 1U + sl >= sizeof(cur_fs)) { err = "invalid path"; break; }
            cur_fs[cl] = '\\';
            memcpy(cur_fs + cl + 1U, seg_c, sl + 1U);
            prefix_ends[depth] = cl + 1U + sl;
            if (mnai_pal_is_symlink(cur_fs)) { err = "symlink path denied"; break; }
            wchar_t wc[1024];
            if (!mnai_u8_to_w(cur_fs, wc, 1024U)) { err = "invalid path"; break; }
            DWORD attr = GetFileAttributesW(wc);
            if (attr == INVALID_FILE_ATTRIBUTES) {
                DWORD ge = GetLastError();
                if (ge != ERROR_FILE_NOT_FOUND && ge != ERROR_PATH_NOT_FOUND) {
                    err = "inaccessible workspace path";
                    break;
                }
                missing_anc = true;
            } else {
                if ((attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0) { err = "symlink path denied"; break; }
                if (has_more && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) { err = "invalid path"; break; }
            }
        }
        segs[depth] = p;
        slens[depth] = sl;
        ++depth;
#else
        if (!missing_anc) {
            struct stat st;
            if (fstatat(fds[depth], seg_c, &st, AT_SYMLINK_NOFOLLOW) == 0) {
                if (S_ISLNK(st.st_mode)) { err = "symlink path denied"; break; }
                if (has_more) {
                    if (!S_ISDIR(st.st_mode)) { err = "invalid path"; break; }
                    int dflags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW;
#ifdef O_CLOEXEC
                    dflags |= O_CLOEXEC;
#endif
                    int nfd = openat(fds[depth], seg_c, dflags);
                    if (nfd < 0) { err = "symlink or inaccessible directory denied"; break; }
                    fds[depth + 1U] = nfd;
                }
            } else {
                if (errno == ELOOP) { err = "symlink path denied"; break; }
                if (errno != ENOENT) { err = "inaccessible workspace path"; break; }
                missing_anc = true;
            }
        }
        segs[depth] = p;
        slens[depth] = sl;
        ++depth;
#endif
        p = e;
    }
#ifndef _WIN32
    for (size_t i = 0U; i < 65U; ++i) {
        if (fds[i] >= 0) { close(fds[i]); }
    }
#endif
    if (err != NULL) { return err; }
    if (depth > 0U) {
        char norm_rel[1024];
        size_t o = 0U;
        for (size_t i = 0U; i < depth; ++i) {
            if (i > 0U) {
                if (o + 1U >= sizeof(norm_rel)) { return "invalid path"; }
                norm_rel[o++] = '/';
            }
            if (o + slens[i] >= sizeof(norm_rel)) { return "invalid path"; }
            memcpy(norm_rel + o, segs[i], slens[i]);
            o += slens[i];
        }
        norm_rel[o] = '\0';
        if (mnai_is_secret_path(norm_rel)) { return "secret path denied"; }
        if (mnai_is_internal_rel(norm_rel)) { return "denied workspace path"; }
        if (check_escape_rules && mnai_is_path_denied(norm_rel)) { return "denied workspace path"; }
    }
    return NULL;
}

static const char *mnai_hook_check_path_ex(const char *raw_p, const char *cwd, bool allow_empty, bool require_on_disk) {
    if (raw_p == NULL) { return "invalid path"; }
    if (raw_p[0] == '\0') { return allow_empty ? NULL : "empty path argument"; }
    size_t rl = strlen(raw_p);
    if (rl > 1000U || !mnai_utf8_ok((const uint8_t *)raw_p, rl)) { return "invalid path"; }
    for (size_t i = 0U; i < rl; ++i) {
        unsigned char uc = (unsigned char)raw_p[i];
        if (uc < 32U || uc == 127U) { return "invalid path"; }
    }
    if (mnai_is_secret_path(raw_p) || mnai_has_secret_prefix(raw_p, rl)) { return "secret path denied"; }
    if (mnai_hook_has_stage_seg(raw_p)) { return "denied workspace path"; }
    if (raw_p[0] == '~') { return "path outside workspace root"; }
    const char *cerr = mnai_hook_check_cwd(cwd, require_on_disk);
    if (cerr != NULL) { return cerr; }
    bool is_abs = (raw_p[0] == '/' || raw_p[0] == '\\' || (rl >= 2U && mnai_is_alpha_ch(raw_p[0]) && raw_p[1] == ':'));
    if (is_abs) {
#ifndef _WIN32
        if (memchr(raw_p, '\\', rl) != NULL) { return "invalid absolute path"; }
#endif
        char nc[1024], np[1024];
        if (!mnai_norm_abs_lexical(cwd, nc) || !mnai_norm_abs_lexical(raw_p, np)) { return "invalid absolute path"; }
        const char *rel_walk = NULL;
        if (mnai_hook_extract_rel_under_root(raw_p, cwd, &rel_walk) != NULL) {
#ifndef _WIN32
            char real_cwd[PATH_MAX];
            if (!require_on_disk || realpath(cwd, real_cwd) == NULL ||
                mnai_hook_extract_rel_under_root(raw_p, real_cwd, &rel_walk) != NULL) {
                return "path outside workspace root";
            }
#else
            return "path outside workspace root";
#endif
        } else {
            size_t ncl = strlen(nc), npl = strlen(np);
            if (npl < ncl || memcmp(np, nc, ncl) != 0 || (npl > ncl && np[ncl] != '/' && !(ncl == 1U && nc[0] == '/'))) {
                return "path outside workspace root";
            }
        }
        return mnai_hook_walk_rel_nofollow(rel_walk, cwd, true, require_on_disk);
    }
#ifndef _WIN32
    if (memchr(raw_p, '\\', rl) != NULL) { return "denied workspace path"; }
#endif
    if (memchr(raw_p, ':', rl) != NULL || mnai_hook_has_dotdot_seg(raw_p)) { return "denied workspace path"; }
    if (strcmp(raw_p, ".") == 0 || strcmp(raw_p, "./") == 0) { return NULL; }
    const char *rp = raw_p;
    while (rp[0] == '.' && (rp[1] == '/'
#ifdef _WIN32
           || rp[1] == '\\'
#endif
    )) { rp += 2; }
    if (rp[0] == '\0' || strcmp(rp, ".") == 0) { return NULL; }
    char trimmed[1024];
    size_t tl = strlen(rp);
    while (tl > 0U && (rp[tl - 1U] == '/'
#ifdef _WIN32
           || rp[tl - 1U] == '\\'
#endif
    )) { --tl; }
    if (tl == 0U) { return NULL; }
    if (tl >= sizeof(trimmed)) { return "invalid path"; }
    memcpy(trimmed, rp, tl);
    trimmed[tl] = '\0';
    if (mnai_is_path_denied(trimmed) || mnai_is_internal_rel(trimmed)) { return "denied workspace path"; }
    return mnai_hook_walk_rel_nofollow(trimmed, cwd, true, require_on_disk);
}

static const char *mnai_hook_check_glob_arg(const char *pat, const char *cwd, bool require_on_disk) {
    if (pat == NULL || pat[0] == '\0') { return "empty glob pattern"; }
    size_t pl = strlen(pat);
    if (pl > 1000U || !mnai_utf8_ok((const uint8_t *)pat, pl)) { return "invalid glob pattern"; }
    for (size_t i = 0U; i < pl; ++i) {
        unsigned char uc = (unsigned char)pat[i];
        if (uc < 32U || uc == 127U) { return "invalid glob pattern"; }
    }
    if (mnai_is_secret_path(pat) || mnai_has_secret_prefix(pat, pl)) { return "secret path denied"; }
    if (mnai_hook_has_stage_seg(pat) || mnai_hook_has_dotdot_seg(pat)) { return "denied glob path"; }
    if (pat[0] == '~' || pat[0] == '/' || pat[0] == '\\' ||
        (pl >= 2U && mnai_is_alpha_ch(pat[0]) && pat[1] == ':')) {
        return "glob outside workspace root";
    }
    /* Walk any concrete directory prefix before the first glob metacharacter against cwd no-follow */
    size_t wild = 0U;
    while (wild < pl && pat[wild] != '*' && pat[wild] != '?' && pat[wild] != '[' && pat[wild] != '{') { ++wild; }
    if (wild == pl) {
        return mnai_hook_walk_rel_nofollow(pat, cwd, false, require_on_disk);
    }
    size_t last_sl = 0U;
    for (size_t i = 0U; i < wild; ++i) {
        if (pat[i] == '/' || pat[i] == '\\') { last_sl = i; }
    }
    if (last_sl > 0U) {
        char pfx[1024];
        memcpy(pfx, pat, last_sl);
        pfx[last_sl] = '\0';
        return mnai_hook_walk_rel_nofollow(pfx, cwd, false, require_on_disk);
    }
    return NULL;
}

static bool mnai_cmd_has_forbidden_var(const char *s, size_t n) {
    for (size_t i = 0U; i < n; ++i) {
        if (s[i] != '$') { continue; }
        size_t rem = n - (i + 1U);
        const char *v = s + i + 1U;
        if (rem >= 4U && memcmp(v, "HOME", 4U) == 0 && (rem == 4U || !mnai_is_word_ch(v[4]))) { return true; }
        if (rem >= 6U && memcmp(v, "{HOME}", 6U) == 0) { return true; }
        if (rem >= 11U && memcmp(v, "USERPROFILE", 11U) == 0 && (rem == 11U || !mnai_is_word_ch(v[11]))) { return true; }
        if (rem >= 13U && memcmp(v, "{USERPROFILE}", 13U) == 0) { return true; }
        /* Reject $VAR/... or ${VAR}/... dynamic path prefixes whose target cannot be statically verified */
        if (rem >= 2U && v[0] == '{') {
            size_t k = 1U;
            while (k < rem && v[k] != '}') { ++k; }
            if (k + 1U < rem && v[k] == '}' && (v[k + 1U] == '/' || v[k + 1U] == '\\')) { return true; }
        } else if (rem >= 2U && (mnai_is_alpha_ch(v[0]) || v[0] == '_')) {
            size_t k = 1U;
            while (k < rem && mnai_is_word_ch(v[k])) { ++k; }
            if (k < rem && (v[k] == '/' || v[k] == '\\')) { return true; }
        }
    }
    return false;
}

static const char *mnai_hook_screen_shell_operand(const char *tok, size_t tl, const char *cwd, bool require_on_disk, unsigned int depth) {
    if (tok == NULL || tl == 0U || depth > 4U) { return NULL; }
    if (tl >= 4096U) { return "shell token exceeds maximum length"; }
    if (tok[0] == '@' && tl > 1U) { ++tok; --tl; }
    if (tok[0] == '~') { return "shell command uses home directory expansion"; }
    if (mnai_cmd_has_forbidden_var(tok, tl)) { return "shell command uses unresolvable environment path"; }
    if (mnai_hook_has_dotdot_seg(tok)) { return "shell command uses parent directory traversal"; }
    if (mnai_is_secret_path(tok)) { return "shell command references denied secret path"; }
    if (mnai_hook_has_stage_seg(tok)) { return "shell command accesses internal staging directory"; }

    const char *eq = (const char *)memchr(tok, '=', tl);
    if (eq != NULL && (size_t)(eq - tok) + 1U < tl) {
        const char *rhs = eq + 1;
        size_t rl = tl - (size_t)(rhs - tok);
        const char *rerr = mnai_hook_screen_shell_operand(rhs, rl, cwd, require_on_disk, depth + 1U);
        if (rerr != NULL) { return rerr; }
    }
    if (tok[0] == '-') {
        if (tok[1] != '-' && tok[1] != '\0' && tok[2] != '\0' && eq == NULL) {
            const char *rest = tok + 2;
            size_t rl = tl - 2U;
            if (rest[0] == '~' || rest[0] == '/' || rest[0] == '\\' ||
                (rl >= 2U && mnai_is_alpha_ch(rest[0]) && rest[1] == ':') ||
                strchr(rest, '/') != NULL || strchr(rest, '\\') != NULL ||
                tok[1] == 'f' || tok[1] == 'C' || tok[1] == 'I' || tok[1] == 'L' || tok[1] == 'o' || tok[1] == 'i') {
                return mnai_hook_screen_shell_operand(rest, rl, cwd, require_on_disk, depth + 1U);
            }
        }
        return NULL;
    }
    bool is_abs = (tok[0] == '/' || tok[0] == '\\' || (tl >= 2U && mnai_is_alpha_ch(tok[0]) && tok[1] == ':'));
    if (is_abs) {
        if (strcmp(tok, "/dev/null") == 0) { return NULL; }
        return mnai_hook_check_path_ex(tok, cwd, false, require_on_disk);
    }
    if (cwd != NULL && cwd[0] != '\0') {
        const char *rp = tok;
        while (rp[0] == '.' && (rp[1] == '/' || rp[1] == '\\')) { rp += 2; }
        if (rp[0] != '\0' && strcmp(rp, ".") != 0) {
            const char *werr = mnai_hook_walk_rel_nofollow(rp, cwd, false, require_on_disk);
            if (werr != NULL) { return werr; }
        }
    }
    return NULL;
}

static bool mnai_is_shell_op_ch(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
           c == ';' || c == '|' || c == '&' || c == '<' || c == '>' ||
           c == '(' || c == ')' || c == '`';
}

static const char *mnai_hook_check_cmd(const char *cmd, size_t clen, const char *cwd, bool require_on_disk) {
    if (cmd == NULL || clen == 0U) { return "empty shell command"; }
    if (clen > MNAI_MAX_FRAME_LEN || memchr(cmd, 0, clen) != NULL || !mnai_utf8_ok((const uint8_t *)cmd, clen)) {
        return "invalid shell command";
    }
    if (mnai_has_secret_prefix(cmd, clen)) { return "command contains inline secret"; }
    if (mnai_cmd_has_forbidden_var(cmd, clen)) { return "shell command uses unresolvable environment path"; }

    /* Pass 1: Quote-aware shell word & redirection lexer (fail-closed on unclosed quotes or oversized tokens) */
    size_t i = 0U, word_idx = 0U;
    bool cmd_is_ln = false;
    while (i < clen) {
        while (i < clen && (cmd[i] == ' ' || cmd[i] == '\t' || cmd[i] == '\r')) { ++i; }
        if (i >= clen) { break; }
        if (cmd[i] == '\n' || cmd[i] == ';' || cmd[i] == '|' || cmd[i] == '&' ||
            cmd[i] == '(' || cmd[i] == ')' || cmd[i] == '`') {
            word_idx = 0U;
            cmd_is_ln = false;
            ++i;
            continue;
        }
        if (cmd[i] == '<' || cmd[i] == '>') {
            ++i;
            while (i < clen && (cmd[i] == '<' || cmd[i] == '>' || cmd[i] == '&')) { ++i; }
            continue;
        }
        if ((cmd[i] == '1' || cmd[i] == '2') && i + 1U < clen && (cmd[i + 1U] == '<' || cmd[i + 1U] == '>')) {
            i += 2U;
            while (i < clen && (cmd[i] == '<' || cmd[i] == '>' || cmd[i] == '&')) { ++i; }
            continue;
        }
        char tok[4096];
        size_t tl = 0U;
        while (i < clen && !mnai_is_shell_op_ch(cmd[i])) {
            if (cmd[i] == '\'') {
                ++i;
                while (i < clen && cmd[i] != '\'') {
                    if (tl + 1U >= sizeof(tok)) { return "shell token exceeds maximum length"; }
                    tok[tl++] = cmd[i++];
                }
                if (i >= clen) { return "unclosed quote in shell command"; }
                ++i;
            } else if (cmd[i] == '"') {
                ++i;
                while (i < clen && cmd[i] != '"') {
                    if (cmd[i] == '\\') {
                        if (i + 1U >= clen) { return "unclosed escape in shell command"; }
                        char nx = cmd[i + 1U];
                        if (nx == '\n') { i += 2U; continue; }
                        if (nx == '"' || nx == '\\' || nx == '$' || nx == '`') { ++i; }
                    }
                    if (tl + 1U >= sizeof(tok)) { return "shell token exceeds maximum length"; }
                    tok[tl++] = cmd[i++];
                }
                if (i >= clen) { return "unclosed quote in shell command"; }
                ++i;
            } else if (cmd[i] == '\\') {
                if (i + 1U >= clen) { return "trailing escape in shell command"; }
                if (cmd[i + 1U] == '\n') { i += 2U; continue; }
                ++i;
                if (tl + 1U >= sizeof(tok)) { return "shell token exceeds maximum length"; }
                tok[tl++] = cmd[i++];
            } else {
                if (tl + 1U >= sizeof(tok)) { return "shell token exceeds maximum length"; }
                tok[tl++] = cmd[i++];
            }
        }
        tok[tl] = '\0';
        if (word_idx == 0U) {
            const char *base = strrchr(tok, '/');
            base = (base != NULL) ? (base + 1) : tok;
            if (strcmp(base, "ln") == 0) { cmd_is_ln = true; }
            if (mnai_seg_eq_ci(base, strlen(base), "mklink")) { return "symlink creation denied in guarded shell"; }
        } else if (cmd_is_ln && tok[0] == '-') {
            if (strcmp(tok, "--symbolic") == 0 || (tok[1] != '-' && strchr(tok + 1, 's') != NULL)) {
                return "symlink creation denied in guarded shell";
            }
        }
        const char *oerr = mnai_hook_screen_shell_operand(tok, tl, cwd, require_on_disk, 0U);
        if (oerr != NULL) { return oerr; }
        ++word_idx;
    }

    /* Pass 2: Delimiter-split inner fragment scan to catch paths embedded inside quoted inline scripts */
    size_t pos = 0U;
    while (pos < clen) {
        while (pos < clen && (cmd[pos] == ' ' || cmd[pos] == '\t' || cmd[pos] == '\r' || cmd[pos] == '\n' ||
               cmd[pos] == ';' || cmd[pos] == '|' || cmd[pos] == '&' || cmd[pos] == '<' || cmd[pos] == '>' ||
               cmd[pos] == '(' || cmd[pos] == ')' || cmd[pos] == '`' || cmd[pos] == '=' || cmd[pos] == ',' ||
               cmd[pos] == '\'' || cmd[pos] == '"')) { ++pos; }
        if (pos >= clen) { break; }
        size_t e = pos;
        while (e < clen && cmd[e] != ' ' && cmd[e] != '\t' && cmd[e] != '\r' && cmd[e] != '\n' &&
               cmd[e] != ';' && cmd[e] != '|' && cmd[e] != '&' && cmd[e] != '<' && cmd[e] != '>' &&
               cmd[e] != '(' && cmd[e] != ')' && cmd[e] != '`' && cmd[e] != '=' && cmd[e] != ',' &&
               cmd[e] != '\'' && cmd[e] != '"') { ++e; }
        size_t tl = e - pos;
        if (tl >= 4096U) { return "shell token exceeds maximum length"; }
        if (tl > 0U) {
            char frag[4096];
            memcpy(frag, cmd + pos, tl);
            frag[tl] = '\0';
            const char *ferr = mnai_hook_screen_shell_operand(frag, tl, cwd, require_on_disk, 0U);
            if (ferr != NULL) { return ferr; }
        }
        pos = e;
    }
    return NULL;
}

typedef enum {
    MNAI_HTOOL_OTHER = 0,
    MNAI_HTOOL_REQ_PATH = 1,
    MNAI_HTOOL_OPT_DIR = 2,
    MNAI_HTOOL_SHELL = 3
} mnai_htool_kind_t;

static mnai_htool_kind_t mnai_hook_tool_kind(const char *tname) {
    if (tname == NULL) { return MNAI_HTOOL_OTHER; }
    static const char *const req_path_tools[] = {
        "Read", "read_file", "view_file", "view_file_outline", "view_code_item", "read_many_files",
        "Edit", "MultiEdit", "NotebookEdit", "Write", "replace", "edit_file", "write_file",
        "write_to_file", "replace_file_content", "multi_replace_file_content",
        "list_dir", "list_directory", "LS"
    };
    for (size_t i = 0U; i < sizeof(req_path_tools) / sizeof(req_path_tools[0]); ++i) {
        if (strcmp(tname, req_path_tools[i]) == 0) { return MNAI_HTOOL_REQ_PATH; }
    }
    static const char *const opt_dir_tools[] = {
        "Grep", "grep", "grep_search", "Glob", "glob", "find_by_name"
    };
    for (size_t i = 0U; i < sizeof(opt_dir_tools) / sizeof(opt_dir_tools[0]); ++i) {
        if (strcmp(tname, opt_dir_tools[i]) == 0) { return MNAI_HTOOL_OPT_DIR; }
    }
    if (strcmp(tname, "Bash") == 0 || strcmp(tname, "run_command") == 0 ||
        strcmp(tname, "run_shell_command") == 0) {
        return MNAI_HTOOL_SHELL;
    }
    return MNAI_HTOOL_OTHER;
}

static bool mnai_hook_any_nonempty_str(const mnai_jval_t *obj, const char *const *keys, size_t n_keys) {
    if (obj == NULL || obj->type != MNAI_JOBJ) { return false; }
    for (size_t i = 0U; i < n_keys; ++i) {
        const mnai_jval_t *v = mnai_jobj_get(obj, keys[i]);
        if (v != NULL && v->type == MNAI_JSTR && v->n > 0U) { return true; }
    }
    return false;
}

static bool mnai_hook_any_nonempty_arr(const mnai_jval_t *obj, const char *const *keys, size_t n_keys) {
    if (obj == NULL || obj->type != MNAI_JOBJ) { return false; }
    for (size_t i = 0U; i < n_keys; ++i) {
        const mnai_jval_t *v = mnai_jobj_get(obj, keys[i]);
        if (v != NULL && v->type == MNAI_JARR && v->n > 0U) { return true; }
    }
    return false;
}

static bool mnai_hook_has_primary_path_operand(const char *tname, const mnai_jval_t *targs) {
    if (tname == NULL || targs == NULL || targs->type != MNAI_JOBJ) { return false; }
    if (strcmp(tname, "Read") == 0 || strcmp(tname, "Edit") == 0 ||
        strcmp(tname, "Write") == 0 || strcmp(tname, "MultiEdit") == 0) {
        static const char *const k[] = {"file_path", "path"};
        return mnai_hook_any_nonempty_str(targs, k, sizeof(k) / sizeof(k[0]));
    }
    if (strcmp(tname, "NotebookEdit") == 0) {
        static const char *const k[] = {"notebook_path", "file_path"};
        return mnai_hook_any_nonempty_str(targs, k, sizeof(k) / sizeof(k[0]));
    }
    if (strcmp(tname, "read_many_files") == 0) {
        static const char *const k[] = {"paths", "Paths", "file_paths", "FilePaths"};
        return mnai_hook_any_nonempty_arr(targs, k, sizeof(k) / sizeof(k[0]));
    }
    if (strcmp(tname, "list_directory") == 0 || strcmp(tname, "list_dir") == 0 ||
        strcmp(tname, "LS") == 0) {
        static const char *const k[] = {"dir_path", "DirectoryPath", "path", "Path", "directory", "Directory"};
        return mnai_hook_any_nonempty_str(targs, k, sizeof(k) / sizeof(k[0]));
    }
    if (strcmp(tname, "view_code_item") == 0 || strcmp(tname, "view_file_outline") == 0) {
        static const char *const k[] = {"Path", "path", "file_path", "filePath", "AbsolutePath", "TargetFile", "File"};
        return mnai_hook_any_nonempty_str(targs, k, sizeof(k) / sizeof(k[0]));
    }
    static const char *const k_file[] = {"Path", "path", "file_path", "filePath", "AbsolutePath", "TargetFile"};
    return mnai_hook_any_nonempty_str(targs, k_file, sizeof(k_file) / sizeof(k_file[0]));
}

static const char *mnai_hook_reroute_target(const char *tname, bool is_agy) {
    (void)is_agy;
    if (tname == NULL) { return NULL; }
    if (strcmp(tname, "Read") == 0 || strcmp(tname, "read_file") == 0 ||
        strcmp(tname, "view_file") == 0 || strcmp(tname, "view_file_outline") == 0 ||
        strcmp(tname, "view_code_item") == 0 || strcmp(tname, "read_many_files") == 0) {
        return "workspace_read";
    }
    if (strcmp(tname, "Grep") == 0 || strcmp(tname, "grep") == 0 ||
        strcmp(tname, "grep_search") == 0) {
        return "workspace_search";
    }
    if (strcmp(tname, "Glob") == 0 || strcmp(tname, "glob") == 0 ||
        strcmp(tname, "find_by_name") == 0 || strcmp(tname, "list_dir") == 0 ||
        strcmp(tname, "list_directory") == 0 || strcmp(tname, "LS") == 0) {
        return "workspace_list";
    }
    if (strcmp(tname, "Edit") == 0 || strcmp(tname, "MultiEdit") == 0 ||
        strcmp(tname, "NotebookEdit") == 0 || strcmp(tname, "Write") == 0 ||
        strcmp(tname, "replace") == 0 || strcmp(tname, "edit_file") == 0 ||
        strcmp(tname, "write_file") == 0 || strcmp(tname, "write_to_file") == 0 ||
        strcmp(tname, "replace_file_content") == 0 ||
        strcmp(tname, "multi_replace_file_content") == 0) {
        return "workspace_stage_edit";
    }
    if (strcmp(tname, "Bash") == 0 || strcmp(tname, "run_command") == 0 ||
        strcmp(tname, "run_shell_command") == 0) {
        return "workspace_read/workspace_search/workspace_query/workspace_diagnostics";
    }
    return NULL;
}

static void mnai_hook_emit(bool is_agy, bool allow, const char *reason, mnai_buf_t *out) {
    if (is_agy) {
        if (allow) {
            const char *ok_rsn = (reason != NULL && reason[0] != '\0') ? reason : "mnai hook: allowed";
            mnai_buf_puts(out, "{\"decision\":\"allow\",\"reason\":\"");
            mnai_buf_json_esc(out, ok_rsn, strlen(ok_rsn));
            mnai_buf_puts(out, "\"}");
        } else {
            mnai_buf_puts(out, "{\"decision\":\"deny\",\"reason\":\"");
            mnai_buf_json_esc(out, reason ? reason : "mnai hook: denied", strlen(reason ? reason : "mnai hook: denied"));
            mnai_buf_puts(out, "\"}");
        }
    } else {
        if (allow) { mnai_buf_puts(out, "{}"); }
        else {
            mnai_buf_puts(out, "{\"hookSpecificOutput\":{\"hookEventName\":\"PreToolUse\",\"permissionDecision\":\"deny\",\"permissionDecisionReason\":\"");
            mnai_buf_json_esc(out, reason ? reason : "mnai hook: denied", strlen(reason ? reason : "mnai hook: denied"));
            mnai_buf_puts(out, "\"}}");
        }
    }
}

static void mnai_op_hook_eval(const char *payload, size_t plen, bool is_agy, bool reroute, mnai_buf_t *out) {
    if (payload == NULL || plen == 0U || plen > MNAI_MAX_FRAME_LEN ||
        memchr(payload, 0, plen) != NULL || !mnai_utf8_ok((const uint8_t *)payload, plen)) {
        mnai_hook_emit(is_agy, false, "mnai hook: invalid payload", out);
        return;
    }
    mnai_jval_t *root = mnai_json_parse_ex(payload, plen, true, true, 32U);
    if (root == NULL || root->type != MNAI_JOBJ) {
        mnai_jval_free(root);
        mnai_hook_emit(is_agy, false, "mnai hook: invalid payload", out);
        return;
    }
    const char *cwd = NULL;
    const mnai_jval_t *vcwd = mnai_jobj_get(root, "cwd");
    if (vcwd != NULL) {
        if (vcwd->type != MNAI_JSTR) {
            mnai_jval_free(root);
            mnai_hook_emit(is_agy, false, "mnai hook: invalid workspace root", out);
            return;
        }
        if (vcwd->n > 0U) { cwd = vcwd->s; }
    }
    if (cwd == NULL && is_agy) {
        const mnai_jval_t *vws = mnai_jobj_get(root, "workspacePaths");
        if (vws != NULL && vws->type == MNAI_JARR && vws->n > 0U &&
            vws->items[0]->type == MNAI_JSTR && vws->items[0]->n > 0U) {
            cwd = vws->items[0]->s;
        }
    }
    const char *tname = NULL;
    const mnai_jval_t *targs = NULL;
    bool bad_targs_type = false;
    if (is_agy) {
        const mnai_jval_t *vtc = mnai_jobj_get(root, "toolCall");
        if (vtc != NULL && vtc->type == MNAI_JOBJ) {
            const mnai_jval_t *vn = mnai_jobj_get(vtc, "name");
            const mnai_jval_t *va = mnai_jobj_get(vtc, "args");
            if (vn != NULL && vn->type == MNAI_JSTR) { tname = vn->s; }
            if (va != NULL) {
                if (va->type == MNAI_JOBJ) { targs = va; }
                else { bad_targs_type = true; }
            }
        }
    } else {
        const mnai_jval_t *vn = mnai_jobj_get(root, "tool_name");
        const mnai_jval_t *va = mnai_jobj_get(root, "tool_input");
        if (vn != NULL && vn->type == MNAI_JSTR) { tname = vn->s; }
        if (va != NULL) {
            if (va->type == MNAI_JOBJ) { targs = va; }
            else { bad_targs_type = true; }
        }
    }
    if (tname == NULL || tname[0] == '\0') {
        mnai_jval_free(root);
        mnai_hook_emit(is_agy, false, "mnai hook: missing tool name", out);
        return;
    }
    if (bad_targs_type) {
        mnai_jval_free(root);
        mnai_hook_emit(is_agy, false, "mnai hook: invalid tool arguments", out);
        return;
    }
    if (mnai_hook_is_mnai_tool(tname, targs)) {
        mnai_jval_free(root);
        mnai_hook_emit(is_agy, true, NULL, out);
        return;
    }

    static const char *const pfields[] = {
        "Path", "AbsolutePath", "TargetFile", "File", "DirectoryPath", "SearchPath", "SearchDirectory",
        "TargetDirectory", "Cwd", "file_path", "path", "filePath", "dir_path", "target_directory",
        "directory", "Directory", "target_path", "source_path", "destination_path",
        "notebook_path", "target_file"
    };
    static const char *const afields[] = {"paths", "Paths", "file_paths", "FilePaths"};
    static const char *const cfields[] = {"CommandLine", "command", "cmd"};

    /* Allow Antigravity deferred MCP schema descriptor reads in both --guard-only and --reroute */
    if (is_agy && (strcmp(tname, "read_file") == 0 || strcmp(tname, "view_file") == 0) &&
        targs != NULL && mnai_hook_has_primary_path_operand(tname, targs)) {
        size_t schema_paths = 0U;
        bool all_schema = true;
        bool has_cmd_field = false;
        for (size_t i = 0U; i < sizeof(cfields) / sizeof(cfields[0]); ++i) {
            if (mnai_jobj_get(targs, cfields[i]) != NULL) { has_cmd_field = true; break; }
        }
        for (size_t i = 0U; i < sizeof(afields) / sizeof(afields[0]); ++i) {
            if (mnai_jobj_get(targs, afields[i]) != NULL) { all_schema = false; break; }
        }
        for (size_t i = 0U; all_schema && i < sizeof(pfields) / sizeof(pfields[0]); ++i) {
            const mnai_jval_t *vp = mnai_jobj_get(targs, pfields[i]);
            if (vp == NULL) { continue; }
            if (vp->type != MNAI_JSTR || !mnai_hook_is_agy_schema_path(vp->s)) {
                all_schema = false;
                break;
            }
            ++schema_paths;
        }
        if (all_schema && schema_paths > 0U) {
            mnai_jval_free(root);
            if (has_cmd_field) {
                mnai_hook_emit(true, false, "mnai hook: unexpected command argument on schema read", out);
            } else {
                mnai_hook_emit(true, true, NULL, out);
            }
            return;
        }
    }

    mnai_htool_kind_t tkind = mnai_hook_tool_kind(tname);
    const char *reroute_repl = reroute ? mnai_hook_reroute_target(tname, is_agy) : NULL;
    bool require_on_disk = (reroute_repl == NULL);

    if (tkind != MNAI_HTOOL_OTHER && targs == NULL) {
        mnai_jval_free(root);
        mnai_hook_emit(is_agy, false, "mnai hook: missing tool arguments", out);
        return;
    }
    if (cwd != NULL || tkind != MNAI_HTOOL_OTHER) {
        const char *cwerr = mnai_hook_check_cwd(cwd, require_on_disk);
        if (cwerr != NULL) {
            char msg[256]; (void)snprintf(msg, sizeof(msg), "mnai hook: %s", cwerr);
            mnai_jval_free(root);
            mnai_hook_emit(is_agy, false, msg, out);
            return;
        }
    }

    size_t valid_nonempty_paths = 0U;
    size_t valid_nonempty_cmds = 0U;
    if (targs != NULL) {
        bool allow_empty_p = (tkind == MNAI_HTOOL_OPT_DIR || tkind == MNAI_HTOOL_OTHER);
        for (size_t i = 0U; i < sizeof(pfields) / sizeof(pfields[0]); ++i) {
            const mnai_jval_t *vp = mnai_jobj_get(targs, pfields[i]);
            if (vp == NULL) { continue; }
            if (vp->type != MNAI_JSTR) {
                mnai_jval_free(root);
                mnai_hook_emit(is_agy, false, "mnai hook: non-string path argument", out);
                return;
            }
            const char *perr = mnai_hook_check_path_ex(vp->s, cwd, allow_empty_p, require_on_disk);
            if (perr != NULL) {
                char msg[256]; (void)snprintf(msg, sizeof(msg), "mnai hook: %s", perr);
                mnai_jval_free(root);
                mnai_hook_emit(is_agy, false, msg, out);
                return;
            }
            if (vp->n > 0U) { ++valid_nonempty_paths; }
        }
        for (size_t i = 0U; i < sizeof(afields) / sizeof(afields[0]); ++i) {
            const mnai_jval_t *va = mnai_jobj_get(targs, afields[i]);
            if (va == NULL) { continue; }
            if (va->type != MNAI_JARR || va->n == 0U) {
                mnai_jval_free(root);
                mnai_hook_emit(is_agy, false, "mnai hook: invalid path array argument", out);
                return;
            }
            for (size_t k = 0U; k < va->n; ++k) {
                const mnai_jval_t *el = va->items[k];
                if (el == NULL || el->type != MNAI_JSTR || el->n == 0U) {
                    mnai_jval_free(root);
                    mnai_hook_emit(is_agy, false, "mnai hook: non-string path argument", out);
                    return;
                }
                const char *perr = mnai_hook_check_path_ex(el->s, cwd, false, require_on_disk);
                if (perr != NULL) {
                    char msg[256]; (void)snprintf(msg, sizeof(msg), "mnai hook: %s", perr);
                    mnai_jval_free(root);
                    mnai_hook_emit(is_agy, false, msg, out);
                    return;
                }
                ++valid_nonempty_paths;
            }
        }
        for (size_t i = 0U; i < sizeof(cfields) / sizeof(cfields[0]); ++i) {
            const mnai_jval_t *vc = mnai_jobj_get(targs, cfields[i]);
            if (vc == NULL) { continue; }
            if (vc->type != MNAI_JSTR || vc->n == 0U) {
                mnai_jval_free(root);
                mnai_hook_emit(is_agy, false, "mnai hook: non-string or empty command argument", out);
                return;
            }
            const char *cerr = mnai_hook_check_cmd(vc->s, vc->n, cwd, require_on_disk);
            if (cerr != NULL) {
                char msg[256]; (void)snprintf(msg, sizeof(msg), "mnai hook: %s", cerr);
                mnai_jval_free(root);
                mnai_hook_emit(is_agy, false, msg, out);
                return;
            }
            ++valid_nonempty_cmds;
        }
    }

    if (tkind == MNAI_HTOOL_REQ_PATH && (valid_nonempty_paths == 0U || !mnai_hook_has_primary_path_operand(tname, targs))) {
        mnai_jval_free(root);
        mnai_hook_emit(is_agy, false, "mnai hook: missing required path argument", out);
        return;
    }
    if (tkind == MNAI_HTOOL_SHELL && valid_nonempty_cmds == 0U) {
        mnai_jval_free(root);
        mnai_hook_emit(is_agy, false, "mnai hook: missing required command argument", out);
        return;
    }
    if (tkind == MNAI_HTOOL_OPT_DIR && targs != NULL) {
        if (strcmp(tname, "Glob") == 0 || strcmp(tname, "glob") == 0 || strcmp(tname, "find_by_name") == 0) {
            static const char *const fbn_dirs[] = {
                "SearchDirectory", "DirectoryPath", "dir_path", "path", "Path", "directory", "Directory"
            };
            bool is_fbn = (strcmp(tname, "find_by_name") == 0);
            bool has_fbn_dir = is_fbn && mnai_hook_any_nonempty_str(targs, fbn_dirs, sizeof(fbn_dirs) / sizeof(fbn_dirs[0]));
            const mnai_jval_t *vpat = mnai_jobj_get(targs, "pattern");
            if (vpat == NULL) { vpat = mnai_jobj_get(targs, "Pattern"); }
            if (vpat == NULL) {
                if (!has_fbn_dir) {
                    mnai_jval_free(root);
                    mnai_hook_emit(is_agy, false, "mnai hook: missing glob pattern argument", out);
                    return;
                }
            } else if (vpat->type != MNAI_JSTR) {
                mnai_jval_free(root);
                mnai_hook_emit(is_agy, false, "mnai hook: non-string glob pattern argument", out);
                return;
            } else if (vpat->n == 0U && !has_fbn_dir) {
                mnai_jval_free(root);
                mnai_hook_emit(is_agy, false, "mnai hook: missing glob pattern argument", out);
                return;
            } else if (vpat->n > 0U) {
                const char *gerr = mnai_hook_check_glob_arg(vpat->s, cwd, require_on_disk);
                if (gerr != NULL) {
                    char msg[256]; (void)snprintf(msg, sizeof(msg), "mnai hook: %s", gerr);
                    mnai_jval_free(root);
                    mnai_hook_emit(is_agy, false, msg, out);
                    return;
                }
            }
        } else if (strcmp(tname, "Grep") == 0 || strcmp(tname, "grep") == 0 || strcmp(tname, "grep_search") == 0) {
            const mnai_jval_t *vq = mnai_jobj_get(targs, "pattern");
            if (vq == NULL) { vq = mnai_jobj_get(targs, "Query"); }
            if (vq == NULL) { vq = mnai_jobj_get(targs, "query"); }
            if (vq == NULL || vq->type != MNAI_JSTR || vq->n == 0U) {
                mnai_jval_free(root);
                mnai_hook_emit(is_agy, false, "mnai hook: missing search pattern argument", out);
                return;
            }
            if (mnai_has_secret_prefix(vq->s, vq->n)) {
                mnai_jval_free(root);
                mnai_hook_emit(is_agy, false, "mnai hook: search pattern contains inline secret", out);
                return;
            }
            const mnai_jval_t *vg = mnai_jobj_get(targs, "glob");
            if (vg == NULL) { vg = mnai_jobj_get(targs, "include"); }
            if (vg != NULL) {
                if (vg->type != MNAI_JSTR) {
                    mnai_jval_free(root);
                    mnai_hook_emit(is_agy, false, "mnai hook: non-string search glob argument", out);
                    return;
                }
                if (vg->n > 0U) {
                    const char *gerr = mnai_hook_check_glob_arg(vg->s, cwd, require_on_disk);
                    if (gerr != NULL) {
                        char msg[256]; (void)snprintf(msg, sizeof(msg), "mnai hook: %s", gerr);
                        mnai_jval_free(root);
                        mnai_hook_emit(is_agy, false, msg, out);
                        return;
                    }
                }
            }
            const mnai_jval_t *vinc = mnai_jobj_get(targs, "Includes");
            if (vinc != NULL) {
                if (vinc->type != MNAI_JARR) {
                    mnai_jval_free(root);
                    mnai_hook_emit(is_agy, false, "mnai hook: invalid Includes array", out);
                    return;
                }
                for (size_t k = 0U; k < vinc->n; ++k) {
                    if (vinc->items[k]->type != MNAI_JSTR) {
                        mnai_jval_free(root);
                        mnai_hook_emit(is_agy, false, "mnai hook: non-string Includes element", out);
                        return;
                    }
                    if (vinc->items[k]->n > 0U) {
                        const char *gerr = mnai_hook_check_glob_arg(vinc->items[k]->s, cwd, require_on_disk);
                        if (gerr != NULL) {
                            char msg[256]; (void)snprintf(msg, sizeof(msg), "mnai hook: %s", gerr);
                            mnai_jval_free(root);
                            mnai_hook_emit(is_agy, false, msg, out);
                            return;
                        }
                    }
                }
            }
        }
    }

    if (reroute_repl != NULL) {
        char msg[256];
        (void)snprintf(msg, sizeof(msg), "mnai hook: use mnai MCP tool (%s) instead of %s.", reroute_repl, tname);
        mnai_jval_free(root);
        mnai_hook_emit(is_agy, false, msg, out);
        return;
    }
    mnai_jval_free(root);
    mnai_hook_emit(is_agy, true, NULL, out);
}

/* =========================================================================
 * Self-Test Suite
 * ========================================================================= */
int mnai_selftest(void) {
    char hx[65];
    char ep[5] = {'.', 'e', 'n', 'v', '\0'}, ep2[9] = {'p', 'r', 'o', 'd', '.', 'e', 'n', 'v', '\0'};
    char tk[13] = {'t', 'o', 'k', '=', 'g', 'h', 'p', '_', '1', '2', '3', '4', '\0'};
    char skt[12] = {'k', '=', 's', 'k', '-', 'a', 'b', 'c', '1', '2', '3', '\0'};
    mnai_sha256_hex((const uint8_t *)"abc", 3U, hx);
    if (strcmp(hx, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") != 0) { return 1; }
    for (unsigned int m = 0U; m < 64U; ++m) {
        if (mnai_eval_tool_gate((m & 1U) != 0U, (m & 2U) != 0U, (m & 4U) != 0U, (m & 8U) != 0U, (m & 16U) != 0U, (m & 32U) != 0U) != (m == 63U)) { return 1; }
    }
    if (!mnai_is_allowed_mcp_tool("workspace_read") || !mnai_is_allowed_mcp_tool("workspace_list") ||
        !mnai_is_allowed_mcp_tool("workspace_query") || !mnai_is_allowed_mcp_tool("workspace_diff") ||
        !mnai_is_allowed_mcp_tool("workspace_diagnostics") || !mnai_is_allowed_mcp_tool("workspace_sanitizer") ||
        !mnai_is_allowed_mcp_tool("workspace_checkpoint") || !mnai_is_allowed_mcp_tool("workspace_guard_scan") ||
        mnai_is_allowed_mcp_tool("bash")) { return 1; }
    if (mnai_is_path_denied("src/main.c") || mnai_is_path_denied("v1..v2/x.c") || mnai_is_path_denied("valid_dsa.txt") ||
        !mnai_is_path_denied(ep) || !mnai_is_path_denied(ep2) || !mnai_is_path_denied("../x") ||
        !mnai_is_path_denied("/abs") || !mnai_is_path_denied("\\unc\\s") || !mnai_is_path_denied(":ads") ||
        !mnai_is_path_denied("C:\\x") || !mnai_is_path_denied("tls.pem") || !mnai_is_path_denied("srv.KEY") ||
        !mnai_is_path_denied("a.p12") || !mnai_is_path_denied("b.pfx") || !mnai_is_path_denied(".npmrc") ||
        !mnai_is_path_denied(".netrc") || !mnai_is_path_denied(".git-credentials") || !mnai_is_path_denied(".pypirc") ||
        !mnai_is_path_denied(".docker/config.json") || !mnai_is_path_denied(".kube/config") ||
        !mnai_is_path_denied(".SSH/config") || !mnai_is_path_denied(".AWS/credentials") || !mnai_is_path_denied(".GNUPG/sec") ||
        !mnai_is_path_denied("keys/ID_RSA") || !mnai_is_path_denied("id_ed25519") ||
        !mnai_is_path_denied("id_ecdsa") || !mnai_is_path_denied("keys/id_dsa") ||
        !mnai_is_path_denied("foo.") || !mnai_is_path_denied("bar ") || !mnai_is_path_denied("NUL") ||
        !mnai_is_path_denied("con.txt") || !mnai_is_path_denied("COM1")) { return 1; }
    char as_tok[21] = {'A','S','I','A','0','1','2','3','4','5','6','7','8','9','A','B','C','D','E','F','\0'};
    char gho_tok[9] = {'g','h','o','_','1','2','3','4','\0'};
    if (mnai_has_secret_prefix("clean des" "k-1 tas" "k-2 ASIA", 24U) || !mnai_has_secret_prefix(tk, 12U) ||
        !mnai_has_secret_prefix(skt, 11U) || !mnai_has_secret_prefix(as_tok, 20U) || !mnai_has_secret_prefix(gho_tok, 8U)) { return 1; }
    const char *jt_s = "{\"id\":9007199254740991,\"path\":\"src/a.c\"}";
    mnai_jval_t *jt = mnai_json_parse_ex(jt_s, strlen(jt_s), true, true, 16U);
    char idb[64];
    if (jt == NULL || !mnai_jval_is_valid_id(mnai_jobj_get(jt, "id"), idb) || strcmp(idb, "9007199254740991") != 0 ||
        mnai_jobj_get(jt, "path") == NULL || strcmp(mnai_jobj_get(jt, "path")->s, "src/a.c") != 0) { mnai_jval_free(jt); return 1; }
    mnai_jval_free(jt);
    const char *dup_s = "{\"a\":1,\"a\":2}";
    if (mnai_json_parse_ex(dup_s, strlen(dup_s), true, true, 16U) != NULL) { return 1; }
    if (mnai_budget_zone(8U, 16U, 20U) != 0U || mnai_budget_zone(16U, 16U, 20U) != 1U || mnai_budget_zone(20U, 16U, 20U) != 2U) { return 1; }
    uint8_t *pk = NULL; size_t pkn = 0U, un = 0U; const uint8_t *up = NULL;
    if (mnai_store_pack((const uint8_t *)"hello\n", 6U, &pk, &pkn) != 0 || mnai_store_unpack(pk, pkn, &up, &un) != 0 || un != 6U || memcmp(up, "hello\n", 6U) != 0) { free(pk); return 1; }
    pk[40] ^= 1U;
    if (mnai_store_unpack(pk, pkn, &up, &un) == 0) { free(pk); return 1; }
    free(pk);

    /* Lossless diagnostics & sanitizer reducer self-checks */
    const char *dsrc = "{\"level\":\"error\",\"msg\":\"e1\"}\n{\"level\":\"warning\",\"msg\":\"w1\"}\n{\"level\":\"error\",\"msg\":\"e1\"}\n{\"level\":\"error\",\"msg\":\"e1\"}\n";
    mnai_buf_t dob; mnai_buf_init(&dob);
    if (mnai_op_diag_summarize(dsrc, strlen(dsrc), &dob) != 0 || strstr(dob.d, "\"unique\":2") == NULL || strstr(dob.d, "\"error_groups\":1") == NULL) { mnai_buf_free(&dob); return 1; }
    mnai_jval_t *djv = mnai_json_parse_ex(dob.d, dob.n, false, false, 16U);
    mnai_buf_t dex; mnai_buf_init(&dex);
    bool dok = (djv != NULL && mnai_jobj_get(djv, "after") != NULL && mnai_jobj_get(djv, "sha256") != NULL &&
                mnai_op_diag_expand_raw(mnai_jobj_get(djv, "after")->s, mnai_jobj_get(djv, "after")->n, mnai_jobj_get(djv, "sha256")->s, &dex) == 0 &&
                dex.n == strlen(dsrc) && memcmp(dex.d, dsrc, dex.n) == 0);
    mnai_jval_free(djv); mnai_buf_free(&dob); mnai_buf_free(&dex);
    if (!dok) { return 1; }
    const char *d1 = "{\"format\":\"rustc\",\"level\":\"error\",\"msg\":\"x\"}\n";
    char d1sha[65]; mnai_sha256_hex((const uint8_t *)d1, strlen(d1), d1sha);
    mnai_buf_t dex1; mnai_buf_init(&dex1);
    if (mnai_op_diag_expand_raw(d1, strlen(d1), d1sha, &dex1) != 0 || dex1.n != strlen(d1)) { mnai_buf_free(&dex1); return 1; }
    mnai_buf_free(&dex1);

    const char *ssrc = "=================================================================\n==123==ERROR: AddressSanitizer: heap-use-after-free on address 0x602000000010\nREAD of size 4 at 0x602000000010 thread T0\n    #0 0x401234 in foo /abs/path/src/app.c:42:5\nfreed by thread T0 here:\n    #0 0x401100 in free_buf /abs/path/src/app.c:20:3\nShadow bytes around the buggy address:\n  0x0c047fff8000: fa fa fd fd\nSUMMARY: AddressSanitizer: heap-use-after-free /abs/path/src/app.c:42 in foo\n";
    mnai_buf_t sob; mnai_buf_init(&sob);
    if (mnai_op_sanitizer_summarize(ssrc, strlen(ssrc), &sob) != 0 || strstr(sob.d, "heap-use-after-free") == NULL ||
        strstr(sob.d, "#0 foo app.c:42:5") == NULL || strstr(sob.d, "/abs/path/") != NULL) { mnai_buf_free(&sob); return 1; }
    mnai_buf_free(&sob);
    const char *ubsrc = "/abs/ci/proj/src/math.c:12:5: runtime error: signed integer overflow\nSUMMARY: UndefinedBehaviorSanitizer: undefined-behavior /abs/ci/proj/src/math.c:12:5\n";
    mnai_buf_t ubob; mnai_buf_init(&ubob);
    if (mnai_op_sanitizer_summarize(ubsrc, strlen(ubsrc), &ubob) != 0 || strstr(ubob.d, "/abs/ci/") != NULL || strstr(ubob.d, "math.c:12:5") == NULL) { mnai_buf_free(&ubob); return 1; }
    mnai_buf_free(&ubob);

    /* Dual-harness hook golden vectors (--agy strict protojson + --claude hookSpecificOutput) */
    {
        mnai_buf_t hb; mnai_buf_init(&hb);
        const char *agy_env = "{\"cwd\":\"/tmp/ws\",\"toolCall\":{\"name\":\"read_file\",\"args\":{\"Path\":\"/tmp/ws/.env\"}}}";
        mnai_op_hook_eval(agy_env, strlen(agy_env), true, false, &hb);
        if (strstr(hb.d, "\"decision\":\"deny\"") == NULL) { mnai_buf_free(&hb); return 1; }
        mnai_buf_free(&hb); mnai_buf_init(&hb);
        const char *agy_esc = "{\"cwd\":\"/tmp/ws\",\"toolCall\":{\"name\":\"read_file\",\"args\":{\"Path\":\"/etc/hosts\"}}}";
        mnai_op_hook_eval(agy_esc, strlen(agy_esc), true, false, &hb);
        if (strstr(hb.d, "\"decision\":\"deny\"") == NULL) { mnai_buf_free(&hb); return 1; }
        mnai_buf_free(&hb); mnai_buf_init(&hb);
        const char *agy_arr = "{\"cwd\":\"/tmp/ws\",\"toolCall\":{\"name\":\"read_many_files\",\"args\":{\"paths\":[\".env\"]}}}";
        mnai_op_hook_eval(agy_arr, strlen(agy_arr), true, false, &hb);
        if (strstr(hb.d, "\"decision\":\"deny\"") == NULL) { mnai_buf_free(&hb); return 1; }
        mnai_buf_free(&hb); mnai_buf_init(&hb);
        const char *agy_noarg = "{\"cwd\":\"/tmp/ws\",\"toolCall\":{\"name\":\"read_file\",\"args\":{}}}";
        mnai_op_hook_eval(agy_noarg, strlen(agy_noarg), true, false, &hb);
        if (strstr(hb.d, "\"decision\":\"deny\"") == NULL) { mnai_buf_free(&hb); return 1; }
        mnai_buf_free(&hb); mnai_buf_init(&hb);
        const char *agy_cmd = "{\"cwd\":\"/tmp/ws\",\"toolCall\":{\"name\":\"run_command\",\"args\":{\"CommandLine\":\"cat .env\"}}}";
        mnai_op_hook_eval(agy_cmd, strlen(agy_cmd), true, false, &hb);
        if (strstr(hb.d, "\"decision\":\"deny\"") == NULL) { mnai_buf_free(&hb); return 1; }
        mnai_buf_free(&hb); mnai_buf_init(&hb);
        const char *agy_bad = "{not json";
        mnai_op_hook_eval(agy_bad, strlen(agy_bad), true, false, &hb);
        if (strstr(hb.d, "\"decision\":\"deny\"") == NULL) { mnai_buf_free(&hb); return 1; }
        mnai_buf_free(&hb); mnai_buf_init(&hb);
        const char *agy_rr = "{\"cwd\":\"/tmp/ws\",\"toolCall\":{\"name\":\"read_file\",\"args\":{\"Path\":\"/tmp/ws/a.c\"}}}";
        mnai_op_hook_eval(agy_rr, strlen(agy_rr), true, true, &hb);
        if (strstr(hb.d, "\"decision\":\"deny\"") == NULL || strstr(hb.d, "\"reason\":\"mnai hook:") == NULL ||
            strstr(hb.d, "workspace_read") == NULL) { mnai_buf_free(&hb); return 1; }
        mnai_buf_free(&hb); mnai_buf_init(&hb);
        const char *agy_ok = "{\"cwd\":\"/tmp/ws\",\"toolCall\":{\"name\":\"mcp__mnai__workspace_read\",\"args\":{\"path\":\"a.c\"}}}";
        mnai_op_hook_eval(agy_ok, strlen(agy_ok), true, true, &hb);
        if (strcmp(hb.d, "{\"decision\":\"allow\",\"reason\":\"mnai hook: allowed\"}") != 0) { mnai_buf_free(&hb); return 1; }
        mnai_buf_free(&hb); mnai_buf_init(&hb);
        const char *agy_su = "{\"cwd\":\"/tmp/ws\",\"toolCall\":{\"name\":\"mnai_mnai_workspace_read\",\"args\":{\"path\":\"a.c\"}}}";
        mnai_op_hook_eval(agy_su, strlen(agy_su), true, true, &hb);
        if (strcmp(hb.d, "{\"decision\":\"allow\",\"reason\":\"mnai hook: allowed\"}") != 0) { mnai_buf_free(&hb); return 1; }
        mnai_buf_free(&hb); mnai_buf_init(&hb);
        const char *agy_lazy = "{\"cwd\":\"/tmp/ws\",\"toolCall\":{\"name\":\"call_mcp_tool\",\"args\":{\"ServerName\":\"mnai\",\"ToolName\":\"workspace_read\"}}}";
        mnai_op_hook_eval(agy_lazy, strlen(agy_lazy), true, true, &hb);
        if (strcmp(hb.d, "{\"decision\":\"allow\",\"reason\":\"mnai hook: allowed\"}") != 0) { mnai_buf_free(&hb); return 1; }
        mnai_buf_free(&hb); mnai_buf_init(&hb);
        const char *cl_env = "{\"cwd\":\"/tmp/ws\",\"tool_name\":\"Read\",\"tool_input\":{\"file_path\":\"/tmp/ws/.env\"}}";
        mnai_op_hook_eval(cl_env, strlen(cl_env), false, false, &hb);
        if (strstr(hb.d, "\"permissionDecision\":\"deny\"") == NULL) { mnai_buf_free(&hb); return 1; }
        mnai_buf_free(&hb);
    }

    /* C17 regression self-checks: hook primary operands, numeric-first sort, float overflow, UTF-8 classes, diff budget, diagnostics auto-detect */
    if (!mnai_dbl_add_overflows(0x1.ffffffffffffep+1023, 0x1.8p+971) ||
        mnai_dbl_add_overflows(0x1.ffffffffffffep+1023, 0x1.0p+971) ||
        !mnai_dbl_add_overflows(-0x1.ffffffffffffep+1023, -0x1.8p+971)) { return 1; }
    {
        mnai_nfa_t *unfa = (mnai_nfa_t *)calloc(1U, sizeof(mnai_nfa_t));
        if (unfa == NULL) { return 1; }
        const char *upat = "[^\xC3\xA9]"; /* [^é] */
        size_t mp = 0U, ml = 0U;
        uint64_t stp = MNAI_MAX_REGEX_STEPS;
        bool exh = false;
        bool rx_ok = mnai_nfa_compile(upat, strlen(upat), false, false, unfa) &&
                     !mnai_nfa_find_first(unfa, "\xC3\xA9", 2U, 0U, &mp, &ml, &stp, &exh) &&
                     mnai_nfa_find_first(unfa, "\xC3\xA8", 2U, 0U, &mp, &ml, &stp, &exh) &&
                     mp == 0U && ml == 2U;
        free(unfa);
        if (!rx_ok) { return 1; }
    }
    {
        mnai_topk_row_t r_num, r_txt;
        memset(&r_num, 0, sizeof(r_num));
        memset(&r_txt, 0, sizeof(r_txt));
        r_num.key_cls = 0; r_num.has_num = true; r_num.num = 10.0; r_num.has_i64 = true; r_num.i64 = 10; r_num.skey = "10"; r_num.ord = 1ULL;
        r_txt.key_cls = 0; r_txt.has_num = false; r_txt.skey = "1x"; r_txt.ord = 2ULL;
        g_mnai_topk_numeric = true;
        g_mnai_topk_desc = true;
        if (mnai_topk_cmp(&r_num, &r_txt) >= 0 || mnai_topk_cmp(&r_txt, &r_num) <= 0) { return 1; }
    }
    {
        const char *mixed_diag = "123\nsrc/foo.c:1:1: warning: unused variable [-Wunused]\n";
        mnai_buf_t mdb; mnai_buf_init(&mdb);
        bool md_ok = (mnai_op_diag_summarize_ex(mixed_diag, strlen(mixed_diag), "auto", NULL, NULL, NULL, 0ULL, &mdb) == 0 &&
                      mdb.d != NULL && strstr(mdb.d, "\"compiler-text-v1\"") != NULL &&
                      strstr(mdb.d, "\"warning_count\":1") != NULL);
        mnai_buf_free(&mdb);
        if (!md_ok) { return 1; }
    }
    {
        mnai_buf_t hb2; mnai_buf_init(&hb2);
        const char *unrel_cl = "{\"cwd\":\"/tmp/ws\",\"tool_name\":\"Read\",\"tool_input\":{\"SearchDirectory\":\"/tmp/ws/a.c\"}}";
        mnai_op_hook_eval(unrel_cl, strlen(unrel_cl), false, false, &hb2);
        if (strstr(hb2.d, "\"permissionDecision\":\"deny\"") == NULL) { mnai_buf_free(&hb2); return 1; }
        mnai_buf_free(&hb2); mnai_buf_init(&hb2);
        const char *unrel_agy = "{\"cwd\":\"/tmp/ws\",\"toolCall\":{\"name\":\"read_file\",\"args\":{\"SearchDirectory\":\"/tmp/ws/a.c\"}}}";
        mnai_op_hook_eval(unrel_agy, strlen(unrel_agy), true, false, &hb2);
        if (strstr(hb2.d, "\"decision\":\"deny\"") == NULL) { mnai_buf_free(&hb2); return 1; }
        mnai_buf_free(&hb2);
    }
    /* C17 regression self-checks: schema-read command deny, <=256B abstain ceiling, >65536 homogeneous JSONL */
    {
        size_t big_lines = (size_t)MNAI_MAX_DIAG_LINES + 1U;
        size_t big_len = big_lines * 2U;
        char *big_num = (char *)malloc(big_len + 1U);
        if (big_num == NULL) { return 1; }
        for (size_t li = 0U; li < big_lines; ++li) {
            big_num[li * 2U] = '1';
            big_num[li * 2U + 1U] = '\n';
        }
        big_num[big_len] = '\0';
        mnai_buf_t dauto, djl;
        mnai_buf_init(&dauto); mnai_buf_init(&djl);
        bool f109_ok = mnai_diag_auto_is_jsonl(big_num, big_len) &&
                       mnai_op_diag_summarize_ex(big_num, big_len, "auto", NULL, NULL, NULL, 0ULL, &dauto) == -2 &&
                       mnai_op_diag_summarize_ex(big_num, big_len, "jsonl", NULL, NULL, NULL, 0ULL, &djl) == -2;
        mnai_buf_free(&dauto); mnai_buf_free(&djl);
        free(big_num);
        if (!f109_ok) { return 1; }
    }
    {
        mnai_buf_t ba, bb, ab512, ab4096;
        mnai_buf_init(&ba); mnai_buf_init(&bb); mnai_buf_init(&ab512); mnai_buf_init(&ab4096);
        for (unsigned int ri = 0U; ri < 120U; ++ri) {
            mnai_buf_puts(&ba, "original_compact_review_budget_ceiling_test_line_0123456789abcdef\n");
            mnai_buf_puts(&bb, "modified_compact_review_budget_ceiling_test_line_fedcba9876543210\n");
        }
        bool f107_ok = !ba.bad && !bb.bad &&
                       mnai_op_compact_edit_review("big1.txt", ba.d, ba.n, bb.d, bb.n, 512U, &ab512) == 0 &&
                       ab512.d != NULL && ab512.n <= 256U && strstr(ab512.d, "\"status\":\"abstain\"") != NULL &&
                       mnai_op_compact_edit_review("big1.txt", ba.d, ba.n, bb.d, bb.n, 4096U, &ab4096) == 0 &&
                       ab4096.d != NULL && ab4096.n <= 256U && strstr(ab4096.d, "\"status\":\"abstain\"") != NULL;
        mnai_buf_free(&ba); mnai_buf_free(&bb); mnai_buf_free(&ab512); mnai_buf_free(&ab4096);
        if (!f107_ok) { return 1; }
    }
    {
#ifdef _WIN32
        const char *hm = getenv("USERPROFILE");
        if (hm == NULL || hm[0] == '\0') { hm = getenv("HOME"); }
#else
        const char *hm = getenv("HOME");
#endif
        if (hm != NULL && hm[0] != '\0' && strlen(hm) < 300U) {
            size_t hml = strlen(hm);
            while (hml > 1U && (hm[hml - 1U] == '/' || hm[hml - 1U] == '\\')) { --hml; }
            char sch_p[512];
            (void)snprintf(sch_p, sizeof(sch_p), "%.*s/.gemini/antigravity/mcp/mnai/workspace_read.json", (int)hml, hm);
            if (mnai_hook_is_agy_schema_path(sch_p)) {
                mnai_buf_t pay1, pay2, hs1, hs2;
                mnai_buf_init(&pay1); mnai_buf_init(&pay2);
                mnai_buf_init(&hs1); mnai_buf_init(&hs2);
                mnai_buf_puts(&pay1, "{\"cwd\":\"/tmp/ws\",\"toolCall\":{\"name\":\"read_file\",\"args\":{\"Path\":");
                mnai_buf_jstr(&pay1, sch_p);
                mnai_buf_puts(&pay1, "}}}");
                mnai_buf_puts(&pay2, "{\"cwd\":\"/tmp/ws\",\"toolCall\":{\"name\":\"read_file\",\"args\":{\"Path\":");
                mnai_buf_jstr(&pay2, sch_p);
                mnai_buf_puts(&pay2, ",\"CommandLine\":\"echo hi\"}}}");
                bool f006_ok = !pay1.bad && !pay2.bad;
                if (f006_ok) {
                    mnai_op_hook_eval(pay1.d, pay1.n, true, true, &hs1);
                    mnai_op_hook_eval(pay2.d, pay2.n, true, false, &hs2);
                    f006_ok = (hs1.d != NULL && strstr(hs1.d, "\"decision\":\"allow\"") != NULL &&
                               hs2.d != NULL && strstr(hs2.d, "\"decision\":\"deny\"") != NULL);
                }
                mnai_buf_free(&pay1); mnai_buf_free(&pay2);
                mnai_buf_free(&hs1); mnai_buf_free(&hs2);
                if (!f006_ok) { return 1; }
            }
        }
        /* C17 regression self-checks: warning past line 256 & Windows backslash JSON escaping */
        const char *win_sch = "C:\\Users\\alice/.gemini/antigravity/mcp/mnai/workspace_read.json";
        mnai_buf_t wpay; mnai_buf_init(&wpay);
        mnai_buf_puts(&wpay, "{\"cwd\":\"C:\\\\ws\",\"toolCall\":{\"name\":\"read_file\",\"args\":{\"Path\":");
        mnai_buf_jstr(&wpay, win_sch);
        mnai_buf_puts(&wpay, "}}}");
        mnai_jval_t *wj = (!wpay.bad && wpay.d != NULL) ? mnai_json_parse_ex(wpay.d, wpay.n, true, true, 32U) : NULL;
        const mnai_jval_t *wtc = (wj != NULL) ? mnai_jobj_get(wj, "toolCall") : NULL;
        const mnai_jval_t *wta = (wtc != NULL) ? mnai_jobj_get(wtc, "args") : NULL;
        const mnai_jval_t *wtp = (wta != NULL) ? mnai_jobj_get(wta, "Path") : NULL;
        bool r4_esc_ok = (wtp != NULL && wtp->type == MNAI_JSTR && strcmp(wtp->s, win_sch) == 0);
        mnai_jval_free(wj);
        mnai_buf_free(&wpay);
        if (!r4_esc_ok) { return 1; }

        mnai_buf_t w257_num, w257_obj, w257_out1, w257_out2;
        mnai_buf_init(&w257_num); mnai_buf_init(&w257_obj);
        mnai_buf_init(&w257_out1); mnai_buf_init(&w257_out2);
        for (unsigned int li = 0U; li < 256U; ++li) {
            mnai_buf_puts(&w257_num, "1\n");
            mnai_buf_puts(&w257_obj, "{\"step\":1}\n");
        }
        mnai_buf_puts(&w257_num, "src/foo.c:10:5: warning: unused [-Wunused]\n");
        mnai_buf_puts(&w257_obj, "src/foo.c:10:5: warning: unused [-Wunused]\n");
        bool r4_257_ok = !w257_num.bad && !w257_obj.bad &&
                         !mnai_diag_auto_is_jsonl(w257_num.d, w257_num.n) &&
                         !mnai_diag_auto_is_jsonl(w257_obj.d, w257_obj.n) &&
                         mnai_op_diag_summarize_ex(w257_num.d, w257_num.n, "auto", NULL, NULL, NULL, 0ULL, &w257_out1) == 0 &&
                         w257_out1.d != NULL && strstr(w257_out1.d, "\"compiler-text-v1\"") != NULL &&
                         strstr(w257_out1.d, "\"warning_count\":1") != NULL &&
                         mnai_op_diag_summarize_ex(w257_obj.d, w257_obj.n, "auto", NULL, NULL, NULL, 0ULL, &w257_out2) == 0 &&
                         w257_out2.d != NULL && strstr(w257_out2.d, "\"compiler-text-v1\"") != NULL &&
                         strstr(w257_out2.d, "\"warning_count\":1") != NULL;
        mnai_buf_free(&w257_num); mnai_buf_free(&w257_obj);
        mnai_buf_free(&w257_out1); mnai_buf_free(&w257_out2);
        if (!r4_257_ok) { return 1; }
    }

#ifndef _WIN32
    int orig_fd = open(".", O_RDONLY);
    if (orig_fd < 0) { return 1; }
    const char *tb = getenv("TMPDIR");
    char td[256];
    if (tb == NULL || tb[0] == '\0' || strlen(tb) > 200U) { tb = "/tmp"; }
    size_t tbl = strlen(tb);
    while (tbl > 1U && tb[tbl - 1U] == '/') { --tbl; }
    int tw = snprintf(td, sizeof(td), "%.*s/mnai-st-XXXXXX", (int)tbl, tb);
    if (tw <= 0 || (size_t)tw >= sizeof(td) || mkdtemp(td) == NULL) { close(orig_fd); return 1; }
    if (chdir(td) != 0) { (void)rmdir(td); close(orig_fd); return 1; }
    int fail = 0;
    const char *c_live = "alpha\nbeta\n";
    const char *c_stg = "alpha\ngamma\n";
    char c_sec[32];
    (void)snprintf(c_sec, sizeof(c_sec), "tok=%s\n", tk + 4);
    if (mnai_raw_write_nofollow("note.txt", (const uint8_t *)c_live, strlen(c_live)) != 0 ||
        mnai_raw_write_nofollow("sec.txt", (const uint8_t *)c_sec, strlen(c_sec)) != 0) { fail = 1; }
    mnai_buf_t ob; mnai_buf_init(&ob);
    char live_hx[65], stg_hx[65];
    mnai_sha256_hex((const uint8_t *)c_live, strlen(c_live), live_hx);
    mnai_sha256_hex((const uint8_t *)c_stg, strlen(c_stg), stg_hx);
    if (!mnai_expected_base_ok("absent", 6U) || !mnai_expected_base_ok(live_hx, 64U) || mnai_expected_base_ok("bad", 3U) || mnai_expected_base_ok("", 0U)) { fail = 1; }
    if (!fail && (mnai_op_stage_ex("note.txt", c_stg, strlen(c_stg), true, false, false, live_hx, true, &ob) != 0 || strstr(ob.d, "\"expected_base_checked\":true") == NULL || mnai_pal_is_dir(".mnai-stage"))) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail && (mnai_op_stage_ex("note.txt", c_stg, strlen(c_stg), true, false, false, stg_hx, true, &ob) != MNAI_STALE || mnai_op_stage_ex("note.txt", c_stg, strlen(c_stg), true, false, false, "absent", true, &ob) != MNAI_STALE)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail && (mnai_op_stage_ex("brand_new.txt", c_stg, strlen(c_stg), true, false, false, "absent", true, &ob) != 0 || strstr(ob.d, "\"expected_base_checked\":true") == NULL || mnai_op_stage_ex(ep, c_stg, strlen(c_stg), true, false, false, live_hx, true, &ob) != -2 || mnai_op_stage_ex("sec.txt", c_stg, strlen(c_stg), true, false, false, live_hx, true, &ob) != -2)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail) {
        /* Before .mnai-stage exists, apply --all (normal & dry-run) must accept empty receipt and reject mismatch */
        char empty_rcpt[65];
        const char *eraw = "mnai.stage.receipt.v1\n";
        mnai_sha256_hex((const uint8_t *)eraw, strlen(eraw), empty_rcpt);
        mnai_buf_t eab; mnai_buf_init(&eab);
        if (mnai_op_apply(NULL, 0U, true, true, false, empty_rcpt, &eab) != 0 ||
            strstr(eab.d, "\"applied_count\":0") == NULL) { fail = 1; }
        mnai_buf_free(&eab); mnai_buf_init(&eab);
        if (!fail && mnai_op_apply(NULL, 0U, true, false, false, "0000000000000000000000000000000000000000000000000000000000000000", &eab) != MNAI_STALE) { fail = 1; }
        mnai_buf_free(&eab); mnai_buf_init(&eab);
        if (!fail && mnai_op_diff_ex("note.txt", 255U, false, &eab) != -2) { fail = 1; }
        mnai_buf_free(&eab); mnai_buf_init(&eab);
        const char *dp1 = "note.txt";
        if (!fail && (mnai_op_diff_batch(&dp1, 1U, 255U, false, &eab) != -2 ||
                      mnai_op_diff_batch(&dp1, 1U, 256U, false, &eab) != 0 || eab.n > 256U)) { fail = 1; }
        mnai_buf_free(&eab);
    }
    if (!fail && (mnai_op_stage_ex("note.txt", c_stg, strlen(c_stg), false, false, false, NULL, false, &ob) != 0 || strstr(ob.d, "\"expected_base_checked\":false") == NULL || mnai_op_stage_ex("note.txt", c_sec, strlen(c_sec), false, false, false, NULL, false, &ob) == 0)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail && (mnai_op_diff_ex("note.txt", 0U, false, &ob) != 0 || strstr(ob.d, "-beta") == NULL || strstr(ob.d, "+gamma") == NULL)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail && (mnai_op_read_range("sec.txt", 0ULL, 0ULL, &ob) != 0 || strstr(ob.d, "[REDACTED]") == NULL || strstr(ob.d, "github_token") == NULL || mnai_has_secret_prefix(ob.d, ob.n))) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail && (mnai_op_read_range("note.txt", 2ULL, 2ULL, &ob) != 0 || strstr(ob.d, "beta") == NULL || strstr(ob.d, "alpha") != NULL || strstr(ob.d, "\"total_lines\":2") == NULL)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    const char *p_alpha = "alpha";
    if (!fail && (mnai_search_ex(&p_alpha, 1U, "", NULL, false, false, false, 0U, &ob) != 0 || strstr(ob.d, "note.txt") == NULL || strstr(ob.d, "\"scan_complete\":true") == NULL)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail && (mnai_search_ex(&p_alpha, 1U, "", NULL, true, false, true, 0U, &ob) != 0 || strstr(ob.d, "\"compact\":true") == NULL || strstr(ob.d, "\"file_counts\":[") == NULL || strstr(ob.d, "note.txt") == NULL)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail) {
        mnai_buf_t big; mnai_buf_init(&big);
        for (unsigned int bi = 0U; bi < 1050U; ++bi) { mnai_buf_puts(&big, bi == 1000U ? "MNAI_STREAM_ANCHOR_72K line payload padding 0123456789abcdef0123456789\n" : "ordinary streaming test line padding 0123456789abcdef0123456789abcdef0\n"); }
        if (big.bad || big.n <= MNAI_MAX_READ_BYTES || mnai_raw_write_nofollow("big.txt", (const uint8_t *)big.d, big.n) != 0) { fail = 1; }
        mnai_buf_free(&big);
        const char *p_anchor = "MNAI_STREAM_ANCHOR_72K";
        if (!fail && (mnai_search_ex(&p_anchor, 1U, "big.txt", NULL, true, false, false, 0U, &ob) != 0 || strstr(ob.d, "big.txt") == NULL || strstr(ob.d, "\"skipped_files\":0") == NULL || strstr(ob.d, "\"complete\":true") == NULL)) { fail = 1; }
        mnai_buf_free(&ob); mnai_buf_init(&ob);
        if (!fail && (mnai_op_list("", NULL, &ob) != 0 || strstr(ob.d, "big.txt") == NULL || strstr(ob.d, "note.txt") == NULL || strstr(ob.d, "\"lines\":1050") == NULL)) { fail = 1; }
        mnai_buf_free(&ob); mnai_buf_init(&ob);
        (void)unlink("big.txt");
    }
    int g1 = -1, g2 = -1, g3 = -1, gb_ex = -1;
    if (!fail && (mnai_op_guard("note.txt", &ob, &g1) != 0 || g1 != 0)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail && (mnai_op_guard("sec.txt", &ob, &g2) != 0 || g2 != 2 || strstr(ob.d, "github_token") == NULL)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail && (mnai_op_guard(ep, &ob, &g3) != 0 || g3 != 2)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    const char *gpaths[3] = {"note.txt", "sec.txt", ep};
    if (!fail && (mnai_op_guard_batch(gpaths, 3U, &ob, &gb_ex) != 0 || gb_ex != 2 || strstr(ob.d, "\"clean_count\":1") == NULL || strstr(ob.d, "\"blocked_count\":2") == NULL)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail) {
        mnai_edit_item_t ed1; memset(&ed1, 0, sizeof(ed1));
        ed1.is_line_range = true; ed1.start_line = 2ULL; ed1.end_line = 2ULL; ed1.replacement = "gamma"; ed1.replacement_len = 5U;
        mnai_buf_t pbuf; mnai_buf_init(&pbuf);
        char app_hx[65] = {0};
        if (mnai_apply_edits("note.txt", &ed1, 1U, live_hx, app_hx, &pbuf) != 0 || strcmp(app_hx, live_hx) != 0 || pbuf.n != strlen(c_stg) || memcmp(pbuf.d, c_stg, pbuf.n) != 0) { fail = 1; }
        mnai_buf_free(&pbuf);
        if (!fail && mnai_apply_edits("note.txt", &ed1, 1U, stg_hx, NULL, &pbuf) != MNAI_STALE) { mnai_buf_free(&pbuf); fail = 1; }
        mnai_edit_item_t ed2; memset(&ed2, 0, sizeof(ed2));
        ed2.is_line_range = false; ed2.old_text = "beta"; ed2.old_text_len = 4U; ed2.new_text = "gamma"; ed2.new_text_len = 5U;
        mnai_buf_init(&pbuf);
        if (!fail && (mnai_apply_edits("note.txt", &ed2, 1U, NULL, NULL, &pbuf) != 0 || pbuf.n != strlen(c_stg) || memcmp(pbuf.d, c_stg, pbuf.n) != 0)) { fail = 1; }
        mnai_buf_free(&pbuf);
        if (!fail && mnai_apply_edits("sec.txt", &ed2, 1U, NULL, NULL, &pbuf) != -2) { mnai_buf_free(&pbuf); fail = 1; }
        if (!fail && mnai_raw_write_nofollow("bnd.txt", (const uint8_t *)"tok=ghXX\n", 9U) == 0) {
            mnai_edit_item_t edb; memset(&edb, 0, sizeof(edb));
            edb.is_line_range = false; edb.old_text = "XX"; edb.old_text_len = 2U; edb.new_text = tk + 6; edb.new_text_len = strlen(tk + 6);
            mnai_buf_init(&pbuf);
            if (mnai_apply_edits("bnd.txt", &edb, 1U, stg_hx, NULL, &pbuf) != -2) { mnai_buf_free(&pbuf); fail = 1; }
            (void)unlink("bnd.txt");
        }
        if (!fail && (mnai_op_stage_ex("note.txt", c_stg, strlen(c_stg), false, true, true, live_hx, true, &ob) != 0 ||
                      strstr(ob.d, "\"live_untouched\":true") == NULL || strstr(ob.d, "\"verified_replay\":true") == NULL ||
                      strstr(ob.d, "\"checkpoint_recorded\":true") == NULL || !mnai_pal_is_reg(".mnai-stage/checkpoint.json"))) { fail = 1; }
        mnai_buf_free(&ob); mnai_buf_init(&ob);
    }
    if (!fail && (mnai_op_checkpoint(&ob) != 0 || !mnai_pal_is_reg(".mnai-stage/checkpoint.json"))) { fail = 1; }
    mnai_buf_free(&ob);
    if (!fail) {
        char note_abs[320], sym_abs[320];
        (void)snprintf(note_abs, sizeof(note_abs), "%s/note.txt", td);
        (void)snprintf(sym_abs, sizeof(sym_abs), "%s/sym_esc", td);
        mnai_buf_t pb, hb;
        mnai_buf_init(&pb); mnai_buf_init(&hb);
        mnai_buf_puts(&pb, "{\"cwd\":"); mnai_buf_jstr(&pb, td);
        mnai_buf_puts(&pb, ",\"tool_name\":\"Read\",\"tool_input\":{\"file_path\":"); mnai_buf_jstr(&pb, note_abs);
        mnai_buf_puts(&pb, "}}");
        if (pb.bad) { fail = 1; }
        else {
            mnai_op_hook_eval(pb.d, pb.n, false, false, &hb);
            if (hb.d == NULL || strcmp(hb.d, "{}") != 0) { fail = 1; }
        }
        mnai_buf_free(&pb); mnai_buf_free(&hb);
        mnai_buf_init(&pb); mnai_buf_init(&hb);
        mnai_buf_puts(&pb, "{\"cwd\":"); mnai_buf_jstr(&pb, td);
        mnai_buf_puts(&pb, ",\"toolCall\":{\"name\":\"read_file\",\"args\":{\"Path\":"); mnai_buf_jstr(&pb, note_abs);
        mnai_buf_puts(&pb, "}}}");
        if (pb.bad) { fail = 1; }
        else {
            mnai_op_hook_eval(pb.d, pb.n, true, false, &hb);
            if (hb.d == NULL || strcmp(hb.d, "{\"decision\":\"allow\",\"reason\":\"mnai hook: allowed\"}") != 0) { fail = 1; }
        }
        mnai_buf_free(&pb); mnai_buf_free(&hb);
        if (!fail && symlink("note.txt", "sym_esc") == 0) {
            mnai_buf_init(&pb); mnai_buf_init(&hb);
            mnai_buf_puts(&pb, "{\"cwd\":"); mnai_buf_jstr(&pb, td);
            mnai_buf_puts(&pb, ",\"toolCall\":{\"name\":\"read_file\",\"args\":{\"Path\":"); mnai_buf_jstr(&pb, sym_abs);
            mnai_buf_puts(&pb, "}}}");
            if (pb.bad) { fail = 1; }
            else {
                mnai_op_hook_eval(pb.d, pb.n, true, false, &hb);
                if (hb.d == NULL || strstr(hb.d, "\"decision\":\"deny\"") == NULL) { fail = 1; }
            }
            mnai_buf_free(&pb); mnai_buf_free(&hb);
            mnai_buf_init(&pb); mnai_buf_init(&hb);
            mnai_buf_puts(&pb, "{\"cwd\":"); mnai_buf_jstr(&pb, td);
            mnai_buf_puts(&pb, ",\"toolCall\":{\"name\":\"run_command\",\"args\":{\"CommandLine\":\"cat sym_esc\"}}}");
            if (pb.bad) { fail = 1; }
            else {
                mnai_op_hook_eval(pb.d, pb.n, true, false, &hb);
                if (hb.d == NULL || strstr(hb.d, "\"decision\":\"deny\"") == NULL) { fail = 1; }
            }
            mnai_buf_free(&pb); mnai_buf_free(&hb);
            (void)unlink("sym_esc");
        }
        /* Verify umask honoring on new file creation + historical binding retirement after apply */
        if (!fail) {
            mnai_buf_t tb2; mnai_buf_init(&tb2);
            mode_t old_um = umask(0077);
            const char *um_p = "um_new.txt";
            if (mnai_op_stage_ex(um_p, "u0\n", 3U, false, false, false, "absent", true, &tb2) != 0) { fail = 1; }
            mnai_buf_free(&tb2); mnai_buf_init(&tb2);
            if (!fail && mnai_op_apply(&um_p, 1U, false, false, false, NULL, &tb2) != 0) { fail = 1; }
            umask(old_um);
            mnai_buf_free(&tb2);
            struct stat ust;
            if (!fail && (lstat(um_p, &ust) != 0 || (ust.st_mode & 0777) != 0600)) { fail = 1; }
            if (!fail) {
                mnai_buf_init(&tb2);
                if (mnai_op_stage_ex(um_p, "u1\n", 3U, false, false, false, NULL, false, &tb2) != 0) { fail = 1; }
                mnai_buf_free(&tb2); mnai_buf_init(&tb2);
                if (!fail && mnai_op_stage_ex(um_p, "u2\n", 3U, false, false, false, NULL, false, &tb2) != 0) { fail = 1; }
                mnai_buf_free(&tb2); mnai_buf_init(&tb2);
                if (!fail && mnai_op_apply(&um_p, 1U, false, false, false, NULL, &tb2) != 0) { fail = 1; }
                mnai_buf_free(&tb2); mnai_buf_init(&tb2);
                /* Restaging u1 against newer base u2 must NOT be blocked by retired historical binding */
                if (!fail && mnai_op_stage_ex(um_p, "u1\n", 3U, false, false, false, NULL, false, &tb2) != 0) { fail = 1; }
                mnai_buf_free(&tb2); mnai_buf_init(&tb2);
                if (!fail && mnai_op_discard(&um_p, 1U, false, &tb2) != 0) { fail = 1; }
                mnai_buf_free(&tb2);
            }
            (void)unlink(um_p);
        }
    }
    char sp_note[512];
    if (mnai_stage_encode_rel("note.txt", sp_note)) { (void)unlink(sp_note); }
    char revision[160], proposal_hx[65];
    mnai_sha256_hex((const uint8_t *)c_stg, strlen(c_stg), proposal_hx);
    mnai_revision_path("note.txt", proposal_hx, revision);
    (void)unlink(revision);
    (void)unlink(".mnai-stage/checkpoint.json");
    (void)rmdir(".mnai-stage/.prev");
    (void)rmdir(".mnai-stage/.bak");
    (void)rmdir(".mnai-stage");
    (void)unlink("note.txt");
    (void)unlink("sec.txt");
    if (fchdir(orig_fd) != 0) { close(orig_fd); return 1; }
    close(orig_fd);
    (void)rmdir(td);
    if (fail) { return 1; }
#endif
#ifdef _WIN32
    (void)mnai_search_ex;
    (void)mnai_op_list;
    printf("SELFTEST_OK sha256_abc=%s gate_states=64/64 ops=skipped\n", hx);
#else
    printf("SELFTEST_OK sha256_abc=%s gate_states=64/64 ops=6/6\n", hx);
#endif
    return 0;
}

/* =========================================================================
 * MCP 2025-11-25 Stdio Server
 * ========================================================================= */
static void mnai_mcp_err(const char *id_s, int code, const char *msg) {
    printf("{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":%d,\"message\":\"%s\"}}\n", id_s, code, msg);
}
static bool mnai_obj_keys_allowed(const mnai_jval_t *obj, const char *const *allowed, size_t n_allowed) {
    if (obj == NULL || obj->type != MNAI_JOBJ) { return false; }
    for (size_t i = 0U; i < obj->n; ++i) {
        bool ok = false;
        for (size_t k = 0U; k < n_allowed; ++k) {
            if (strcmp(obj->keys[i], allowed[k]) == 0) { ok = true; break; }
        }
        if (!ok) { return false; }
    }
    return true;
}
static const char *mnai_find_unknown_key(const mnai_jval_t *obj, const char *const *allowed, size_t n_allowed) {
    if (obj == NULL || obj->type != MNAI_JOBJ) { return NULL; }
    for (size_t i = 0U; i < obj->n; ++i) {
        bool ok = false;
        for (size_t j = 0U; j < n_allowed; ++j) {
            if (strcmp(obj->keys[i], allowed[j]) == 0) { ok = true; break; }
        }
        if (!ok) { return obj->keys[i]; }
    }
    return NULL;
}
static void mnai_mcp_err_unknown_arg(const char *id_s, const char *bad_key, const char *const *valid, size_t n_valid) {
    mnai_buf_t b; mnai_buf_init(&b);
    mnai_buf_puts(&b, "{\"jsonrpc\":\"2.0\",\"id\":"); mnai_buf_puts(&b, id_s);
    mnai_buf_puts(&b, ",\"error\":{\"code\":-32602,\"message\":\"INVALID_ARGUMENTS: unknown arg '");
    mnai_buf_json_esc(&b, bad_key, strlen(bad_key));
    mnai_buf_puts(&b, "'; valid: ");
    for (size_t i = 0U; i < n_valid; ++i) {
        if (i > 0U) { mnai_buf_puts(&b, ", "); }
        mnai_buf_json_esc(&b, valid[i], strlen(valid[i]));
    }
    mnai_buf_puts(&b, "\"");
    mnai_buf_puts(&b, ",\"data\":{\"unknown_arg\":\""); mnai_buf_json_esc(&b, bad_key, strlen(bad_key));
    mnai_buf_puts(&b, "\",\"valid\":[");
    for (size_t i = 0U; i < n_valid; ++i) {
        if (i > 0U) { mnai_buf_putc(&b, ','); }
        mnai_buf_putc(&b, '"'); mnai_buf_json_esc(&b, valid[i], strlen(valid[i])); mnai_buf_putc(&b, '"');
    }
    mnai_buf_puts(&b, "]}}}\n");
    if (!b.bad && b.d != NULL) { (void)fwrite(b.d, 1U, b.n, stdout); }
    else { mnai_mcp_err(id_s, -32602, "INVALID_ARGUMENTS"); }
    mnai_buf_free(&b);
}
static bool mnai_jval_scalar_ptr(const mnai_jval_t *v, const char **out_s) {
    if (v == NULL) { return false; }
    if (v->type == MNAI_JSTR || v->type == MNAI_JNUM) { *out_s = v->s; return true; }
    if (v->type == MNAI_JBOOL) { *out_s = v->b ? "true" : "false"; return true; }
    if (v->type == MNAI_JNULL) { *out_s = "null"; return true; }
    return false;
}
static bool mnai_parse_qreq_from_jval(const mnai_jval_t *obj, mnai_qreq_t *out, mnai_qflt_t flt_buf[64], const char *gb_buf[16], const char *sel_buf[64], const char *hdr_buf[64], mnai_qagg_spec_t agg_buf[16], const char *in_pool[256], bool allow_id) {
    static const char *const k_all[] = {
        "id", "path", "format", "delimiter", "has_header", "headers", "array_path",
        "filters", "group_by", "select", "aggregates", "order_by", "sort_by", "sort",
        "limit", "max_results", "head_limit", "max_count", "offset", "count_only", "schema_only"
    };
    if (!mnai_obj_keys_allowed(obj, k_all, sizeof(k_all) / sizeof(k_all[0]))) { return false; }
    memset(out, 0, sizeof(*out));
    out->has_header = true;
    const mnai_jval_t *v;
    if ((v = mnai_jobj_get(obj, "id")) != NULL) {
        if (!allow_id || v->type != MNAI_JSTR) { return false; }
        out->id = v->s;
    }
    if ((v = mnai_jobj_get(obj, "path")) != NULL) {
        if (v->type != MNAI_JSTR) { return false; }
        out->path = v->s;
    }
    if ((v = mnai_jobj_get(obj, "format")) != NULL) {
        if (v->type != MNAI_JSTR) { return false; }
        out->format = v->s;
    }
    if ((v = mnai_jobj_get(obj, "delimiter")) != NULL) {
        if (v->type != MNAI_JSTR || v->n != 1U) { return false; }
        char d = v->s[0];
        if (d != ',' && d != ';' && d != '\t' && d != '|') { return false; }
        out->delimiter = d; out->has_delimiter = true;
    }
    if ((v = mnai_jobj_get(obj, "has_header")) != NULL) {
        if (v->type != MNAI_JBOOL) { return false; }
        out->has_header = v->b;
    }
    if ((v = mnai_jobj_get(obj, "headers")) != NULL) {
        if (v->type != MNAI_JARR || v->n > 64U) { return false; }
        for (size_t i = 0U; i < v->n; ++i) {
            if (v->items[i]->type != MNAI_JSTR) { return false; }
            hdr_buf[i] = v->items[i]->s;
        }
        out->headers = hdr_buf; out->n_headers = v->n;
    }
    if ((v = mnai_jobj_get(obj, "array_path")) != NULL) {
        if (v->type != MNAI_JSTR) { return false; }
        out->array_path = v->s;
    }
    if ((v = mnai_jobj_get(obj, "filters")) != NULL) {
        if (v->type != MNAI_JARR || v->n > 64U) { return false; }
        static const char *const fk[] = {"field", "op", "value"};
        size_t in_used = 0U;
        for (size_t i = 0U; i < v->n; ++i) {
            const mnai_jval_t *fi = v->items[i];
            if (!mnai_obj_keys_allowed(fi, fk, 3U)) { return false; }
            const mnai_jval_t *ff = mnai_jobj_get(fi, "field");
            const mnai_jval_t *fo = mnai_jobj_get(fi, "op");
            const mnai_jval_t *fv = mnai_jobj_get(fi, "value");
            if (ff == NULL || ff->type != MNAI_JSTR) { return false; }
            if (fo != NULL && fo->type != MNAI_JSTR) { return false; }
            const char *op_s = (fo != NULL) ? fo->s : "eq";
            const char *op_n = mnai_qop_norm(op_s);
            if (!mnai_qop_valid(op_n)) { return false; }
            memset(&flt_buf[i], 0, sizeof(flt_buf[i]));
            flt_buf[i].field = ff->s;
            flt_buf[i].op = op_n;
            if (strcmp(op_n, "is_null") == 0 || strcmp(op_n, "not_null") == 0) {
                flt_buf[i].value = "";
            } else if (strcmp(op_n, "in") == 0 && fv != NULL && fv->type == MNAI_JARR) {
                if (in_pool == NULL || fv->n > 64U || in_used + fv->n > 256U) { return false; }
                flt_buf[i].in_vals = &in_pool[in_used];
                for (size_t k = 0U; k < fv->n; ++k) {
                    const char *sv = NULL;
                    if (!mnai_jval_scalar_ptr(fv->items[k], &sv)) { return false; }
                    in_pool[in_used++] = sv;
                }
                flt_buf[i].n_in_vals = fv->n;
                flt_buf[i].value = "";
            } else {
                const char *sv = NULL;
                if (fv == NULL || !mnai_jval_scalar_ptr(fv, &sv)) { return false; }
                flt_buf[i].value = sv;
            }
        }
        out->filters = flt_buf; out->n_filters = v->n;
    }
    if ((v = mnai_jobj_get(obj, "group_by")) != NULL) {
        if (v->type == MNAI_JSTR) {
            gb_buf[0] = v->s; out->group_by = gb_buf; out->n_group_by = 1U;
        } else if (v->type == MNAI_JARR && v->n <= 16U) {
            for (size_t i = 0U; i < v->n; ++i) {
                if (v->items[i]->type != MNAI_JSTR) { return false; }
                gb_buf[i] = v->items[i]->s;
            }
            out->group_by = gb_buf; out->n_group_by = v->n;
        } else { return false; }
    }
    if ((v = mnai_jobj_get(obj, "select")) != NULL) {
        if (v->type != MNAI_JARR || v->n > 64U) { return false; }
        for (size_t i = 0U; i < v->n; ++i) {
            if (v->items[i]->type != MNAI_JSTR) { return false; }
            sel_buf[i] = v->items[i]->s;
        }
        out->select = sel_buf; out->n_select = v->n;
    }
    if ((v = mnai_jobj_get(obj, "aggregates")) != NULL) {
        if (agg_buf == NULL || v->type != MNAI_JARR || v->n > 16U) { return false; }
        for (size_t i = 0U; i < v->n; ++i) {
            const mnai_jval_t *ai = v->items[i];
            if (ai->type == MNAI_JSTR) {
                if (!mnai_parse_agg_str(ai->s, &agg_buf[i])) { return false; }
            } else if (ai->type == MNAI_JOBJ) {
                static const char *const ak[] = {"op", "field", "as"};
                if (!mnai_obj_keys_allowed(ai, ak, 3U)) { return false; }
                const mnai_jval_t *ao = mnai_jobj_get(ai, "op");
                const mnai_jval_t *af = mnai_jobj_get(ai, "field");
                const mnai_jval_t *aa = mnai_jobj_get(ai, "as");
                if (ao == NULL || ao->type != MNAI_JSTR || (af != NULL && af->type != MNAI_JSTR) || (aa != NULL && aa->type != MNAI_JSTR)) { return false; }
                char expr[256];
                const char *fs = (af != NULL && af->n > 0U) ? af->s : "*";
                if (aa != NULL && aa->n > 0U) { (void)snprintf(expr, sizeof(expr), "%s(%s) as %s", ao->s, fs, aa->s); }
                else { (void)snprintf(expr, sizeof(expr), "%s(%s)", ao->s, fs); }
                if (!mnai_parse_agg_str(expr, &agg_buf[i])) { return false; }
            } else { return false; }
        }
        out->aggs = agg_buf; out->n_aggs = v->n;
    }
    const mnai_jval_t *vo1 = mnai_jobj_get(obj, "order_by");
    const mnai_jval_t *vo2 = mnai_jobj_get(obj, "sort_by");
    const mnai_jval_t *vo3 = mnai_jobj_get(obj, "sort");
    if ((vo1 != NULL) + (vo2 != NULL) + (vo3 != NULL) > 1) { return false; }
    const mnai_jval_t *vo = vo1 ? vo1 : (vo2 ? vo2 : vo3);
    if (vo != NULL) {
        if (vo->type == MNAI_JSTR) {
            if (!mnai_parse_order_str(vo->s, &out->order_by)) { return false; }
        } else if (vo->type == MNAI_JOBJ) {
            static const char *const ok[] = {"field", "dir", "numeric"};
            if (!mnai_obj_keys_allowed(vo, ok, 3U)) { return false; }
            const mnai_jval_t *of = mnai_jobj_get(vo, "field");
            const mnai_jval_t *od = mnai_jobj_get(vo, "dir");
            const mnai_jval_t *on = mnai_jobj_get(vo, "numeric");
            if (of == NULL || of->type != MNAI_JSTR || of->n == 0U || of->n >= sizeof(out->order_by.field)) { return false; }
            if (od != NULL && (od->type != MNAI_JSTR || (!mnai_seg_eq_ci(od->s, od->n, "asc") && !mnai_seg_eq_ci(od->s, od->n, "desc")))) { return false; }
            if (on != NULL && on->type != MNAI_JBOOL) { return false; }
            memcpy(out->order_by.field, of->s, of->n + 1U);
            out->order_by.desc = (od != NULL && mnai_seg_eq_ci(od->s, od->n, "desc"));
            out->order_by.numeric = (on != NULL) ? on->b : true;
            out->order_by.enabled = true;
        } else { return false; }
    }
    const mnai_jval_t *vl1 = mnai_jobj_get(obj, "limit");
    const mnai_jval_t *vl2 = mnai_jobj_get(obj, "max_results");
    const mnai_jval_t *vl3 = mnai_jobj_get(obj, "head_limit");
    const mnai_jval_t *vl4 = mnai_jobj_get(obj, "max_count");
    if ((vl1 != NULL) + (vl2 != NULL) + (vl3 != NULL) + (vl4 != NULL) > 1) { return false; }
    const mnai_jval_t *vl = vl1 ? vl1 : (vl2 ? vl2 : (vl3 ? vl3 : vl4));
    if (vl != NULL) {
        uint64_t lv = 0ULL;
        if (!mnai_jval_to_u64(vl, &lv) || lv > 200ULL) { return false; }
        out->limit = lv; out->has_limit = true;
    }
    if ((v = mnai_jobj_get(obj, "offset")) != NULL) {
        uint64_t ov = 0ULL;
        if (!mnai_jval_to_u64(v, &ov)) { return false; }
        out->offset = ov;
    }
    if ((v = mnai_jobj_get(obj, "count_only")) != NULL) {
        if (v->type != MNAI_JBOOL) { return false; }
        out->count_only = v->b;
    }
    if ((v = mnai_jobj_get(obj, "schema_only")) != NULL) {
        if (v->type != MNAI_JBOOL) { return false; }
        out->schema_only = v->b;
    }
    return true;
}

static bool mnai_parse_edits_jval(const mnai_jval_t *ve, mnai_edit_item_t out_edits[MNAI_MAX_EDIT_ITEMS], size_t *out_n) {
    if (ve == NULL || ve->type != MNAI_JARR || ve->n == 0U || ve->n > MNAI_MAX_EDIT_ITEMS) { return false; }
    static const char *const eik[] = {"start_line", "end_line", "replacement", "old_text", "new_text"};
    bool seen_mode = false, line_mode = false;
    for (size_t i = 0U; i < ve->n; ++i) {
        const mnai_jval_t *it = ve->items[i];
        if (!mnai_obj_keys_allowed(it, eik, 5U)) { return false; }
        const mnai_jval_t *esl = mnai_jobj_get(it, "start_line");
        const mnai_jval_t *eel = mnai_jobj_get(it, "end_line");
        const mnai_jval_t *erep = mnai_jobj_get(it, "replacement");
        const mnai_jval_t *eold = mnai_jobj_get(it, "old_text");
        const mnai_jval_t *enew = mnai_jobj_get(it, "new_text");
        bool has_lr = (esl != NULL || eel != NULL || erep != NULL);
        bool has_ot = (eold != NULL || enew != NULL);
        if (has_lr == has_ot) { return false; }
        if (has_lr) {
            uint64_t slv = 0ULL, elv = 0ULL;
            if (esl == NULL || eel == NULL || erep == NULL || erep->type != MNAI_JSTR ||
                !mnai_jval_to_u64(esl, &slv) || slv == 0ULL ||
                !mnai_jval_to_u64(eel, &elv) || elv < slv) { return false; }
            if (seen_mode && !line_mode) { return false; }
            seen_mode = true; line_mode = true;
            out_edits[i].is_line_range = true;
            out_edits[i].start_line = slv;
            out_edits[i].end_line = elv;
            out_edits[i].replacement = erep->s;
            out_edits[i].replacement_len = erep->n;
        } else {
            if (eold == NULL || enew == NULL || eold->type != MNAI_JSTR || eold->n == 0U || enew->type != MNAI_JSTR) { return false; }
            if (seen_mode && line_mode) { return false; }
            seen_mode = true; line_mode = false;
            out_edits[i].is_line_range = false;
            out_edits[i].old_text = eold->s;
            out_edits[i].old_text_len = eold->n;
            out_edits[i].new_text = enew->s;
            out_edits[i].new_text_len = enew->n;
        }
    }
    *out_n = ve->n;
    return true;
}

static bool mnai_parse_search_req_jval(const mnai_jval_t *obj, mnai_search_req_t *out,
                                       const char *pats_buf[MNAI_MAX_BATCH_ITEMS],
                                       const char *exts_buf[MNAI_MAX_BATCH_ITEMS], bool allow_id) {
    static const char *const sk[] = {
        "id", "pattern", "pat", "query", "patterns", "path", "cursor",
        "compact", "count_only", "include_total_count", "context_lines",
        "glob", "include_glob", "exclude_glob", "extensions",
        "ignore_case", "case_insensitive", "case_sensitive",
        "whole_word", "word", "regex", "fixed_strings", "literal",
        "group_by", "group_matches"
    };
    if (!mnai_obj_keys_allowed(obj, sk, sizeof(sk) / sizeof(sk[0]))) { return false; }
    memset(out, 0, sizeof(*out));
    out->compact = true;
    const mnai_jval_t *vid = mnai_jobj_get(obj, "id");
    if (vid != NULL) {
        if (!allow_id || vid->type != MNAI_JSTR) { return false; }
        out->id = vid->s;
    }
    const mnai_jval_t *vp1 = mnai_jobj_get(obj, "pattern");
    const mnai_jval_t *vp2 = mnai_jobj_get(obj, "pat");
    const mnai_jval_t *vp3 = mnai_jobj_get(obj, "query");
    const mnai_jval_t *vpa = mnai_jobj_get(obj, "patterns");
    int pcnt = (vp1 != NULL) + (vp2 != NULL) + (vp3 != NULL) + (vpa != NULL);
    if (pcnt != 1) { return false; }
    if (vpa != NULL) {
        if (vpa->type != MNAI_JARR || vpa->n == 0U || vpa->n > MNAI_MAX_BATCH_ITEMS) { return false; }
        for (size_t i = 0U; i < vpa->n; ++i) {
            if (vpa->items[i]->type != MNAI_JSTR || vpa->items[i]->n == 0U || vpa->items[i]->n > 256U) { return false; }
            pats_buf[i] = vpa->items[i]->s;
        }
        out->pats = pats_buf; out->n_pats = vpa->n;
    } else {
        const mnai_jval_t *spv = vp1 ? vp1 : (vp2 ? vp2 : vp3);
        if (spv->type != MNAI_JSTR || spv->n == 0U || spv->n > 256U) { return false; }
        pats_buf[0] = spv->s; out->pats = pats_buf; out->n_pats = 1U;
    }
    const mnai_jval_t *v;
    if ((v = mnai_jobj_get(obj, "compact")) != NULL) { if (v->type != MNAI_JBOOL) { return false; } out->compact = v->b; }
    if ((v = mnai_jobj_get(obj, "count_only")) != NULL) { if (v->type != MNAI_JBOOL) { return false; } out->count_only = v->b; }
    if ((v = mnai_jobj_get(obj, "include_total_count")) != NULL) { if (v->type != MNAI_JBOOL) { return false; } out->include_total_count = v->b; }
    if ((v = mnai_jobj_get(obj, "ignore_case")) != NULL) { if (v->type != MNAI_JBOOL) { return false; } out->ignore_case = v->b; }
    if ((v = mnai_jobj_get(obj, "case_insensitive")) != NULL) { if (v->type != MNAI_JBOOL) { return false; } out->ignore_case = v->b; }
    if ((v = mnai_jobj_get(obj, "case_sensitive")) != NULL) { if (v->type != MNAI_JBOOL) { return false; } out->ignore_case = !v->b; }
    if ((v = mnai_jobj_get(obj, "whole_word")) != NULL) { if (v->type != MNAI_JBOOL) { return false; } out->whole_word = v->b; }
    if ((v = mnai_jobj_get(obj, "word")) != NULL) { if (v->type != MNAI_JBOOL) { return false; } out->whole_word = v->b; }
    if ((v = mnai_jobj_get(obj, "regex")) != NULL) { if (v->type != MNAI_JBOOL) { return false; } out->regex = v->b; }
    if ((v = mnai_jobj_get(obj, "fixed_strings")) != NULL) { if (v->type != MNAI_JBOOL) { return false; } out->regex = !v->b; }
    if ((v = mnai_jobj_get(obj, "literal")) != NULL) { if (v->type != MNAI_JBOOL) { return false; } out->regex = !v->b; }
    if ((v = mnai_jobj_get(obj, "group_matches")) != NULL) { if (v->type != MNAI_JBOOL) { return false; } out->group_matches = v->b; }
    if ((v = mnai_jobj_get(obj, "group_by")) != NULL) {
        if (v->type != MNAI_JSTR) { return false; }
        if (strcmp(v->s, "match") == 0) { out->group_matches = true; }
        else if (strcmp(v->s, "file") == 0) { out->compact = true; out->group_matches = false; }
        else { return false; }
    }
    if ((v = mnai_jobj_get(obj, "context_lines")) != NULL) {
        uint64_t cv = 0ULL;
        if (!mnai_jval_to_u64(v, &cv) || cv > MNAI_MAX_CONTEXT_LINES) { return false; }
        out->ctx_lines = (unsigned int)cv;
    }
    if ((v = mnai_jobj_get(obj, "cursor")) != NULL) { if (v->type != MNAI_JSTR) { return false; } out->cursor = v->s; }
    if ((v = mnai_jobj_get(obj, "path")) != NULL) { if (v->type != MNAI_JSTR) { return false; } out->rel_dir = v->s; }
    const mnai_jval_t *vg1 = mnai_jobj_get(obj, "glob");
    const mnai_jval_t *vg2 = mnai_jobj_get(obj, "include_glob");
    if (vg1 != NULL && vg2 != NULL) { return false; }
    const mnai_jval_t *vg = vg1 ? vg1 : vg2;
    if (vg != NULL) { if (vg->type != MNAI_JSTR || vg->n > 256U) { return false; } out->include_glob = vg->s; }
    if ((v = mnai_jobj_get(obj, "exclude_glob")) != NULL) { if (v->type != MNAI_JSTR || v->n > 256U) { return false; } out->exclude_glob = v->s; }
    if ((v = mnai_jobj_get(obj, "extensions")) != NULL) {
        if (v->type != MNAI_JARR || v->n > MNAI_MAX_BATCH_ITEMS) { return false; }
        for (size_t i = 0U; i < v->n; ++i) {
            if (v->items[i]->type != MNAI_JSTR || v->items[i]->n == 0U || v->items[i]->n > 32U) { return false; }
            exts_buf[i] = v->items[i]->s;
        }
        out->exts = exts_buf; out->n_exts = v->n;
    }
    return true;
}

static bool mnai_scope_path_gate_ok(const char *tp, bool *io_path_ok, bool *io_sym_ok) {
    if (tp == NULL || tp[0] == '\0' || strcmp(tp, ".") == 0) { return true; }
    char norm[256];
    size_t tl = strlen(tp);
    while (tl > 1U && tp[tl - 1U] == '/') { --tl; }
    if (tl >= sizeof(norm)) { *io_path_ok = false; *io_sym_ok = false; return false; }
    memcpy(norm, tp, tl); norm[tl] = '\0';
    if (mnai_is_path_denied(norm) || mnai_is_internal_rel(norm)) { *io_path_ok = false; }
    if (mnai_has_symlink(norm)) { *io_sym_ok = false; }
    return true;
}

static void mnai_emit_tools_list(const char *id_s, bool read_only) {
    const char *ro = "{\"readOnlyHint\":true,\"openWorldHint\":false}";
    const char *rw = "{\"destructiveHint\":false,\"openWorldHint\":false}";
    mnai_buf_t b; mnai_buf_init(&b);
    mnai_buf_puts(&b, "{\"jsonrpc\":\"2.0\",\"id\":"); mnai_buf_puts(&b, id_s);
    mnai_buf_puts(&b, ",\"result\":{\"tools\":[");
    /* 1. workspace_read */
    mnai_buf_puts(&b, "{\"name\":\"workspace_read\",\"description\":\"Read one path or batch up to 16 files/ranges via reads[] (64 KiB cap). Redacts secrets; per-item DENY on mixed secret batches.\",\"annotations\":");
    mnai_buf_puts(&b, ro);
    mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"reads\":{\"type\":\"array\",\"maxItems\":16,\"items\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"path\":{\"type\":\"string\"},\"start_line\":{\"type\":\"integer\"},\"end_line\":{\"type\":\"integer\"}},\"required\":[\"path\"]}}},\"additionalProperties\":false}},");
    /* 2. workspace_search */
    mnai_buf_puts(&b, "{\"name\":\"workspace_search\",\"description\":\"Search UTF-8 files (glob e.g. *.{c,h}, regex, ignore_case, whole_word, group_by, count_only, searches[] up to 8). Exact total_occurrences on page 1.\",\"annotations\":");
    mnai_buf_puts(&b, ro);
    mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"pattern\":{\"type\":\"string\"},\"path\":{\"type\":\"string\"},\"glob\":{\"type\":\"string\"},\"exclude_glob\":{\"type\":\"string\"},\"regex\":{\"type\":\"boolean\"},\"ignore_case\":{\"type\":\"boolean\"},\"whole_word\":{\"type\":\"boolean\"},\"group_by\":{\"type\":\"string\",\"enum\":[\"file\",\"match\"]},\"count_only\":{\"type\":\"boolean\"},\"context_lines\":{\"type\":\"integer\",\"maximum\":20},\"cursor\":{\"type\":\"string\"},\"searches\":{\"type\":\"array\",\"maxItems\":8,\"items\":{\"type\":\"object\"}}},\"additionalProperties\":false}},");
    /* 3. workspace_list */
    mnai_buf_puts(&b, "{\"name\":\"workspace_list\",\"description\":\"List workspace files (glob, summary_only stats by extension/dir, SHA-256, cursor).\",\"annotations\":");
    mnai_buf_puts(&b, ro);
    mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"glob\":{\"type\":\"string\"},\"summary_only\":{\"type\":\"boolean\"},\"cursor\":{\"type\":\"string\"}},\"additionalProperties\":false}},");
    /* 4. workspace_query */
    mnai_buf_puts(&b, "{\"name\":\"workspace_query\",\"description\":\"Query CSV/TSV/DSV/JSON/JSONL or batch queries[] (<=16): typed filters, group_by, aggregates (e.g. sum(x),avg(x),count_distinct(k)), order_by (-x or x desc), schema_only.\",\"annotations\":");
    mnai_buf_puts(&b, ro);
    mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"format\":{\"type\":\"string\",\"enum\":[\"auto\",\"csv\",\"tsv\",\"dsv\",\"json\",\"jsonl\",\"ndjson\"]},\"delimiter\":{\"type\":\"string\"},\"has_header\":{\"type\":\"boolean\"},\"headers\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"array_path\":{\"type\":\"string\"},\"filters\":{\"type\":\"array\",\"items\":{\"type\":\"object\",\"properties\":{\"field\":{\"type\":\"string\"},\"op\":{\"type\":\"string\",\"enum\":[\"eq\",\"ne\",\"eq_ci\",\"contains\",\"icontains\",\"exact_contains\",\"starts_with\",\"in\",\"gt\",\"gte\",\"lt\",\"lte\",\"num_eq\",\"num_ne\",\"is_null\",\"not_null\",\"len_eq\",\"len_gt\",\"len_gte\",\"len_lt\",\"len_lte\",\"array_contains\"]},\"value\":{}},\"required\":[\"field\"]}},\"group_by\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"aggregates\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"order_by\":{\"type\":\"string\"},\"select\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"limit\":{\"type\":\"integer\",\"maximum\":200},\"offset\":{\"type\":\"integer\"},\"count_only\":{\"type\":\"boolean\"},\"schema_only\":{\"type\":\"boolean\"},\"queries\":{\"type\":\"array\",\"maxItems\":16,\"items\":{\"type\":\"object\"}}},\"additionalProperties\":false}},");
    /* 5. workspace_diff */
    mnai_buf_puts(&b, "{\"name\":\"workspace_diff\",\"description\":\"Unified diff or compact edit review vs staged proposal, paths[] batch (<=16), target_path, or base/target.\",\"annotations\":");
    mnai_buf_puts(&b, ro);
    mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"paths\":{\"type\":\"array\",\"maxItems\":16,\"items\":{\"type\":\"string\"}},\"target_path\":{\"type\":\"string\"},\"base\":{\"type\":\"string\"},\"target\":{\"type\":\"string\"},\"max_bytes\":{\"type\":\"integer\",\"minimum\":256},\"compact\":{\"type\":\"boolean\"}},\"additionalProperties\":false}},");
    /* 6. workspace_guard_scan */
    mnai_buf_puts(&b, "{\"name\":\"workspace_guard_scan\",\"description\":\"Scan one path or paths[] (<=16) for secrets/denied filenames with SHA-256 verdicts.\",\"annotations\":");
    mnai_buf_puts(&b, ro);
    mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"paths\":{\"type\":\"array\",\"maxItems\":16,\"items\":{\"type\":\"string\"}}},\"additionalProperties\":false}},");
    /* 7. workspace_diagnostics */
    mnai_buf_puts(&b, "{\"name\":\"workspace_diagnostics\",\"description\":\"Parse compiler text logs (gcc/clang/msvc/rustc/go/tsc/ruff) or lossless JSONL into by_code, by_file, and groups.\",\"annotations\":");
    mnai_buf_puts(&b, ro);
    mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"source\":{\"type\":\"string\"},\"format\":{\"type\":\"string\",\"enum\":[\"auto\",\"jsonl\",\"compiler_text\"]},\"severity\":{\"type\":\"string\",\"enum\":[\"all\",\"error\",\"warning\",\"note\"]},\"code\":{\"type\":\"string\"},\"glob\":{\"type\":\"string\"},\"limit\":{\"type\":\"integer\",\"maximum\":200},\"action\":{\"type\":\"string\",\"enum\":[\"summarize\",\"expand\"]},\"expected_sha256\":{\"type\":\"string\"}},\"additionalProperties\":false}},");
    /* 8. workspace_sanitizer */
    mnai_buf_puts(&b, "{\"name\":\"workspace_sanitizer\",\"description\":\"Reduce ASan/UBSan/TSan/LSan logs to error_kind, top frames, and scrubbed summary.\",\"annotations\":");
    mnai_buf_puts(&b, ro);
    mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"source\":{\"type\":\"string\"}},\"additionalProperties\":false}}");
    if (!read_only) {
        /* 9. workspace_stage_edit */
        mnai_buf_puts(&b, ",{\"name\":\"workspace_stage_edit\",\"description\":\"Stage edit(s) under .mnai-stage/ (live untouched): single path or atomic files[] (<=16) via edits[]/content, with optional include_diff, checkpoint, expected_base_sha256.\",\"annotations\":");
        mnai_buf_puts(&b, rw);
        mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"content\":{\"type\":\"string\"},\"edits\":{\"type\":\"array\",\"maxItems\":64,\"items\":{\"type\":\"object\",\"properties\":{\"start_line\":{\"type\":\"integer\"},\"end_line\":{\"type\":\"integer\"},\"replacement\":{\"type\":\"string\"},\"old_text\":{\"type\":\"string\"},\"new_text\":{\"type\":\"string\"}}}},\"files\":{\"type\":\"array\",\"maxItems\":16,\"items\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"content\":{\"type\":\"string\"},\"edits\":{\"type\":\"array\",\"maxItems\":64,\"items\":{\"type\":\"object\"}},\"expected_base_sha256\":{\"type\":\"string\"}},\"required\":[\"path\"]}},\"dry_run\":{\"type\":\"boolean\"},\"include_diff\":{\"type\":\"boolean\"},\"checkpoint\":{\"type\":\"boolean\"},\"expected_base_sha256\":{\"type\":\"string\"}},\"required\":[\"dry_run\"],\"additionalProperties\":false}},");
        /* 10. workspace_checkpoint */
        mnai_buf_puts(&b, "{\"name\":\"workspace_checkpoint\",\"description\":\"Record deterministic SHA-256 snapshot at .mnai-stage/checkpoint.json.\",\"annotations\":");
        mnai_buf_puts(&b, rw);
        mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}}");
    }
    mnai_buf_puts(&b, "]}}\n");
    if (!b.bad && b.d != NULL) { (void)fwrite(b.d, 1U, b.n, stdout); }
    mnai_buf_free(&b);
}

static int mnai_mcp_serve(bool allow_stage, bool read_only, bool raw_parity, uint64_t max_calls) {
    char *ln = (char *)malloc(MNAI_MAX_FRAME_LEN + 2U);
    if (ln == NULL) { return 1; }
    uint64_t calls = 0ULL;
    for (;;) {
        size_t n = 0U; int ch = 0; bool over = false, has_nul = false;
        while ((ch = fgetc(stdin)) != EOF && ch != '\n') {
            if (ch == 0) { has_nul = true; }
            if (n < MNAI_MAX_FRAME_LEN) { ln[n++] = (char)ch; } else { over = true; }
        }
        if (ch == EOF && n == 0U && !over && !has_nul) { break; }
        ln[n] = '\0';
        if (over || has_nul || !mnai_utf8_ok((const uint8_t *)ln, n)) { ++calls; mnai_mcp_err("null", -32001, "DENY"); fflush(stdout); continue; }
        mnai_jval_t *req = mnai_json_parse_ex(ln, n, true, true, 32U);
        if (req == NULL || req->type != MNAI_JOBJ) { mnai_jval_free(req); ++calls; mnai_mcp_err("null", -32600, "DENY"); fflush(stdout); continue; }
        const mnai_jval_t *vrpc = mnai_jobj_get(req, "jsonrpc");
        const mnai_jval_t *vid = mnai_jobj_get(req, "id");
        const mnai_jval_t *vmth = mnai_jobj_get(req, "method");
        const mnai_jval_t *vparams = mnai_jobj_get(req, "params");
        char id_s[64];
        bool id_ok = mnai_jval_is_valid_id(vid, id_s);
        if (!id_ok || vmth == NULL || vmth->type != MNAI_JSTR) { mnai_jval_free(req); ++calls; mnai_mcp_err("null", -32600, "DENY"); fflush(stdout); continue; }
        const char *mth = vmth->s;
        if (vid == NULL && strncmp(mth, "notifications/", 14U) == 0) { mnai_jval_free(req); continue; }
        static const char *const top_keys[] = {"jsonrpc", "id", "method", "params"};
        if (vrpc == NULL || vrpc->type != MNAI_JSTR || strcmp(vrpc->s, "2.0") != 0 || !mnai_obj_keys_allowed(req, top_keys, 4U)) {
            mnai_jval_free(req); mnai_mcp_err(id_s, -32600, "INVALID_REQUEST"); fflush(stdout); continue;
        }
        if (strcmp(mth, "initialize") == 0 || strcmp(mth, "tools/list") == 0 || strcmp(mth, "ping") == 0) {
            if (vid == NULL || (vparams != NULL && vparams->type != MNAI_JOBJ)) {
                mnai_jval_free(req); mnai_mcp_err(id_s, -32600, "INVALID_REQUEST"); fflush(stdout); continue;
            }
            if (strcmp(mth, "initialize") == 0) {
                printf("{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"protocolVersion\":\"2025-11-25\",\"supportedVersions\":[\"2025-11-25\"],\"serverInfo\":{\"name\":\"mnai\",\"version\":\"%s\"},\"capabilities\":{\"tools\":{}},\"instructions\":\"Batch calls: workspace_read(reads[]), workspace_search(searches[],regex,glob,group_by), workspace_query(queries[],aggregates,order_by), workspace_stage_edit(files[],include_diff,checkpoint). Use workspace_diagnostics for gcc/clang/build text or JSONL logs. Relative paths only.\"}}\n", id_s, MNAI_VERSION);
            } else if (strcmp(mth, "ping") == 0) {
                printf("{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{}}\n", id_s);
            } else {
                mnai_emit_tools_list(id_s, read_only);
            }
            mnai_jval_free(req); fflush(stdout); continue;
        }
        if (strcmp(mth, "tools/call") == 0) {
            ++calls;
            static const char *const pkeys[] = {"name", "arguments", "_meta"};
            if (vid == NULL || vparams == NULL || !mnai_obj_keys_allowed(vparams, pkeys, 3U)) {
                mnai_jval_free(req); mnai_mcp_err(id_s, -32602, "INVALID_ARGUMENTS"); fflush(stdout); continue;
            }
            const mnai_jval_t *vname = mnai_jobj_get(vparams, "name");
            const mnai_jval_t *vargs = mnai_jobj_get(vparams, "arguments");
            if (vname == NULL || vname->type != MNAI_JSTR || (vargs != NULL && vargs->type != MNAI_JOBJ)) {
                mnai_jval_free(req); mnai_mcp_err(id_s, -32602, "INVALID_ARGUMENTS"); fflush(stdout); continue;
            }
            const char *tn = vname->s;
            mnai_jval_t empty_obj; memset(&empty_obj, 0, sizeof(empty_obj)); empty_obj.type = MNAI_JOBJ;
            const mnai_jval_t *args = (vargs != NULL) ? vargs : &empty_obj;
            bool is_read = (strcmp(tn, "workspace_read") == 0);
            bool is_search = (strcmp(tn, "workspace_search") == 0);
            bool is_list = (strcmp(tn, "workspace_list") == 0);
            bool is_query = (strcmp(tn, "workspace_query") == 0);
            bool is_diff = (strcmp(tn, "workspace_diff") == 0);
            bool is_guard = (strcmp(tn, "workspace_guard_scan") == 0);
            bool is_diag = (strcmp(tn, "workspace_diagnostics") == 0);
            bool is_san = (strcmp(tn, "workspace_sanitizer") == 0);
            bool is_stage = (strcmp(tn, "workspace_stage_edit") == 0);
            bool is_ckpt = (strcmp(tn, "workspace_checkpoint") == 0 || strcmp(tn, "session_checkpoint") == 0);

            /* Validate per-tool argument schemas and gate inputs */
            bool schema_ok = true;
            bool path_ok = false, sym_ok = false, dry = false;
            const char *tp = NULL;
            mnai_read_req_t batch_reads[MNAI_MAX_BATCH_ITEMS];
            memset(batch_reads, 0, sizeof(batch_reads));
            size_t n_batch_reads = 0U;
            mnai_search_req_t single_s; memset(&single_s, 0, sizeof(single_s));
            const char *ss_pats[MNAI_MAX_BATCH_ITEMS] = {NULL};
            const char *ss_exts[MNAI_MAX_BATCH_ITEMS] = {NULL};
            mnai_search_req_t *batch_ss = NULL;
            const char *(*bs_pats)[MNAI_MAX_BATCH_ITEMS] = NULL;
            const char *(*bs_exts)[MNAI_MAX_BATCH_ITEMS] = NULL;
            size_t n_batch_ss = 0U;
            const char *list_glob = NULL;
            const char *list_exts[MNAI_MAX_BATCH_ITEMS] = {NULL};
            size_t n_list_exts = 0U;
            bool list_summary_only = false;
            const char *cursor_s = NULL;
            const char *guard_paths[MNAI_MAX_BATCH_ITEMS] = {NULL};
            size_t n_guard_paths = 0U;
            const char *diff_paths[MNAI_MAX_BATCH_ITEMS] = {NULL};
            size_t n_diff_paths = 0U;
            mnai_edit_item_t stage_edits[MNAI_MAX_EDIT_ITEMS];
            memset(stage_edits, 0, sizeof(stage_edits));
            size_t n_stage_edits = 0U;
            mnai_stage_file_req_t *stage_files = NULL;
            mnai_edit_item_t (*stage_file_edits)[MNAI_MAX_EDIT_ITEMS] = NULL;
            size_t n_stage_files = 0U;
            bool stage_inc_diff = false, stage_ckpt = false;
            const char *stage_expected_base = NULL;
            mnai_qreq_t single_q;
            memset(&single_q, 0, sizeof(single_q));
            mnai_qflt_t sq_flts[64]; const char *sq_gb[16]; const char *sq_sel[64]; const char *sq_hdr[64];
            mnai_qagg_spec_t sq_aggs[16]; const char *sq_in[256];
            mnai_qreq_t *batch_qs = NULL;
            mnai_qflt_t (*bq_flts)[64] = NULL;
            const char *(*bq_gb)[16] = NULL;
            const char *(*bq_sel)[64] = NULL;
            const char *(*bq_hdr)[64] = NULL;
            mnai_qagg_spec_t (*bq_aggs)[16] = NULL;
            const char *(*bq_in)[256] = NULL;
            size_t n_batch_qs = 0U;
            bool query_is_batch = false;
            const char *bad_arg_key = NULL;
            const char *const *valid_arg_keys = NULL;
            size_t n_valid_arg_keys = 0U;
            const char *custom_schema_err = NULL;

            if (is_read) {
                static const char *const rk[] = {"path", "start_line", "end_line", "reads"};
                bad_arg_key = mnai_find_unknown_key(args, rk, 4U);
                if (bad_arg_key != NULL) { valid_arg_keys = rk; n_valid_arg_keys = 4U; }
                schema_ok = (vargs != NULL) && (bad_arg_key == NULL);
                const mnai_jval_t *vr = mnai_jobj_get(args, "reads");
                const mnai_jval_t *vp = mnai_jobj_get(args, "path");
                if (schema_ok && vr != NULL) {
                    if (vp != NULL || mnai_jobj_get(args, "start_line") != NULL || mnai_jobj_get(args, "end_line") != NULL ||
                        vr->type != MNAI_JARR || vr->n == 0U || vr->n > MNAI_MAX_BATCH_ITEMS) { schema_ok = false; }
                    else {
                        static const char *const rik[] = {"id", "path", "start_line", "end_line"};
                        path_ok = true; sym_ok = true;
                        size_t non_secret_cnt = 0U;
                        for (size_t i = 0U; i < vr->n; ++i) {
                            const mnai_jval_t *it = vr->items[i];
                            if (!mnai_obj_keys_allowed(it, rik, 4U)) { schema_ok = false; break; }
                            const mnai_jval_t *ip = mnai_jobj_get(it, "path");
                            const mnai_jval_t *ii = mnai_jobj_get(it, "id");
                            const mnai_jval_t *isl = mnai_jobj_get(it, "start_line");
                            const mnai_jval_t *iel = mnai_jobj_get(it, "end_line");
                            uint64_t slv = 0ULL, elv = 0ULL;
                            if (ip == NULL || ip->type != MNAI_JSTR || (ii != NULL && ii->type != MNAI_JSTR) ||
                                (isl != NULL && (!mnai_jval_to_u64(isl, &slv) || slv == 0ULL)) ||
                                (iel != NULL && (!mnai_jval_to_u64(iel, &elv) || elv == 0ULL))) { schema_ok = false; break; }
                            batch_reads[i].id = (ii != NULL) ? ii->s : NULL;
                            batch_reads[i].path = ip->s;
                            batch_reads[i].start_line = slv;
                            batch_reads[i].end_line = elv;
                            if (mnai_is_escape_only(ip->s) || mnai_is_internal_rel(ip->s)) { path_ok = false; }
                            else if (!mnai_is_secret_path(ip->s)) {
                                ++non_secret_cnt;
                                if (mnai_has_symlink(ip->s)) { sym_ok = false; }
                            }
                        }
                        if (non_secret_cnt == 0U) { path_ok = false; }
                        n_batch_reads = vr->n;
                    }
                } else if (schema_ok) {
                    const mnai_jval_t *vsl = mnai_jobj_get(args, "start_line");
                    const mnai_jval_t *vel = mnai_jobj_get(args, "end_line");
                    uint64_t slv = 0ULL, elv = 0ULL;
                    if (vp == NULL || vp->type != MNAI_JSTR ||
                        (vsl != NULL && (!mnai_jval_to_u64(vsl, &slv) || slv == 0ULL)) ||
                        (vel != NULL && (!mnai_jval_to_u64(vel, &elv) || elv == 0ULL))) { schema_ok = false; }
                    else {
                        tp = vp->s;
                        path_ok = !mnai_is_path_denied(tp) && !mnai_is_internal_rel(tp);
                        sym_ok = !mnai_has_symlink(tp);
                    }
                }
            } else if (is_search) {
                const mnai_jval_t *vss = mnai_jobj_get(args, "searches");
                if (vss != NULL) {
                    static const char *const sbk[] = {"searches"};
                    schema_ok = (vargs != NULL) && mnai_obj_keys_allowed(args, sbk, 1U) &&
                                vss->type == MNAI_JARR && vss->n > 0U && vss->n <= MNAI_MAX_SEARCH_BATCH;
                    if (schema_ok) {
                        n_batch_ss = vss->n;
                        batch_ss = (mnai_search_req_t *)calloc(n_batch_ss, sizeof(mnai_search_req_t));
                        bs_pats = (const char *(*)[MNAI_MAX_BATCH_ITEMS])calloc(n_batch_ss, sizeof(*bs_pats));
                        bs_exts = (const char *(*)[MNAI_MAX_BATCH_ITEMS])calloc(n_batch_ss, sizeof(*bs_exts));
                        if (!batch_ss || !bs_pats || !bs_exts) { schema_ok = false; }
                        else {
                            path_ok = true; sym_ok = true;
                            for (size_t i = 0U; i < n_batch_ss; ++i) {
                                if (!mnai_parse_search_req_jval(vss->items[i], &batch_ss[i], bs_pats[i], bs_exts[i], true)) { schema_ok = false; break; }
                                (void)mnai_scope_path_gate_ok(batch_ss[i].rel_dir, &path_ok, &sym_ok);
                            }
                        }
                    }
                } else {
                    static const char *const sadv[] = {"pattern", "path", "glob", "exclude_glob", "regex", "ignore_case", "whole_word", "group_by", "count_only", "context_lines", "cursor", "searches"};
                    bad_arg_key = mnai_find_unknown_key(args, sadv, sizeof(sadv) / sizeof(sadv[0]));
                    schema_ok = (vargs != NULL) && mnai_parse_search_req_jval(args, &single_s, ss_pats, ss_exts, false);
                    if (schema_ok) { bad_arg_key = NULL; }
                    else if (bad_arg_key != NULL) { valid_arg_keys = sadv; n_valid_arg_keys = sizeof(sadv) / sizeof(sadv[0]); }
                    if (schema_ok) {
                        path_ok = true; sym_ok = true;
                        (void)mnai_scope_path_gate_ok(single_s.rel_dir, &path_ok, &sym_ok);
                    }
                }
            } else if (is_list) {
                static const char *const lk[] = {"path", "cursor", "glob", "extensions", "summary_only"};
                static const char *const ladv[] = {"path", "glob", "summary_only", "cursor"};
                bad_arg_key = mnai_find_unknown_key(args, lk, 5U);
                if (bad_arg_key != NULL) { valid_arg_keys = ladv; n_valid_arg_keys = 4U; }
                schema_ok = (bad_arg_key == NULL);
                const mnai_jval_t *vp = mnai_jobj_get(args, "path");
                const mnai_jval_t *vcur = mnai_jobj_get(args, "cursor");
                const mnai_jval_t *vgl = mnai_jobj_get(args, "glob");
                const mnai_jval_t *vex = mnai_jobj_get(args, "extensions");
                const mnai_jval_t *vso = mnai_jobj_get(args, "summary_only");
                if (vp != NULL) { if (vp->type != MNAI_JSTR) { schema_ok = false; } else { tp = vp->s; } }
                if (vcur != NULL) { if (vcur->type != MNAI_JSTR) { schema_ok = false; } else { cursor_s = vcur->s; } }
                if (vgl != NULL) { if (vgl->type != MNAI_JSTR || vgl->n > 256U) { schema_ok = false; } else { list_glob = vgl->s; } }
                if (vso != NULL) { if (vso->type != MNAI_JBOOL) { schema_ok = false; } else { list_summary_only = vso->b; } }
                if (vex != NULL) {
                    if (vex->type != MNAI_JARR || vex->n > MNAI_MAX_BATCH_ITEMS) { schema_ok = false; }
                    else {
                        for (size_t i = 0U; i < vex->n; ++i) {
                            if (vex->items[i]->type != MNAI_JSTR || vex->items[i]->n == 0U || vex->items[i]->n > 32U) { schema_ok = false; break; }
                            list_exts[i] = vex->items[i]->s;
                        }
                        n_list_exts = vex->n;
                    }
                }
                if (schema_ok) {
                    path_ok = true; sym_ok = true;
                    (void)mnai_scope_path_gate_ok(tp, &path_ok, &sym_ok);
                }
            } else if (is_query) {
                const mnai_jval_t *vqs = mnai_jobj_get(args, "queries");
                if (vqs != NULL) {
                    query_is_batch = true;
                    static const char *const qbk[] = {"path", "queries"};
                    schema_ok = mnai_obj_keys_allowed(args, qbk, 2U) && vqs->type == MNAI_JARR;
                    const mnai_jval_t *vdp = mnai_jobj_get(args, "path");
                    if (vdp != NULL) { if (vdp->type != MNAI_JSTR) { schema_ok = false; } else { tp = vdp->s; } }
                    if (schema_ok && vqs->n > 0U && vqs->n <= MNAI_MAX_BATCH_ITEMS) {
                        n_batch_qs = vqs->n;
                        batch_qs = (mnai_qreq_t *)calloc(n_batch_qs, sizeof(mnai_qreq_t));
                        bq_flts = (mnai_qflt_t (*)[64])calloc(n_batch_qs, sizeof(*bq_flts));
                        bq_gb = (const char *(*)[16])calloc(n_batch_qs, sizeof(*bq_gb));
                        bq_sel = (const char *(*)[64])calloc(n_batch_qs, sizeof(*bq_sel));
                        bq_hdr = (const char *(*)[64])calloc(n_batch_qs, sizeof(*bq_hdr));
                        bq_aggs = (mnai_qagg_spec_t (*)[16])calloc(n_batch_qs, sizeof(*bq_aggs));
                        bq_in = (const char *(*)[256])calloc(n_batch_qs, sizeof(*bq_in));
                        if (!batch_qs || !bq_flts || !bq_gb || !bq_sel || !bq_hdr || !bq_aggs || !bq_in) { schema_ok = false; }
                        else {
                            path_ok = true; sym_ok = true;
                            if (tp != NULL && tp[0] != '\0' && (mnai_is_escape_only(tp) || mnai_is_internal_rel(tp))) {
                                path_ok = false;
                            }
                            size_t non_secret_cnt = 0U;
                            for (size_t i = 0U; i < n_batch_qs; ++i) {
                                if (!mnai_parse_qreq_from_jval(vqs->items[i], &batch_qs[i], bq_flts[i], bq_gb[i], bq_sel[i], bq_hdr[i], bq_aggs[i], bq_in[i], true)) { schema_ok = false; break; }
                                const char *ep = (batch_qs[i].path != NULL && batch_qs[i].path[0] != '\0') ? batch_qs[i].path : tp;
                                if (ep != NULL && ep[0] != '\0') {
                                    if (mnai_is_escape_only(ep) || mnai_is_internal_rel(ep)) { path_ok = false; }
                                    else if (!mnai_is_secret_path(ep)) {
                                        ++non_secret_cnt;
                                        if (mnai_has_symlink(ep)) { sym_ok = false; }
                                    }
                                }
                            }
                            if (schema_ok && non_secret_cnt == 0U) { path_ok = false; }
                        }
                    } else if (schema_ok) {
                        /* Empty or >16 queries: let mnai_op_query_batch return clean abstain */
                        n_batch_qs = vqs->n;
                        path_ok = true; sym_ok = true;
                    }
                } else {
                    static const char *const qadv[] = {"path", "format", "delimiter", "has_header", "headers", "array_path", "filters", "group_by", "aggregates", "order_by", "select", "limit", "offset", "count_only", "schema_only", "queries"};
                    bad_arg_key = mnai_find_unknown_key(args, qadv, sizeof(qadv) / sizeof(qadv[0]));
                    schema_ok = (vargs != NULL) && mnai_parse_qreq_from_jval(args, &single_q, sq_flts, sq_gb, sq_sel, sq_hdr, sq_aggs, sq_in, false);
                    if (schema_ok) { bad_arg_key = NULL; }
                    else if (bad_arg_key != NULL) { valid_arg_keys = qadv; n_valid_arg_keys = sizeof(qadv) / sizeof(qadv[0]); }
                    if (schema_ok && (single_q.path == NULL || single_q.path[0] == '\0')) { schema_ok = false; }
                    if (schema_ok) {
                        tp = single_q.path;
                        path_ok = !mnai_is_path_denied(tp) && !mnai_is_internal_rel(tp);
                        sym_ok = !mnai_has_symlink(tp);
                    }
                }
            } else if (is_diff) {
                static const char *const dk[] = {"path", "paths", "target_path", "base", "target", "max_bytes", "compact"};
                schema_ok = (vargs != NULL) && mnai_obj_keys_allowed(args, dk, 7U);
                const mnai_jval_t *vp = mnai_jobj_get(args, "path");
                const mnai_jval_t *vps = mnai_jobj_get(args, "paths");
                const mnai_jval_t *vtp = mnai_jobj_get(args, "target_path");
                const mnai_jval_t *vb = mnai_jobj_get(args, "base");
                const mnai_jval_t *vt = mnai_jobj_get(args, "target");
                const mnai_jval_t *vmb = mnai_jobj_get(args, "max_bytes");
                const mnai_jval_t *vcmp = mnai_jobj_get(args, "compact");
                uint64_t mbv = 0ULL;
                if (vmb != NULL && (!mnai_jval_to_u64(vmb, &mbv) || mbv < (uint64_t)MNAI_MIN_MAX_BYTES)) {
                    schema_ok = false;
                    custom_schema_err = "INVALID_ARGUMENTS: max_bytes must be >= 256";
                } else if (vcmp != NULL && vcmp->type != MNAI_JBOOL) { schema_ok = false; }
                else if (schema_ok && vps != NULL) {
                    if (vp != NULL || vtp != NULL || vb != NULL || vt != NULL ||
                        vps->type != MNAI_JARR || vps->n == 0U || vps->n > MNAI_MAX_BATCH_ITEMS) { schema_ok = false; }
                    else {
                        path_ok = true; sym_ok = true;
                        for (size_t i = 0U; i < vps->n; ++i) {
                            if (vps->items[i]->type != MNAI_JSTR || vps->items[i]->n == 0U) { schema_ok = false; break; }
                            const char *dp = vps->items[i]->s;
                            diff_paths[i] = dp;
                            if (mnai_is_path_denied(dp) || mnai_is_internal_rel(dp)) { path_ok = false; }
                            if (mnai_has_symlink(dp)) { sym_ok = false; }
                        }
                        n_diff_paths = vps->n;
                    }
                } else if (schema_ok) {
                    if (vp == NULL || vp->type != MNAI_JSTR ||
                        (vtp != NULL && vtp->type != MNAI_JSTR) ||
                        ((vb != NULL) != (vt != NULL)) ||
                        (vb != NULL && (vb->type != MNAI_JSTR || vt->type != MNAI_JSTR || vtp != NULL))) { schema_ok = false; }
                    else {
                        tp = vp->s;
                        path_ok = !mnai_is_path_denied(tp) && !mnai_is_internal_rel(tp);
                        sym_ok = (vb != NULL) ? true : !mnai_has_symlink(tp);
                        if (vtp != NULL) {
                            if (mnai_is_path_denied(vtp->s) || mnai_is_internal_rel(vtp->s)) { path_ok = false; }
                            if (mnai_has_symlink(vtp->s)) { sym_ok = false; }
                        }
                    }
                }
            } else if (is_guard) {
                static const char *const gk[] = {"path", "paths"};
                schema_ok = (vargs != NULL) && mnai_obj_keys_allowed(args, gk, 2U);
                const mnai_jval_t *vp = mnai_jobj_get(args, "path");
                const mnai_jval_t *vps = mnai_jobj_get(args, "paths");
                if (schema_ok && vps != NULL) {
                    if (vp != NULL || vps->type != MNAI_JARR || vps->n == 0U || vps->n > MNAI_MAX_BATCH_ITEMS) { schema_ok = false; }
                    else {
                        path_ok = true; sym_ok = true;
                        for (size_t i = 0U; i < vps->n; ++i) {
                            if (vps->items[i]->type != MNAI_JSTR || vps->items[i]->n == 0U) { schema_ok = false; break; }
                            const char *gp = vps->items[i]->s;
                            guard_paths[i] = gp;
                            if (mnai_is_escape_only(gp) || mnai_is_internal_rel(gp)) { path_ok = false; }
                            if (mnai_has_symlink(gp)) { sym_ok = false; }
                        }
                        n_guard_paths = vps->n;
                    }
                } else if (schema_ok) {
                    if (vp == NULL || vp->type != MNAI_JSTR || vp->n == 0U) { schema_ok = false; }
                    else {
                        tp = vp->s;
                        path_ok = !mnai_is_escape_only(tp) && !mnai_is_internal_rel(tp);
                        sym_ok = !mnai_has_symlink(tp);
                    }
                }
            } else if (is_diag) {
                static const char *const dg[] = {"path", "source", "action", "expected_sha256", "format", "severity", "code", "glob", "file_glob", "limit", "max_results", "head_limit", "max_count"};
                static const char *const dg_adv[] = {"path", "source", "format", "severity", "code", "glob", "limit", "action", "expected_sha256"};
                bad_arg_key = mnai_find_unknown_key(args, dg, sizeof(dg) / sizeof(dg[0]));
                if (bad_arg_key != NULL) { valid_arg_keys = dg_adv; n_valid_arg_keys = sizeof(dg_adv) / sizeof(dg_adv[0]); }
                schema_ok = (vargs != NULL) && (bad_arg_key == NULL);
                const mnai_jval_t *vp = mnai_jobj_get(args, "path");
                const mnai_jval_t *vs = mnai_jobj_get(args, "source");
                const mnai_jval_t *va = mnai_jobj_get(args, "action");
                const mnai_jval_t *vh = mnai_jobj_get(args, "expected_sha256");
                const mnai_jval_t *vfmt = mnai_jobj_get(args, "format");
                const mnai_jval_t *vsev = mnai_jobj_get(args, "severity");
                const mnai_jval_t *vcd = mnai_jobj_get(args, "code");
                const mnai_jval_t *vfg1 = mnai_jobj_get(args, "glob");
                const mnai_jval_t *vfg2 = mnai_jobj_get(args, "file_glob");
                const mnai_jval_t *vfg = vfg1 ? vfg1 : vfg2;
                const mnai_jval_t *vl1 = mnai_jobj_get(args, "limit");
                const mnai_jval_t *vl2 = mnai_jobj_get(args, "max_results");
                const mnai_jval_t *vl3 = mnai_jobj_get(args, "head_limit");
                const mnai_jval_t *vl4 = mnai_jobj_get(args, "max_count");
                const mnai_jval_t *vlim = vl1 ? vl1 : (vl2 ? vl2 : (vl3 ? vl3 : vl4));
                uint64_t dlim = 0ULL;
                bool sev_ok = true;
                if (vsev != NULL) {
                    sev_ok = (vsev->type == MNAI_JSTR) &&
                             (mnai_seg_eq_ci(vsev->s, vsev->n, "all") ||
                              mnai_seg_eq_ci(vsev->s, vsev->n, "error") || mnai_seg_eq_ci(vsev->s, vsev->n, "errors") ||
                              mnai_seg_eq_ci(vsev->s, vsev->n, "warning") || mnai_seg_eq_ci(vsev->s, vsev->n, "warnings") ||
                              mnai_seg_eq_ci(vsev->s, vsev->n, "note") || mnai_seg_eq_ci(vsev->s, vsev->n, "notes"));
                }
                if ((vp == NULL && vs == NULL) || (vp != NULL && vp->type != MNAI_JSTR) ||
                    (vs != NULL && vs->type != MNAI_JSTR) ||
                    (vfg1 != NULL && vfg2 != NULL) ||
                    ((vl1 != NULL) + (vl2 != NULL) + (vl3 != NULL) + (vl4 != NULL) > 1) ||
                    (va != NULL && (va->type != MNAI_JSTR || (strcmp(va->s, "summarize") != 0 && strcmp(va->s, "expand") != 0))) ||
                    (vh != NULL && vh->type != MNAI_JSTR) ||
                    (vfmt != NULL && (vfmt->type != MNAI_JSTR || (strcmp(vfmt->s, "auto") != 0 && strcmp(vfmt->s, "jsonl") != 0 && strcmp(vfmt->s, "compiler_text") != 0))) ||
                    !sev_ok ||
                    (vcd != NULL && vcd->type != MNAI_JSTR) ||
                    (vfg != NULL && (vfg->type != MNAI_JSTR || vfg->n > 256U)) ||
                    (vlim != NULL && (!mnai_jval_to_u64(vlim, &dlim) || dlim == 0ULL || dlim > 200ULL))) { schema_ok = false; }
                else if (vp != NULL) {
                    tp = vp->s;
                    path_ok = !mnai_is_path_denied(tp) && !mnai_is_internal_rel(tp);
                    sym_ok = !mnai_has_symlink(tp);
                } else {
                    path_ok = true; sym_ok = true;
                }
            } else if (is_san) {
                static const char *const snk[] = {"path", "source"};
                schema_ok = (vargs != NULL) && mnai_obj_keys_allowed(args, snk, 2U);
                const mnai_jval_t *vp = mnai_jobj_get(args, "path");
                const mnai_jval_t *vs = mnai_jobj_get(args, "source");
                if ((vp == NULL && vs == NULL) || (vp != NULL && vp->type != MNAI_JSTR) || (vs != NULL && vs->type != MNAI_JSTR)) { schema_ok = false; }
                else if (vp != NULL) {
                    tp = vp->s;
                    path_ok = !mnai_is_path_denied(tp) && !mnai_is_internal_rel(tp);
                    sym_ok = !mnai_has_symlink(tp);
                } else {
                    path_ok = true; sym_ok = true;
                }
            } else if (is_stage) {
                static const char *const stk[] = {"path", "content", "edits", "files", "dry_run", "include_diff", "checkpoint", "expected_base_sha256"};
                schema_ok = (vargs != NULL) && mnai_obj_keys_allowed(args, stk, 8U);
                const mnai_jval_t *vp = mnai_jobj_get(args, "path");
                const mnai_jval_t *vc = mnai_jobj_get(args, "content");
                const mnai_jval_t *ve = mnai_jobj_get(args, "edits");
                const mnai_jval_t *vf = mnai_jobj_get(args, "files");
                const mnai_jval_t *vd = mnai_jobj_get(args, "dry_run");
                const mnai_jval_t *vidf = mnai_jobj_get(args, "include_diff");
                const mnai_jval_t *vck = mnai_jobj_get(args, "checkpoint");
                const mnai_jval_t *veb = mnai_jobj_get(args, "expected_base_sha256");
                if (vd == NULL || vd->type != MNAI_JBOOL ||
                    (vidf != NULL && vidf->type != MNAI_JBOOL) ||
                    (vck != NULL && vck->type != MNAI_JBOOL)) { schema_ok = false; }
                else if (schema_ok && vf != NULL) {
                    if (vp != NULL || vc != NULL || ve != NULL || veb != NULL ||
                        vf->type != MNAI_JARR || vf->n == 0U || vf->n > MNAI_MAX_BATCH_ITEMS) { schema_ok = false; }
                    else {
                        dry = vd->b;
                        if (vidf != NULL) { stage_inc_diff = vidf->b; }
                        if (vck != NULL) { stage_ckpt = vck->b; }
                        n_stage_files = vf->n;
                        stage_files = (mnai_stage_file_req_t *)calloc(n_stage_files, sizeof(mnai_stage_file_req_t));
                        stage_file_edits = (mnai_edit_item_t (*)[MNAI_MAX_EDIT_ITEMS])calloc(n_stage_files, sizeof(*stage_file_edits));
                        if (!stage_files || !stage_file_edits) { schema_ok = false; }
                        else {
                            static const char *const sfk[] = {"path", "content", "edits", "expected_base_sha256"};
                            path_ok = true;
                            sym_ok = !stage_ckpt || !mnai_pal_is_symlink(".mnai-stage");
                            for (size_t i = 0U; i < n_stage_files; ++i) {
                                const mnai_jval_t *fi = vf->items[i];
                                if (!mnai_obj_keys_allowed(fi, sfk, 4U)) { schema_ok = false; break; }
                                const mnai_jval_t *fip = mnai_jobj_get(fi, "path");
                                const mnai_jval_t *fic = mnai_jobj_get(fi, "content");
                                const mnai_jval_t *fie = mnai_jobj_get(fi, "edits");
                                const mnai_jval_t *fieb = mnai_jobj_get(fi, "expected_base_sha256");
                                if (fip == NULL || fip->type != MNAI_JSTR || ((fic != NULL) == (fie != NULL)) ||
                                    (fic != NULL && fic->type != MNAI_JSTR) ||
                                    (fieb != NULL && (fieb->type != MNAI_JSTR || !mnai_expected_base_ok(fieb->s, fieb->n)))) {
                                    schema_ok = false; break;
                                }
                                stage_files[i].path = fip->s;
                                stage_files[i].expected_base = (fieb != NULL) ? fieb->s : NULL;
                                if (fic != NULL) {
                                    stage_files[i].content = fic->s;
                                    stage_files[i].content_len = fic->n;
                                } else {
                                    size_t ne = 0U;
                                    if (!mnai_parse_edits_jval(fie, stage_file_edits[i], &ne)) { schema_ok = false; break; }
                                    stage_files[i].edits = stage_file_edits[i];
                                    stage_files[i].n_edits = ne;
                                }
                                if (mnai_is_path_denied(fip->s) || mnai_is_internal_rel(fip->s)) { path_ok = false; }
                                if (mnai_has_symlink(fip->s)) { sym_ok = false; }
                            }
                        }
                    }
                } else if (schema_ok) {
                    if (vp == NULL || vp->type != MNAI_JSTR ||
                        ((vc != NULL) == (ve != NULL)) ||
                        (vc != NULL && vc->type != MNAI_JSTR) ||
                        (veb != NULL && (veb->type != MNAI_JSTR || !mnai_expected_base_ok(veb->s, veb->n)))) { schema_ok = false; }
                    else {
                        tp = vp->s; dry = vd->b;
                        if (vidf != NULL) { stage_inc_diff = vidf->b; }
                        if (vck != NULL) { stage_ckpt = vck->b; }
                        if (veb != NULL) { stage_expected_base = veb->s; }
                        if (ve != NULL) {
                            if (!mnai_parse_edits_jval(ve, stage_edits, &n_stage_edits)) { schema_ok = false; }
                        }
                        if (schema_ok) {
                            path_ok = !mnai_is_path_denied(tp) && !mnai_is_internal_rel(tp);
                            sym_ok = !mnai_has_symlink(tp) && (!stage_ckpt || !mnai_pal_is_symlink(".mnai-stage"));
                        }
                    }
                }
            } else if (is_ckpt) {
                schema_ok = (args->n == 0U);
                path_ok = true;
                sym_ok = !mnai_pal_is_symlink(".mnai-stage");
            } else {
                schema_ok = false;
            }

            if (!schema_ok) {
                free(batch_qs); free(bq_flts); free(bq_gb); free(bq_sel); free(bq_hdr); free(bq_aggs); free(bq_in);
                free(stage_files); free(stage_file_edits);
                free(batch_ss); free(bs_pats); free(bs_exts);
                if (bad_arg_key != NULL && valid_arg_keys != NULL) {
                    mnai_mcp_err_unknown_arg(id_s, bad_arg_key, valid_arg_keys, n_valid_arg_keys);
                } else if (custom_schema_err != NULL) {
                    mnai_mcp_err(id_s, -32602, custom_schema_err);
                } else {
                    mnai_mcp_err(id_s, -32602, "INVALID_ARGUMENTS");
                }
                mnai_jval_free(req); fflush(stdout); continue;
            }
            bool frame_clean = !mnai_has_secret_prefix(ln, n) && !mnai_jval_has_secret(req);
            bool under_cap = (max_calls == 0ULL) ? true : (calls <= max_calls);
            bool confirmed = read_only ? (!is_ckpt && !is_stage) : (!is_stage || dry || allow_stage);
            if (!mnai_eval_tool_gate(mnai_is_allowed_mcp_tool(tn), path_ok, sym_ok, frame_clean, under_cap, confirmed)) {
                free(batch_qs); free(bq_flts); free(bq_gb); free(bq_sel); free(bq_hdr); free(bq_aggs); free(bq_in);
                free(stage_files); free(stage_file_edits);
                free(batch_ss); free(bs_pats); free(bs_exts);
                mnai_jval_free(req); mnai_mcp_err(id_s, -32001, "DENY"); fflush(stdout); continue;
            }

            mnai_buf_t res; mnai_buf_init(&res); int orc = -2;
            if (is_read) {
                if (n_batch_reads > 0U) {
                    orc = mnai_op_read_batch(batch_reads, n_batch_reads, &res);
                } else {
                    uint64_t sl = 0ULL, el = 0ULL;
                    const mnai_jval_t *vsl = mnai_jobj_get(args, "start_line");
                    const mnai_jval_t *vel = mnai_jobj_get(args, "end_line");
                    if (vsl != NULL) { (void)mnai_jval_to_u64(vsl, &sl); }
                    if (vel != NULL) { (void)mnai_jval_to_u64(vel, &el); }
                    orc = mnai_op_read_range(tp, sl, el, &res);
                }
            } else if (is_search) {
                if (n_batch_ss > 0U) { orc = mnai_op_search_batch(batch_ss, n_batch_ss, &res); }
                else { orc = mnai_search_v2(&single_s, &res); }
            } else if (is_list) {
                orc = mnai_op_list_ex(tp != NULL ? tp : "", cursor_s, list_glob, list_exts, n_list_exts, list_summary_only, &res);
            } else if (is_query) {
                if (query_is_batch) {
                    orc = mnai_op_query_batch(tp, batch_qs, n_batch_qs, &res);
                } else {
                    orc = mnai_op_query_one(&single_q, &res);
                }
            } else if (is_diff) {
                uint64_t mb = 0ULL;
                const mnai_jval_t *vmb = mnai_jobj_get(args, "max_bytes");
                if (vmb != NULL) { (void)mnai_jval_to_u64(vmb, &mb); }
                const mnai_jval_t *vcmp = mnai_jobj_get(args, "compact");
                bool cmp = (vcmp != NULL && vcmp->b);
                const mnai_jval_t *vb = mnai_jobj_get(args, "base");
                const mnai_jval_t *vt = mnai_jobj_get(args, "target");
                const mnai_jval_t *vtp = mnai_jobj_get(args, "target_path");
                size_t clamped_mb = (mb > (uint64_t)MNAI_MAX_DIAG_BYTES) ? MNAI_MAX_DIAG_BYTES : (size_t)mb;
                if (n_diff_paths > 0U) {
                    orc = mnai_op_diff_batch(diff_paths, n_diff_paths, clamped_mb, cmp, &res);
                } else if (vb != NULL && vt != NULL) {
                    size_t eff_mb = (mb > 0ULL) ? clamped_mb : 4096U;
                    orc = mnai_op_compact_edit_review(tp, vb->s, vb->n, vt->s, vt->n, eff_mb, &res);
                } else if (vtp != NULL) {
                    size_t n1 = 0U, n2 = 0U; bool pd1 = false, pd2 = false;
                    uint8_t *b1 = mnai_raw_read_nofollow_ex(tp, MNAI_MAX_REVIEW_BYTES, &n1, &pd1);
                    uint8_t *b2 = (b1 != NULL) ? mnai_raw_read_nofollow_ex(vtp->s, MNAI_MAX_REVIEW_BYTES, &n2, &pd2) : NULL;
                    if (b1 == NULL || b2 == NULL) { free(b1); free(b2); orc = (pd1 || pd2) ? -2 : -1; }
                    else {
                        size_t eff_mb = (mb > 0ULL) ? clamped_mb : MNAI_MAX_READ_BYTES;
                        orc = mnai_op_compact_edit_review(tp, (const char *)b1, n1, (const char *)b2, n2, eff_mb, &res);
                        free(b1); free(b2);
                    }
                } else {
                    orc = mnai_op_diff_ex(tp, clamped_mb, cmp, &res);
                }
            } else if (is_guard) {
                int gex = 0;
                if (n_guard_paths > 0U) { orc = mnai_op_guard_batch(guard_paths, n_guard_paths, &res, &gex); }
                else { orc = mnai_op_guard(tp, &res, &gex); }
            } else if (is_diag) {
                const mnai_jval_t *vs = mnai_jobj_get(args, "source");
                const mnai_jval_t *va = mnai_jobj_get(args, "action");
                const mnai_jval_t *vh = mnai_jobj_get(args, "expected_sha256");
                bool do_exp = (va != NULL && strcmp(va->s, "expand") == 0);
                uint8_t *loaded = NULL; const char *data_p = NULL; size_t data_n = 0U;
                if (tp != NULL) {
                    bool pd = false;
                    loaded = mnai_raw_read_nofollow_ex(tp, MNAI_MAX_DIAG_BYTES, &data_n, &pd);
                    if (loaded == NULL) { orc = pd ? -2 : -1; } else { data_p = (const char *)loaded; }
                } else if (vs != NULL) { data_p = vs->s; data_n = vs->n; }
                if (data_p != NULL) {
                    if (do_exp) {
                        if (vh == NULL) { orc = -2; }
                        else {
                            mnai_buf_t rec; mnai_buf_init(&rec);
                            orc = mnai_op_diag_expand_raw(data_p, data_n, vh->s, &rec);
                            if (orc == 0) {
                                mnai_buf_puts(&res, "{\"status\":\"ALLOW\",\"sha256\":\""); mnai_buf_puts(&res, vh->s);
                                mnai_buf_puts(&res, "\",\"bytes\":"); mnai_buf_u64(&res, (uint64_t)rec.n);
                                mnai_buf_puts(&res, ",\"content\":\""); mnai_buf_json_esc(&res, rec.d != NULL ? rec.d : "", rec.n);
                                mnai_buf_puts(&res, "\"}");
                            }
                            mnai_buf_free(&rec);
                        }
                    } else {
                        const mnai_jval_t *vfmt = mnai_jobj_get(args, "format");
                        const mnai_jval_t *vsev = mnai_jobj_get(args, "severity");
                        const mnai_jval_t *vcd = mnai_jobj_get(args, "code");
                        const mnai_jval_t *vfg = mnai_jobj_get(args, "glob");
                        if (vfg == NULL) { vfg = mnai_jobj_get(args, "file_glob"); }
                        const mnai_jval_t *vlim = mnai_jobj_get(args, "limit");
                        if (vlim == NULL) { vlim = mnai_jobj_get(args, "max_results"); }
                        if (vlim == NULL) { vlim = mnai_jobj_get(args, "head_limit"); }
                        if (vlim == NULL) { vlim = mnai_jobj_get(args, "max_count"); }
                        uint64_t dlim = 0ULL;
                        if (vlim != NULL) { (void)mnai_jval_to_u64(vlim, &dlim); }
                        orc = mnai_op_diag_summarize_ex(data_p, data_n, vfmt ? vfmt->s : "auto",
                                                        vsev ? vsev->s : NULL, vcd ? vcd->s : NULL,
                                                        vfg ? vfg->s : NULL, dlim, &res);
                    }
                }
                free(loaded);
            } else if (is_san) {
                const mnai_jval_t *vs = mnai_jobj_get(args, "source");
                uint8_t *loaded = NULL; const char *data_p = NULL; size_t data_n = 0U;
                if (tp != NULL) {
                    bool pd = false;
                    loaded = mnai_raw_read_nofollow_ex(tp, MNAI_MAX_DIAG_BYTES, &data_n, &pd);
                    if (loaded == NULL) { orc = pd ? -2 : -1; } else { data_p = (const char *)loaded; }
                } else if (vs != NULL) { data_p = vs->s; data_n = vs->n; }
                if (data_p != NULL) { orc = mnai_op_sanitizer_summarize(data_p, data_n, &res); }
                free(loaded);
            } else if (is_stage) {
                if (n_stage_files > 0U) {
                    orc = mnai_op_stage_batch(stage_files, n_stage_files, dry, stage_inc_diff, stage_ckpt, &res);
                } else if (n_stage_edits > 0U) {
                    mnai_buf_t patched; mnai_buf_init(&patched);
                    char applied_base[65] = {0};
                    orc = mnai_apply_edits(tp, stage_edits, n_stage_edits, stage_expected_base, applied_base, &patched);
                    if (orc == 0) {
                        const char *eff_exp = (stage_expected_base != NULL) ? stage_expected_base : applied_base;
                        orc = mnai_op_stage_ex(tp, patched.d != NULL ? patched.d : "", patched.n, dry, stage_inc_diff, stage_ckpt, eff_exp, stage_expected_base != NULL, &res);
                    }
                    mnai_buf_free(&patched);
                } else {
                    const mnai_jval_t *vc = mnai_jobj_get(args, "content");
                    orc = mnai_op_stage_ex(tp, vc->s, vc->n, dry, stage_inc_diff, stage_ckpt, stage_expected_base, stage_expected_base != NULL, &res);
                }
            } else if (is_ckpt) {
                orc = mnai_op_checkpoint(&res);
            }

            free(batch_qs); free(bq_flts); free(bq_gb); free(bq_sel); free(bq_hdr); free(bq_aggs); free(bq_in);
            free(stage_files); free(stage_file_edits);
            free(batch_ss); free(bs_pats); free(bs_exts);
            if (orc == 0 && res.d != NULL && !res.bad) {
                if (raw_parity) {
                    printf("{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":%s}\n", id_s, res.d);
                } else {
                    mnai_buf_t wrap; mnai_buf_init(&wrap);
                    mnai_buf_puts(&wrap, "{\"jsonrpc\":\"2.0\",\"id\":"); mnai_buf_puts(&wrap, id_s);
                    mnai_buf_puts(&wrap, ",\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"");
                    mnai_buf_json_esc(&wrap, res.d, res.n);
                    mnai_buf_puts(&wrap, "\"}],\"structuredContent\":");
                    mnai_buf_put(&wrap, res.d, res.n);
                    mnai_buf_puts(&wrap, ",\"isError\":false}}\n");
                    if (!wrap.bad && wrap.d != NULL) { (void)fwrite(wrap.d, 1U, wrap.n, stdout); }
                    else { mnai_mcp_err(id_s, -32001, "INTERNAL_ERROR"); }
                    mnai_buf_free(&wrap);
                }
            } else {
                const char *msg = (orc == MNAI_CLEANUP_ERR) ? mnai_edit_error(orc) :
                    (is_ckpt || orc == MNAI_CKPT_ERR) ? "INCOMPLETE_OR_UNSTABLE_CHECKPOINT" :
                    orc == -1 ? "IO_OR_NOT_FOUND" : orc == -15 ? "READ_LIMIT" : mnai_edit_error(orc);
                mnai_mcp_err(id_s, (orc == -1 || orc == MNAI_CKPT_ERR) ? -32002 : -32001, msg);
            }
            mnai_buf_free(&res);
            mnai_jval_free(req);
            fflush(stdout);
            continue;
        }
        if (strcmp(id_s, "null") != 0) { mnai_mcp_err(id_s, -32601, "METHOD_NOT_FOUND"); }
        mnai_jval_free(req);
        fflush(stdout);
    }
    free(ln);
    return 0;
}

/* =========================================================================
 * CLI Entry Point
 * ========================================================================= */
int main(int argc, char **argv) {
#ifdef _WIN32
    mnai_set_binary_stdio(true, true);
    (void)mnai_win_utf8_argv(&argc, &argv);
#endif
    if (argc > 0 && argv[0] != NULL && argv[0][0] == '.' && (argv[0][1] == '/' || argv[0][1] == '\\') && argv[0][2] != '\0' && strchr(argv[0] + 2, '/') == NULL && strchr(argv[0] + 2, '\\') == NULL) { g_mnai_self_leaf = argv[0] + 2; }
    const char *c = (argc > 1) ? argv[1] : "help";
    if (strcmp(c, "help") == 0 || strcmp(c, "--help") == 0 || strcmp(c, "-h") == 0) {
        printf("mnai %s (Machine-Native AI Toolkit, Apache-2.0)\ncode-slice FILE FIRST LAST | transcript-slice FILE FIRST LAST (1-based, inclusive)\nread | search | list | query | stage | stage-status | apply | discard | diff | guard | diagnostics | sanitizer | hook | fold | unfold | ctx-meter | mcp-serve | selftest\n", MNAI_VERSION);
        return 0;
    }
    if (strcmp(c, "hook") == 0) {
        bool saw_agy = false;
        for (int k = 2; k < argc; ++k) {
            if (argv[k] != NULL && strcmp(argv[k], "--agy") == 0) { saw_agy = true; break; }
        }
        bool is_agy = false, is_claude = false, reroute = false, guard_only = false, bad_args = false;
        for (int k = 2; k < argc; ++k) {
            if (strcmp(argv[k], "--agy") == 0 && !is_agy) { is_agy = true; }
            else if (strcmp(argv[k], "--claude") == 0 && !is_claude) { is_claude = true; }
            else if (strcmp(argv[k], "--reroute") == 0 && !reroute) { reroute = true; }
            else if (strcmp(argv[k], "--guard-only") == 0 && !guard_only) { guard_only = true; }
            else { bad_args = true; }
        }
        if (bad_args || (is_agy == is_claude) || (reroute && guard_only)) {
            if (saw_agy) {
                printf("{\"decision\":\"deny\",\"reason\":\"mnai hook: invalid CLI arguments\"}\n");
                return 0;
            }
            fprintf(stderr, "ERR_ARGS\n");
            return 2;
        }
        mnai_set_binary_stdio(true, false);
        size_t pn = 0U;
        uint8_t *raw = mnai_read_stdin_bounded(MNAI_MAX_FRAME_LEN, &pn);
        mnai_buf_t out; mnai_buf_init(&out);
        mnai_op_hook_eval(raw != NULL ? (const char *)raw : NULL, raw != NULL ? pn : 0U, is_agy, reroute, &out);
        free(raw);
        if (out.d != NULL && !out.bad) { printf("%s\n", out.d); }
        else { printf("%s\n", is_agy ? "{\"decision\":\"deny\",\"reason\":\"mnai hook: internal error\"}" : "{\"hookSpecificOutput\":{\"hookEventName\":\"PreToolUse\",\"permissionDecision\":\"deny\",\"permissionDecisionReason\":\"mnai hook: internal error\"}}"); }
        mnai_buf_free(&out);
        return 0;
    }
    if (strcmp(c, "stage-status") == 0 || strcmp(c, "stage_status") == 0) {
        for (int k = 2; k < argc; ++k) {
            if (strcmp(argv[k], "--json") != 0) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        }
        mnai_buf_t b; mnai_buf_init(&b);
        int rc = mnai_op_stage_status(&b);
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
        mnai_buf_free(&b); fprintf(stderr, "%s\n", mnai_edit_error(rc)); return (rc == -2) ? 2 : 1;
    }
    if (strcmp(c, "apply") == 0) {
        bool apply_all = false, dry = false, force = false;
        const char *rcpt = NULL;
        const char *paths[MNAI_MAX_BATCH_ITEMS]; size_t n_paths = 0U;
        for (int k = 2; k < argc; ++k) {
            if (strcmp(argv[k], "--all") == 0 && !apply_all) { apply_all = true; }
            else if (strcmp(argv[k], "--dry-run") == 0 && !dry) { dry = true; }
            else if (strcmp(argv[k], "--force") == 0 && !force) { force = true; }
            else if (strcmp(argv[k], "--receipt") == 0 && rcpt == NULL && k + 1 < argc) { rcpt = argv[++k]; }
            else if (argv[k][0] == '-') { fprintf(stderr, "ERR_ARGS\n"); return 2; }
            else if (n_paths < MNAI_MAX_BATCH_ITEMS) { paths[n_paths++] = argv[k]; }
            else { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        }
        if ((apply_all && n_paths > 0U) || (!apply_all && n_paths == 0U) ||
            (rcpt != NULL && !mnai_is_valid_sha256_hex(rcpt))) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        mnai_buf_t b; mnai_buf_init(&b);
        int rc = mnai_op_apply(paths, n_paths, apply_all, dry, force, rcpt, &b);
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
        mnai_buf_free(&b); fprintf(stderr, "%s\n", mnai_edit_error(rc)); return (rc == -2) ? 2 : 1;
    }
    if (strcmp(c, "discard") == 0) {
        bool disc_all = false;
        const char *paths[MNAI_MAX_BATCH_ITEMS]; size_t n_paths = 0U;
        for (int k = 2; k < argc; ++k) {
            if (strcmp(argv[k], "--all") == 0 && !disc_all) { disc_all = true; }
            else if (argv[k][0] == '-') { fprintf(stderr, "ERR_ARGS\n"); return 2; }
            else if (n_paths < MNAI_MAX_BATCH_ITEMS) { paths[n_paths++] = argv[k]; }
            else { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        }
        if ((disc_all && n_paths > 0U) || (!disc_all && n_paths == 0U)) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        mnai_buf_t b; mnai_buf_init(&b);
        int rc = mnai_op_discard(paths, n_paths, disc_all, &b);
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
        mnai_buf_free(&b); fprintf(stderr, "%s\n", mnai_edit_error(rc)); return (rc == -2) ? 2 : 1;
    }
    if (strcmp(c, "version") == 0 || strcmp(c, "--version") == 0) { printf("mnai %s\n", MNAI_VERSION); return 0; }
    if (strcmp(c, "selftest") == 0) { return mnai_selftest(); }
    if (strcmp(c, "jail-shim") == 0 || strcmp(c, "jail_shim") == 0) { fprintf(stderr, "DENY_EMPTY_CWD_JAIL\n"); return 126; }
    if (strcmp(c, "mcp-tools") == 0 || strcmp(c, "mcp_tools") == 0) {
        printf("{\"jsonrpc\":\"2.0\",\"tools\":[\"workspace_read\",\"workspace_search\",\"workspace_list\",\"workspace_query\",\"workspace_diff\",\"workspace_guard_scan\",\"workspace_diagnostics\",\"workspace_sanitizer\",\"workspace_stage_edit\",\"workspace_checkpoint\"]}\n");
        return 0;
    }
    if (strcmp(c, "mcp-serve") == 0 || strcmp(c, "mcp_serve") == 0) {
        bool allow_stage = false, read_only = false, raw_parity = false, has_max_calls = false;
        uint64_t max_calls = 0ULL;
        const char *ws_dir = NULL;
        for (int k = 2; k < argc; ++k) {
            if (strcmp(argv[k], "--allow-stage") == 0 && !allow_stage && !read_only) { allow_stage = true; }
            else if (strcmp(argv[k], "--read-only") == 0 && !read_only && !allow_stage) { read_only = true; }
            else if (strcmp(argv[k], "--raw-parity") == 0 && !raw_parity) { raw_parity = true; }
            else if (strcmp(argv[k], "--max-calls") == 0 && !has_max_calls && k + 1 < argc) {
                if (!mnai_parse_u64(argv[++k], &max_calls) || max_calls == 0ULL) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
                has_max_calls = true;
            } else if (strcmp(argv[k], "--workspace") == 0 && ws_dir == NULL && k + 1 < argc) { ws_dir = argv[++k]; }
            else { return 2; }
        }
        if (ws_dir != NULL) {
            size_t wn = strlen(ws_dir);
            if (wn == 0U || wn >= 1024U || !mnai_utf8_ok((const uint8_t *)ws_dir, wn) || mnai_is_secret_path(ws_dir)) { fprintf(stderr, "ERR_WORKSPACE\n"); return 2; }
            for (size_t wi = 0U; wi < wn; ++wi) { unsigned char wc = (unsigned char)ws_dir[wi]; if (wc < 32U || wc == 127U) { fprintf(stderr, "ERR_WORKSPACE\n"); return 2; } }
            if (!mnai_pal_chdir(ws_dir) || mnai_cwd_is_secret()) { fprintf(stderr, "ERR_WORKSPACE\n"); return 2; }
            g_mnai_self_leaf = NULL;
        }
        return mnai_mcp_serve(allow_stage, read_only, raw_parity, max_calls);
    }
    if (strcmp(c, "meter") == 0 || strcmp(c, "ctx_meter") == 0 || strcmp(c, "ctx-meter") == 0) {
        uint64_t v = 0ULL;
        if (!mnai_parse_u64((argc > 2) ? argv[2] : "", &v)) { fprintf(stderr, "INVALID_CALL_COUNT\n"); return 2; }
        unsigned int z = mnai_budget_zone(v, MNAI_SOFT_CALL_LIMIT, MNAI_HARD_CALL_LIMIT);
        printf("%s\n", (z == 0U) ? "GREEN" : ((z == 1U) ? "WARN_SOFT_CLIFF" : "BLOCK_HARD_CAP"));
        return (z == 2U) ? 1 : 0;
    }
    if (strcmp(c, "read") == 0) {
        const char *rel = NULL; uint64_t sl = 0ULL, el = 0ULL;
        for (int k = 2; k < argc; ++k) {
            if (strcmp(argv[k], "--start-line") == 0 && sl == 0ULL && k + 1 < argc) { if (!mnai_parse_u64(argv[++k], &sl) || sl == 0ULL) { fprintf(stderr, "ERR_ARGS\n"); return 2; } }
            else if (strcmp(argv[k], "--end-line") == 0 && el == 0ULL && k + 1 < argc) { if (!mnai_parse_u64(argv[++k], &el) || el == 0ULL) { fprintf(stderr, "ERR_ARGS\n"); return 2; } }
            else if ((argv[k][0] == '-' && argv[k][1] == '-') || rel != NULL) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
            else { rel = argv[k]; }
        }
        if (rel == NULL) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        mnai_buf_t b; mnai_buf_init(&b); int rc = mnai_op_read_range(rel, sl, el, &b);
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
        mnai_buf_free(&b); fprintf(stderr, "%s\n", rc == -15 ? "ERR_READ_LIMIT" : "DENY"); return (rc == -2) ? 2 : 1;
    }
    if (strcmp(c, "grep") == 0 || strcmp(c, "search") == 0) {
        if (argc < 3) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        const char *pats[MNAI_MAX_BATCH_ITEMS]; size_t n_pats = 0U;
        const char *exts[MNAI_MAX_BATCH_ITEMS]; size_t n_exts = 0U;
        mnai_search_req_t sr; memset(&sr, 0, sizeof(sr));
        uint64_t ctx = 0ULL;
        for (int k = 2; k < argc; ++k) {
            if (strcmp(argv[k], "--compact") == 0 && !sr.compact) { sr.compact = true; }
            else if (strcmp(argv[k], "--count-only") == 0 && !sr.count_only) { sr.count_only = true; }
            else if (strcmp(argv[k], "--include-total-count") == 0 && !sr.include_total_count) { sr.include_total_count = true; }
            else if ((strcmp(argv[k], "--ignore-case") == 0 || strcmp(argv[k], "-i") == 0) && !sr.ignore_case) { sr.ignore_case = true; }
            else if ((strcmp(argv[k], "--whole-word") == 0 || strcmp(argv[k], "-w") == 0) && !sr.whole_word) { sr.whole_word = true; }
            else if ((strcmp(argv[k], "--regex") == 0 || strcmp(argv[k], "-E") == 0) && !sr.regex) { sr.regex = true; }
            else if (strcmp(argv[k], "--group-matches") == 0 && !sr.group_matches) { sr.group_matches = true; }
            else if ((strcmp(argv[k], "--include-glob") == 0 || strcmp(argv[k], "--glob") == 0) && sr.include_glob == NULL && k + 1 < argc) { sr.include_glob = argv[++k]; }
            else if (strcmp(argv[k], "--exclude-glob") == 0 && sr.exclude_glob == NULL && k + 1 < argc) { sr.exclude_glob = argv[++k]; }
            else if (strcmp(argv[k], "--ext") == 0 && n_exts < MNAI_MAX_BATCH_ITEMS && k + 1 < argc) { exts[n_exts++] = argv[++k]; }
            else if ((strcmp(argv[k], "--context") == 0 || strcmp(argv[k], "-C") == 0) && ctx == 0ULL && k + 1 < argc) {
                if (!mnai_parse_u64(argv[++k], &ctx) || ctx > MNAI_MAX_CONTEXT_LINES) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
            } else if (strcmp(argv[k], "--pattern") == 0 && n_pats < MNAI_MAX_BATCH_ITEMS && k + 1 < argc) {
                pats[n_pats++] = argv[++k];
            } else if (strcmp(argv[k], "--cursor") == 0 && sr.cursor == NULL && k + 1 < argc) { sr.cursor = argv[++k]; }
            else if (argv[k][0] == '-') { return 2; }
            else if (n_pats == 0U) { pats[n_pats++] = argv[k]; }
            else if (sr.rel_dir == NULL) { sr.rel_dir = argv[k]; }
            else { return 2; }
        }
        if (n_pats == 0U) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        sr.pats = pats; sr.n_pats = n_pats; sr.exts = exts; sr.n_exts = n_exts;
        sr.ctx_lines = (unsigned int)ctx;
        if (sr.rel_dir == NULL) { sr.rel_dir = ""; }
        mnai_buf_t b; mnai_buf_init(&b);
        int rc = mnai_search_v2(&sr, &b);
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
        mnai_buf_free(&b); fprintf(stderr, "DENY\n"); return 2;
    }
    if (strcmp(c, "list") == 0) {
        const char *dir = NULL, *cursor = NULL, *glob_pat = NULL;
        const char *exts[MNAI_MAX_BATCH_ITEMS]; size_t n_exts = 0U;
        bool summary_only = false;
        for (int k = 2; k < argc; ++k) {
            if (strcmp(argv[k], "--cursor") == 0 && cursor == NULL && k + 1 < argc) { cursor = argv[++k]; }
            else if (strcmp(argv[k], "--glob") == 0 && glob_pat == NULL && k + 1 < argc) { glob_pat = argv[++k]; }
            else if (strcmp(argv[k], "--ext") == 0 && n_exts < MNAI_MAX_BATCH_ITEMS && k + 1 < argc) { exts[n_exts++] = argv[++k]; }
            else if (strcmp(argv[k], "--summary-only") == 0 && !summary_only) { summary_only = true; }
            else if (argv[k][0] == '-' || dir != NULL) { return 2; }
            else { dir = argv[k]; }
        }
        mnai_buf_t b; mnai_buf_init(&b);
        int rc = mnai_op_list_ex(dir ? dir : "", cursor, glob_pat, exts, n_exts, summary_only, &b);
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
        mnai_buf_free(&b); fprintf(stderr, "DENY\n"); return 2;
    }
    if (strcmp(c, "query") == 0) {
        mnai_qreq_t qr; memset(&qr, 0, sizeof(qr)); qr.has_header = true;
        mnai_qflt_t flts[64]; size_t n_flts = 0U; char *flt_dups[64] = {0};
        const char *gbs[16]; size_t n_gbs = 0U;
        const char *sels[64]; size_t n_sels = 0U; char *sel_dup = NULL;
        const char *hdrs[64]; size_t n_hdrs = 0U; char *hdr_dup = NULL;
        mnai_qagg_spec_t qaggs[16]; size_t n_aggs = 0U;
        int rc = 0;
        for (int k = 2; k < argc; ++k) {
            if (strcmp(argv[k], "--format") == 0 && k + 1 < argc) { qr.format = argv[++k]; }
            else if (strcmp(argv[k], "--delimiter") == 0 && k + 1 < argc) {
                const char *ds = argv[++k];
                if (strcmp(ds, "\\t") == 0 || strcmp(ds, "tab") == 0) { qr.delimiter = '\t'; qr.has_delimiter = true; }
                else if (strlen(ds) == 1U && (ds[0] == ',' || ds[0] == ';' || ds[0] == '\t' || ds[0] == '|')) { qr.delimiter = ds[0]; qr.has_delimiter = true; }
                else { rc = 2; break; }
            } else if (strcmp(argv[k], "--no-header") == 0) { qr.has_header = false; }
            else if (strcmp(argv[k], "--headers") == 0 && hdr_dup == NULL && k + 1 < argc) {
                hdr_dup = mnai_strdup(argv[++k]);
                if (hdr_dup == NULL) { rc = 1; break; }
                char *p = hdr_dup;
                while (*p != '\0' && n_hdrs < 64U) {
                    hdrs[n_hdrs++] = p;
                    char *cm = strchr(p, ',');
                    if (cm == NULL) { break; }
                    *cm = '\0'; p = cm + 1;
                }
            } else if (strcmp(argv[k], "--array-path") == 0 && k + 1 < argc) { qr.array_path = argv[++k]; }
            else if (strcmp(argv[k], "--filter") == 0 && n_flts < 64U && k + 1 < argc) {
                /* Format: FIELD:OP:VALUE, FIELD:is_null, FIELD:not_null, or FIELD=VALUE */
                char *d = mnai_strdup(argv[++k]);
                if (d == NULL) { rc = 1; break; }
                flt_dups[n_flts] = d;
                memset(&flts[n_flts], 0, sizeof(flts[n_flts]));
                char *c1 = strchr(d, ':');
                char *c2 = (c1 != NULL) ? strchr(c1 + 1, ':') : NULL;
                if (c1 != NULL && c2 != NULL) {
                    *c1 = '\0'; *c2 = '\0';
                    flts[n_flts].field = d; flts[n_flts].op = c1 + 1; flts[n_flts].value = c2 + 1;
                    ++n_flts;
                } else if (c1 != NULL && (strcmp(c1 + 1, "is_null") == 0 || strcmp(c1 + 1, "not_null") == 0)) {
                    *c1 = '\0';
                    flts[n_flts].field = d; flts[n_flts].op = c1 + 1; flts[n_flts].value = "";
                    ++n_flts;
                } else {
                    char *eq = strchr(d, '=');
                    if (eq == NULL) { rc = 2; break; }
                    *eq = '\0';
                    flts[n_flts].field = d; flts[n_flts].op = "eq"; flts[n_flts].value = eq + 1;
                    ++n_flts;
                }
            } else if (strcmp(argv[k], "--group-by") == 0 && n_gbs < 16U && k + 1 < argc) { gbs[n_gbs++] = argv[++k]; }
            else if (strcmp(argv[k], "--agg") == 0 && n_aggs < 16U && k + 1 < argc) {
                if (!mnai_parse_agg_str(argv[++k], &qaggs[n_aggs])) { rc = 2; break; }
                ++n_aggs;
            } else if ((strcmp(argv[k], "--order-by") == 0 || strcmp(argv[k], "--sort-by") == 0) && k + 1 < argc) {
                if (!mnai_parse_order_str(argv[++k], &qr.order_by)) { rc = 2; break; }
            } else if (strcmp(argv[k], "--select") == 0 && sel_dup == NULL && k + 1 < argc) {
                sel_dup = mnai_strdup(argv[++k]);
                if (sel_dup == NULL) { rc = 1; break; }
                char *p = sel_dup;
                while (*p != '\0' && n_sels < 64U) {
                    sels[n_sels++] = p;
                    char *cm = strchr(p, ',');
                    if (cm == NULL) { break; }
                    *cm = '\0'; p = cm + 1;
                }
            } else if (strcmp(argv[k], "--limit") == 0 && k + 1 < argc) {
                if (!mnai_parse_u64(argv[++k], &qr.limit) || qr.limit > 200ULL) { rc = 2; break; }
                qr.has_limit = true;
            } else if (strcmp(argv[k], "--offset") == 0 && k + 1 < argc) {
                if (!mnai_parse_u64(argv[++k], &qr.offset)) { rc = 2; break; }
            } else if (strcmp(argv[k], "--count-only") == 0) { qr.count_only = true; }
            else if (strcmp(argv[k], "--schema-only") == 0) { qr.schema_only = true; }
            else if (argv[k][0] == '-' || qr.path != NULL) { rc = 2; break; }
            else { qr.path = argv[k]; }
        }
        if (rc == 0 && qr.path == NULL) { rc = 2; }
        if (rc == 0) {
            qr.filters = flts; qr.n_filters = n_flts;
            qr.group_by = gbs; qr.n_group_by = n_gbs;
            qr.select = sels; qr.n_select = n_sels;
            qr.headers = hdrs; qr.n_headers = n_hdrs;
            qr.aggs = qaggs; qr.n_aggs = n_aggs;
            mnai_buf_t b; mnai_buf_init(&b);
            int qrc = mnai_op_query_one(&qr, &b);
            if (qrc == 0 && b.d != NULL) { printf("%s\n", b.d); rc = 0; }
            else { fprintf(stderr, "DENY\n"); rc = (qrc == -2) ? 2 : 1; }
            mnai_buf_free(&b);
        } else { fprintf(stderr, "ERR_ARGS\n"); }
        for (size_t i = 0U; i < 64U; ++i) { free(flt_dups[i]); }
        free(sel_dup); free(hdr_dup);
        return rc;
    }
    if (strcmp(c, "stage") == 0) {
        bool dry = false, inc_diff = false, do_ckpt = false;
        const char *rel = NULL, *cnt = NULL, *from_file = NULL, *exp_base = NULL;
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "--dry-run") == 0 && !dry) { dry = true; }
            else if (strcmp(argv[i], "--include-diff") == 0 && !inc_diff) { inc_diff = true; }
            else if (strcmp(argv[i], "--checkpoint") == 0 && !do_ckpt) { do_ckpt = true; }
            else if (strcmp(argv[i], "--from-file") == 0 && from_file == NULL && i + 1 < argc) { from_file = argv[++i]; }
            else if (strcmp(argv[i], "--expected-base-sha256") == 0 && exp_base == NULL && i + 1 < argc) { exp_base = argv[++i]; }
            else if (argv[i][0] == '-' && rel == NULL) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
            else if (strcmp(argv[i], "--dry-run") == 0 || strcmp(argv[i], "--include-diff") == 0 || strcmp(argv[i], "--checkpoint") == 0 || strcmp(argv[i], "--from-file") == 0 || strcmp(argv[i], "--expected-base-sha256") == 0) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
            else if (rel == NULL) { rel = argv[i]; }
            else if (cnt == NULL && from_file == NULL) { cnt = argv[i]; }
            else { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        }
        if (rel == NULL || (cnt == NULL && from_file == NULL) || (exp_base != NULL && !mnai_expected_base_ok(exp_base, strlen(exp_base)))) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        uint8_t *loaded = NULL; size_t clen = 0U;
        if (from_file != NULL) {
            if (mnai_is_path_denied(from_file) || mnai_is_internal_rel(from_file)) { fprintf(stderr, "DENY\n"); return 2; }
            loaded = mnai_raw_read_nofollow(from_file, MNAI_MAX_REVIEW_BYTES, &clen);
            if (loaded == NULL) { fprintf(stderr, "ERR_REVIEW_SIZE_LIMIT\n"); return 2; }
            cnt = (const char *)loaded;
        } else { clen = strlen(cnt); }
        mnai_buf_t b; mnai_buf_init(&b); int rc = mnai_op_stage_ex(rel, cnt, clen, dry, inc_diff, do_ckpt, exp_base, exp_base != NULL, &b);
        free(loaded);
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
        mnai_buf_free(&b); fprintf(stderr, "%s\n", mnai_edit_error(rc)); return 2;
    }
    if (strcmp(c, "diff") == 0) {
        const char *rel = NULL, *cmp_base = NULL, *cmp_tgt = NULL;
        uint64_t max_bytes = 0ULL; bool compact = false;
        for (int k = 2; k < argc; ++k) {
            if (strcmp(argv[k], "--max-bytes") == 0 && max_bytes == 0ULL && k + 1 < argc) {
                if (!mnai_parse_u64(argv[++k], &max_bytes) || max_bytes < (uint64_t)MNAI_MIN_MAX_BYTES) { fprintf(stderr, "ERR_ARGS: max_bytes must be >= 256\n"); return 2; }
            } else if (strcmp(argv[k], "--compact") == 0 && !compact) { compact = true; }
            else if (strcmp(argv[k], "--compare") == 0 && cmp_base == NULL && k + 2 < argc) {
                cmp_base = argv[++k]; cmp_tgt = argv[++k];
            } else if (argv[k][0] == '-' || rel != NULL) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
            else { rel = argv[k]; }
        }
        size_t clamped_mb = (max_bytes > (uint64_t)MNAI_MAX_DIAG_BYTES) ? MNAI_MAX_DIAG_BYTES : (size_t)max_bytes;
        if (cmp_base != NULL) {
            if (mnai_is_path_denied(cmp_base) || mnai_is_internal_rel(cmp_base) || mnai_is_path_denied(cmp_tgt) || mnai_is_internal_rel(cmp_tgt)) { fprintf(stderr, "DENY\n"); return 2; }
            errno = 0; size_t n1 = 0U, n2 = 0U;
            uint8_t *b1 = mnai_raw_read_nofollow(cmp_base, MNAI_MAX_REVIEW_BYTES + 1U, &n1);
            uint8_t *b2 = (b1 != NULL) ? mnai_raw_read_nofollow(cmp_tgt, MNAI_MAX_REVIEW_BYTES + 1U, &n2) : NULL;
            if (b1 == NULL || b2 == NULL) {
                free(b1); free(b2);
                if (errno == EFBIG) {
                    printf("{\"status\":\"abstain\",\"reason\":\"target exceeds maximum review size\",\"maxReviewTargetBytes\":%u,\"doNotRetryShell\":true}\n", MNAI_MAX_REVIEW_BYTES);
                    return 0;
                }
                fprintf(stderr, "ERR_BASE_UNAVAILABLE\n"); return 1;
            }
            mnai_buf_t b; mnai_buf_init(&b);
            size_t mb = (max_bytes > 0ULL) ? clamped_mb : MNAI_MAX_READ_BYTES;
            int rc = mnai_op_compact_edit_review(rel != NULL ? rel : cmp_base, (const char *)b1, n1, (const char *)b2, n2, mb, &b);
            free(b1); free(b2);
            if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
            mnai_buf_free(&b); fprintf(stderr, "DENY\n"); return 1;
        }
        if (rel == NULL) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        mnai_buf_t b; mnai_buf_init(&b); int rc = mnai_op_diff_ex(rel, clamped_mb, compact, &b);
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
        mnai_buf_free(&b); fprintf(stderr, "%s\n", mnai_edit_error(rc)); return (rc == -2) ? 2 : 1;
    }
    if (strcmp(c, "diagnostics") == 0 || strcmp(c, "diag") == 0) {
        bool use_stdin = false, do_expand = false, raw_out = false;
        const char *path = NULL, *exp_sha = NULL, *dfmt = "auto", *dsev = NULL, *dcode = NULL, *dfglob = NULL;
        uint64_t dlim = 0ULL;
        for (int k = 2; k < argc; ++k) {
            if (strcmp(argv[k], "--stdin") == 0 && !use_stdin) { use_stdin = true; }
            else if (strcmp(argv[k], "--expand") == 0 && !do_expand) { do_expand = true; }
            else if (strcmp(argv[k], "--raw") == 0 && !raw_out) { raw_out = true; }
            else if (strcmp(argv[k], "--sha256") == 0 && exp_sha == NULL && k + 1 < argc) { exp_sha = argv[++k]; }
            else if (strcmp(argv[k], "--format") == 0 && k + 1 < argc) { dfmt = argv[++k]; }
            else if (strcmp(argv[k], "--severity") == 0 && dsev == NULL && k + 1 < argc) { dsev = argv[++k]; }
            else if (strcmp(argv[k], "--code") == 0 && dcode == NULL && k + 1 < argc) { dcode = argv[++k]; }
            else if ((strcmp(argv[k], "--file-glob") == 0 || strcmp(argv[k], "--glob") == 0) && dfglob == NULL && k + 1 < argc) { dfglob = argv[++k]; }
            else if (strcmp(argv[k], "--limit") == 0 && dlim == 0ULL && k + 1 < argc) {
                if (!mnai_parse_u64(argv[++k], &dlim) || dlim == 0ULL || dlim > 200ULL) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
            }
            else if (argv[k][0] == '-' || path != NULL) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
            else { path = argv[k]; }
        }
        if ((path == NULL && !use_stdin) || (do_expand && exp_sha == NULL)) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        size_t sn = 0U; uint8_t *raw = NULL;
        if (use_stdin) {
            mnai_set_binary_stdio(true, true);
            raw = mnai_read_stdin_bounded(MNAI_MAX_DIAG_BYTES, &sn);
            if (raw == NULL) { fprintf(stderr, "ERR_DIAG_INPUT\n"); return 2; }
        } else {
            if (mnai_is_path_denied(path) || mnai_is_internal_rel(path)) { fprintf(stderr, "DENY\n"); return 2; }
            raw = mnai_raw_read_nofollow(path, MNAI_MAX_DIAG_BYTES, &sn);
            if (raw == NULL) { fprintf(stderr, "ERR_DIAG_INPUT\n"); return 1; }
        }
        mnai_buf_t b; mnai_buf_init(&b);
        int rc = 0;
        if (do_expand) {
            mnai_buf_t rec; mnai_buf_init(&rec);
            rc = mnai_op_diag_expand_raw((const char *)raw, sn, exp_sha, &rec);
            free(raw);
            if (rc == 0) {
                if (raw_out) {
                    mnai_set_binary_stdio(true, true);
                    bool wok = (fwrite(rec.d != NULL ? rec.d : "", 1U, rec.n, stdout) == rec.n && fflush(stdout) == 0);
                    mnai_buf_free(&rec); mnai_buf_free(&b); return wok ? 0 : 1;
                }
                mnai_buf_puts(&b, "{\"status\":\"ALLOW\",\"sha256\":\""); mnai_buf_puts(&b, exp_sha);
                mnai_buf_puts(&b, "\",\"bytes\":"); mnai_buf_u64(&b, (uint64_t)rec.n);
                mnai_buf_puts(&b, ",\"content\":\""); mnai_buf_json_esc(&b, rec.d != NULL ? rec.d : "", rec.n);
                mnai_buf_puts(&b, "\"}");
            }
            mnai_buf_free(&rec);
        } else {
            rc = mnai_op_diag_summarize_ex((const char *)raw, sn, dfmt, dsev, dcode, dfglob, dlim, &b);
            free(raw);
        }
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
        mnai_buf_free(&b); fprintf(stderr, "ERR_DIAG\n"); return (rc == -2) ? 2 : 1;
    }
    if (strcmp(c, "sanitizer") == 0 || strcmp(c, "reduce-trace") == 0) {
        bool use_stdin = false; const char *path = NULL;
        for (int k = 2; k < argc; ++k) {
            if (strcmp(argv[k], "--stdin") == 0 && !use_stdin) { use_stdin = true; }
            else if (argv[k][0] == '-' || path != NULL) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
            else { path = argv[k]; }
        }
        if (path == NULL && !use_stdin) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        size_t sn = 0U; uint8_t *raw = NULL;
        if (use_stdin) {
            mnai_set_binary_stdio(true, false);
            raw = mnai_read_stdin_bounded(MNAI_MAX_DIAG_BYTES, &sn);
            if (raw == NULL) { fprintf(stderr, "ERR_SANITIZER_INPUT\n"); return 2; }
        } else {
            if (mnai_is_path_denied(path) || mnai_is_internal_rel(path)) { fprintf(stderr, "DENY\n"); return 2; }
            raw = mnai_raw_read_nofollow(path, MNAI_MAX_DIAG_BYTES, &sn);
            if (raw == NULL) { fprintf(stderr, "ERR_SANITIZER_INPUT\n"); return 1; }
        }
        mnai_buf_t b; mnai_buf_init(&b);
        int rc = mnai_op_sanitizer_summarize((const char *)raw, sn, &b);
        free(raw);
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
        mnai_buf_free(&b); fprintf(stderr, "ERR_SANITIZER\n"); return (rc == -2) ? 2 : 1;
    }
    if (strcmp(c, "guard") == 0) {
        bool as_json = argc >= 4 && strcmp(argv[2], "--json") == 0;
        if (!as_json && argc != 3) { return 2; }
        if (as_json && (argc - 3) > (int)MNAI_MAX_BATCH_ITEMS) { return 2; }
        mnai_buf_t b; mnai_buf_init(&b); int gex = 2; int rc = -2;
        if (as_json && argc > 4) {
            rc = mnai_op_guard_batch((const char *const *)(argv + 3), (size_t)(argc - 3), &b, &gex);
        } else {
            rc = mnai_op_guard(argv[as_json ? 3 : 2], &b, &gex);
        }
        if (as_json) {
            if (rc == 0 && b.d && !b.bad) { printf("%s\n", b.d); } else { gex = rc == -1 ? 1 : 2; }
            mnai_buf_free(&b); return gex;
        }
        mnai_buf_free(&b);
        if (rc == -1) { fprintf(stderr, "ERR_NOT_FOUND\n"); return 1; }
        printf("%s\n", (gex == 0) ? "CLEAN" : "BLOCKED");
        return gex;
    }
    if (strcmp(c, "checkpoint") == 0 && (argc == 2 || argv[2][0] == '-')) {
        const char *scope_dir = "", *exclude_seg = NULL; bool ignore_sym = false, saw_ws = false;
        for (int k = 2; k < argc; ++k) {
            if (strcmp(argv[k], "--workspace") == 0 && !saw_ws) { saw_ws = true; }
            else if (strcmp(argv[k], "--ignore-symlinks") == 0 && !ignore_sym) { ignore_sym = true; }
            else if (strcmp(argv[k], "--exclude") == 0 && exclude_seg == NULL && k + 1 < argc) { exclude_seg = argv[++k]; }
            else if (strcmp(argv[k], "--scope") == 0 && scope_dir[0] == '\0' && k + 1 < argc) { scope_dir = argv[++k]; }
            else { return 2; }
        }
        mnai_buf_t b, eb; mnai_buf_init(&b); mnai_buf_init(&eb);
        int rc = mnai_op_checkpoint_ex(scope_dir, exclude_seg, ignore_sym, &b, &eb);
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); mnai_buf_free(&eb); return 0; }
        mnai_buf_free(&b);
        if (eb.d != NULL && eb.n > 0U) {
            fprintf(stderr, "%s\n", eb.d);
        } else {
            fprintf(stderr, "%s\n", (rc == MNAI_CLEANUP_ERR) ? mnai_edit_error(rc) : "ERR_INCOMPLETE_OR_UNSTABLE_CHECKPOINT");
        }
        mnai_buf_free(&eb); return (rc == -2) ? 2 : 1;
    }
    if (strcmp(c, "fold") == 0 || strcmp(c, "checkpoint") == 0) {
        mnai_set_binary_stdio(true, false);
        if (argc < 3 || argc > 4 || argv[2][0] == '-' || (argc == 4 && argv[3][0] == '-')) { return 2; }
        size_t n = 0U, pn = 0U; bool cp = strcmp(c, "checkpoint") == 0; uint8_t *in = cp ? NULL : mnai_read_file(argv[2], &n), *pk = NULL;
        const uint8_t *src = cp ? (const uint8_t *)argv[2] : in; char hx[65];
        if (cp) { n = strlen(argv[2]); } else if (in == NULL) { return 1; }
        if (mnai_has_secret_prefix((const char *)src, n)) { free(in); return 1; }
        const char *outp = argc > 3 ? argv[3] : "store.bin";
        int rc = (mnai_store_pack(src, n, &pk, &pn) == 0 && mnai_write_file(outp, pk, pn) == 0) ? 0 : 1;
        if (rc == 0) { mnai_sha256_hex(src, n, hx); printf("%s\n", hx); }
        free(pk); free(in); return rc;
    }
    if (strcmp(c, "unfold") == 0 || strcmp(c, "resume") == 0 || strcmp(c, "decode") == 0) {
        if (argc < 3 || argc > 4 || argv[2][0] == '-' || (argc == 4 && argv[3][0] == '-')) { return 2; }
        mnai_set_binary_stdio(true, true);
        size_t rn = 0U, pn = 0U; const uint8_t *pay = NULL; uint8_t *raw = (mnai_is_path_denied(argv[2]) || mnai_is_internal_rel(argv[2])) ? NULL :
            mnai_raw_read_nofollow(argv[2], MNAI_PAYLOAD_MAX + 40U, &rn);
        if (raw == NULL || mnai_store_unpack(raw, rn, &pay, &pn) != 0) { free(raw); return 1; }
        if (mnai_has_secret_prefix((const char *)pay, pn)) { free(raw); return 2; }
        int rc = (argc > 3) ? mnai_write_file(argv[3], pay, pn) : ((fwrite(pay, 1U, pn, stdout) == pn) ? 0 : 1); fflush(stdout); free(raw); return rc;
    }
    if (strcmp(c, "code_slice") == 0 || strcmp(c, "code-slice") == 0 || strcmp(c, "transcript_slice") == 0 || strcmp(c, "transcript-slice") == 0) {
        uint64_t first = 0ULL, last = 0ULL;
        if (argc != 5 || !mnai_parse_u64(argv[3], &first) || !mnai_parse_u64(argv[4], &last) || first == 0ULL || last < first) {
            fprintf(stderr, "EXPECTED_FILE_FIRST_LAST\n"); return 2;
        }
        const char *path = argv[2];
        if (mnai_is_path_denied(path) || mnai_is_internal_rel(path) || mnai_has_symlink(path)) { return 2; }
        size_t n = 0U;
        uint8_t *raw = mnai_raw_read_nofollow(path, 16U * 1024U * 1024U, &n);
        if (raw == NULL) { fprintf(stderr, "UNREADABLE_OR_OVERSIZED\n"); return 1; }
        if (memchr(raw, 0, n) != NULL || !mnai_utf8_ok(raw, n)) { free(raw); fprintf(stderr, "INVALID_TEXT\n"); return 1; }
        size_t start = 0U, end = 0U;
        uint64_t line = 0ULL;
        while (end < n && line < last) {
            ++line;
            if (line == first) { start = end; }
            while (end < n && raw[end] != '\n') { ++end; }
            if (end < n) { ++end; }
        }
        if (line != last) { free(raw); fprintf(stderr, "INCOMPLETE_RANGE\n"); return 1; }
        size_t count = end - start;
        if (count > MNAI_MAX_READ_BYTES) { free(raw); fprintf(stderr, "NARROW_RANGE\n"); return 1; }
        if (mnai_has_secret_prefix((const char *)raw, n)) { free(raw); fprintf(stderr, "BLOCKED\n"); return 2; }
        mnai_set_binary_stdio(true, true);
        bool ok = fwrite(raw + start, 1U, count, stdout) == count && fflush(stdout) == 0;
        free(raw); return ok ? 0 : 1;
    }
    if (strcmp(c, "clean") == 0) {
        if (argc != 3) { return 2; }
        mnai_set_binary_stdio(true, true);
        size_t n = 0U; uint8_t *b = mnai_read_file(argv[2], &n);
        if (b == NULL) { return 1; }
        size_t len = 0U;
        for (size_t i = 0U; i < n; ++i) {
            if (b[i] == '\r' && i + 1U < n && b[i + 1U] == '\n') { continue; }
            b[len++] = b[i];
        }
        if (memchr(b, 0, len) || !mnai_utf8_ok(b, len) || mnai_has_secret_prefix((const char *)b, len)) { free(b); return 2; }
        bool ok = fwrite(b, 1U, len, stdout) == len && fflush(stdout) == 0;
        free(b); return ok ? 0 : 1;
    }
    if (strcmp(c, "diff_slice") == 0 || strcmp(c, "diff-slice") == 0) {
        size_t n1 = 0U, n2 = 0U; uint8_t *b1 = (argc > 3) ? mnai_read_file(argv[2], &n1) : NULL, *b2 = (argc > 3) ? mnai_read_file(argv[3], &n2) : NULL;
        if (b1 == NULL || b2 == NULL) { free(b1); free(b2); return 1; }
        printf("%s\n", (n1 == n2 && memcmp(b1, b2, n1) == 0) ? "DIFF_CLEAN" : "DIFF_CHANGED"); free(b1); free(b2); return 0;
    }
    if (strcmp(c, "plan") == 0 || strcmp(c, "stepback") == 0 || strcmp(c, "session") == 0 || strcmp(c, "compact_hook") == 0 || strcmp(c, "compact-hook") == 0) { fprintf(stderr, "UNSUPPORTED_COMMAND\n"); return 2; }
    fprintf(stderr, "UNKNOWN_CMD\n"); return 2;
}
