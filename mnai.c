/* SPDX-License-Identifier: Apache-2.0 */
#ifdef _WIN32
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS 1
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#else
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE 1
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#endif
#include "mnai.h"
#include <errno.h>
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
static HANDLE mnai_win_open_reg_nofollow(const char *p, uint64_t max_sz, uint64_t *out_sz) {
    if (mnai_has_symlink(p)) { return INVALID_HANDLE_VALUE; }
    wchar_t wp[1024];
    if (!mnai_u8_to_w(p, wp, 1024U)) { return INVALID_HANDLE_VALUE; }
    HANDLE h = CreateFileW(wp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) { return INVALID_HANDLE_VALUE; }
    if (GetFileType(h) != FILE_TYPE_DISK) { CloseHandle(h); return INVALID_HANDLE_VALUE; }
    BY_HANDLE_FILE_INFORMATION fi;
    if (!GetFileInformationByHandle(h, &fi) ||
        (fi.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) != 0) {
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
        CloseHandle(h); return INVALID_HANDLE_VALUE;
    }
    char rel_fin[4096];
    if (!mnai_w_to_u8(wfin + rlen + 1U, rel_fin, sizeof(rel_fin)) || mnai_is_secret_path(rel_fin)) {
        CloseHandle(h); return INVALID_HANDLE_VALUE;
    }
    LARGE_INTEGER li;
    if (!GetFileSizeEx(h, &li) || li.QuadPart < 0) { CloseHandle(h); return INVALID_HANDLE_VALUE; }
    if ((uint64_t)li.QuadPart > max_sz) { CloseHandle(h); errno = EFBIG; return INVALID_HANDLE_VALUE; }
    *out_sz = (uint64_t)li.QuadPart;
    return h;
}
#else
static int mnai_open_rel_nofollow(const char *rel, int flags) {
    if (rel == NULL || rel[0] == '\0' || rel[0] == '/') { return -1; }
    int dirfd = AT_FDCWD;
    const char *p = rel;
    for (;;) {
        const char *slash = strchr(p, '/');
        if (slash == NULL) {
            if (p[0] == '\0' || strcmp(p, ".") == 0 || strcmp(p, "..") == 0) {
                if (dirfd != AT_FDCWD) { close(dirfd); }
                return -1;
            }
            int fd = openat(dirfd, p, flags | O_NOFOLLOW);
            if (dirfd != AT_FDCWD) { close(dirfd); }
            return fd;
        }
        size_t slen = (size_t)(slash - p);
        if (slen == 0U || slen >= 256U || (slen == 1U && p[0] == '.') || (slen == 2U && p[0] == '.' && p[1] == '.')) {
            if (dirfd != AT_FDCWD) { close(dirfd); }
            return -1;
        }
        char seg[256];
        memcpy(seg, p, slen); seg[slen] = '\0';
        int dflags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW;
#ifdef O_CLOEXEC
        dflags |= O_CLOEXEC;
#endif
        int nextfd = openat(dirfd, seg, dflags);
        if (dirfd != AT_FDCWD) { close(dirfd); }
        if (nextfd < 0) { return -1; }
        dirfd = nextfd;
        p = slash + 1;
    }
}
#endif
static uint8_t *mnai_raw_read_nofollow(const char *p, size_t max_sz, size_t *out_n) {
    if (mnai_has_symlink(p)) { return NULL; }
#ifdef _WIN32
    uint64_t sz64 = 0ULL;
    HANDLE h = mnai_win_open_reg_nofollow(p, (uint64_t)max_sz, &sz64);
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
    int fd = mnai_open_rel_nofollow(p, O_RDONLY | O_NONBLOCK);
    if (fd < 0) { return NULL; }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) { close(fd); return NULL; }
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
    (void)DeleteFileW(wtmp);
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
        if (!replace && link(tmp, p) == 0) { (void)unlink(tmp); return 0; }
    }
    (void)unlink(tmp);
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
static bool mnai_stage_decode_leaf(const char *leaf, char out_rel[256]) {
    size_t n = strlen(leaf);
    if (n < 7U || strncmp(leaf, "s_", 2U) != 0 || strcmp(leaf + n - 4U, ".stg") != 0) { return false; }
    size_t o = 0U;
    for (size_t i = 2U; i < n - 4U;) {
        if (o + 1U >= 256U) { return false; }
        if (leaf[i] == '%') {
            if (i + 2U >= n - 4U) { return false; }
            int hi = mnai_hex_val(leaf[i + 1U]), lo = mnai_hex_val(leaf[i + 2U]);
            if (hi < 0 || lo < 0) { return false; }
            out_rel[o++] = (char)((hi << 4) | lo); i += 3U;
        } else { out_rel[o++] = leaf[i++]; }
    }
    out_rel[o] = '\0';
    return o > 0U && !mnai_is_path_denied(out_rel);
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
    if (l->n == l->c) {
        size_t nc = (l->c == 0U) ? 16U : l->c * 2U;
        char **nv = (char **)realloc(l->v, nc * sizeof(char *));
        if (nv == NULL) { return false; }
        l->v = nv; l->c = nc;
    }
    char *cp = mnai_strdup(s);
    if (cp == NULL) { return false; }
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
    char *s;
    size_t n;
    mnai_jval_t **items;
    char **keys;
    size_t cap;
};

static void mnai_jval_free(mnai_jval_t *v) {
    if (v == NULL) { return; }
    if (v->type == MNAI_JSTR || v->type == MNAI_JNUM) {
        free(v->s);
    } else if (v->type == MNAI_JARR) {
        for (size_t i = 0U; i < v->n; ++i) { mnai_jval_free(v->items[i]); }
        free(v->items);
    } else if (v->type == MNAI_JOBJ) {
        for (size_t i = 0U; i < v->n; ++i) { free(v->keys[i]); mnai_jval_free(v->items[i]); }
        free(v->keys);
        free(v->items);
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
        obj->cap = nc;
    }
    obj->keys[obj->n] = key;
    obj->items[obj->n] = val;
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
static bool mnai_jval_has_secret(const mnai_jval_t *v) {
    if (v == NULL) { return false; }
    if (v->type == MNAI_JSTR) { return mnai_has_secret_prefix(v->s, v->n); }
    if (v->type == MNAI_JARR) {
        for (size_t i = 0U; i < v->n; ++i) { if (mnai_jval_has_secret(v->items[i])) { return true; } }
    } else if (v->type == MNAI_JOBJ) {
        for (size_t i = 0U; i < v->n; ++i) {
            if (mnai_has_secret_prefix(v->keys[i], strlen(v->keys[i])) || mnai_jval_has_secret(v->items[i])) { return true; }
        }
    }
    return false;
}
static bool mnai_jval_pem_step(const mnai_jval_t *v, bool was_open) {
    bool open = was_open;
    if (v == NULL) { return open; }
    if (v->type == MNAI_JSTR) { return mnai_pem_line_leaves_open(v->s, v->n, open); }
    if (v->type == MNAI_JARR) {
        for (size_t i = 0U; i < v->n; ++i) { open = mnai_jval_pem_step(v->items[i], open); }
    } else if (v->type == MNAI_JOBJ) {
        for (size_t i = 0U; i < v->n; ++i) {
            open = mnai_pem_line_leaves_open(v->keys[i], strlen(v->keys[i]), open);
            open = mnai_jval_pem_step(v->items[i], open);
        }
    }
    return open;
}
static void mnai_jval_write_json_ex(const mnai_jval_t *v, mnai_buf_t *out, bool redact, bool force_pem_red, bool *was_red, mnai_sec_info_t *sec_info) {
    if (v == NULL || v->type == MNAI_JNULL) { mnai_buf_puts(out, "null"); return; }
    if (v->type == MNAI_JBOOL) { mnai_buf_puts(out, v->b ? "true" : "false"); return; }
    if (v->type == MNAI_JNUM) { mnai_buf_put(out, v->s, v->n); return; }
    if (v->type == MNAI_JSTR) {
        mnai_buf_putc(out, '"');
        if (redact) {
            unsigned int k = mnai_secret_kinds_in(v->s, v->n);
            if (force_pem_red) { k |= MNAI_SEC_PEM; }
            if (k != 0U) {
                if (was_red != NULL) { *was_red = true; }
                mnai_sec_note_line(sec_info, k, 0ULL);
                mnai_buf_puts(out, "[REDACTED]");
                mnai_buf_putc(out, '"');
                return;
            }
        }
        mnai_buf_json_esc(out, v->s, v->n);
        mnai_buf_putc(out, '"');
        return;
    }
    if (v->type == MNAI_JARR) {
        mnai_buf_putc(out, '[');
        for (size_t i = 0U; i < v->n; ++i) {
            if (i > 0U) { mnai_buf_putc(out, ','); }
            mnai_jval_write_json_ex(v->items[i], out, redact, force_pem_red, was_red, sec_info);
        }
        mnai_buf_putc(out, ']');
        return;
    }
    if (v->type == MNAI_JOBJ) {
        mnai_buf_putc(out, '{');
        for (size_t i = 0U; i < v->n; ++i) {
            if (i > 0U) { mnai_buf_putc(out, ','); }
            mnai_buf_putc(out, '"');
            size_t kn = strlen(v->keys[i]);
            unsigned int kk = redact ? mnai_secret_kinds_in(v->keys[i], kn) : 0U;
            if (kk != 0U) {
                if (was_red != NULL) { *was_red = true; }
                mnai_sec_note_line(sec_info, kk, 0ULL);
                mnai_buf_puts(out, "[REDACTED]");
            } else {
                mnai_buf_json_esc(out, v->keys[i], kn);
            }
            mnai_buf_puts(out, "\":");
            mnai_jval_write_json_ex(v->items[i], out, redact, force_pem_red, was_red, sec_info);
        }
        mnai_buf_putc(out, '}');
    }
}
static void mnai_jval_scalar_str(const mnai_jval_t *v, mnai_buf_t *out) {
    if (v == NULL || v->type == MNAI_JNULL) { mnai_buf_puts(out, "null"); return; }
    if (v->type == MNAI_JBOOL) { mnai_buf_puts(out, v->b ? "true" : "false"); return; }
    if (v->type == MNAI_JNUM || v->type == MNAI_JSTR) { mnai_buf_put(out, v->s, v->n); return; }
    mnai_jval_write_json_ex(v, out, false, false, NULL, NULL);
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
    uint8_t *raw = mnai_raw_read_nofollow(rel, max_raw, &n);
    if (raw == NULL) { return errno == EFBIG ? -15 : -1; }
    if (memchr(raw, 0, n) != NULL || !mnai_utf8_ok(raw, n)) { free(raw); return -1; }
    char hx[65]; mnai_sha256_hex(raw, n, hx);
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
        mnai_buf_puts(jb, ",\"sha256\":\""); mnai_buf_puts(jb, hx); mnai_buf_puts(jb, "\"}");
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
        } else if (total_lines < eff_start) {
            size_t bn = lbytes; while (bn > 0U && (raw[pos + bn - 1U] == '\n' || raw[pos + bn - 1U] == '\r')) { --bn; }
            in_pem = mnai_pem_line_leaves_open((const char *)raw + pos, bn, in_pem);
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
    mnai_buf_puts(jb, ",\"sha256\":\""); mnai_buf_puts(jb, hx); mnai_buf_puts(jb, "\"}");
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
    for (size_t i = 0U; i < n_reqs; ++i) {
        if (reqs[i].path == NULL || mnai_is_path_denied(reqs[i].path) || mnai_is_internal_rel(reqs[i].path) || mnai_has_symlink(reqs[i].path)) {
            return -2;
        }
        uint64_t es = (reqs[i].start_line > 0ULL) ? reqs[i].start_line : 1ULL;
        if ((reqs[i].start_line > 0ULL || reqs[i].end_line > 0ULL) && reqs[i].end_line > 0ULL && reqs[i].end_line < es) {
            return -2;
        }
    }
    mnai_buf_t items; mnai_buf_init(&items);
    size_t used_budget = 0U, ok_cnt = 0U, err_cnt = 0U;
    bool truncated = false, any_red = false;
    for (size_t i = 0U; i < n_reqs; ++i) {
        if (i > 0U) { mnai_buf_putc(&items, ','); }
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
        if (rc == 0 && !one.bad) {
            if (items.n + one.n + 512U > MNAI_MAX_READ_BYTES && i > 0U) {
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
    size_t start = 0U;
    if (match_pos + match_len > 200U) { start = (match_pos > 48U) ? (match_pos - 48U) : 0U; }
    while (start < match_pos && ((unsigned char)s[start] & 0xC0U) == 0x80U) { ++start; }
    size_t last = start + 200U;
    if (last < match_pos + match_len) { last = match_pos + match_len; }
    if (last > n) { last = n; }
    while (last < n && ((unsigned char)s[last] & 0xC0U) == 0x80U) { --last; }
    size_t slen = last - start;
    char *cp = mnai_strndup(s + start, slen);
    if (out_len != NULL) { *out_len = (cp != NULL) ? slen : 0U; }
    return cp;
}

typedef struct {
    const char *const *pats;
    const size_t *plens;
    size_t n_pats;
    bool count_only;
    unsigned int ctx_lines;
    uint64_t skip;
    size_t base_total;
    size_t base_count;
    size_t *pat_counts;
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
static bool mnai_search_proc_line_ex(const char *ldata, size_t llen, mnai_sctx_t *sc, bool *in_pem, size_t *line_no, size_t *ftotal, mnai_fhit_t *fhits, size_t *fhit_n) {
    if (llen > 0U && ldata[llen - 1U] == '\r') { --llen; }
    ++(*line_no);
    const char *txt = ldata;
    size_t tlen = llen;
    if (*in_pem || mnai_line_may_have_secret(ldata, llen)) {
        sc->red_scratch.n = 0U;
        if (sc->red_scratch.d != NULL) { sc->red_scratch.d[0] = '\0'; }
        bool masked = false;
        mnai_redact_line_ex(ldata, llen, (uint64_t)(*line_no), in_pem, &masked, NULL, &sc->red_scratch);
        if (sc->red_scratch.bad) { return false; }
        txt = (sc->red_scratch.d != NULL) ? sc->red_scratch.d : "";
        tlen = sc->red_scratch.n;
    }
    /* Append trailing context to any prior captured hits within ctx_lines. */
    if (!sc->count_only && sc->ctx_lines > 0U && *fhit_n > 0U) {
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
    const char *first_hit = NULL;
    size_t first_pat = 0U;
    bool any_match = false;
    for (size_t pi = 0U; pi < sc->n_pats; ++pi) {
        const char *hit = (tlen >= sc->plens[pi]) ? mnai_memmem(txt, tlen, sc->pats[pi], sc->plens[pi]) : NULL;
        if (hit != NULL) {
            if (sc->pat_counts != NULL) { ++sc->pat_counts[pi]; }
            if (!any_match) { any_match = true; first_hit = hit; first_pat = pi; }
            if (!sc->count_only && sc->pat_counts == NULL) { break; }
        }
    }
    if (any_match) {
        size_t gidx = sc->base_total + (*ftotal);
        ++(*ftotal);
        if (!sc->count_only && (uint64_t)gidx >= sc->skip && (sc->base_count + (*fhit_n)) < MNAI_MAX_SEARCH_HITS) {
            size_t slen = 0U;
            size_t mpos = (size_t)(first_hit - txt);
            char *cp = mnai_clip_utf8_line(txt, tlen, mpos, sc->plens[first_pat], &slen);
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
    if (!sc->count_only && sc->ctx_lines > 0U) {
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
static bool mnai_stream_search_file_ex(const char *path, mnai_sctx_t *sc, size_t *out_ftotal, mnai_fhit_t *fhits, size_t *out_fhit_n, char out_hx[65]) {
    *out_ftotal = 0U; *out_fhit_n = 0U;
    sc->ring_head = 0U; sc->ring_count = 0U;
    for (size_t ri = 0U; ri < MNAI_MAX_CONTEXT_LINES; ++ri) { free(sc->ring[ri]); sc->ring[ri] = NULL; }
    mnai_sfile_t sf;
    if (mnai_sopen(path, MNAI_MAX_SEARCH_BYTES, &sf) != 0) { return false; }
    uint8_t *chunk = (uint8_t *)malloc(65536U);
    if (chunk == NULL) { (void)mnai_sclose_ok(&sf); return false; }
    mnai_sha_ctx_t sha; mnai_sha_init(&sha);
    mnai_u8s_t u8s = {0U, 0U};
    mnai_buf_t lbuf; mnai_buf_init(&lbuf);
    bool in_pem = false, ok = true; size_t line_no = 0U;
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
                /* Zero-copy fast path for complete lines inside chunk. */
                char saved = (char)chunk[e];
                chunk[e] = '\0';
                if (!mnai_search_proc_line_ex((const char *)(chunk + pos), seg, sc, &in_pem, &line_no, out_ftotal, fhits, out_fhit_n)) {
                    chunk[e] = (uint8_t)saved; ok = false; break;
                }
                chunk[e] = (uint8_t)saved;
                pos = e + 1U;
            } else {
                if (seg > 0U) { mnai_buf_put(&lbuf, chunk + pos, seg); }
                if (lbuf.bad) { ok = false; break; }
                if (nl != NULL) {
                    if (!mnai_search_proc_line_ex(lbuf.d != NULL ? lbuf.d : "", lbuf.n, sc, &in_pem, &line_no, out_ftotal, fhits, out_fhit_n)) { ok = false; break; }
                    lbuf.n = 0U; if (lbuf.d != NULL) { lbuf.d[0] = '\0'; }
                    pos = e + 1U;
                } else { pos = e; }
            }
        }
        if (!ok) { break; }
    }
    if (ok && lbuf.n > 0U) {
        if (!mnai_search_proc_line_ex(lbuf.d, lbuf.n, sc, &in_pem, &line_no, out_ftotal, fhits, out_fhit_n)) { ok = false; }
    }
    bool closed_ok = mnai_sclose_ok(&sf);
    free(chunk); mnai_buf_free(&lbuf);
    for (size_t ri = 0U; ri < MNAI_MAX_CONTEXT_LINES; ++ri) { free(sc->ring[ri]); sc->ring[ri] = NULL; }
    if (!ok || !closed_ok || u8s.need != 0U) {
        for (size_t k = 0U; k < *out_fhit_n; ++k) { mnai_fhit_free(&fhits[k]); }
        *out_fhit_n = 0U; *out_ftotal = 0U; return false;
    }
    mnai_sha_final_hex(&sha, out_hx); return true;
}
static int mnai_search_ex(const char *const *pats, size_t n_pats, const char *rel_dir, const char *cursor, bool compact, bool count_only, bool include_total_count, unsigned int ctx_lines, mnai_buf_t *jb) {
    uint64_t skip = 0ULL;
    if (ctx_lines > MNAI_MAX_CONTEXT_LINES || n_pats == 0U || n_pats > MNAI_MAX_BATCH_ITEMS) { return -2; }
    if (cursor != NULL) {
        if (count_only || strlen(cursor) < 66U || cursor[64] != ':' || !mnai_parse_u64(cursor + 65, &skip) || skip == 0ULL) { return -2; }
    }
    size_t plens[MNAI_MAX_BATCH_ITEMS];
    for (size_t pi = 0U; pi < n_pats; ++pi) {
        size_t pl = (pats[pi] != NULL) ? strlen(pats[pi]) : 0U;
        if (pl == 0U || pl > 256U || mnai_has_secret_prefix(pats[pi], pl)) { return -2; }
        plens[pi] = pl;
    }
    char norm_dir[256] = {0}; bool is_single = false;
    if (mnai_norm_scope_path(rel_dir, norm_dir, &is_single) != 0) { return -2; }
    mnai_slist_t files = {0}; mnai_coverage_t coverage = {0};
    if (is_single) { if (!mnai_slist_push(&files, norm_dir)) { return -1; } }
    else { mnai_collect_ws_files(norm_dir, 0U, &files, &coverage, NULL); }
    if (files.n > 1U) { qsort(files.v, files.n, sizeof(char *), mnai_cmp_cstr); }

    mnai_buf_t hits, identity, fcounts;
    mnai_buf_init(&hits); mnai_buf_init(&identity); mnai_buf_init(&fcounts);
    for (size_t pi = 0U; pi < n_pats; ++pi) { mnai_buf_put(&identity, pats[pi], plens[pi] + 1U); }
    mnai_buf_put(&identity, norm_dir, strlen(norm_dir) + 1U);
    if (ctx_lines > 0U) { mnai_buf_puts(&identity, "ctx="); mnai_buf_u64(&identity, (uint64_t)ctx_lines); mnai_buf_putc(&identity, '\0'); }

    size_t pat_counts[MNAI_MAX_BATCH_ITEMS] = {0};
    mnai_sctx_t sc; memset(&sc, 0, sizeof(sc));
    sc.pats = pats; sc.plens = plens; sc.n_pats = n_pats;
    sc.count_only = count_only; sc.ctx_lines = ctx_lines; sc.skip = skip;
    sc.pat_counts = (n_pats > 1U || count_only) ? pat_counts : NULL;
    mnai_buf_init(&sc.red_scratch);

    size_t count = 0U, total = 0U, omitted = 0U, fgroups = 0U, matched_files = 0U, fcount_emitted = 0U;
    bool hit_byte_cap = false;
    for (size_t i = 0U; i < files.n; ++i) {
        const char *path = files.v[i];
        mnai_buf_put(&identity, path, strlen(path) + 1U);
        mnai_fhit_t fhits[MNAI_MAX_SEARCH_HITS]; size_t ftotal = 0U, fhit_n = 0U; char hx[65];
        sc.base_total = total;
        sc.base_count = hit_byte_cap ? MNAI_MAX_SEARCH_HITS : count;
        if (!mnai_stream_search_file_ex(path, &sc, &ftotal, fhits, &fhit_n, hx)) {
            mnai_buf_putc(&identity, '-'); ++omitted; continue;
        }
        mnai_buf_puts(&identity, hx);
        total += ftotal;
        if (ftotal > 0U) {
            ++matched_files;
            if ((count_only || include_total_count) && fcount_emitted < MNAI_MAX_LIST_ENTRIES) {
                if (fcount_emitted++) { mnai_buf_putc(&fcounts, ','); }
                mnai_buf_puts(&fcounts, "{\"path\":\""); mnai_buf_json_esc(&fcounts, path, strlen(path));
                mnai_buf_puts(&fcounts, "\",\"matches\":"); mnai_buf_u64(&fcounts, (uint64_t)ftotal);
                mnai_buf_putc(&fcounts, '}');
            }
        }
        if (!count_only && fhit_n > 0U) {
            size_t emitted_in_file = 0U;
            for (size_t k = 0U; k < fhit_n; ++k) {
                if (!hit_byte_cap) {
                    mnai_buf_t one; mnai_buf_init(&one);
                    if (compact) {
                        mnai_buf_puts(&one, "{\"line\":"); mnai_buf_u64(&one, (uint64_t)fhits[k].line);
                        if (n_pats > 1U) { mnai_buf_puts(&one, ",\"pattern\":\""); mnai_buf_json_esc(&one, pats[fhits[k].pat_idx], plens[fhits[k].pat_idx]); mnai_buf_putc(&one, '"'); }
                        mnai_buf_puts(&one, ",\"snippet\":\""); mnai_buf_json_esc(&one, fhits[k].snip, fhits[k].snlen); mnai_buf_putc(&one, '"');
                    } else {
                        mnai_buf_puts(&one, "{\"path\":\""); mnai_buf_json_esc(&one, path, strlen(path));
                        mnai_buf_puts(&one, "\",\"line\":"); mnai_buf_u64(&one, (uint64_t)fhits[k].line);
                        if (n_pats > 1U) { mnai_buf_puts(&one, ",\"pattern\":\""); mnai_buf_json_esc(&one, pats[fhits[k].pat_idx], plens[fhits[k].pat_idx]); mnai_buf_putc(&one, '"'); }
                        mnai_buf_puts(&one, ",\"sha256\":\""); mnai_buf_puts(&one, hx);
                        mnai_buf_puts(&one, "\",\"snippet\":\""); mnai_buf_json_esc(&one, fhits[k].snip, fhits[k].snlen); mnai_buf_putc(&one, '"');
                    }
                    if (ctx_lines > 0U) {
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
                    if (!one.bad && (hits.n + one.n + 1024U <= MNAI_MAX_READ_BYTES || count == 0U)) {
                        if (compact) {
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
            if (compact && emitted_in_file > 0U) { mnai_buf_puts(&hits, "]}"); }
        } else {
            for (size_t k = 0U; k < fhit_n; ++k) { mnai_fhit_free(&fhits[k]); }
        }
    }
    mnai_buf_free(&sc.red_scratch);

    size_t unavail_all = coverage.unavailable + coverage.symlinks;
    bool more = !count_only && (skip + (uint64_t)count < (uint64_t)total);
    bool incomplete = (omitted > 0U) || (coverage.depth > 0U) || (coverage.limit > 0U) || (unavail_all > 0U);
    char stats[256], snapshot[65], key[96];
    (void)snprintf(stats, sizeof(stats), ",\"scanned_files\":%zu,\"skipped_files\":%zu,\"depth_omissions\":%zu,\"limit_omissions\":%zu,\"unavailable_entries\":%zu", files.n - omitted, omitted, coverage.depth, coverage.limit, unavail_all);
    mnai_slist_free(&files);
    mnai_buf_puts(&identity, stats);
    if (identity.bad || hits.bad || fcounts.bad) { mnai_buf_free(&identity); mnai_buf_free(&hits); mnai_buf_free(&fcounts); return -1; }
    mnai_sha256_hex((const uint8_t *)identity.d, identity.n, snapshot); mnai_buf_free(&identity);
    mnai_page_key(snapshot, skip, key);
    if (cursor != NULL && (skip >= (uint64_t)total || strcmp(cursor, key) != 0)) { mnai_buf_free(&hits); mnai_buf_free(&fcounts); return -2; }

    if (count_only) {
        mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"count_only\":true,\"count\":"); mnai_buf_u64(jb, (uint64_t)total);
        mnai_buf_puts(jb, ",\"total_matches\":"); mnai_buf_u64(jb, (uint64_t)total);
        mnai_buf_puts(jb, ",\"matched_files\":"); mnai_buf_u64(jb, (uint64_t)matched_files);
        mnai_buf_puts(jb, ",\"file_counts\":["); mnai_buf_put(jb, fcounts.d, fcounts.n); mnai_buf_putc(jb, ']');
        if (matched_files > fcount_emitted) { mnai_buf_puts(jb, ",\"file_counts_truncated\":true"); }
        if (n_pats > 1U) {
            mnai_buf_puts(jb, ",\"pattern_counts\":{");
            for (size_t pi = 0U; pi < n_pats; ++pi) {
                if (pi > 0U) { mnai_buf_putc(jb, ','); }
                mnai_buf_putc(jb, '"'); mnai_buf_json_esc(jb, pats[pi], plens[pi]); mnai_buf_puts(jb, "\":");
                mnai_buf_u64(jb, (uint64_t)pat_counts[pi]);
            }
            mnai_buf_putc(jb, '}');
        }
        mnai_buf_free(&hits); mnai_buf_free(&fcounts);
    } else {
        mnai_buf_puts(jb, compact ? "{\"status\":\"ALLOW\",\"compact\":true,\"count\":" : "{\"status\":\"ALLOW\",\"count\":");
        mnai_buf_u64(jb, (uint64_t)count);
        mnai_buf_puts(jb, ",\"total_matches\":"); mnai_buf_u64(jb, (uint64_t)total);
        mnai_buf_puts(jb, ",\"matched_files\":"); mnai_buf_u64(jb, (uint64_t)matched_files);
        if (ctx_lines > 0U) { mnai_buf_puts(jb, ",\"context_lines\":"); mnai_buf_u64(jb, (uint64_t)ctx_lines); }
        mnai_buf_puts(jb, compact ? ",\"files\":[" : ",\"hits\":[");
        mnai_buf_put(jb, hits.d, hits.n); mnai_buf_free(&hits);
        mnai_buf_putc(jb, ']');
        if (include_total_count) {
            mnai_buf_puts(jb, ",\"file_counts\":["); mnai_buf_put(jb, fcounts.d, fcounts.n); mnai_buf_putc(jb, ']');
            if (matched_files > fcount_emitted) { mnai_buf_puts(jb, ",\"file_counts_truncated\":true"); }
        }
        mnai_buf_free(&fcounts);
        if (n_pats > 1U) {
            mnai_buf_puts(jb, ",\"pattern_counts\":{");
            for (size_t pi = 0U; pi < n_pats; ++pi) {
                if (pi > 0U) { mnai_buf_putc(jb, ','); }
                mnai_buf_putc(jb, '"'); mnai_buf_json_esc(jb, pats[pi], plens[pi]); mnai_buf_puts(jb, "\":");
                mnai_buf_u64(jb, (uint64_t)pat_counts[pi]);
            }
            mnai_buf_putc(jb, '}');
        }
    }
    mnai_buf_puts(jb, ",\"snapshot_sha256\":\""); mnai_buf_puts(jb, snapshot); mnai_buf_putc(jb, '"');
    mnai_buf_puts(jb, stats);
    mnai_buf_puts(jb, incomplete ? ",\"scan_complete\":false" : ",\"scan_complete\":true");
    mnai_buf_puts(jb, (incomplete || more) ? ",\"complete\":false" : ",\"complete\":true");
    if (more) {
        mnai_page_key(snapshot, skip + (uint64_t)count, key);
        mnai_buf_puts(jb, ",\"has_more\":true,\"next_cursor\":\""); mnai_buf_puts(jb, key); mnai_buf_putc(jb, '"');
        if (!incomplete) {
            mnai_buf_puts(jb, ",\"hint\":\"All workspace files were scanned (scan_complete:true; total_matches is exact). Pass next_cursor only if you need more hit snippets.\"");
        } else {
            mnai_buf_puts(jb, ",\"hint\":\"More matches available and some entries were omitted (see skipped_files/unavailable_entries); pass next_cursor or narrow path.\"");
        }
    } else {
        mnai_buf_puts(jb, ",\"has_more\":false");
        if (incomplete) {
            mnai_buf_puts(jb, ",\"hint\":\"Some entries were omitted (see skipped_files/unavailable_entries); narrow path to inspect.\"");
        }
    }
    mnai_buf_putc(jb, '}');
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
static int mnai_op_list(const char *rel_dir, const char *cursor, mnai_buf_t *jb) {
    uint64_t skip = 0ULL;
    if (cursor && (strlen(cursor) < 66U || cursor[64] != ':' || !mnai_parse_u64(cursor + 65, &skip) || skip == 0ULL || (skip % MNAI_MAX_LIST_ENTRIES) != 0ULL)) { return -2; }
    char norm_dir[256] = {0}; bool is_single = false;
    if (mnai_norm_scope_path(rel_dir, norm_dir, &is_single) != 0) { return -2; }
    mnai_slist_t files = {0}; mnai_coverage_t coverage = {0};
    if (is_single) { if (!mnai_slist_push(&files, norm_dir)) { return -1; } }
    else { mnai_collect_ws_files(norm_dir, 0U, &files, &coverage, NULL); }
    if (files.n > 1U) { qsort(files.v, files.n, sizeof(char *), mnai_cmp_cstr); }
    mnai_buf_t entries, identity;
    mnai_buf_init(&entries); mnai_buf_init(&identity);
    mnai_buf_puts(&identity, "list:"); mnai_buf_put(&identity, norm_dir, strlen(norm_dir) + 1U);
    size_t count = 0U, total = 0U, omitted = 0U;
    for (size_t i = 0U; i < files.n; ++i) {
        const char *path = files.v[i];
        mnai_buf_put(&identity, path, strlen(path) + 1U);
        uint64_t fbytes = 0ULL, flines = 0ULL; bool is_u8 = false; char hx[65];
        if (!mnai_stream_stat_file(path, &fbytes, &flines, &is_u8, hx)) {
            mnai_buf_putc(&identity, '-'); ++omitted; continue;
        }
        mnai_buf_puts(&identity, hx);
        if ((uint64_t)total >= skip && count < MNAI_MAX_LIST_ENTRIES) {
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
    bool more = (skip + (uint64_t)count) < (uint64_t)total, incomplete = omitted || coverage.depth || coverage.limit || unavail_all;
    char stats[256], snapshot[65], key[96];
    (void)snprintf(stats, sizeof(stats), ",\"scanned_files\":%zu,\"skipped_files\":%zu,\"depth_omissions\":%zu,\"limit_omissions\":%zu,\"unavailable_entries\":%zu", total, omitted, coverage.depth, coverage.limit, unavail_all);
    mnai_slist_free(&files);
    mnai_buf_puts(&identity, stats);
    if (identity.bad || entries.bad) { mnai_buf_free(&identity); mnai_buf_free(&entries); return -1; }
    mnai_sha256_hex((const uint8_t *)identity.d, identity.n, snapshot); mnai_buf_free(&identity);
    mnai_page_key(snapshot, skip, key);
    if (cursor && (skip >= (uint64_t)total || strcmp(cursor, key) != 0)) { mnai_buf_free(&entries); return -2; }
    mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"count\":"); mnai_buf_u64(jb, (uint64_t)count);
    mnai_buf_puts(jb, ",\"total_files\":"); mnai_buf_u64(jb, (uint64_t)total);
    mnai_buf_puts(jb, ",\"entries\":["); mnai_buf_put(jb, entries.d, entries.n); mnai_buf_free(&entries);
    mnai_buf_puts(jb, "],\"snapshot_sha256\":\""); mnai_buf_puts(jb, snapshot); mnai_buf_putc(jb, '"');
    mnai_buf_puts(jb, stats);
    mnai_buf_puts(jb, (incomplete || more) ? ",\"complete\":false" : ",\"complete\":true");
    if (more) {
        mnai_page_key(snapshot, skip + (uint64_t)count, key);
        mnai_buf_puts(jb, ",\"has_more\":true,\"next_cursor\":\""); mnai_buf_puts(jb, key); mnai_buf_putc(jb, '"');
        mnai_buf_puts(jb, ",\"hint\":\"More files available: pass next_cursor or narrow path.\"");
    } else {
        mnai_buf_puts(jb, ",\"has_more\":false");
        if (incomplete) { mnai_buf_puts(jb, ",\"hint\":\"Some entries were omitted; narrow path to inspect.\""); }
    }
    mnai_buf_putc(jb, '}');
    return jb->bad ? -1 : 0;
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

typedef struct {
    const char *field;
    const char *op;
    const char *value;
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
    uint64_t limit;
    bool has_limit;
    uint64_t offset;
    bool count_only;
    bool schema_only;
} mnai_qreq_t;

static void mnai_qabstain(mnai_buf_t *jb, const char *reason) {
    mnai_buf_puts(jb, "{\"status\":\"abstain\",\"reason\":\"");
    mnai_buf_json_esc(jb, reason, strlen(reason));
    mnai_buf_puts(jb, "\",\"doNotRetryShell\":true}");
}
static bool mnai_qop_valid(const char *op) {
    if (op == NULL) { return false; }
    return strcmp(op, "eq") == 0 || strcmp(op, "ne") == 0 || strcmp(op, "eq_ci") == 0 ||
           strcmp(op, "contains") == 0 || strcmp(op, "icontains") == 0 ||
           strcmp(op, "exact_contains") == 0 || strcmp(op, "starts_with") == 0 ||
           strcmp(op, "in") == 0;
}
static bool mnai_qmatch_str(const char *s, size_t sn, const mnai_qflt_t *f) {
    const char *t = (f->value != NULL) ? f->value : "";
    size_t tn = strlen(t);
    if (s == NULL) { return strcmp(f->op, "ne") == 0; }
    if (strcmp(f->op, "eq") == 0) { return sn == tn && (sn == 0U || memcmp(s, t, sn) == 0); }
    if (strcmp(f->op, "ne") == 0) { return !(sn == tn && (sn == 0U || memcmp(s, t, sn) == 0)); }
    if (strcmp(f->op, "eq_ci") == 0) { return mnai_seg_eq_ci(s, sn, t); }
    if (strcmp(f->op, "contains") == 0 || strcmp(f->op, "icontains") == 0) { return mnai_contains_ci(s, sn, t, tn); }
    if (strcmp(f->op, "exact_contains") == 0) {
        if (tn == 0U) { return true; }
        if (sn < tn) { return false; }
        for (size_t i = 0U; i + tn <= sn; ++i) { if (memcmp(s + i, t, tn) == 0) { return true; } }
        return false;
    }
    if (strcmp(f->op, "starts_with") == 0) { return sn >= tn && (tn == 0U || memcmp(s, t, tn) == 0); }
    if (strcmp(f->op, "in") == 0) {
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
static const mnai_jval_t *mnai_qlookup_jval(const mnai_jval_t *row, const char *field) {
    if (row == NULL || field == NULL || field[0] == '\0') { return NULL; }
    if (row->type == MNAI_JOBJ) {
        const mnai_jval_t *direct = mnai_jobj_get(row, field);
        if (direct != NULL) { return direct; }
    }
    const mnai_jval_t *cur = row;
    const char *p = field;
    while (*p != '\0') {
        const char *dot = strchr(p, '.');
        size_t slen = (dot != NULL) ? (size_t)(dot - p) : strlen(p);
        if (cur->type == MNAI_JOBJ) {
            const mnai_jval_t *next = NULL;
            for (size_t i = 0U; i < cur->n; ++i) {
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
static bool mnai_qmatch_redacted(const char *s, size_t sn, bool force_pem, const mnai_qflt_t *f) {
    if (s == NULL) { return mnai_qmatch_str(NULL, 0U, f); }
    if (force_pem || mnai_secret_kinds_in(s, sn) != 0U) {
        return mnai_qmatch_str("[REDACTED]", 10U, f);
    }
    return mnai_qmatch_str(s, sn, f);
}
static bool mnai_qmatch_jval(const mnai_jval_t *row, bool force_pem, const mnai_qflt_t *f) {
    const mnai_jval_t *v = mnai_qlookup_jval(row, f->field);
    if (v == NULL) { return strcmp(f->op, "ne") == 0; }
    if (force_pem || mnai_jval_has_secret(v)) {
        return mnai_qmatch_str("[REDACTED]", 10U, f);
    }
    mnai_buf_t sb; mnai_buf_init(&sb);
    mnai_jval_scalar_str(v, &sb);
    bool ok = !sb.bad && mnai_qmatch_redacted(sb.d != NULL ? sb.d : "", sb.n, false, f);
    mnai_buf_free(&sb);
    return ok;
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
static int mnai_op_query_content(const char *path, const char *content, size_t clen, const char *sha_hex, const mnai_qreq_t *req, mnai_buf_t *jb, size_t *out_total_rows, size_t *out_matched_rows, size_t *out_ret_rows, bool *out_redacted) {
    if (out_total_rows != NULL) { *out_total_rows = 0U; }
    if (out_matched_rows != NULL) { *out_matched_rows = 0U; }
    if (out_ret_rows != NULL) { *out_ret_rows = 0U; }
    if (out_redacted != NULL) { *out_redacted = false; }
    if (mnai_is_path_denied(path) || mnai_is_internal_rel(path) || mnai_has_secret_prefix(path, strlen(path))) { mnai_qabstain(jb, "unsafe or denied relative path"); return 0; }
    if (memchr(content, 0, clen) != NULL || !mnai_utf8_ok((const uint8_t *)content, clen)) { mnai_qabstain(jb, "binary, NUL, or invalid UTF-8 content is not supported"); return 0; }
    if (clen > MNAI_MAX_DIAG_BYTES) { mnai_qabstain(jb, "input exceeds maximum structured query size"); return 0; }
    for (size_t i = 0U; i < req->n_filters; ++i) {
        if (!mnai_qop_valid(req->filters[i].op)) { mnai_qabstain(jb, "unsupported filter op"); return 0; }
    }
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

    mnai_slist_t columns = {0}, avail_arrs = {0};
    char *resolved_ap = NULL;
    mnai_buf_t root_meta_buf, rows_buf;
    mnai_buf_init(&root_meta_buf); mnai_buf_init(&rows_buf);
    mnai_hist_t *hists = NULL;
    if (req->n_group_by > 0U) {
        hists = (mnai_hist_t *)calloc(req->n_group_by, sizeof(mnai_hist_t));
        if (hists == NULL) { return -1; }
    }
    size_t total_rows = 0U, matched_rows = 0U, ret_rows = 0U;
    bool truncated = false, redacted = false, rows_overflow = false;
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
                for (size_t gi = 0U; gi < req->n_group_by; ++gi) { mnai_hist_free(&hists[gi]); }
                free(hists); mnai_buf_free(&root_meta_buf); mnai_buf_free(&rows_buf);
                if (cerr) { mnai_qabstain(jb, "malformed CSV: unclosed quoted field"); return 0; }
                return 0;
            }
            bool use_first_as_data = false, in_pem = false;
            if (req->n_headers > 0U) {
                for (size_t hi = 0U; hi < req->n_headers; ++hi) { (void)mnai_slist_push(&columns, req->headers[hi]); }
                use_first_as_data = !req->has_header;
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
                    in_pem = mnai_pem_line_leaves_open(ts, tl, in_pem);
                    unsigned int hk = mnai_secret_kinds_in(ts, tl);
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
                    for (size_t gi = 0U; gi < req->n_group_by; ++gi) { mnai_hist_free(&hists[gi]); }
                    free(hists); mnai_buf_free(&root_meta_buf); mnai_buf_free(&rows_buf);
                    mnai_qabstain(jb, "malformed CSV: empty header row"); return 0;
                }
            }
            int flt_idx[64];
            size_t nf = req->n_filters < 64U ? req->n_filters : 64U;
            for (size_t fi = 0U; fi < nf; ++fi) { flt_idx[fi] = mnai_csv_col_idx(&columns, req->filters[fi].field); }
            int gb_idx[16];
            size_t ngb = req->n_group_by < 16U ? req->n_group_by : 16U;
            for (size_t gi = 0U; gi < ngb; ++gi) { gb_idx[gi] = mnai_csv_col_idx(&columns, req->group_by[gi]); }

            mnai_slist_t row = {0};
            for (bool first_iter = true; ; first_iter = false) {
                mnai_slist_t *cur_row = NULL;
                if (first_iter && use_first_as_data) {
                    cur_row = &first_row;
                } else {
                    if (!mnai_csv_next_row(content, clen, &pos, delim, &row, &eof, &cerr)) { break; }
                    cur_row = &row;
                }
                if (cur_row->n == 1U) {
                    size_t tl = 0U; (void)mnai_trim_ws_span(cur_row->v[0], &tl);
                    if (tl == 0U) { continue; }
                }
                ++total_rows;
                bool row_pem_in = in_pem;
                for (size_t ci = 0U; ci < cur_row->n; ++ci) {
                    in_pem = mnai_pem_line_leaves_open(cur_row->v[ci], strlen(cur_row->v[ci]), in_pem);
                }
                bool match = true;
                for (size_t fi = 0U; fi < req->n_filters; ++fi) {
                    int cidx = (fi < 64U) ? flt_idx[fi] : mnai_csv_col_idx(&columns, req->filters[fi].field);
                    if (cidx < 0) {
                        if (!mnai_qmatch_str(NULL, 0U, &req->filters[fi])) { match = false; break; }
                    } else {
                        const char *v = ((size_t)cidx < cur_row->n) ? cur_row->v[(size_t)cidx] : "";
                        if (!mnai_qmatch_redacted(v, strlen(v), row_pem_in, &req->filters[fi])) { match = false; break; }
                    }
                }
                if (!match) { continue; }
                size_t midx = matched_rows++;
                for (size_t gi = 0U; gi < req->n_group_by; ++gi) {
                    int cidx = (gi < 16U) ? gb_idx[gi] : mnai_csv_col_idx(&columns, req->group_by[gi]);
                    const char *gv = (cidx < 0) ? "<missing>" : (((size_t)cidx < cur_row->n) ? cur_row->v[(size_t)cidx] : "");
                    size_t gl = strlen(gv);
                    unsigned int sk = mnai_secret_kinds_in(gv, gl);
                    if (row_pem_in) { sk |= MNAI_SEC_PEM; }
                    if (sk != 0U) { redacted = true; mnai_sec_note_line(&sinfo, sk, 0ULL); gv = "[REDACTED]"; gl = 10U; }
                    (void)mnai_hist_inc(&hists[gi], gv, gl);
                }
                if (emit_rows && (uint64_t)midx >= offset) {
                    if ((uint64_t)ret_rows >= limit) {
                        truncated = true;
                    } else if (rows_buf.n > MNAI_MAX_READ_BYTES) {
                        rows_overflow = true;
                    } else {
                        if (ret_rows++) { mnai_buf_putc(&rows_buf, ','); }
                        mnai_buf_putc(&rows_buf, '{');
                        if (req->n_select == 0U) {
                            for (size_t ci = 0U; ci < columns.n; ++ci) {
                                if (ci > 0U) { mnai_buf_putc(&rows_buf, ','); }
                                mnai_qemit_str_redacted(&rows_buf, columns.v[ci], strlen(columns.v[ci]), &redacted, &sinfo);
                                mnai_buf_putc(&rows_buf, ':');
                                const char *v = (ci < cur_row->n) ? cur_row->v[ci] : "";
                                mnai_qemit_str_redacted_ex(&rows_buf, v, strlen(v), row_pem_in, &redacted, &sinfo);
                            }
                        } else {
                            for (size_t si = 0U; si < req->n_select; ++si) {
                                if (si > 0U) { mnai_buf_putc(&rows_buf, ','); }
                                mnai_qemit_str_redacted(&rows_buf, req->select[si], strlen(req->select[si]), &redacted, &sinfo);
                                mnai_buf_putc(&rows_buf, ':');
                                int cidx = mnai_csv_col_idx(&columns, req->select[si]);
                                if (cidx < 0) { mnai_buf_puts(&rows_buf, "null"); }
                                else {
                                    const char *v = ((size_t)cidx < cur_row->n) ? cur_row->v[(size_t)cidx] : "";
                                    mnai_qemit_str_redacted_ex(&rows_buf, v, strlen(v), row_pem_in, &redacted, &sinfo);
                                }
                            }
                        }
                        mnai_buf_putc(&rows_buf, '}');
                        if (rows_buf.n > MNAI_MAX_READ_BYTES) { rows_overflow = true; }
                    }
                }
            }
            mnai_slist_free(&first_row);
            mnai_slist_free(&row);
            if (cerr) {
                mnai_slist_free(&columns);
                for (size_t gi = 0U; gi < req->n_group_by; ++gi) { mnai_hist_free(&hists[gi]); }
                free(hists); mnai_buf_free(&root_meta_buf); mnai_buf_free(&rows_buf);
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
                for (size_t gi = 0U; gi < req->n_group_by; ++gi) { mnai_hist_free(&hists[gi]); }
                free(hists); mnai_buf_free(&root_meta_buf); mnai_buf_free(&rows_buf);
                mnai_qabstain(jb, "malformed JSON"); return 0;
            }
            const mnai_jval_t *arr_node = NULL;
            const mnai_jval_t *single_rec = NULL;
            if (req->array_path != NULL && req->array_path[0] != '\0') {
                const mnai_jval_t *tgt = mnai_qlookup_jval(root, req->array_path);
                if (tgt == NULL || tgt->type != MNAI_JARR) {
                    mnai_jval_free(root);
                    for (size_t gi = 0U; gi < req->n_group_by; ++gi) { mnai_hist_free(&hists[gi]); }
                    free(hists); mnai_buf_free(&root_meta_buf); mnai_buf_free(&rows_buf);
                    mnai_qabstain(jb, tgt == NULL ? "array_path not found in JSON" : "array_path is not a JSON array");
                    return 0;
                }
                resolved_ap = mnai_strdup(req->array_path);
                arr_node = tgt;
            } else if (root->type == MNAI_JARR) {
                arr_node = root;
            } else if (root->type == MNAI_JOBJ) {
                size_t meta_cnt = 0U;
                for (size_t i = 0U; i < root->n; ++i) {
                    if (root->items[i]->type == MNAI_JARR) { (void)mnai_slist_push(&avail_arrs, root->keys[i]); }
                    else if (root->items[i]->type != MNAI_JOBJ) {
                        if (meta_cnt++) { mnai_buf_putc(&root_meta_buf, ','); }
                        mnai_qemit_str_redacted(&root_meta_buf, root->keys[i], strlen(root->keys[i]), &redacted, &sinfo);
                        mnai_buf_putc(&root_meta_buf, ':');
                        mnai_jval_write_json_ex(root->items[i], &root_meta_buf, true, false, &redacted, &sinfo);
                    }
                }
                if (avail_arrs.n > 1U) { qsort(avail_arrs.v, avail_arrs.n, sizeof(char *), mnai_cmp_cstr); }
                if (avail_arrs.n == 1U) {
                    resolved_ap = mnai_strdup(avail_arrs.v[0]);
                    arr_node = mnai_jobj_get(root, avail_arrs.v[0]);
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
                        (void)mnai_hist_inc(&col_set, rec->keys[ki], strlen(rec->keys[ki]));
                    }
                }
            }
            for (size_t ci = 0U; ci < col_set.n; ++ci) { (void)mnai_slist_push(&columns, col_set.entries[ci].key); }
            mnai_hist_free(&col_set);
            if (columns.n > 1U) { qsort(columns.v, columns.n, sizeof(char *), mnai_cmp_cstr); }
            bool in_pem = false;
            for (size_t i = 0U; i < rec_n; ++i) {
                const mnai_jval_t *rec = (arr_node != NULL) ? arr_node->items[i] : single_rec;
                bool rec_pem_in = in_pem;
                in_pem = mnai_jval_pem_step(rec, in_pem);
                bool match = true;
                for (size_t fi = 0U; fi < req->n_filters; ++fi) {
                    if (!mnai_qmatch_jval(rec, rec_pem_in, &req->filters[fi])) { match = false; break; }
                }
                if (!match) { continue; }
                size_t midx = matched_rows++;
                for (size_t gi = 0U; gi < req->n_group_by; ++gi) {
                    const mnai_jval_t *gv = mnai_qlookup_jval(rec, req->group_by[gi]);
                    if (gv == NULL) { (void)mnai_hist_inc(&hists[gi], "<missing>", 9U); }
                    else {
                        mnai_buf_t sb; mnai_buf_init(&sb);
                        mnai_jval_scalar_str(gv, &sb);
                        const char *gs = (sb.d != NULL) ? sb.d : "";
                        size_t gl = sb.n;
                        unsigned int sk = mnai_secret_kinds_in(gs, gl);
                        if (rec_pem_in) { sk |= MNAI_SEC_PEM; }
                        if (sk != 0U) { redacted = true; mnai_sec_note_line(&sinfo, sk, 0ULL); gs = "[REDACTED]"; gl = 10U; }
                        (void)mnai_hist_inc(&hists[gi], gs, gl);
                        mnai_buf_free(&sb);
                    }
                }
                if (emit_rows && (uint64_t)midx >= offset) {
                    if ((uint64_t)ret_rows >= limit) { truncated = true; }
                    else if (rows_buf.n > MNAI_MAX_READ_BYTES) { rows_overflow = true; }
                    else {
                        if (ret_rows++) { mnai_buf_putc(&rows_buf, ','); }
                        if (req->n_select == 0U) {
                            mnai_jval_write_json_ex(rec, &rows_buf, true, rec_pem_in, &redacted, &sinfo);
                        } else {
                            mnai_buf_putc(&rows_buf, '{');
                            for (size_t si = 0U; si < req->n_select; ++si) {
                                if (si > 0U) { mnai_buf_putc(&rows_buf, ','); }
                                mnai_qemit_str_redacted(&rows_buf, req->select[si], strlen(req->select[si]), &redacted, &sinfo);
                                mnai_buf_putc(&rows_buf, ':');
                                const mnai_jval_t *sv = mnai_qlookup_jval(rec, req->select[si]);
                                mnai_jval_write_json_ex(sv, &rows_buf, true, rec_pem_in, &redacted, &sinfo);
                            }
                            mnai_buf_putc(&rows_buf, '}');
                        }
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
                for (size_t gi = 0U; gi < req->n_group_by; ++gi) { mnai_hist_free(&hists[gi]); }
                free(hists); mnai_buf_free(&root_meta_buf); mnai_buf_free(&rows_buf);
                mnai_qabstain(jb, msg); return 0;
            }
            if (total_rows < 64U && rec->type == MNAI_JOBJ) {
                for (size_t ki = 0U; ki < rec->n && col_set.n < 1024U; ++ki) {
                    (void)mnai_hist_inc(&col_set, rec->keys[ki], strlen(rec->keys[ki]));
                }
            }
            ++total_rows;
            bool rec_pem_in = in_pem;
            in_pem = mnai_jval_pem_step(rec, in_pem);
            bool match = true;
            for (size_t fi = 0U; fi < req->n_filters; ++fi) {
                if (!mnai_qmatch_jval(rec, rec_pem_in, &req->filters[fi])) { match = false; break; }
            }
            if (match) {
                size_t midx = matched_rows++;
                for (size_t gi = 0U; gi < req->n_group_by; ++gi) {
                    const mnai_jval_t *gv = mnai_qlookup_jval(rec, req->group_by[gi]);
                    if (gv == NULL) { (void)mnai_hist_inc(&hists[gi], "<missing>", 9U); }
                    else {
                        mnai_buf_t sb; mnai_buf_init(&sb);
                        mnai_jval_scalar_str(gv, &sb);
                        const char *gs = (sb.d != NULL) ? sb.d : "";
                        size_t gl = sb.n;
                        unsigned int sk = mnai_secret_kinds_in(gs, gl);
                        if (rec_pem_in) { sk |= MNAI_SEC_PEM; }
                        if (sk != 0U) { redacted = true; mnai_sec_note_line(&sinfo, sk, 0ULL); gs = "[REDACTED]"; gl = 10U; }
                        (void)mnai_hist_inc(&hists[gi], gs, gl);
                        mnai_buf_free(&sb);
                    }
                }
                if (emit_rows && (uint64_t)midx >= offset) {
                    if ((uint64_t)ret_rows >= limit) { truncated = true; }
                    else if (rows_buf.n > MNAI_MAX_READ_BYTES) { rows_overflow = true; }
                    else {
                        if (ret_rows++) { mnai_buf_putc(&rows_buf, ','); }
                        if (req->n_select == 0U) {
                            mnai_jval_write_json_ex(rec, &rows_buf, true, rec_pem_in, &redacted, &sinfo);
                        } else {
                            mnai_buf_putc(&rows_buf, '{');
                            for (size_t si = 0U; si < req->n_select; ++si) {
                                if (si > 0U) { mnai_buf_putc(&rows_buf, ','); }
                                mnai_qemit_str_redacted(&rows_buf, req->select[si], strlen(req->select[si]), &redacted, &sinfo);
                                mnai_buf_putc(&rows_buf, ':');
                                const mnai_jval_t *sv = mnai_qlookup_jval(rec, req->select[si]);
                                mnai_jval_write_json_ex(sv, &rows_buf, true, rec_pem_in, &redacted, &sinfo);
                            }
                            mnai_buf_putc(&rows_buf, '}');
                        }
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

    mnai_buf_t out; mnai_buf_init(&out);
    mnai_buf_puts(&out, "{\"status\":\"ok\"");
    if (req->id != NULL && req->id[0] != '\0') { mnai_buf_puts(&out, ",\"id\":\""); mnai_buf_json_esc(&out, req->id, strlen(req->id)); mnai_buf_putc(&out, '"'); }
    mnai_buf_puts(&out, ",\"path\":\""); mnai_buf_json_esc(&out, path, strlen(path));
    mnai_buf_puts(&out, "\",\"format\":\""); mnai_buf_puts(&out, fmt);
    mnai_buf_puts(&out, "\",\"sha256\":\""); mnai_buf_puts(&out, sha_hex); mnai_buf_putc(&out, '"');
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
    mnai_buf_puts(&out, redacted ? ",\"redacted\":true" : ",\"redacted\":false");
    if (redacted) { mnai_append_sec_meta(&out, &sinfo); }
    if (req->schema_only) { mnai_buf_puts(&out, ",\"schema_only\":true"); }
    if (req->n_group_by > 0U) {
        mnai_buf_puts(&out, ",\"histograms\":{");
        for (size_t gi = 0U; gi < req->n_group_by; ++gi) {
            if (gi > 0U) { mnai_buf_putc(&out, ','); }
            mnai_qemit_str_redacted(&out, req->group_by[gi], strlen(req->group_by[gi]), &redacted, &sinfo);
            mnai_buf_puts(&out, ":{");
            if (hists[gi].n > 1U) { qsort(hists[gi].entries, hists[gi].n, sizeof(mnai_hkv_t), mnai_cmp_hkv); }
            for (size_t hi = 0U; hi < hists[gi].n; ++hi) {
                if (hi > 0U) { mnai_buf_putc(&out, ','); }
                mnai_buf_putc(&out, '"'); mnai_buf_json_esc(&out, hists[gi].entries[hi].key, strlen(hists[gi].entries[hi].key)); mnai_buf_puts(&out, "\":");
                mnai_buf_u64(&out, hists[gi].entries[hi].count);
            }
            mnai_buf_putc(&out, '}');
        }
        mnai_buf_putc(&out, '}');
    }
    if (emit_rows) {
        mnai_buf_puts(&out, ",\"rows\":["); mnai_buf_put(&out, rows_buf.d, rows_buf.n); mnai_buf_putc(&out, ']');
    }
    mnai_buf_putc(&out, '}');

    if (out_total_rows != NULL) { *out_total_rows = total_rows; }
    if (out_matched_rows != NULL) { *out_matched_rows = matched_rows; }
    if (out_ret_rows != NULL) { *out_ret_rows = ret_rows; }
    if (out_redacted != NULL) { *out_redacted = redacted; }

    if (!out.bad && (rows_overflow || out.n > MNAI_MAX_READ_BYTES)) {
        mnai_buf_puts(jb, "{\"status\":\"abstain\"");
        if (req->id != NULL && req->id[0] != '\0') { mnai_buf_puts(jb, ",\"id\":\""); mnai_buf_json_esc(jb, req->id, strlen(req->id)); mnai_buf_putc(jb, '"'); }
        mnai_buf_puts(jb, ",\"reason\":\"query output exceeds 64 KiB cap; narrow select/filters/limit or set count_only=true\",\"doNotRetryShell\":true,\"path\":\"");
        mnai_buf_json_esc(jb, path, strlen(path));
        mnai_buf_puts(jb, "\",\"sha256\":\""); mnai_buf_puts(jb, sha_hex);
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
    } else if (!out.bad) {
        mnai_buf_put(jb, out.d, out.n);
    }

    mnai_buf_free(&out); mnai_buf_free(&root_meta_buf); mnai_buf_free(&rows_buf);
    mnai_slist_free(&columns); mnai_slist_free(&avail_arrs); free(resolved_ap);
    for (size_t gi = 0U; gi < req->n_group_by; ++gi) { mnai_hist_free(&hists[gi]); }
    free(hists);
    return jb->bad ? -1 : 0;
}
static int mnai_op_query_one(const mnai_qreq_t *req, mnai_buf_t *jb) {
    if (req == NULL || req->path == NULL || mnai_is_path_denied(req->path) || mnai_is_internal_rel(req->path) || mnai_has_symlink(req->path) || mnai_has_secret_prefix(req->path, strlen(req->path))) { return -2; }
    errno = 0; size_t fn = 0U;
    uint8_t *raw = mnai_raw_read_nofollow(req->path, MNAI_MAX_DIAG_BYTES, &fn);
    if (raw == NULL) {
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
    const char *eff_paths[MNAI_MAX_BATCH_ITEMS];
    for (size_t i = 0U; i < n_reqs; ++i) {
        const char *tp = (reqs[i].path != NULL && reqs[i].path[0] != '\0') ? reqs[i].path : default_path;
        if (tp == NULL || tp[0] == '\0') { mnai_qabstain(jb, "each batch query requires path (or a top-level default path)"); return 0; }
        if (mnai_is_path_denied(tp) || mnai_is_internal_rel(tp) || mnai_has_symlink(tp) || mnai_has_secret_prefix(tp, strlen(tp))) { return -2; }
        eff_paths[i] = tp;
    }
    typedef struct { char *path; uint8_t *raw; size_t len; char sha[65]; } qcache_t;
    qcache_t cache[MNAI_MAX_BATCH_ITEMS];
    size_t cache_n = 0U;
    mnai_buf_t results, summaries;
    mnai_buf_init(&results); mnai_buf_init(&summaries);
    size_t ok_cnt = 0U, abst_cnt = 0U;
    bool any_red = false;
    int fatal_rc = 0;

    for (size_t i = 0U; i < n_reqs; ++i) {
        const char *tp = eff_paths[i];
        size_t ci = cache_n;
        for (size_t k = 0U; k < cache_n; ++k) {
            if (strcmp(cache[k].path, tp) == 0) { ci = k; break; }
        }
        if (ci == cache_n) {
            errno = 0; size_t fn = 0U;
            uint8_t *raw = mnai_raw_read_nofollow(tp, MNAI_MAX_DIAG_BYTES, &fn);
            if (raw == NULL) {
                fatal_rc = (errno == EFBIG) ? -15 : -1;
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
        char auto_id[24];
        if (sub_req.id == NULL || sub_req.id[0] == '\0') {
            (void)snprintf(auto_id, sizeof(auto_id), "q%zu", i);
            sub_req.id = auto_id;
        }
        sub_req.path = tp;
        mnai_buf_t one; mnai_buf_init(&one);
        size_t tot_r = 0U, mat_r = 0U, ret_r = 0U; bool rred = false;
        int rc = mnai_op_query_content(tp, (const char *)cache[ci].raw, cache[ci].len, cache[ci].sha, &sub_req, &one, &tot_r, &mat_r, &ret_r, &rred);
        if (rc != 0 || one.bad) { mnai_buf_free(&one); fatal_rc = -1; break; }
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

    const char *bstat = (abst_cnt == 0U) ? "ok" : (ok_cnt > 0U ? "partial" : "abstain");
    mnai_buf_t out; mnai_buf_init(&out);
    mnai_buf_puts(&out, "{\"status\":\""); mnai_buf_puts(&out, bstat);
    mnai_buf_puts(&out, "\",\"batch\":true,\"query_count\":"); mnai_buf_u64(&out, (uint64_t)n_reqs);
    mnai_buf_puts(&out, ",\"ok_count\":"); mnai_buf_u64(&out, (uint64_t)ok_cnt);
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
enum { MNAI_REVIEW_LIMIT = -11, MNAI_BASE_UNAVAILABLE = -12, MNAI_STALE = -13, MNAI_BAD_PROPOSAL = -14, MNAI_CKPT_ERR = -16 };
typedef struct { bool present; size_t bytes; char sha[65]; } mnai_revision_t;
static const char *mnai_edit_error(int rc) {
    switch (rc) {
        case MNAI_REVIEW_LIMIT: return "ERR_REVIEW_SIZE_LIMIT";
        case MNAI_BASE_UNAVAILABLE: return "ERR_BASE_UNAVAILABLE";
        case MNAI_STALE: return "ERR_STALE_REVISION";
        case MNAI_BAD_PROPOSAL: return "ERR_INVALID_PROPOSAL";
        case MNAI_CKPT_ERR: return "ERR_INCOMPLETE_OR_UNSTABLE_CHECKPOINT";
        default: return "DENY";
    }
}
static int mnai_edit_path(const char *rel, char sp[512]) {
    if (mnai_is_path_denied(rel) || mnai_is_internal_rel(rel) || mnai_has_symlink(rel) ||
        mnai_has_secret_prefix(rel, strlen(rel)) ||
        !mnai_utf8_ok((const uint8_t *)rel, strlen(rel)) || strchr(rel, '\\') != NULL ||
        !mnai_stage_encode_rel(rel, sp) || mnai_pal_is_symlink(".mnai-stage")) { return -2; }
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
static int mnai_snapshot_ex(mnai_buf_t *cf_out, size_t *wc, size_t *sc, char ws_hx[65], char st_hx[65], const char *scope_dir, const char *exclude_seg, bool ignore_symlinks, size_t *omitted_sym, mnai_buf_t *eb, int stage_dirfd);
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
                return ((urc == 0 || uerr == ENOENT) && frc == 0) ? 0 : -1;
            }
        }
    }
    (void)unlinkat(dirfd, tmp, 0);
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
#endif
static int mnai_commit_stage(const char *rel, const char *sp, const char *content, size_t n, const mnai_revision_t *base,
                             const mnai_revision_t *previous, const char *metadata, const char *binding,
                             bool do_checkpoint, size_t *cp_wcnt, size_t *cp_scnt,
                             char cp_ws_hx[65], char cp_st_hx[65], char cp_hx[65], size_t *cp_osym, bool *cp_done) {
    if (cp_done != NULL) { *cp_done = false; }
    if (!mnai_ensure_stage_dir()) { return -1; }
    if (strncmp(sp, ".mnai-stage/", 12U) != 0 || strncmp(metadata, ".mnai-stage/", 12U) != 0) { return -1; }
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
#else
    const char *sp_leaf = sp + 12U;
    const char *meta_leaf = metadata + 12U;
    int lock = open(".mnai-stage", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (lock < 0) { return -1; }
    if (flock(lock, LOCK_EX | LOCK_NB) != 0) { close(lock); return MNAI_STALE; }
    if (!mnai_stage_dir_same(lock)) { close(lock); return MNAI_STALE; }
#endif
    uint8_t *prev_raw = NULL;
    size_t prev_len = 0U;
    uint8_t *prev_cp = NULL;
    size_t prev_cp_len = 0U;
    bool prev_cp_present = false;
    bool wrote_meta = false;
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
    if (rc == 0) {
#ifdef _WIN32
        rc = mnai_revision_binding(metadata, binding);
#else
        rc = mnai_stage_binding_check_at(lock, meta_leaf, binding);
#endif
        if (rc == 1) {
#ifdef _WIN32
            rc = mnai_publish(metadata, (const uint8_t *)binding, strlen(binding), false);
            if (rc == 0) { wrote_meta = true; }
#else
            bool meta_vis = false;
            rc = mnai_stage_dir_same(lock) ? mnai_stage_publish_at(lock, meta_leaf, (const uint8_t *)binding, strlen(binding), false, &meta_vis) : MNAI_STALE;
            if (meta_vis) { wrote_meta = true; }
#endif
        }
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
    bool published_stage = false;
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
#ifdef _WIN32
        DWORD cpa = GetFileAttributesW(L".mnai-stage\\checkpoint.json");
        if (cpa != INVALID_FILE_ATTRIBUTES) {
            if ((cpa & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0) { rc = MNAI_CKPT_ERR; }
            else {
                prev_cp = mnai_raw_read_nofollow(".mnai-stage/checkpoint.json", MNAI_MAX_REVIEW_BYTES, &prev_cp_len);
                if (prev_cp == NULL) { rc = MNAI_CKPT_ERR; } else { prev_cp_present = true; }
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
                if (prev_cp == NULL) { rc = MNAI_CKPT_ERR; } else { prev_cp_present = true; }
            }
        } else if (errno != ENOENT) { rc = MNAI_CKPT_ERR; }
#endif
        if (rc == 0) {
            size_t wcnt = 0U, scnt = 0U, osym1 = 0U, osym2 = 0U;
            mnai_buf_t cf, confirm;
#ifdef _WIN32
            int sfd = -1;
#else
            int sfd = lock;
#endif
            int c1 = mnai_snapshot_ex(&cf, &wcnt, &scnt, cp_ws_hx, cp_st_hx, "", NULL, false, &osym1, NULL, sfd);
            if (c1 != 0) { rc = MNAI_CKPT_ERR; }
            else {
                int c2 = mnai_snapshot_ex(&confirm, &wcnt, &scnt, cp_ws_hx, cp_st_hx, "", NULL, false, &osym2, NULL, sfd);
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
                    if (wrc != 0) { mnai_buf_free(&cf); rc = MNAI_CKPT_ERR; }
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
    }
    if (rc != 0) {
        bool rb_ok = true;
        if (published_cp) {
#ifdef _WIN32
            if (prev_cp_present && prev_cp != NULL) { if (mnai_publish(".mnai-stage/checkpoint.json", prev_cp, prev_cp_len, true) != 0) { rb_ok = false; } }
            else { if (!DeleteFileW(L".mnai-stage\\checkpoint.json") && GetLastError() != ERROR_FILE_NOT_FOUND) { rb_ok = false; } }
#else
            if (prev_cp_present && prev_cp != NULL) { if (mnai_stage_publish_at(lock, "checkpoint.json", prev_cp, prev_cp_len, true, NULL) != 0) { rb_ok = false; } }
            else { if (unlinkat(lock, "checkpoint.json", 0) != 0 && errno != ENOENT) { rb_ok = false; } }
#endif
        }
        if (published_stage) {
#ifdef _WIN32
            if (previous->present && prev_raw != NULL) { if (mnai_publish(sp, prev_raw, prev_len, true) != 0) { rb_ok = false; } }
            else { wchar_t wsp[1024]; if (!mnai_u8_to_w(sp, wsp, 1024U) || (!DeleteFileW(wsp) && GetLastError() != ERROR_FILE_NOT_FOUND)) { rb_ok = false; } }
#else
            if (previous->present && prev_raw != NULL) { if (mnai_stage_publish_at(lock, sp_leaf, prev_raw, prev_len, true, NULL) != 0) { rb_ok = false; } }
            else { if (unlinkat(lock, sp_leaf, 0) != 0 && errno != ENOENT) { rb_ok = false; } }
#endif
        }
        if (wrote_meta) {
#ifdef _WIN32
            wchar_t wmp[1024]; if (!mnai_u8_to_w(metadata, wmp, 1024U) || (!DeleteFileW(wmp) && GetLastError() != ERROR_FILE_NOT_FOUND)) { rb_ok = false; }
#else
            if (unlinkat(lock, meta_leaf, 0) != 0 && errno != ENOENT) { rb_ok = false; }
#endif
        }
#ifndef _WIN32
        if (published_cp || published_stage || wrote_meta) { if (fsync(lock) != 0 && errno != EINVAL) { rb_ok = false; } }
#endif
        if (!rb_ok) { rc = -1; }
    }
    free(prev_cp);
    free(prev_raw);
#ifdef _WIN32
    (void)CloseHandle(lock);
    (void)CloseHandle(dirh);
#else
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

static int mnai_op_compact_edit_review(const char *path, const char *base, size_t blen, const char *target, size_t tlen, size_t max_bytes, mnai_buf_t *jb) {
    if (mnai_is_path_denied(path) || mnai_is_internal_rel(path) || mnai_has_secret_prefix(path, strlen(path))) { mnai_qabstain(jb, "unsafe or denied relative path"); return 0; }
    if (max_bytes == 0U) { mnai_qabstain(jb, "max_bytes must be positive"); return 0; }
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
        mnai_buf_puts(jb, "{\"status\":\"abstain\",\"reason\":\"compact edit review exceeds max_bytes budget\",\"path\":\"");
        mnai_buf_json_esc(jb, path, strlen(path));
        mnai_buf_puts(jb, "\",\"base_sha256\":\""); mnai_buf_puts(jb, bsha);
        mnai_buf_puts(jb, "\",\"staged_sha256\":\""); mnai_buf_puts(jb, tsha);
        mnai_buf_puts(jb, "\",\"outputBytes\":"); mnai_buf_u64(jb, (uint64_t)wire.n);
        mnai_buf_puts(jb, ",\"maxBytes\":"); mnai_buf_u64(jb, (uint64_t)max_bytes);
        mnai_buf_puts(jb, ",\"doNotRetryShell\":true}");
    } else {
        mnai_buf_put(jb, wire.d, wire.n);
    }
    mnai_buf_free(&wire);
    return jb->bad ? -1 : 0;
}

static int mnai_op_diff_ex(const char *rel, size_t max_bytes, bool compact_review, mnai_buf_t *jb) {
    char sp[512], metadata[160], binding[160];
    int rc = mnai_edit_path(rel, sp);
    if (rc != 0) { return rc; }
    mnai_revision_t base = {0}, proposal = {0};
    uint8_t *stg = NULL, *live_raw = NULL;
    rc = mnai_revision_read(sp, true, &proposal, &stg);
    if (rc != 0) { return rc; }
    if (!proposal.present) {
        mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"path\":\""); mnai_buf_json_esc(jb, rel, strlen(rel));
        mnai_buf_puts(jb, "\",\"has_staged\":false,\"changed\":false,\"hunk_count\":0,\"diff\":\"\"}");
        return jb->bad ? -1 : 0;
    }
    rc = mnai_revision_read(rel, false, &base, &live_raw);
    if (rc != 0) { free(stg); return rc; }
    if (base.present && !mnai_unique_target(rel)) { free(stg); free(live_raw); return MNAI_STALE; }
    mnai_revision_path(rel, proposal.sha, metadata);
    mnai_revision_text(&base, proposal.sha, binding);
    rc = mnai_revision_binding(metadata, binding);
    if (rc != 0) { free(stg); free(live_raw); return rc == 1 ? MNAI_BAD_PROPOSAL : rc; }
    size_t sn = proposal.bytes, ln = base.bytes;
    if (compact_review) {
        size_t mb = (max_bytes > 0U) ? max_bytes : MNAI_MAX_READ_BYTES;
        int crc = mnai_op_compact_edit_review(rel, base.present ? (const char *)live_raw : "", ln, (const char *)stg, sn, mb, jb);
        free(stg); free(live_raw);
        if (crc != 0) { return crc; }
        rc = mnai_revision_check(sp, true, &proposal);
        if (rc == 0) { rc = mnai_revision_check(rel, false, &base); }
        if (rc == 0 && mnai_revision_binding(metadata, binding) != 0) { rc = MNAI_STALE; }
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
        }
        hunk_cnt = mnai_emit_unified_hunks(rel, al, nl, as, ns, &sv, &df);
        free(sv.v); free(al); free(as);
        if (!lwas && base.present) {
            size_t rnb = 0U, rnt = 0U;
            mnai_slice_t *rbl = mnai_split_lines_ex((const char *)live_raw, ln, true, &rnb);
            mnai_slice_t *rtl = mnai_split_lines_ex((const char *)stg, sn, true, &rnt);
            if (rbl != NULL && rtl != NULL) {
                mnai_spanv_t rsv = {0};
                mnai_compute_spans(rbl, rnb, rtl, rnt, &rsv);
                verified_replay = !rsv.bad && mnai_replay_verify_spans(rbl, rnb, rtl, rnt, &rsv, stg, sn, proposal.sha);
                free(rsv.v);
            }
            free(rbl); free(rtl);
        } else if (!base.present) {
            verified_replay = true;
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
        mnai_buf_puts(jb, "{\"status\":\"abstain\",\"reason\":\"diff exceeds max_bytes budget\",\"path\":\"");
        mnai_buf_json_esc(jb, rel, strlen(rel));
        mnai_buf_puts(jb, "\"");
        mnai_revision_fields(jb, &base, proposal.sha);
        mnai_buf_puts(jb, ",\"hunk_count\":"); mnai_buf_u64(jb, (uint64_t)hunk_cnt);
        mnai_buf_puts(jb, ",\"outputBytes\":"); mnai_buf_u64(jb, (uint64_t)out.n);
        mnai_buf_puts(jb, ",\"maxBytes\":"); mnai_buf_u64(jb, (uint64_t)max_bytes);
        mnai_buf_puts(jb, ",\"doNotRetryShell\":true}");
    } else {
        mnai_buf_put(jb, out.d, out.n);
    }
    mnai_buf_free(&out);
    if (jb->bad) { return -1; }
    rc = mnai_revision_check(sp, true, &proposal);
    if (rc == 0) { rc = mnai_revision_check(rel, false, &base); }
    if (rc == 0 && mnai_revision_binding(metadata, binding) != 0) { rc = MNAI_STALE; }
    return rc;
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
static int mnai_snapshot_ex(mnai_buf_t *cf_out, size_t *wc, size_t *sc, char ws_hx[65], char st_hx[65], const char *scope_dir, const char *exclude_seg, bool ignore_symlinks, size_t *omitted_sym, mnai_buf_t *eb, int stage_dirfd) {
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
            if (strcmp(leaf, "checkpoint.json") == 0 || strncmp(leaf, "r_", 2U) == 0 || strcmp(leaf, ".mnai-lock") == 0) { continue; }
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
    int rc = mnai_snapshot_ex(&cf, &wcnt, &scnt, ws_hx, st_hx, scope_dir, exclude_seg, ignore_symlinks, &osym1, eb, sfd);
    if (rc == 0) {
        rc = mnai_snapshot_ex(&confirm, &wcnt, &scnt, ws_hx, st_hx, scope_dir, exclude_seg, ignore_symlinks, &osym2, eb, sfd);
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
                    if (prev_cp_present && prev_cp != NULL) { (void)mnai_stage_publish_at(lock, "checkpoint.json", prev_cp, prev_cp_len, true, NULL); }
                    else { (void)unlinkat(lock, "checkpoint.json", 0); }
                    (void)fsync(lock);
                }
                free(prev_cp);
#endif
            }
            if (wrc != 0) {
                mnai_coverage_t ec = {0}; mnai_ckpt_err_json(eb, stable ? "stage_write_failed" : "unstable_snapshot", &ec);
                mnai_buf_free(&cf); rc = -1;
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
        bool same = base.present && base.bytes == clen && (clen == 0U || memcmp(live_raw, content, clen) == 0);
        bool eol_changed = base.present && mnai_eol_changed(live_raw, base.bytes, (const uint8_t *)content, clen);
        mnai_buf_t live_red; mnai_buf_init(&live_red); bool lwas = false; size_t lcnt_tmp = 0U;
        if (base.present) { mnai_redact_bytes_ex((const char *)live_raw, base.bytes, &lwas, &lcnt_tmp, NULL, &live_red); }
        if (live_red.bad) { mnai_buf_free(&live_red); free(live_raw); return -1; }
        const char *bp = base.present ? (live_red.d != NULL ? live_red.d : "") : "";
        size_t bn = base.present ? live_red.n : 0U;
        size_t nb = 0U, nt = 0U;
        mnai_slice_t *bl = mnai_split_lines_ex(bp, bn, true, &nb);
        mnai_slice_t *tl = mnai_split_lines_ex(content, clen, true, &nt);
        if (bl == NULL || tl == NULL) { free(bl); free(tl); mnai_buf_free(&live_red); free(live_raw); return -1; }
        mnai_spanv_t sv = {0};
        if (!same) { mnai_compute_spans(bl, nb, tl, nt, &sv); }
        bool verified_replay = same || (!base.present && !sv.bad);
        if (!same && !sv.bad && base.present && !lwas) {
            verified_replay = mnai_replay_verify_spans(bl, nb, tl, nt, &sv, (const uint8_t *)content, clen, hx);
        }
        mnai_buf_t ed_buf; mnai_buf_init(&ed_buf);
        bool ed_trunc = false;
        if (!sv.bad) {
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
                if (one.bad || ed_buf.n + one.n + 1U > 32768U) {
                    ed_trunc = true; mnai_buf_free(&one); break;
                }
                if (ed_buf.n > 0U) { mnai_buf_putc(&ed_buf, ','); }
                mnai_buf_put(&ed_buf, one.d, one.n);
                mnai_buf_free(&one);
            }
        }
        size_t hunk_cnt = sv.bad ? 0U : sv.n;
        free(sv.v); free(bl); free(tl); mnai_buf_free(&live_red);
        mnai_buf_puts(jb, base.present ? ",\"live_sha256\":\"" : ",\"live_sha256\":null");
        if (base.present) { mnai_buf_puts(jb, base.sha); mnai_buf_putc(jb, '"'); }
        mnai_buf_puts(jb, ",\"diff\":{\"changed\":"); mnai_buf_puts(jb, same ? "false" : "true");
        mnai_buf_puts(jb, ",\"hunk_count\":"); mnai_buf_u64(jb, (uint64_t)hunk_cnt);
        mnai_buf_puts(jb, ",\"verified_replay\":"); mnai_buf_puts(jb, verified_replay ? "true" : "false");
        mnai_buf_puts(jb, ",\"eol_changed\":"); mnai_buf_puts(jb, eol_changed ? "true" : "false");
        mnai_buf_puts(jb, base.present ? ",\"live_sha256\":\"" : ",\"live_sha256\":null");
        if (base.present) { mnai_buf_puts(jb, base.sha); mnai_buf_putc(jb, '"'); }
        mnai_buf_puts(jb, ",\"staged_sha256\":\""); mnai_buf_puts(jb, hx); mnai_buf_putc(jb, '"');
        if (ed_trunc) {
            mnai_buf_puts(jb, ",\"edits_truncated\":true");
        } else {
            mnai_buf_puts(jb, ",\"edits\":["); mnai_buf_put(jb, ed_buf.d, ed_buf.n); mnai_buf_putc(jb, ']');
        }
        mnai_buf_putc(jb, '}');
        mnai_buf_free(&ed_buf);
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

    for (size_t i = 0U; i < nl; ++i) {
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
                }
                if (error_kind == NULL) {
                    const char *rp = col + 1; size_t rn = rem - (size_t)(rp - epos);
                    while (rn > 0U && (*rp == ' ' || *rp == '\t')) { ++rp; --rn; }
                    size_t wlen = 0U;
                    while (wlen < rn && rp[wlen] != ' ' && rp[wlen] != '\t') { ++wlen; }
                    error_kind = mnai_strip_abs_paths_str(rp, wlen);
                }
            }
            section = 0U; continue;
        }
        if (mnai_has_pair(t, tn, ": runtime ", "error:")) {
            if (sanitizer == NULL) { sanitizer = mnai_strdup("UndefinedBehaviorSanitizer"); }
            if (error_kind == NULL) { error_kind = mnai_strip_abs_paths_str(t, tn); }
            section = 0U; continue;
        }
        if (tn >= 8U && memcmp(t, "SUMMARY:", 8U) == 0) {
            if (summary_line == NULL) { summary_line = mnai_strip_abs_paths_str(t, tn); }
            if (sanitizer == NULL && mnai_has_pair(t, tn, "Address", "Sanitizer")) { sanitizer = mnai_strdup("AddressSanitizer"); }
            section = 3U; continue;
        }
        if (fault_op == NULL && (
            (tn >= 13U && memcmp(t, "READ of size ", 13U) == 0) ||
            (tn >= 14U && memcmp(t, "WRITE of size ", 14U) == 0) ||
            (tn >= 8U && memcmp(t, "SEGV on ", 8U) == 0))) {
            fault_op = mnai_strip_abs_paths_str(t, tn);
            section = 0U; continue;
        }
        if (tn >= 16U && memcmp(t, "freed by thread ", 16U) == 0) { section = 1U; continue; }
        if (tn >= 31U && memcmp(t, "previously allocated by thread ", 31U) == 0) { section = 2U; continue; }
        if (mnai_san_is_frame(t, tn)) {
            char *cf = mnai_compact_san_frame(t, tn);
            if (cf != NULL) {
                if (section == 0U && pframes.n < 6U) { (void)mnai_slist_push(&pframes, cf); }
                else if (section == 1U && fframes.n < 5U) { (void)mnai_slist_push(&fframes, cf); }
                else if (section == 2U && aframes.n < 5U) { (void)mnai_slist_push(&aframes, cf); }
                else { ++stripped; }
                free(cf);
            }
            continue;
        }
        ++stripped;
    }
    free(lines);
    if (sanitizer == NULL) { sanitizer = mnai_strdup("AddressSanitizer"); }
    if (error_kind == NULL) { error_kind = mnai_strdup(summary_line != NULL ? summary_line : "sanitizer_error"); }
    if (sanitizer == NULL || error_kind == NULL) {
        free(sanitizer); free(error_kind); free(fault_op); free(summary_line);
        mnai_slist_free(&pframes); mnai_slist_free(&fframes); mnai_slist_free(&aframes);
        return -1;
    }
    char hx[65]; mnai_sha256_hex((const uint8_t *)src, slen, hx);
    bool redacted = false; mnai_sec_info_t sinfo; memset(&sinfo, 0, sizeof(sinfo));

    mnai_buf_t out; mnai_buf_init(&out);
    mnai_buf_puts(&out, "{\"status\":\"ALLOW\",\"sha256\":\""); mnai_buf_puts(&out, hx);
    mnai_buf_puts(&out, "\",\"sanitizer\":"); mnai_qemit_str_redacted(&out, sanitizer, strlen(sanitizer), &redacted, &sinfo);
    mnai_buf_puts(&out, ",\"error_kind\":"); mnai_qemit_str_redacted(&out, error_kind, strlen(error_kind), &redacted, &sinfo);
    mnai_buf_puts(&out, ",\"fault_operation\":");
    if (fault_op != NULL) { mnai_qemit_str_redacted(&out, fault_op, strlen(fault_op), &redacted, &sinfo); } else { mnai_buf_puts(&out, "null"); }
    mnai_buf_puts(&out, ",\"primary_frames\":[");
    for (size_t i = 0U; i < pframes.n; ++i) { if (i > 0U) { mnai_buf_putc(&out, ','); } mnai_qemit_str_redacted(&out, pframes.v[i], strlen(pframes.v[i]), &redacted, &sinfo); }
    mnai_buf_puts(&out, "],\"freed_by_frames\":[");
    for (size_t i = 0U; i < fframes.n; ++i) { if (i > 0U) { mnai_buf_putc(&out, ','); } mnai_qemit_str_redacted(&out, fframes.v[i], strlen(fframes.v[i]), &redacted, &sinfo); }
    mnai_buf_puts(&out, "],\"allocated_by_frames\":[");
    for (size_t i = 0U; i < aframes.n; ++i) { if (i > 0U) { mnai_buf_putc(&out, ','); } mnai_qemit_str_redacted(&out, aframes.v[i], strlen(aframes.v[i]), &redacted, &sinfo); }
    mnai_buf_puts(&out, "],\"summary_line\":");
    if (summary_line != NULL) { mnai_qemit_str_redacted(&out, summary_line, strlen(summary_line), &redacted, &sinfo); } else { mnai_buf_puts(&out, "null"); }
    mnai_buf_puts(&out, ",\"stripped_lines\":"); mnai_buf_u64(&out, (uint64_t)stripped);
    mnai_buf_puts(&out, ",\"raw_bytes\":"); mnai_buf_u64(&out, (uint64_t)slen);
    mnai_buf_puts(&out, redacted ? ",\"redacted\":true" : ",\"redacted\":false");
    if (redacted) { mnai_append_sec_meta(&out, &sinfo); }
    mnai_buf_putc(&out, '}');

    free(sanitizer); free(error_kind); free(fault_op); free(summary_line);
    mnai_slist_free(&pframes); mnai_slist_free(&fframes); mnai_slist_free(&aframes);
    if (out.bad) { mnai_buf_free(&out); return -1; }
    mnai_buf_put(jb, out.d, out.n);
    mnai_buf_free(&out);
    return jb->bad ? -1 : 0;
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
    char sp_note[512];
    if (mnai_stage_encode_rel("note.txt", sp_note)) { (void)unlink(sp_note); }
    char revision[160], proposal_hx[65];
    mnai_sha256_hex((const uint8_t *)c_stg, strlen(c_stg), proposal_hx);
    mnai_revision_path("note.txt", proposal_hx, revision);
    (void)unlink(revision);
    (void)unlink(".mnai-stage/checkpoint.json");
    (void)rmdir(".mnai-stage");
    (void)unlink("note.txt");
    (void)unlink("sec.txt");
    if (fchdir(orig_fd) != 0) { close(orig_fd); return 1; }
    close(orig_fd);
    (void)rmdir(td);
    if (fail) { return 1; }
#endif
#ifdef _WIN32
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
static bool mnai_parse_qreq_from_jval(const mnai_jval_t *obj, mnai_qreq_t *out, mnai_qflt_t flt_buf[64], const char *gb_buf[16], const char *sel_buf[64], const char *hdr_buf[64], bool allow_id) {
    static const char *const k_all[] = {
        "id", "path", "format", "delimiter", "has_header", "headers", "array_path",
        "filters", "group_by", "select", "limit", "offset", "count_only", "schema_only"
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
        for (size_t i = 0U; i < v->n; ++i) {
            const mnai_jval_t *fi = v->items[i];
            if (!mnai_obj_keys_allowed(fi, fk, 3U)) { return false; }
            const mnai_jval_t *ff = mnai_jobj_get(fi, "field");
            const mnai_jval_t *fo = mnai_jobj_get(fi, "op");
            const mnai_jval_t *fv = mnai_jobj_get(fi, "value");
            if (ff == NULL || ff->type != MNAI_JSTR || fv == NULL || fv->type != MNAI_JSTR) { return false; }
            if (fo != NULL && fo->type != MNAI_JSTR) { return false; }
            flt_buf[i].field = ff->s;
            flt_buf[i].op = (fo != NULL) ? fo->s : "eq";
            flt_buf[i].value = fv->s;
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
    if ((v = mnai_jobj_get(obj, "limit")) != NULL) {
        uint64_t lv = 0ULL;
        if (!mnai_jval_to_u64(v, &lv) || lv > 200ULL) { return false; }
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

static void mnai_emit_tools_list(const char *id_s, bool read_only) {
    const char *ro = "{\"readOnlyHint\":true,\"destructiveHint\":false,\"idempotentHint\":true,\"openWorldHint\":false}";
    const char *rw = "{\"readOnlyHint\":false,\"destructiveHint\":false,\"idempotentHint\":false,\"openWorldHint\":false}";
    mnai_buf_t b; mnai_buf_init(&b);
    mnai_buf_puts(&b, "{\"jsonrpc\":\"2.0\",\"id\":"); mnai_buf_puts(&b, id_s);
    mnai_buf_puts(&b, ",\"result\":{\"tools\":[");
    /* 1. workspace_read */
    mnai_buf_puts(&b, "{\"name\":\"workspace_read\",\"description\":\"Batch up to 16 files/line ranges in ONE call via reads[] (64 KiB cap), or read one path/range. Auto-redacts inline secrets with SHA-256.\",\"annotations\":");
    mnai_buf_puts(&b, ro);
    mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"start_line\":{\"type\":\"integer\",\"minimum\":1},\"end_line\":{\"type\":\"integer\",\"minimum\":1},\"reads\":{\"type\":\"array\",\"maxItems\":16,\"items\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"path\":{\"type\":\"string\"},\"start_line\":{\"type\":\"integer\",\"minimum\":1},\"end_line\":{\"type\":\"integer\",\"minimum\":1}},\"required\":[\"path\"],\"additionalProperties\":false}}},\"additionalProperties\":false}},");
    /* 2. workspace_search */
    mnai_buf_puts(&b, "{\"name\":\"workspace_search\",\"description\":\"Stream-search UTF-8 files (up to 16 MiB). Returns exact total_matches and scan_complete on page 1; use patterns[] (up to 16), count_only:true, or include_total_count:true.\",\"annotations\":");
    mnai_buf_puts(&b, ro);
    mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"pattern\":{\"type\":\"string\"},\"patterns\":{\"type\":\"array\",\"maxItems\":16,\"items\":{\"type\":\"string\"}},\"path\":{\"type\":\"string\"},\"cursor\":{\"type\":\"string\"},\"compact\":{\"type\":\"boolean\"},\"count_only\":{\"type\":\"boolean\"},\"include_total_count\":{\"type\":\"boolean\"},\"context_lines\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":20}},\"additionalProperties\":false}},");
    /* 3. workspace_list */
    mnai_buf_puts(&b, "{\"name\":\"workspace_list\",\"description\":\"List jailed workspace files (sorted paths, bytes, lines, UTF-8, SHA-256) with pagination.\",\"annotations\":");
    mnai_buf_puts(&b, ro);
    mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"cursor\":{\"type\":\"string\"}},\"additionalProperties\":false}},");
    /* 4. workspace_query */
    mnai_buf_puts(&b, "{\"name\":\"workspace_query\",\"description\":\"Batch up to 16 queries across CSV/TSV/DSV/JSON/JSONL files in ONE call via queries[], or query one path (filters, group_by, select, count_only, schema_only, redaction, SHA-256).\",\"annotations\":");
    mnai_buf_puts(&b, ro);
    mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"format\":{\"type\":\"string\",\"enum\":[\"auto\",\"csv\",\"tsv\",\"dsv\",\"json\",\"jsonl\",\"ndjson\"]},\"delimiter\":{\"type\":\"string\"},\"has_header\":{\"type\":\"boolean\"},\"headers\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"array_path\":{\"type\":\"string\"},\"filters\":{\"type\":\"array\",\"items\":{\"type\":\"object\",\"properties\":{\"field\":{\"type\":\"string\"},\"op\":{\"type\":\"string\",\"enum\":[\"eq\",\"ne\",\"eq_ci\",\"contains\",\"icontains\",\"exact_contains\",\"starts_with\",\"in\"]},\"value\":{\"type\":\"string\"}},\"required\":[\"field\",\"value\"],\"additionalProperties\":false}},\"group_by\":{\"oneOf\":[{\"type\":\"string\"},{\"type\":\"array\",\"items\":{\"type\":\"string\"}}]},\"select\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"limit\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":200},\"offset\":{\"type\":\"integer\",\"minimum\":0},\"count_only\":{\"type\":\"boolean\"},\"schema_only\":{\"type\":\"boolean\"},\"queries\":{\"type\":\"array\",\"maxItems\":16,\"items\":{\"type\":\"object\"}}},\"additionalProperties\":false}},");
    /* 5. workspace_diff */
    mnai_buf_puts(&b, "{\"name\":\"workspace_diff\",\"description\":\"Compute multi-hunk unified diff or SHA-256-verified compact edit review (up to 1 MiB) vs staged proposal, target_path, or base/target.\",\"annotations\":");
    mnai_buf_puts(&b, ro);
    mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"target_path\":{\"type\":\"string\"},\"base\":{\"type\":\"string\"},\"target\":{\"type\":\"string\"},\"max_bytes\":{\"type\":\"integer\",\"minimum\":1},\"compact\":{\"type\":\"boolean\"}},\"required\":[\"path\"],\"additionalProperties\":false}},");
    /* 6. workspace_guard_scan */
    mnai_buf_puts(&b, "{\"name\":\"workspace_guard_scan\",\"description\":\"Batch-scan up to 16 paths via paths[], or one path, for secret tokens/denied filenames with SHA-256 verdicts.\",\"annotations\":");
    mnai_buf_puts(&b, ro);
    mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"paths\":{\"type\":\"array\",\"maxItems\":16,\"items\":{\"type\":\"string\"}}},\"additionalProperties\":false}},");
    /* 7. workspace_diagnostics */
    mnai_buf_puts(&b, "{\"name\":\"workspace_diagnostics\",\"description\":\"Losslessly deduplicate compiler/build JSONL logs (cargo/rustc/gcc/clang/linter) into unique error/warning groups with counts, spans, and SHA-256 expand/verify.\",\"annotations\":");
    mnai_buf_puts(&b, ro);
    mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"source\":{\"type\":\"string\"},\"action\":{\"type\":\"string\",\"enum\":[\"summarize\",\"expand\"]},\"expected_sha256\":{\"type\":\"string\"}},\"additionalProperties\":false}},");
    /* 8. workspace_sanitizer */
    mnai_buf_puts(&b, "{\"name\":\"workspace_sanitizer\",\"description\":\"Parse AddressSanitizer/UBSan/TSan/LSan crash logs into error_kind, top stack frames (fn+file+line), and host-path-scrubbed summary.\",\"annotations\":");
    mnai_buf_puts(&b, ro);
    mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"source\":{\"type\":\"string\"}},\"additionalProperties\":false}}");
    if (!read_only) {
        /* 9. workspace_stage_edit */
        mnai_buf_puts(&b, ",{\"name\":\"workspace_stage_edit\",\"description\":\"Stage UTF-8 edit under .mnai-stage/ (live untouched) via edits[] (line-range or old_text/new_text) or full content. Optional expected_base_sha256 (<64-hex>|absent) rejects pre-stage drift. Set include_diff:true and checkpoint:true for atomic diff+checkpoint in ONE call.\",\"annotations\":");
        mnai_buf_puts(&b, rw);
        mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"content\":{\"type\":\"string\"},\"edits\":{\"type\":\"array\",\"maxItems\":64,\"items\":{\"type\":\"object\",\"properties\":{\"start_line\":{\"type\":\"integer\",\"minimum\":1},\"end_line\":{\"type\":\"integer\",\"minimum\":1},\"replacement\":{\"type\":\"string\"},\"old_text\":{\"type\":\"string\"},\"new_text\":{\"type\":\"string\"}},\"additionalProperties\":false}},\"dry_run\":{\"type\":\"boolean\"},\"include_diff\":{\"type\":\"boolean\"},\"checkpoint\":{\"type\":\"boolean\"},\"expected_base_sha256\":{\"type\":\"string\"}},\"required\":[\"path\",\"dry_run\"],\"additionalProperties\":false}},");
        /* 10. workspace_checkpoint */
        mnai_buf_puts(&b, "{\"name\":\"workspace_checkpoint\",\"description\":\"Record deterministic SHA-256 workspace/staging snapshot at .mnai-stage/checkpoint.json.\",\"annotations\":");
        mnai_buf_puts(&b, rw);
        mnai_buf_puts(&b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{},\"required\":[],\"additionalProperties\":false}}");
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
                printf("{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"protocolVersion\":\"2025-11-25\",\"supportedVersions\":[\"2025-11-25\"],\"serverInfo\":{\"name\":\"mnai\",\"version\":\"%s\"},\"capabilities\":{\"tools\":{}},\"instructions\":\"Batch multi-file calls: workspace_read(reads[]), workspace_query(queries[]), workspace_search(patterns[]), workspace_guard_scan(paths[]). Use workspace_diagnostics for build JSONL, workspace_sanitizer for ASan/UBSan logs, workspace_diff for hunks, and workspace_stage_edit(edits[],include_diff:true,checkpoint:true) for atomic staging. Relative paths only.\"}}\n", id_s, MNAI_VERSION);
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
            const char *search_pats[MNAI_MAX_BATCH_ITEMS] = {NULL};
            size_t n_search_pats = 0U;
            bool search_compact = true, search_count_only = false, search_inc_total = false;
            uint64_t search_ctx = 0ULL;
            const char *cursor_s = NULL;
            const char *guard_paths[MNAI_MAX_BATCH_ITEMS] = {NULL};
            size_t n_guard_paths = 0U;
            mnai_edit_item_t stage_edits[MNAI_MAX_EDIT_ITEMS];
            memset(stage_edits, 0, sizeof(stage_edits));
            size_t n_stage_edits = 0U;
            bool stage_inc_diff = false, stage_ckpt = false;
            const char *stage_expected_base = NULL;
            mnai_qreq_t single_q;
            memset(&single_q, 0, sizeof(single_q));
            mnai_qflt_t sq_flts[64]; const char *sq_gb[16]; const char *sq_sel[64]; const char *sq_hdr[64];
            mnai_qreq_t *batch_qs = NULL;
            mnai_qflt_t (*bq_flts)[64] = NULL;
            const char *(*bq_gb)[16] = NULL;
            const char *(*bq_sel)[64] = NULL;
            const char *(*bq_hdr)[64] = NULL;
            size_t n_batch_qs = 0U;
            bool query_is_batch = false;

            if (is_read) {
                static const char *const rk[] = {"path", "start_line", "end_line", "reads"};
                schema_ok = (vargs != NULL) && mnai_obj_keys_allowed(args, rk, 4U);
                const mnai_jval_t *vr = mnai_jobj_get(args, "reads");
                const mnai_jval_t *vp = mnai_jobj_get(args, "path");
                if (schema_ok && vr != NULL) {
                    if (vp != NULL || mnai_jobj_get(args, "start_line") != NULL || mnai_jobj_get(args, "end_line") != NULL ||
                        vr->type != MNAI_JARR || vr->n == 0U || vr->n > MNAI_MAX_BATCH_ITEMS) { schema_ok = false; }
                    else {
                        static const char *const rik[] = {"id", "path", "start_line", "end_line"};
                        path_ok = true; sym_ok = true;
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
                            if (mnai_is_path_denied(ip->s) || mnai_is_internal_rel(ip->s)) { path_ok = false; }
                            if (mnai_has_symlink(ip->s)) { sym_ok = false; }
                        }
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
                static const char *const sk[] = {"pattern", "pat", "query", "patterns", "path", "cursor", "compact", "count_only", "include_total_count", "context_lines"};
                schema_ok = (vargs != NULL) && mnai_obj_keys_allowed(args, sk, 10U);
                const mnai_jval_t *vp1 = mnai_jobj_get(args, "pattern");
                const mnai_jval_t *vp2 = mnai_jobj_get(args, "pat");
                const mnai_jval_t *vp3 = mnai_jobj_get(args, "query");
                const mnai_jval_t *vpa = mnai_jobj_get(args, "patterns");
                int pcnt = (vp1 != NULL) + (vp2 != NULL) + (vp3 != NULL) + (vpa != NULL);
                if (pcnt != 1) { schema_ok = false; }
                if (schema_ok && vpa != NULL) {
                    if (vpa->type != MNAI_JARR || vpa->n == 0U || vpa->n > MNAI_MAX_BATCH_ITEMS) { schema_ok = false; }
                    else {
                        for (size_t i = 0U; i < vpa->n; ++i) {
                            if (vpa->items[i]->type != MNAI_JSTR || vpa->items[i]->n == 0U || vpa->items[i]->n > 256U) { schema_ok = false; break; }
                            search_pats[i] = vpa->items[i]->s;
                        }
                        n_search_pats = vpa->n;
                    }
                } else if (schema_ok) {
                    const mnai_jval_t *spv = vp1 ? vp1 : (vp2 ? vp2 : vp3);
                    if (spv->type != MNAI_JSTR || spv->n == 0U || spv->n > 256U) { schema_ok = false; }
                    else { search_pats[0] = spv->s; n_search_pats = 1U; }
                }
                const mnai_jval_t *vcmp = mnai_jobj_get(args, "compact");
                const mnai_jval_t *vco = mnai_jobj_get(args, "count_only");
                const mnai_jval_t *vit = mnai_jobj_get(args, "include_total_count");
                const mnai_jval_t *vctx = mnai_jobj_get(args, "context_lines");
                const mnai_jval_t *vcur = mnai_jobj_get(args, "cursor");
                const mnai_jval_t *vp = mnai_jobj_get(args, "path");
                if (vcmp != NULL) { if (vcmp->type != MNAI_JBOOL) { schema_ok = false; } else { search_compact = vcmp->b; } }
                if (vco != NULL) { if (vco->type != MNAI_JBOOL) { schema_ok = false; } else { search_count_only = vco->b; } }
                if (vit != NULL) { if (vit->type != MNAI_JBOOL) { schema_ok = false; } else { search_inc_total = vit->b; } }
                if (vctx != NULL) { if (!mnai_jval_to_u64(vctx, &search_ctx) || search_ctx > MNAI_MAX_CONTEXT_LINES) { schema_ok = false; } }
                if (vcur != NULL) { if (vcur->type != MNAI_JSTR) { schema_ok = false; } else { cursor_s = vcur->s; } }
                if (vp != NULL) { if (vp->type != MNAI_JSTR) { schema_ok = false; } else { tp = vp->s; } }
                if (schema_ok) {
                    if (tp == NULL || tp[0] == '\0' || strcmp(tp, ".") == 0) { path_ok = true; sym_ok = true; }
                    else {
                        char norm[256]; bool isf = false; (void)isf;
                        size_t tl = strlen(tp);
                        while (tl > 1U && tp[tl - 1U] == '/') { --tl; }
                        if (tl >= sizeof(norm)) { path_ok = false; sym_ok = false; }
                        else {
                            memcpy(norm, tp, tl); norm[tl] = '\0';
                            path_ok = !mnai_is_path_denied(norm) && !mnai_is_internal_rel(norm);
                            sym_ok = !mnai_has_symlink(norm);
                        }
                    }
                }
            } else if (is_list) {
                static const char *const lk[] = {"path", "cursor"};
                schema_ok = mnai_obj_keys_allowed(args, lk, 2U);
                const mnai_jval_t *vp = mnai_jobj_get(args, "path");
                const mnai_jval_t *vcur = mnai_jobj_get(args, "cursor");
                if (vp != NULL) { if (vp->type != MNAI_JSTR) { schema_ok = false; } else { tp = vp->s; } }
                if (vcur != NULL) { if (vcur->type != MNAI_JSTR) { schema_ok = false; } else { cursor_s = vcur->s; } }
                if (schema_ok) {
                    if (tp == NULL || tp[0] == '\0' || strcmp(tp, ".") == 0) { path_ok = true; sym_ok = true; }
                    else {
                        char norm[256]; size_t tl = strlen(tp);
                        while (tl > 1U && tp[tl - 1U] == '/') { --tl; }
                        if (tl >= sizeof(norm)) { path_ok = false; sym_ok = false; }
                        else {
                            memcpy(norm, tp, tl); norm[tl] = '\0';
                            path_ok = !mnai_is_path_denied(norm) && !mnai_is_internal_rel(norm);
                            sym_ok = !mnai_has_symlink(norm);
                        }
                    }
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
                        if (!batch_qs || !bq_flts || !bq_gb || !bq_sel || !bq_hdr) { schema_ok = false; }
                        else {
                            path_ok = true; sym_ok = true;
                            for (size_t i = 0U; i < n_batch_qs; ++i) {
                                if (!mnai_parse_qreq_from_jval(vqs->items[i], &batch_qs[i], bq_flts[i], bq_gb[i], bq_sel[i], bq_hdr[i], true)) { schema_ok = false; break; }
                                const char *ep = (batch_qs[i].path != NULL && batch_qs[i].path[0] != '\0') ? batch_qs[i].path : tp;
                                if (ep != NULL && ep[0] != '\0') {
                                    if (mnai_is_path_denied(ep) || mnai_is_internal_rel(ep)) { path_ok = false; }
                                    if (mnai_has_symlink(ep)) { sym_ok = false; }
                                }
                            }
                        }
                    } else if (schema_ok) {
                        /* Empty or >16 queries: let mnai_op_query_batch return clean abstain */
                        n_batch_qs = vqs->n;
                        path_ok = true; sym_ok = true;
                    }
                } else {
                    schema_ok = (vargs != NULL) && mnai_parse_qreq_from_jval(args, &single_q, sq_flts, sq_gb, sq_sel, sq_hdr, false);
                    if (schema_ok && (single_q.path == NULL || single_q.path[0] == '\0')) { schema_ok = false; }
                    if (schema_ok) {
                        tp = single_q.path;
                        path_ok = !mnai_is_path_denied(tp) && !mnai_is_internal_rel(tp);
                        sym_ok = !mnai_has_symlink(tp);
                    }
                }
            } else if (is_diff) {
                static const char *const dk[] = {"path", "target_path", "base", "target", "max_bytes", "compact"};
                schema_ok = (vargs != NULL) && mnai_obj_keys_allowed(args, dk, 6U);
                const mnai_jval_t *vp = mnai_jobj_get(args, "path");
                const mnai_jval_t *vtp = mnai_jobj_get(args, "target_path");
                const mnai_jval_t *vb = mnai_jobj_get(args, "base");
                const mnai_jval_t *vt = mnai_jobj_get(args, "target");
                const mnai_jval_t *vmb = mnai_jobj_get(args, "max_bytes");
                const mnai_jval_t *vcmp = mnai_jobj_get(args, "compact");
                uint64_t mbv = 0ULL;
                if (vp == NULL || vp->type != MNAI_JSTR ||
                    (vtp != NULL && vtp->type != MNAI_JSTR) ||
                    ((vb != NULL) != (vt != NULL)) ||
                    (vb != NULL && (vb->type != MNAI_JSTR || vt->type != MNAI_JSTR || vtp != NULL)) ||
                    (vmb != NULL && (!mnai_jval_to_u64(vmb, &mbv) || mbv == 0ULL)) ||
                    (vcmp != NULL && vcmp->type != MNAI_JBOOL)) { schema_ok = false; }
                else {
                    tp = vp->s;
                    path_ok = !mnai_is_path_denied(tp) && !mnai_is_internal_rel(tp);
                    sym_ok = (vb != NULL) ? true : !mnai_has_symlink(tp);
                    if (vtp != NULL) {
                        if (mnai_is_path_denied(vtp->s) || mnai_is_internal_rel(vtp->s)) { path_ok = false; }
                        if (mnai_has_symlink(vtp->s)) { sym_ok = false; }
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
                static const char *const dg[] = {"path", "source", "action", "expected_sha256"};
                schema_ok = (vargs != NULL) && mnai_obj_keys_allowed(args, dg, 4U);
                const mnai_jval_t *vp = mnai_jobj_get(args, "path");
                const mnai_jval_t *vs = mnai_jobj_get(args, "source");
                const mnai_jval_t *va = mnai_jobj_get(args, "action");
                const mnai_jval_t *vh = mnai_jobj_get(args, "expected_sha256");
                if ((vp == NULL && vs == NULL) || (vp != NULL && vp->type != MNAI_JSTR) ||
                    (vs != NULL && vs->type != MNAI_JSTR) ||
                    (va != NULL && (va->type != MNAI_JSTR || (strcmp(va->s, "summarize") != 0 && strcmp(va->s, "expand") != 0))) ||
                    (vh != NULL && vh->type != MNAI_JSTR)) { schema_ok = false; }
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
                static const char *const stk[] = {"path", "content", "edits", "dry_run", "include_diff", "checkpoint", "expected_base_sha256"};
                schema_ok = (vargs != NULL) && mnai_obj_keys_allowed(args, stk, 7U);
                const mnai_jval_t *vp = mnai_jobj_get(args, "path");
                const mnai_jval_t *vc = mnai_jobj_get(args, "content");
                const mnai_jval_t *ve = mnai_jobj_get(args, "edits");
                const mnai_jval_t *vd = mnai_jobj_get(args, "dry_run");
                const mnai_jval_t *vidf = mnai_jobj_get(args, "include_diff");
                const mnai_jval_t *vck = mnai_jobj_get(args, "checkpoint");
                const mnai_jval_t *veb = mnai_jobj_get(args, "expected_base_sha256");
                if (vp == NULL || vp->type != MNAI_JSTR || vd == NULL || vd->type != MNAI_JBOOL ||
                    ((vc != NULL) == (ve != NULL)) ||
                    (vc != NULL && vc->type != MNAI_JSTR) ||
                    (vidf != NULL && vidf->type != MNAI_JBOOL) ||
                    (vck != NULL && vck->type != MNAI_JBOOL) ||
                    (veb != NULL && (veb->type != MNAI_JSTR || !mnai_expected_base_ok(veb->s, veb->n)))) { schema_ok = false; }
                else {
                    tp = vp->s; dry = vd->b;
                    if (vidf != NULL) { stage_inc_diff = vidf->b; }
                    if (vck != NULL) { stage_ckpt = vck->b; }
                    if (veb != NULL) { stage_expected_base = veb->s; }
                    if (ve != NULL) {
                        if (ve->type != MNAI_JARR || ve->n == 0U || ve->n > MNAI_MAX_EDIT_ITEMS) { schema_ok = false; }
                        else {
                            static const char *const eik[] = {"start_line", "end_line", "replacement", "old_text", "new_text"};
                            bool seen_mode = false, line_mode = false;
                            for (size_t i = 0U; i < ve->n; ++i) {
                                const mnai_jval_t *it = ve->items[i];
                                if (!mnai_obj_keys_allowed(it, eik, 5U)) { schema_ok = false; break; }
                                const mnai_jval_t *esl = mnai_jobj_get(it, "start_line");
                                const mnai_jval_t *eel = mnai_jobj_get(it, "end_line");
                                const mnai_jval_t *erep = mnai_jobj_get(it, "replacement");
                                const mnai_jval_t *eold = mnai_jobj_get(it, "old_text");
                                const mnai_jval_t *enew = mnai_jobj_get(it, "new_text");
                                bool has_lr = (esl != NULL || eel != NULL || erep != NULL);
                                bool has_ot = (eold != NULL || enew != NULL);
                                if (has_lr == has_ot) { schema_ok = false; break; }
                                if (has_lr) {
                                    uint64_t slv = 0ULL, elv = 0ULL;
                                    if (esl == NULL || eel == NULL || erep == NULL || erep->type != MNAI_JSTR ||
                                        !mnai_jval_to_u64(esl, &slv) || slv == 0ULL ||
                                        !mnai_jval_to_u64(eel, &elv) || elv < slv) { schema_ok = false; break; }
                                    if (seen_mode && !line_mode) { schema_ok = false; break; }
                                    seen_mode = true; line_mode = true;
                                    stage_edits[i].is_line_range = true;
                                    stage_edits[i].start_line = slv;
                                    stage_edits[i].end_line = elv;
                                    stage_edits[i].replacement = erep->s;
                                    stage_edits[i].replacement_len = erep->n;
                                } else {
                                    if (eold == NULL || enew == NULL || eold->type != MNAI_JSTR || eold->n == 0U || enew->type != MNAI_JSTR) { schema_ok = false; break; }
                                    if (seen_mode && line_mode) { schema_ok = false; break; }
                                    seen_mode = true; line_mode = false;
                                    stage_edits[i].is_line_range = false;
                                    stage_edits[i].old_text = eold->s;
                                    stage_edits[i].old_text_len = eold->n;
                                    stage_edits[i].new_text = enew->s;
                                    stage_edits[i].new_text_len = enew->n;
                                }
                            }
                            n_stage_edits = ve->n;
                        }
                    }
                    if (schema_ok) {
                        path_ok = !mnai_is_path_denied(tp) && !mnai_is_internal_rel(tp);
                        sym_ok = !mnai_has_symlink(tp) && (!stage_ckpt || !mnai_pal_is_symlink(".mnai-stage"));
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
                free(batch_qs); free(bq_flts); free(bq_gb); free(bq_sel); free(bq_hdr);
                mnai_jval_free(req); mnai_mcp_err(id_s, -32602, "INVALID_ARGUMENTS"); fflush(stdout); continue;
            }
            bool frame_clean = !mnai_has_secret_prefix(ln, n) && !mnai_jval_has_secret(req);
            bool under_cap = (max_calls == 0ULL) ? true : (calls <= max_calls);
            bool confirmed = read_only ? (!is_ckpt && !is_stage) : (!is_stage || dry || allow_stage);
            if (!mnai_eval_tool_gate(mnai_is_allowed_mcp_tool(tn), path_ok, sym_ok, frame_clean, under_cap, confirmed)) {
                free(batch_qs); free(bq_flts); free(bq_gb); free(bq_sel); free(bq_hdr);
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
                orc = mnai_search_ex(search_pats, n_search_pats, tp != NULL ? tp : "", cursor_s, search_compact, search_count_only, search_inc_total, (unsigned int)search_ctx, &res);
            } else if (is_list) {
                orc = mnai_op_list(tp != NULL ? tp : "", cursor_s, &res);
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
                if (vb != NULL && vt != NULL) {
                    size_t eff_mb = (mb > 0ULL) ? clamped_mb : 4096U;
                    orc = mnai_op_compact_edit_review(tp, vb->s, vb->n, vt->s, vt->n, eff_mb, &res);
                } else if (vtp != NULL) {
                    size_t n1 = 0U, n2 = 0U;
                    uint8_t *b1 = mnai_raw_read_nofollow(tp, MNAI_MAX_REVIEW_BYTES, &n1);
                    uint8_t *b2 = (b1 != NULL) ? mnai_raw_read_nofollow(vtp->s, MNAI_MAX_REVIEW_BYTES, &n2) : NULL;
                    if (b1 == NULL || b2 == NULL) { free(b1); free(b2); orc = -1; }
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
                    loaded = mnai_raw_read_nofollow(tp, MNAI_MAX_DIAG_BYTES, &data_n);
                    if (loaded == NULL) { orc = -1; } else { data_p = (const char *)loaded; }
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
                        orc = mnai_op_diag_summarize(data_p, data_n, &res);
                    }
                }
                free(loaded);
            } else if (is_san) {
                const mnai_jval_t *vs = mnai_jobj_get(args, "source");
                uint8_t *loaded = NULL; const char *data_p = NULL; size_t data_n = 0U;
                if (tp != NULL) {
                    loaded = mnai_raw_read_nofollow(tp, MNAI_MAX_DIAG_BYTES, &data_n);
                    if (loaded == NULL) { orc = -1; } else { data_p = (const char *)loaded; }
                } else if (vs != NULL) { data_p = vs->s; data_n = vs->n; }
                if (data_p != NULL) { orc = mnai_op_sanitizer_summarize(data_p, data_n, &res); }
                free(loaded);
            } else if (is_stage) {
                if (n_stage_edits > 0U) {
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

            free(batch_qs); free(bq_flts); free(bq_gb); free(bq_sel); free(bq_hdr);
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
                const char *msg = (is_ckpt || orc == MNAI_CKPT_ERR) ? "INCOMPLETE_OR_UNSTABLE_CHECKPOINT" :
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
        printf("mnai %s (Machine-Native AI Toolkit, Apache-2.0)\ncode-slice FILE FIRST LAST | transcript-slice FILE FIRST LAST (1-based, inclusive)\nread | search | list | query | stage | diff | guard | diagnostics | sanitizer | fold | unfold | ctx-meter | mcp-serve | selftest\n", MNAI_VERSION);
        return 0;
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
        const char *dir = NULL, *cursor = NULL; bool compact = false, count_only = false, inc_total = false; uint64_t ctx = 0ULL;
        for (int k = 2; k < argc; ++k) {
            if (strcmp(argv[k], "--compact") == 0 && !compact) { compact = true; }
            else if (strcmp(argv[k], "--count-only") == 0 && !count_only) { count_only = true; }
            else if (strcmp(argv[k], "--include-total-count") == 0 && !inc_total) { inc_total = true; }
            else if ((strcmp(argv[k], "--context") == 0 || strcmp(argv[k], "-C") == 0) && ctx == 0ULL && k + 1 < argc) {
                if (!mnai_parse_u64(argv[++k], &ctx) || ctx > MNAI_MAX_CONTEXT_LINES) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
            } else if (strcmp(argv[k], "--pattern") == 0 && n_pats < MNAI_MAX_BATCH_ITEMS && k + 1 < argc) {
                pats[n_pats++] = argv[++k];
            } else if (strcmp(argv[k], "--cursor") == 0 && cursor == NULL && k + 1 < argc) { cursor = argv[++k]; }
            else if (argv[k][0] == '-') { return 2; }
            else if (n_pats == 0U) { pats[n_pats++] = argv[k]; }
            else if (dir == NULL) { dir = argv[k]; }
            else { return 2; }
        }
        if (n_pats == 0U) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        mnai_buf_t b; mnai_buf_init(&b);
        int rc = mnai_search_ex(pats, n_pats, dir ? dir : "", cursor, compact, count_only, inc_total, (unsigned int)ctx, &b);
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
        mnai_buf_free(&b); fprintf(stderr, "DENY\n"); return 2;
    }
    if (strcmp(c, "list") == 0) {
        const char *dir = NULL, *cursor = NULL;
        for (int k = 2; k < argc; ++k) {
            if (strcmp(argv[k], "--cursor") == 0 && cursor == NULL && k + 1 < argc) { cursor = argv[++k]; }
            else if (argv[k][0] == '-' || dir != NULL) { return 2; }
            else { dir = argv[k]; }
        }
        mnai_buf_t b; mnai_buf_init(&b); int rc = mnai_op_list(dir ? dir : "", cursor, &b);
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
        mnai_buf_free(&b); fprintf(stderr, "DENY\n"); return 2;
    }
    if (strcmp(c, "query") == 0) {
        mnai_qreq_t qr; memset(&qr, 0, sizeof(qr)); qr.has_header = true;
        mnai_qflt_t flts[64]; size_t n_flts = 0U; char *flt_dups[64] = {0};
        const char *gbs[16]; size_t n_gbs = 0U;
        const char *sels[64]; size_t n_sels = 0U; char *sel_dup = NULL;
        const char *hdrs[64]; size_t n_hdrs = 0U; char *hdr_dup = NULL;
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
                /* Format: FIELD:OP:VALUE or FIELD=VALUE (default eq) */
                char *d = mnai_strdup(argv[++k]);
                if (d == NULL) { rc = 1; break; }
                flt_dups[n_flts] = d;
                char *c1 = strchr(d, ':');
                char *c2 = (c1 != NULL) ? strchr(c1 + 1, ':') : NULL;
                if (c1 != NULL && c2 != NULL) {
                    *c1 = '\0'; *c2 = '\0';
                    flts[n_flts].field = d; flts[n_flts].op = c1 + 1; flts[n_flts].value = c2 + 1;
                    ++n_flts;
                } else {
                    char *eq = strchr(d, '=');
                    if (eq == NULL) { rc = 2; break; }
                    *eq = '\0';
                    flts[n_flts].field = d; flts[n_flts].op = "eq"; flts[n_flts].value = eq + 1;
                    ++n_flts;
                }
            } else if (strcmp(argv[k], "--group-by") == 0 && n_gbs < 16U && k + 1 < argc) { gbs[n_gbs++] = argv[++k]; }
            else if (strcmp(argv[k], "--select") == 0 && sel_dup == NULL && k + 1 < argc) {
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
                if (!mnai_parse_u64(argv[++k], &max_bytes) || max_bytes == 0ULL) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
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
        const char *path = NULL, *exp_sha = NULL;
        for (int k = 2; k < argc; ++k) {
            if (strcmp(argv[k], "--stdin") == 0 && !use_stdin) { use_stdin = true; }
            else if (strcmp(argv[k], "--expand") == 0 && !do_expand) { do_expand = true; }
            else if (strcmp(argv[k], "--raw") == 0 && !raw_out) { raw_out = true; }
            else if (strcmp(argv[k], "--sha256") == 0 && exp_sha == NULL && k + 1 < argc) { exp_sha = argv[++k]; }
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
            rc = mnai_op_diag_summarize((const char *)raw, sn, &b);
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
        if (eb.d != NULL && eb.n > 0U) { fprintf(stderr, "%s\n", eb.d); } else { fprintf(stderr, "ERR_INCOMPLETE_OR_UNSTABLE_CHECKPOINT\n"); }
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
