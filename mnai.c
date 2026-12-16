/* SPDX-License-Identifier: Apache-2.0 */
#ifndef _WIN32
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
#define O_NOFOLLOW 0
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
    static const char *const allow[8] = {"workspace_read", "workspace_search", "workspace_list", "workspace_stage_edit", "workspace_diff", "workspace_checkpoint", "workspace_guard_scan", "session_checkpoint"};
    if (s == NULL) { return false; }
    for (int i = 0; i < 8; ++i) { if (strcmp(s, allow[i]) == 0) { return true; } }
    return false;
}

static unsigned char mnai_lower_ch(unsigned char c) { return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + 32U) : c; }
static bool mnai_is_word_ch(char c) {
    unsigned char u = (unsigned char)c;
    return (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || u == '_';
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
    size_t t = slen - 4U;
    if (s[t] == '.' && mnai_lower_ch((unsigned char)s[t + 1U]) == 'e' && mnai_lower_ch((unsigned char)s[t + 2U]) == 'n' && mnai_lower_ch((unsigned char)s[t + 3U]) == 'v') { return true; }
    return false;
}
bool mnai_is_path_denied(const char *p) {
    size_t n = (p != NULL) ? strlen(p) : 0U;
    if (n == 0U || n > MNAI_MAX_PATH_LEN || p[0] == '/' || p[0] == '\\' || p[0] == ':' || p[n - 1U] == '/' || p[n - 1U] == '\\' || memchr(p, ':', n) != NULL) { return true; }
    for (size_t k = 0U; k < n; ++k) { unsigned char uc = (unsigned char)p[k]; if (uc < 32U || uc == 127U) { return true; } }
    for (size_t pos = 0U; pos < n;) {
        size_t e = pos;
        while (e < n && p[e] != '/' && p[e] != '\\') { ++e; }
        size_t slen = e - pos;
        if (slen == 0U || (slen == 1U && p[pos] == '.') || (slen == 2U && p[pos] == '.' && p[pos + 1U] == '.') || mnai_is_dotenv_seg(p + pos, slen)) { return true; }
        pos = e + 1U;
    }
    if (mnai_has_pair(p, n, ".ss", "h") && n == 4U) { return true; }
    if (mnai_has_pair(p, n, ".aw", "s") && n == 4U) { return true; }
    return mnai_has_pair(p, n, ".ss", "h/") || mnai_has_pair(p, n, ".ss", "h\\") || mnai_has_pair(p, n, ".aw", "s/") ||
           mnai_has_pair(p, n, ".aw", "s\\") || mnai_has_pair(p, n, ".gnu", "pg") || mnai_has_pair(p, n, "id_", "rsa") || mnai_has_pair(p, n, "id_ed", "25519");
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
        pos = e + 1U;
    }
    return false;
}
static bool mnai_internal_segment(const char *p, size_t n) {
    if (n!=4 && n!=11) { return false; }
    const char *word=n==4 ? ".git" : ".mnai-stage";
    for (size_t i=0;i<n;++i) {
        if (mnai_lower_ch((unsigned char)p[i])!=(unsigned char)word[i]) { return false; }
    }
    return true;
}
static bool mnai_is_internal_rel(const char *p) {
    if (p == NULL) { return true; }
    for (size_t pos = 0U; p[pos] != '\0';) {
        size_t e = pos;
        while (p[e] != '\0' && p[e] != '/' && p[e] != '\\') { ++e; }
        size_t slen = e - pos;
        if (mnai_internal_segment(p+pos,slen)) { return true; }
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

static bool mnai_secret_tok_at(const char *t, size_t n, size_t i) {
    if (i + 3U < n && t[i] == 's' && t[i + 1U] == 'k' && t[i + 2U] == '-' && (i == 0U || !mnai_is_word_ch(t[i - 1U])) && mnai_is_word_ch(t[i + 3U])) { return true; }
    if (i + 6U <= n && memcmp(t + i, "AIz", 3U) == 0 && memcmp(t + i + 3U, "aSy", 3U) == 0) { return true; }
    if (i + 4U <= n && memcmp(t + i, "AK", 2U) == 0 && memcmp(t + i + 2U, "IA", 2U) == 0) { return true; }
    if (i + 4U <= n && memcmp(t + i, "gh", 2U) == 0 && memcmp(t + i + 2U, "p_", 2U) == 0) { return true; }
    if (i + 11U <= n && memcmp(t + i, "github_", 7U) == 0 && memcmp(t + i + 7U, "pat_", 4U) == 0) { return true; }
    return false;
}
bool mnai_has_secret_prefix(const char *t, size_t n) {
    if (t == NULL || n < 4U) { return false; }
    for (size_t i = 0U; i < n; ++i) { if (mnai_secret_tok_at(t, n, i)) { return true; } }
    return mnai_has_pair(t, n, "-----BE", "GIN ") || mnai_has_pair(t, n, "PRIV", "ATE KEY");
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
    if (b->n + add + 1U <= b->c) { return true; }
    size_t nc = (b->c == 0U) ? 256U : b->c;
    while (nc < b->n + add + 1U) { nc *= 2U; }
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

static bool mnai_is_tok_delim(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '"' || c == '\'' || c == ',' || c == ';' || c == ')' || c == ']' || c == '}' || c == '>';
}
static void mnai_redact_line(const char *s, size_t n, bool *in_pem, bool *out_red, mnai_buf_t *out) {
    size_t bn = n;
    while (bn > 0U && (s[bn - 1U] == '\n' || s[bn - 1U] == '\r')) { --bn; }
    if (*in_pem) {
        *out_red = true; mnai_buf_puts(out, "[REDACTED]");
        if (mnai_has_pair(s, bn, "-----EN", "D ")) { *in_pem = false; }
        mnai_buf_put(out, s + bn, n - bn); return;
    }
    if (mnai_has_pair(s, bn, "-----BE", "GIN ") || mnai_has_pair(s, bn, "PRIV", "ATE KEY")) {
        *out_red = true;
        if (mnai_has_pair(s, bn, "-----BE", "GIN ") && !mnai_has_pair(s, bn, "-----EN", "D ")) { *in_pem = true; }
        mnai_buf_puts(out, "[REDACTED]");
        mnai_buf_put(out, s + bn, n - bn); return;
    }
    if (!mnai_has_secret_prefix(s, bn)) { mnai_buf_put(out, s, n); return; }
    *out_red = true;
    for (size_t i = 0U; i < bn;) {
        if (mnai_secret_tok_at(s, bn, i)) {
            mnai_buf_puts(out, "[REDACTED]");
            while (i < bn && !mnai_is_tok_delim(s[i])) { ++i; }
        } else { mnai_buf_putc(out, s[i]); ++i; }
    }
    mnai_buf_put(out, s + bn, n - bn);
}
static void mnai_redact_bytes(const char *s, size_t n, bool *out_red, size_t *out_lines, mnai_buf_t *out) {
    bool in_pem = false; *out_red = false; size_t lns = 0U;
    for (size_t pos = 0U; pos < n;) {
        size_t e = pos;
        while (e < n && s[e] != '\n') { ++e; }
        if (e < n && s[e] == '\n') { ++e; }
        ++lns; mnai_redact_line(s + pos, e - pos, &in_pem, out_red, out); pos = e;
    }
    if (out->n == 0U && !out->bad) { mnai_buf_put(out, "", 0U); }
    *out_lines = lns;
}

static const char *mnai_skip_ws(const char *p) { while (p != NULL && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) { ++p; } return p; }
static const char *mnai_metadata(const char *p, unsigned int depth);
static const char *mnai_find_json_val(const char *ln, const char *qkey, const char **after_key) {
    size_t kl = strlen(qkey);
    if (ln == NULL) { return NULL; }
    for (const char *p = ln; *p != '\0';) {
        if (*p == '"') {
            const char *qs = p++;
            while (*p != '\0' && *p != '"') { if (*p == '\\' && p[1] != '\0') { p += 2; } else { ++p; } }
            if (*p == '"') { ++p; }
            size_t tok_n = (size_t)(p - qs);
            const char * a = mnai_skip_ws(p);
            if (*a == ':') {
                if (tok_n == kl && memcmp(qs, qkey, kl) == 0) {
                    if (after_key != NULL) { *after_key = a + 1; }
                    return mnai_skip_ws(a + 1);
                }
                if (tok_n == 7U && memcmp(qs, "\"_meta\"", 7U) == 0) {
                    const char *skip = mnai_metadata(mnai_skip_ws(a + 1), 0U);
                    if (skip == NULL) { return NULL; }
                    p = skip; continue;
                }
            }
            p = a;
        } else { ++p; }
    }
    return NULL;
}
static bool mnai_extract_json_id(const char *ln, char out_id[64]) {
    const char *after = NULL, *v = mnai_find_json_val(ln, "\"id\"", &after);
    if (v == NULL) { memcpy(out_id, "null", 5U); return true; }
    if (mnai_find_json_val(after, "\"id\"", NULL) != NULL) { memcpy(out_id, "null", 5U); return false; }
    if (strncmp(v, "null", 4U) == 0) { const char *e = mnai_skip_ws(v + 4U); if (*e == ',' || *e == '}' || *e == '\0') { memcpy(out_id, "null", 5U); return true; } return false; }
    if (*v == '"') {
        size_t o = 0U; out_id[o++] = '"'; ++v;
        while (*v != '\0' && *v != '"') {
            if ((unsigned char)*v < 32U || o + 3U >= 64U) { memcpy(out_id, "null", 5U); return false; }
            if (*v == '\\') { out_id[o++] = *v++; if (*v == '\0' || (unsigned char)*v < 32U) { memcpy(out_id, "null", 5U); return false; } }
            out_id[o++] = *v++;
        }
        if (*v != '"') { memcpy(out_id, "null", 5U); return false; }
        out_id[o++] = '"'; out_id[o] = '\0'; return true;
    }
    if (*v == '-' || (*v >= '0' && *v <= '9')) {
        char *endp = NULL; errno = 0; long long iv = strtoll(v, &endp, 10);
        const char *e = mnai_skip_ws(endp);
        if (errno != 0 || endp == v || (*e != ',' && *e != '}' && *e != '\0')) { memcpy(out_id, "null", 5U); return false; }
        (void)snprintf(out_id, 64U, "%lld", iv); return true;
    }
    memcpy(out_id, "null", 5U); return false;
}
static int mnai_hex_val(char c) { if (c >= '0' && c <= '9') { return c - '0'; } if (c >= 'a' && c <= 'f') { return 10 + (c - 'a'); } if (c >= 'A' && c <= 'F') { return 10 + (c - 'A'); } return -1; }
/* Validate and decode the same scalar in both passes. The input pointer
 * starts on the u of a JSON Unicode escape and advances past its last digit. */
static const char *mnai_hex_unit(const char *p, uint32_t *unit) {
    *unit=0;
    if (*p!='u') { return NULL; }
    for (int i=0;i<4;++i) {
        int h=mnai_hex_val(*++p);
        if (h<0) { return NULL; }
        *unit=(*unit<<4)|(uint32_t)h;
    }
    return p+1;
}
static const char *mnai_json_scalar(const char *p, uint32_t *cp) {
    p=mnai_hex_unit(p,cp);
    if (!p || !*cp || (*cp>=0xdc00U && *cp<=0xdfffU)) { return NULL; }
    if (*cp>=0xd800U && *cp<=0xdbffU) {
        uint32_t low;
        if (*p!='\\') { return NULL; }
        p=mnai_hex_unit(p+1,&low);
        if (!p || low<0xdc00U || low>0xdfffU) { return NULL; }
        *cp=0x10000U+((*cp-0xd800U)<<10)+(low-0xdc00U);
    }
    return p;
}
static int mnai_json_get_str(const char *ln, const char *qkey, char *out, size_t cap) {
    const char *after = NULL, *v = mnai_find_json_val(ln, qkey, &after);
    if (v == NULL) { out[0] = '\0'; return 0; }
    if (mnai_find_json_val(after, qkey, NULL) != NULL || *v != '"') { out[0] = '\0'; return -1; }
    size_t o = 0U; ++v;
    while (*v != '\0') {
        unsigned char c = (unsigned char)*v;
        if (c == '"') { out[o] = '\0'; return 1; }
        if (c < 32U) { out[0] = '\0'; return -1; }
        if (c == '\\') {
            ++v; char esc = *v;
            if (esc == '"' || esc == '\\' || esc == '/') { if (o + 1U >= cap) { return -1; } out[o++] = esc; ++v; }
            else if (esc == 'b' || esc == 'f' || esc == 'n' || esc == 'r' || esc == 't') { if (o + 1U >= cap) { return -1; } out[o++] = (esc == 'n') ? '\n' : ((esc == 'r') ? '\r' : ((esc == 't') ? '\t' : ((esc == 'f') ? '\f' : '\b'))); ++v; }
            else if (esc == 'u') {
                uint32_t cp;
                v=mnai_json_scalar(v,&cp);
                if (!v) { return -1; }
                if (cp < 0x80U) { if (o + 1U >= cap) { return -1; } out[o++] = (char)cp; }
                else if (cp < 0x800U) { if (o + 2U >= cap) { return -1; } out[o++] = (char)(0xC0U | (cp >> 6)); out[o++] = (char)(0x80U | (cp & 0x3FU)); }
                else if (cp <= 0xffffU) { if (o + 3U >= cap) { return -1; } out[o++] = (char)(0xE0U | (cp >> 12)); out[o++] = (char)(0x80U | ((cp >> 6) & 0x3FU)); out[o++] = (char)(0x80U | (cp & 0x3FU)); }
                else {
                    if (o+4U>=cap) { return -1; }
                    out[o++]=(char)(0xf0U | (cp>>18));
                    out[o++]=(char)(0x80U | ((cp>>12)&63U));
                    out[o++]=(char)(0x80U | ((cp>>6)&63U));
                    out[o++]=(char)(0x80U | (cp&63U));
                }
            } else { return -1; }
        } else { if (o + 1U >= cap) { return -1; } out[o++] = (char)c; ++v; }
    }
    return -1;
}
/* Deliberately small tools/call grammar. Every key has one owner and one type.
 * Reject duplicate, escaped or unknown keys before extracting any arguments. */
enum { J_RPC=1, J_ID=2, J_METHOD=4, J_PARAMS=8, J_NAME=16, J_ARGS=32,
       J_PATH=64, J_CONTENT=128, J_DRY=256, J_QUERY=512, J_CURSOR=1024, J_COMPACT=2048,
       J_META=4096, J_START_LINE=8192, J_END_LINE=16384 };
static const char *mnai_end_string(const char *p) {
    if (*p != '"') { return NULL; }
    for (++p; *p; ++p) {
        if (*p == '"') { return p+1; }
        if ((unsigned char)*p < 32U) { return NULL; }
        if (*p == '\\') {
            ++p;
            if (*p == 'u') {
                uint32_t cp;
                const char *next=mnai_json_scalar(p,&cp);
                if (!next) { return NULL; }
                p=next-1;
            } else if (!*p || !strchr("\"\\/bfnrt",*p)) { return NULL; }
        }
    }
    return NULL;
}
/* Consume initialization or _meta metadata without interpreting it as tool arguments. */
static const char *mnai_metadata(const char *p, unsigned int depth) {
    if (depth>16) { return NULL; }
    if (*p=='"') { return mnai_end_string(p); }
    if (*p=='{' || *p=='[') {
        char close=*p=='{' ? '}' : ']';
        p=mnai_skip_ws(p+1);
        if (*p==close) { return p+1; }
        for (;;) {
            if (close=='}') {
                p=mnai_skip_ws(mnai_end_string(p));
                if (!p || *p!=':') { return NULL; }
                p=mnai_skip_ws(p+1);
            }
            p=mnai_skip_ws(mnai_metadata(p,depth+1));
            if (!p) { return NULL; }
            if (*p==close) { return p+1; }
            if (*p!=',') { return NULL; }
            p=mnai_skip_ws(p+1);
        }
    }
    if (!strncmp(p,"true",4) || !strncmp(p,"null",4)) { return p+4; }
    if (!strncmp(p,"false",5)) { return p+5; }
    if (*p=='-') { ++p; }
    if (*p<'0' || *p>'9') { return NULL; }
    if (*p=='0') { ++p; } else { while (*p>='0' && *p<='9') { ++p; } }
    if (*p=='.') { ++p; if (*p<'0' || *p>'9') { return NULL; } while (*p>='0' && *p<='9') { ++p; } }
    if (*p=='e' || *p=='E') { ++p; if (*p=='+' || *p=='-') { ++p; } if (*p<'0' || *p>'9') { return NULL; } while (*p>='0' && *p<='9') { ++p; } }
    return p;
}
static const char *mnai_call_object(const char *p, unsigned int level, unsigned int *seen, bool hello) {
    static const struct { const char *key; unsigned int field, level; } keys[] = {
        {"jsonrpc",J_RPC,0}, {"id",J_ID,0}, {"method",J_METHOD,0}, {"params",J_PARAMS,0},
        {"name",J_NAME,1}, {"arguments",J_ARGS,1}, {"_meta",J_META,1}, {"path",J_PATH,2}, {"content",J_CONTENT,2},
        {"dry_run",J_DRY,2}, {"pattern",J_QUERY,2}, {"pat",J_QUERY,2}, {"query",J_QUERY,2}, {"cursor",J_CURSOR,2}, {"compact",J_COMPACT,2}, {"start_line",J_START_LINE,2}, {"end_line",J_END_LINE,2}
    };
    if (*p!='{') { return NULL; }
    p=mnai_skip_ws(p+1);
    if (*p=='}') { return p+1; }
    for (;;) {
        const char *end=mnai_end_string(p);
        if (!end) { return NULL; }
        unsigned int field=0;
        for (size_t i=0; i<sizeof(keys)/sizeof(keys[0]); ++i) {
            size_t k=strlen(keys[i].key);
            if (keys[i].level==level && (size_t)(end-p)==k+2 && !memcmp(p+1,keys[i].key,k)) { field=keys[i].field; break; }
        }
        p=mnai_skip_ws(end);
        if (!field || (*seen & field) || *p!=':') { return NULL; }
        *seen |= field;
        p=mnai_skip_ws(p+1);
        if ((field==J_PARAMS && hello) || field==J_META) { p=*p=='{' ? mnai_metadata(p,0) : NULL; }
        else if (field==J_PARAMS || field==J_ARGS) { p=mnai_call_object(p,level+1,seen,false); }
        else if (field==J_DRY || field==J_COMPACT) {
            if (!strncmp(p,"true",4)) { p+=4; }
            else if (!strncmp(p,"false",5)) { p+=5; }
            else { return NULL; }
        } else if (field==J_START_LINE || field==J_END_LINE) {
            if (*p<'1' || *p>'9') { return NULL; }
            while (*p>='0' && *p<='9') { ++p; }
        } else if (field==J_ID && *p!='"') {
            if (*p=='-') { ++p; }
            if (*p<'0' || *p>'9') { return NULL; }
            if (*p=='0') { ++p; }
            else { while (*p>='0' && *p<='9') { ++p; } }
        } else if (field==J_RPC) {
            if (strncmp(p,"\"2.0\"",5)) { return NULL; }
            p+=5;
        } else { p=mnai_end_string(p); }
        if (!p) { return NULL; }
        p=mnai_skip_ws(p);
        if (*p=='}') { return p+1; }
        if (*p!=',') { return NULL; }
        p=mnai_skip_ws(p+1);
    }
}
static bool mnai_valid_call(const char *ln, const char *name) {
    unsigned int seen=0, required=J_RPC|J_ID|J_METHOD|J_PARAMS|J_NAME|J_ARGS, optional=J_META;
    const char *e=mnai_call_object(mnai_skip_ws(ln),0,&seen,false);
    if (!e || *mnai_skip_ws(e)) { return false; }
    if (!strcmp(name,"workspace_stage_edit")) { required|=J_PATH|J_CONTENT|J_DRY; }
    else if (!strcmp(name,"workspace_search")) { required|=J_QUERY; optional|=J_PATH|J_CURSOR|J_COMPACT; }
    else if (!strcmp(name,"workspace_list")) { required &= ~J_ARGS; optional|=J_ARGS|J_PATH|J_CURSOR; }
    else if (!strcmp(name,"workspace_read")) { required|=J_PATH; optional|=J_START_LINE|J_END_LINE; }
    else if (!strcmp(name,"workspace_checkpoint") || !strcmp(name,"session_checkpoint")) { required &= ~J_ARGS; optional|=J_ARGS; }
    else { required|=J_PATH; }
    return (seen & ~optional)==required;
}
static bool mnai_json_bool(const char *ln, const char *qkey) {
    const char *v = mnai_find_json_val(ln, qkey, NULL);
    if (v == NULL || strncmp(v, "true", 4U) != 0) { return false; }
    const char *e = mnai_skip_ws(v + 4U);
    return (*e == ',' || *e == '}' || *e == '\0');
}
static int mnai_json_u64(const char *ln, const char *qkey, uint64_t *out) {
    const char *after = NULL, *v = mnai_find_json_val(ln, qkey, &after);
    if (v == NULL) { *out = 0ULL; return 0; }
    if (mnai_find_json_val(after, qkey, NULL) != NULL || *v < '1' || *v > '9') { return -1; }
    char nb[24]; size_t o = 0U;
    while (*v >= '0' && *v <= '9') { if (o + 1U >= sizeof(nb)) { return -1; } nb[o++] = *v++; }
    nb[o] = '\0';
    const char *e = mnai_skip_ws(v);
    if ((*e != ',' && *e != '}' && *e != '\0') || !mnai_parse_u64(nb, out) || *out == 0ULL) { return -1; }
    return 1;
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

static uint8_t *mnai_raw_read_nofollow(const char *p, size_t max_sz, size_t *out_n) {
    if (mnai_has_symlink(p)) { return NULL; }
#ifdef _WIN32
    wchar_t wp[1024];
    if (!mnai_pal_is_reg(p) || !mnai_u8_to_w(p, wp, 1024U)) { return NULL; }
    FILE *f = _wfopen(wp, L"rb");
    if (f == NULL) { return NULL; }
    if (fseek(f, 0L, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz>=0L && (uint64_t)sz>(uint64_t)max_sz) { fclose(f); errno=EFBIG; return NULL; }
    if (sz < 0L || fseek(f, 0L, SEEK_SET) != 0) { fclose(f); return NULL; }
    uint8_t *b = (uint8_t *)malloc((size_t)sz + 1U);
    if (b == NULL) { fclose(f); return NULL; }
    size_t rd = (sz > 0L) ? fread(b, 1U, (size_t)sz, f) : 0U;
    bool exact=fgetc(f)==EOF && !ferror(f); fclose(f);
    if (!exact || rd != (size_t)sz) { free(b); return NULL; }
    b[rd] = 0U; *out_n = rd; return b;
#else
    int fd = open(p, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) { return NULL; }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) { close(fd); return NULL; }
    if ((uint64_t)st.st_size > (uint64_t)max_sz) { close(fd); errno=EFBIG; return NULL; }
    size_t sz = (size_t)st.st_size;
    uint8_t *b = (uint8_t *)malloc(sz + 1U);
    if (b == NULL) { close(fd); return NULL; }
    size_t off = 0U;
    while (off < sz) {
        ssize_t r = read(fd, b + off, sz - off);
        if (r <= 0) { free(b); close(fd); return NULL; }
        off += (size_t)r;
    }
    uint8_t extra;
    if (read(fd,&extra,1)!=0) { close(fd); free(b); return NULL; }
    close(fd); b[sz] = 0U; *out_n = sz; return b;
#endif
}
/* Complete the temporary file before publishing it in the same directory.
 * No-clobber mode rejects even another name for the source inode. */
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
        if (strcmp(tmp,p) == 0 || !mnai_u8_to_w(tmp, wtmp, 1024U)) { continue; }
        fd = CreateFileW(wtmp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    if (fd == INVALID_HANDLE_VALUE) { return -1; }
    DWORD wr = 0;
    bool ok = n <= UINT32_MAX && WriteFile(fd, d, (DWORD)n, &wr, NULL) && wr == n && FlushFileBuffers(fd);
    if (!CloseHandle(fd)) { ok = false; }
    if (ok && !mnai_has_symlink(p) && MoveFileExW(wtmp, wp, replace ? MOVEFILE_REPLACE_EXISTING : 0)) { return 0; }
    (void)DeleteFileW(wtmp);
    return -1;
#else
    strcpy(tmp + prefix, ".mnai-tmp-XXXXXX");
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
static int mnai_raw_write_nofollow(const char *p, const uint8_t *d, size_t n) {
    return mnai_publish(p, d, n, true);
}
static uint8_t *mnai_read_file(const char *p, size_t *out_n) {
    if (mnai_is_path_denied(p) || mnai_is_internal_rel(p)) { return NULL; }
    return mnai_raw_read_nofollow(p, MNAI_PAYLOAD_MAX, out_n);
}
static int mnai_write_file(const char *p, const uint8_t *d, size_t n) {
    if (mnai_is_path_denied(p) || mnai_is_internal_rel(p)) { return -1; }
    return mnai_publish(p, d, n, false);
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
static char *mnai_strdup(const char *s) {
    size_t n = strlen(s); char *d = (char *)malloc(n + 1U);
    if (d != NULL) { memcpy(d, s, n + 1U); }
    return d;
}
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
    while ((errno=0, de=readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") != 0 && strcmp(de->d_name, "..") != 0) {
            if (!mnai_slist_push(out, de->d_name)) { closedir(d); return false; }
        }
    }
    if (errno!=0) { closedir(d); return false; }
    if (closedir(d)!=0) { return false; }
#endif
    if (out->n > 1U) { qsort(out->v, out->n, sizeof(char *), mnai_cmp_cstr); }
    return true;
}
static const char *g_mnai_self_leaf = NULL;
typedef struct { size_t depth, limit, unavailable, symlinks, sample_n; char sample[4][128]; } mnai_coverage_t;
static void mnai_cov_note(mnai_coverage_t *cov, const char *p) {
    if (cov == NULL || cov->sample_n >= 4U || p == NULL || p[0] == '\0') { return; }
    size_t pn = strlen(p);
    if (mnai_has_secret_prefix(p, pn)) { return; }
    size_t cp = pn < 127U ? pn : 127U;
    memcpy(cov->sample[cov->sample_n], p, cp); cov->sample[cov->sample_n][cp] = '\0'; ++cov->sample_n;
}
static void mnai_collect_ws_files(const char *rel_prefix, unsigned int depth, mnai_slist_t *files, mnai_coverage_t *coverage, const char *exclude_seg) {
    if (depth>16U) { ++coverage->depth; mnai_cov_note(coverage, rel_prefix); return; }
    const char *dir_fs = (rel_prefix[0] == '\0') ? "." : rel_prefix;
    if (rel_prefix[0] != '\0' && (mnai_pal_is_symlink(rel_prefix) || !mnai_pal_is_dir(rel_prefix))) { ++coverage->unavailable; mnai_cov_note(coverage, rel_prefix); return; }
    mnai_slist_t names = {0};
    if (!mnai_list_dir_names(dir_fs, &names)) { mnai_slist_free(&names); ++coverage->unavailable; mnai_cov_note(coverage, dir_fs); return; }
    for (size_t i = 0U; i < names.n; ++i) {
        const char *nm = names.v[i];
        if (mnai_internal_segment(nm,strlen(nm)) || mnai_is_dotenv_seg(nm, strlen(nm))) { continue; }
        if (exclude_seg != NULL && exclude_seg[0] != '\0' && strcmp(nm, exclude_seg) == 0) { continue; }
        char child[512];
        int w = (rel_prefix[0] == '\0') ? snprintf(child, sizeof(child), "%s", nm) : snprintf(child, sizeof(child), "%s/%s", rel_prefix, nm);
        if (files->n>=4096U) { coverage->limit+=names.n-i; mnai_cov_note(coverage, child); break; }
        if (w>0 && (size_t)w<=MNAI_MAX_PATH_LEN && mnai_pal_is_symlink(child)) {
            if (depth==0U && g_mnai_self_leaf!=NULL && strcmp(nm,g_mnai_self_leaf)==0) { continue; }
            ++coverage->symlinks; mnai_cov_note(coverage, child); continue;
        }
        if (w<=0 || (size_t)w>MNAI_MAX_PATH_LEN || mnai_is_path_denied(child) ||
            mnai_has_secret_prefix(child,(size_t)w) || !mnai_utf8_ok((const uint8_t *)child,(size_t)w)) { ++coverage->unavailable; mnai_cov_note(coverage, child); continue; }
        if (mnai_pal_is_dir(child)) { mnai_collect_ws_files(child,depth+1,files,coverage,exclude_seg); }
        else if (!mnai_pal_is_reg(child) || !mnai_slist_push(files,child)) { ++coverage->unavailable; mnai_cov_note(coverage, child); }
    }
    mnai_slist_free(&names);
}

static int mnai_op_read_range(const char *rel, uint64_t start_line, uint64_t end_line, mnai_buf_t *jb) {
    if (mnai_is_path_denied(rel) || mnai_is_internal_rel(rel) || mnai_has_symlink(rel)) { return -2; }
    bool ranged = (start_line > 0ULL || end_line > 0ULL);
    uint64_t eff_start = (start_line > 0ULL) ? start_line : 1ULL;
    if (ranged && end_line > 0ULL && end_line < eff_start) { return -2; }
    errno=0;
    size_t n = 0U; size_t max_raw = ranged ? (16U * 1024U * 1024U) : MNAI_MAX_READ_BYTES;
    uint8_t *raw = mnai_raw_read_nofollow(rel, max_raw, &n);
    if (raw == NULL) { return errno==EFBIG ? -15 : -1; }
    if ((ranged && memchr(raw, 0, n) != NULL) || !mnai_utf8_ok(raw, n)) { free(raw); return -1; }
    char hx[65]; mnai_sha256_hex(raw, n, hx);
    if (!ranged) {
        mnai_buf_t red; mnai_buf_init(&red); bool was_red = false; size_t lines = 0U;
        mnai_redact_bytes((const char *)raw, n, &was_red, &lines, &red);
        free(raw);
        if (red.bad) { mnai_buf_free(&red); return -1; }
        mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"path\":\""); mnai_buf_json_esc(jb, rel, strlen(rel));
        mnai_buf_puts(jb, "\",\"content\":\""); mnai_buf_json_esc(jb, red.d != NULL ? red.d : "", red.n);
        mnai_buf_puts(jb, "\",\"lines\":"); mnai_buf_u64(jb, (uint64_t)lines);
        mnai_buf_puts(jb, ",\"bytes\":"); mnai_buf_u64(jb, (uint64_t)n);
        mnai_buf_puts(jb, was_red ? ",\"redacted\":true,\"sha256\":\"" : ",\"redacted\":false,\"sha256\":\"");
        mnai_buf_puts(jb, hx); mnai_buf_puts(jb, "\"}");
        mnai_buf_free(&red);
        return jb->bad ? -1 : 0;
    }
    mnai_buf_t red; mnai_buf_init(&red); bool in_pem = false, was_red = false;
    uint64_t total_lines = 0ULL, ret_lines = 0ULL, actual_end = 0ULL; size_t slice_bytes = 0U;
    for (size_t pos = 0U; pos < n;) {
        size_t e = pos; while (e < n && raw[e] != '\n') { ++e; }
        if (e < n && raw[e] == '\n') { ++e; }
        ++total_lines; size_t lbytes = e - pos;
        bool in_range = (total_lines >= eff_start) && (end_line == 0ULL || total_lines <= end_line);
        if (in_range) {
            if (slice_bytes + lbytes > MNAI_MAX_READ_BYTES) { free(raw); mnai_buf_free(&red); return -15; }
            slice_bytes += lbytes; mnai_redact_line((const char *)raw + pos, lbytes, &in_pem, &was_red, &red);
            ++ret_lines; actual_end = total_lines;
        } else if (total_lines < eff_start) {
            size_t bn = lbytes; while (bn > 0U && (raw[pos + bn - 1U] == '\n' || raw[pos + bn - 1U] == '\r')) { --bn; }
            if (in_pem) { if (mnai_has_pair((const char *)raw + pos, bn, "-----EN", "D ")) { in_pem = false; } }
            else if (mnai_has_pair((const char *)raw + pos, bn, "-----BE", "GIN ") && !mnai_has_pair((const char *)raw + pos, bn, "-----EN", "D ")) { in_pem = true; }
        }
        pos = e;
    }
    free(raw);
    if (red.bad) { mnai_buf_free(&red); return -1; }
    mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"path\":\""); mnai_buf_json_esc(jb, rel, strlen(rel));
    mnai_buf_puts(jb, "\",\"content\":\""); mnai_buf_json_esc(jb, red.d != NULL ? red.d : "", red.n);
    mnai_buf_puts(jb, "\",\"lines\":"); mnai_buf_u64(jb, ret_lines);
    mnai_buf_puts(jb, ",\"total_lines\":"); mnai_buf_u64(jb, total_lines);
    mnai_buf_puts(jb, ",\"start_line\":"); mnai_buf_u64(jb, eff_start);
    mnai_buf_puts(jb, ",\"end_line\":"); mnai_buf_u64(jb, actual_end);
    mnai_buf_puts(jb, ",\"bytes\":"); mnai_buf_u64(jb, (uint64_t)slice_bytes);
    mnai_buf_puts(jb, ",\"total_bytes\":"); mnai_buf_u64(jb, (uint64_t)n);
    mnai_buf_puts(jb, was_red ? ",\"redacted\":true,\"sha256\":\"" : ",\"redacted\":false,\"sha256\":\"");
    mnai_buf_puts(jb, hx); mnai_buf_puts(jb, "\"}");
    mnai_buf_free(&red);
    return jb->bad ? -1 : 0;
}
static int mnai_op_read(const char *rel, mnai_buf_t *jb) { return mnai_op_read_range(rel, 0ULL, 0ULL, jb); }

/* A continuation identifies one page of the same query, directory, ordered
 * file revisions and coverage. It does not grant permission to read a path. */
static void mnai_page_key(const char *snapshot, uint64_t skip, char key[96]) {
    char data[96], digest[65];
    (void)snprintf(data,sizeof(data),"%s:%llu",snapshot,(unsigned long long)skip);
    mnai_sha256_hex((const uint8_t *)data,strlen(data),digest);
    (void)snprintf(key,96,"%s:%llu",digest,(unsigned long long)skip);
}
#ifdef _WIN32
typedef struct { FILE *f; uint64_t expected; uint64_t got; } mnai_sfile_t;
static int mnai_sopen(const char *p, size_t max_sz, mnai_sfile_t *sf) {
    memset(sf, 0, sizeof(*sf));
    if (mnai_has_symlink(p)) { return -1; }
    wchar_t wp[1024];
    if (!mnai_pal_is_reg(p) || !mnai_u8_to_w(p, wp, 1024U)) { return -1; }
    FILE *f = _wfopen(wp, L"rb");
    if (f == NULL) { return -1; }
    if (fseek(f, 0L, SEEK_END) != 0) { fclose(f); return -1; }
    long sz = ftell(f);
    if (sz < 0L || (uint64_t)sz > (uint64_t)max_sz || fseek(f, 0L, SEEK_SET) != 0) { fclose(f); return -1; }
    sf->f = f; sf->expected = (uint64_t)sz; return 0;
}
static int mnai_sread(mnai_sfile_t *sf, uint8_t *buf, size_t cap, size_t *out_n) {
    size_t rd = fread(buf, 1U, cap, sf->f);
    if (ferror(sf->f)) { return -1; }
    sf->got += (uint64_t)rd;
    if (sf->got > sf->expected) { return -1; }
    *out_n = rd; return 0;
}
static bool mnai_sclose_ok(mnai_sfile_t *sf) {
    bool ok = sf->got == sf->expected && fgetc(sf->f) == EOF && !ferror(sf->f);
    fclose(sf->f); sf->f = NULL; return ok;
}
#else
typedef struct { int fd; uint64_t expected; uint64_t got; } mnai_sfile_t;
static int mnai_sopen(const char *p, size_t max_sz, mnai_sfile_t *sf) {
    sf->fd = -1; sf->expected = 0ULL; sf->got = 0ULL;
    if (mnai_has_symlink(p)) { return -1; }
    int fd = open(p, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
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
typedef struct { size_t line; char *snip; size_t snlen; } mnai_fhit_t;
static bool mnai_search_proc_line(const char *ldata, size_t llen, const char *pat, size_t plen, bool *in_pem, size_t *line_no, size_t base_total, size_t base_count, uint64_t skip, size_t *ftotal, mnai_fhit_t *fhits, size_t *fhit_n) {
    if (llen > 0U && ldata[llen - 1U] == '\r') { --llen; }
    ++(*line_no);
    mnai_buf_t red; mnai_buf_init(&red); bool masked = false;
    mnai_redact_line(ldata, llen, in_pem, &masked, &red);
    if (red.bad) { mnai_buf_free(&red); return false; }
    const char *hit = (red.d != NULL) ? strstr(red.d, pat) : NULL;
    if (hit != NULL) {
        size_t gidx = base_total + (*ftotal);
        ++(*ftotal);
        if ((uint64_t)gidx >= skip && (base_count + (*fhit_n)) < MNAI_MAX_SEARCH_HITS) {
            size_t match = (size_t)(hit - red.d), start = 0U;
            if (match + plen > 200U) { start = (match > 48U) ? (match - 48U) : 0U; }
            while (start < match && ((unsigned char)red.d[start] & 0xc0U) == 0x80U) { ++start; }
            size_t last = start + 200U;
            if (last < match + plen) { last = match + plen; }
            if (last > red.n) { last = red.n; }
            while (last < red.n && ((unsigned char)red.d[last] & 0xc0U) == 0x80U) { --last; }
            size_t slen = last - start;
            char *cp = (char *)malloc(slen + 1U);
            if (cp == NULL) { mnai_buf_free(&red); return false; }
            if (slen > 0U) { memcpy(cp, red.d + start, slen); }
            cp[slen] = '\0';
            fhits[*fhit_n].line = *line_no; fhits[*fhit_n].snip = cp; fhits[*fhit_n].snlen = slen;
            ++(*fhit_n);
        }
    }
    mnai_buf_free(&red); return true;
}
static bool mnai_stream_search_file(const char *path, const char *pat, size_t plen, uint64_t skip, size_t base_total, size_t base_count, size_t *out_ftotal, mnai_fhit_t *fhits, size_t *out_fhit_n, char out_hx[65]) {
    *out_ftotal = 0U; *out_fhit_n = 0U;
    mnai_sfile_t sf;
    if (mnai_sopen(path, MNAI_MAX_SEARCH_BYTES, &sf) != 0) { return false; }
    uint8_t *chunk = (uint8_t *)malloc(16384U);
    if (chunk == NULL) { (void)mnai_sclose_ok(&sf); return false; }
    mnai_sha_ctx_t sha; mnai_sha_init(&sha);
    mnai_u8s_t u8s = {0U, 0U};
    mnai_buf_t lbuf; mnai_buf_init(&lbuf);
    bool in_pem = false, ok = true; size_t line_no = 0U;
    for (;;) {
        size_t rd = 0U;
        if (mnai_sread(&sf, chunk, 16384U, &rd) != 0) { ok = false; break; }
        if (rd == 0U) { break; }
        if (memchr(chunk, 0, rd) != NULL || !mnai_utf8_step(&u8s, chunk, rd)) { ok = false; break; }
        mnai_sha_update(&sha, chunk, rd);
        size_t pos = 0U;
        while (pos < rd) {
            size_t e = pos;
            while (e < rd && chunk[e] != '\n') { ++e; }
            size_t seg = e - pos;
            if (lbuf.n + seg > (2U * 1024U * 1024U)) { ok = false; break; }
            if (seg > 0U) { mnai_buf_put(&lbuf, chunk + pos, seg); }
            if (lbuf.bad) { ok = false; break; }
            if (e < rd && chunk[e] == '\n') {
                if (!mnai_search_proc_line(lbuf.d != NULL ? lbuf.d : "", lbuf.n, pat, plen, &in_pem, &line_no, base_total, base_count, skip, out_ftotal, fhits, out_fhit_n)) { ok = false; break; }
                lbuf.n = 0U; if (lbuf.d != NULL) { lbuf.d[0] = '\0'; }
                pos = e + 1U;
            } else { pos = e; }
        }
        if (!ok) { break; }
    }
    if (ok && lbuf.n > 0U) {
        if (!mnai_search_proc_line(lbuf.d, lbuf.n, pat, plen, &in_pem, &line_no, base_total, base_count, skip, out_ftotal, fhits, out_fhit_n)) { ok = false; }
    }
    bool closed_ok = mnai_sclose_ok(&sf);
    free(chunk); mnai_buf_free(&lbuf);
    if (!ok || !closed_ok || u8s.need != 0U) {
        for (size_t k = 0U; k < *out_fhit_n; ++k) { free(fhits[k].snip); }
        *out_fhit_n = 0U; *out_ftotal = 0U; return false;
    }
    mnai_sha_final_hex(&sha, out_hx); return true;
}
static int mnai_search_page(const char *pat, const char *rel_dir, const char *cursor, bool compact, mnai_buf_t *jb) {
    uint64_t skip=0;
    if (cursor && (strlen(cursor)<66 || cursor[64]!=':' || !mnai_parse_u64(cursor+65,&skip) || skip==0 || skip%MNAI_MAX_SEARCH_HITS)) { return -2; }
    size_t plen = (pat != NULL) ? strlen(pat) : 0U;
    if (plen == 0U || plen > 256U || mnai_has_secret_prefix(pat, plen)) { return -2; }
    char norm_dir[256] = {0}; bool is_single = false;
    if (mnai_norm_scope_path(rel_dir, norm_dir, &is_single) != 0) { return -2; }
    mnai_slist_t files={0}; mnai_coverage_t coverage={0};
    if (is_single) { if (!mnai_slist_push(&files, norm_dir)) { return -1; } }
    else { mnai_collect_ws_files(norm_dir,0,&files,&coverage,NULL); }
    if (files.n>1) { qsort(files.v,files.n,sizeof(char *),mnai_cmp_cstr); }
    mnai_buf_t hits, identity;
    mnai_buf_init(&hits); mnai_buf_init(&identity);
    mnai_buf_put(&identity,pat,plen+1);
    mnai_buf_put(&identity,norm_dir,strlen(norm_dir)+1);
    size_t count=0, total=0, omitted=0, fgroups=0;
    for (size_t i=0;i<files.n;++i) {
        const char *path=files.v[i];
        mnai_buf_put(&identity,path,strlen(path)+1);
        mnai_fhit_t fhits[MNAI_MAX_SEARCH_HITS]; size_t ftotal=0U, fhit_n=0U; char hx[65];
        if (!mnai_stream_search_file(path, pat, plen, skip, total, count, &ftotal, fhits, &fhit_n, hx)) {
            mnai_buf_putc(&identity,'-'); ++omitted; continue;
        }
        mnai_buf_puts(&identity,hx);
        total += ftotal;
        for (size_t k=0U; k<fhit_n; ++k) {
            if (compact) {
                if (k == 0U) { if (fgroups++) { mnai_buf_putc(&hits,','); } mnai_buf_puts(&hits,"{\"path\":\""); mnai_buf_json_esc(&hits,path,strlen(path)); mnai_buf_puts(&hits,"\",\"hits\":["); } else { mnai_buf_putc(&hits,','); }
                mnai_buf_puts(&hits,"{\"line\":"); mnai_buf_u64(&hits,fhits[k].line);
                mnai_buf_puts(&hits,",\"snippet\":\""); mnai_buf_json_esc(&hits,fhits[k].snip,fhits[k].snlen); mnai_buf_puts(&hits,"\"}"); ++count;
            } else {
                if (count++) { mnai_buf_putc(&hits,','); }
                mnai_buf_puts(&hits,"{\"path\":\""); mnai_buf_json_esc(&hits,path,strlen(path));
                mnai_buf_puts(&hits,"\",\"line\":"); mnai_buf_u64(&hits,fhits[k].line);
                mnai_buf_puts(&hits,",\"sha256\":\""); mnai_buf_puts(&hits,hx);
                mnai_buf_puts(&hits,"\",\"snippet\":\""); mnai_buf_json_esc(&hits,fhits[k].snip,fhits[k].snlen);
                mnai_buf_puts(&hits,"\"}");
            }
            free(fhits[k].snip);
        }
        if (compact && fhit_n > 0U) { mnai_buf_puts(&hits,"]}"); }
    }
    size_t unavail_all=coverage.unavailable+coverage.symlinks;
    bool more=skip+count<total, incomplete=omitted || coverage.depth || coverage.limit || unavail_all;
    char stats[256], snapshot[65], key[96];
    (void)snprintf(stats,sizeof(stats),",\"scanned_files\":%zu,\"skipped_files\":%zu,\"depth_omissions\":%zu,\"limit_omissions\":%zu,\"unavailable_entries\":%zu",files.n-omitted,omitted,coverage.depth,coverage.limit,unavail_all);
    mnai_slist_free(&files);
    mnai_buf_puts(&identity,stats);
    if (identity.bad || hits.bad) { mnai_buf_free(&identity); mnai_buf_free(&hits); return -1; }
    mnai_sha256_hex((const uint8_t *)identity.d,identity.n,snapshot); mnai_buf_free(&identity);
    mnai_page_key(snapshot,skip,key);
    if (cursor && (skip>=total || strcmp(cursor,key))) { mnai_buf_free(&hits); return -2; }
    mnai_buf_puts(jb,compact ? "{\"status\":\"ALLOW\",\"compact\":true,\"count\":" : "{\"status\":\"ALLOW\",\"count\":"); mnai_buf_u64(jb,count);
    mnai_buf_puts(jb,compact ? ",\"files\":[" : ",\"hits\":["); mnai_buf_put(jb,hits.d,hits.n); mnai_buf_free(&hits);
    mnai_buf_puts(jb,"],\"snapshot_sha256\":\""); mnai_buf_puts(jb,snapshot); mnai_buf_putc(jb,'"');
    mnai_buf_puts(jb,stats);
    mnai_buf_puts(jb,(incomplete||more) ? ",\"complete\":false" : ",\"complete\":true");
    if (more) { mnai_page_key(snapshot,skip+count,key); mnai_buf_puts(jb,",\"has_more\":true,\"next_cursor\":\""); mnai_buf_puts(jb,key); mnai_buf_putc(jb,'"'); }
    else { mnai_buf_puts(jb,",\"has_more\":false"); }
    mnai_buf_putc(jb,'}');
    return jb->bad ? -1 : 0;
}
static bool mnai_stream_stat_file(const char *path, uint64_t *out_bytes, uint64_t *out_lines, bool *out_utf8, char out_hx[65]) {
    *out_bytes = 0ULL; *out_lines = 0ULL; *out_utf8 = false;
    mnai_sfile_t sf;
    if (mnai_sopen(path, MNAI_MAX_SEARCH_BYTES, &sf) != 0) { return false; }
    uint8_t *chunk = (uint8_t *)malloc(16384U);
    if (chunk == NULL) { (void)mnai_sclose_ok(&sf); return false; }
    mnai_sha_ctx_t sha; mnai_sha_init(&sha);
    mnai_u8s_t u8s = {0U, 0U};
    bool ok = true, is_u8 = true; uint64_t nls = 0ULL, tot = 0ULL; uint8_t last_b = 0U;
    for (;;) {
        size_t rd = 0U;
        if (mnai_sread(&sf, chunk, 16384U, &rd) != 0) { ok = false; break; }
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
    else { mnai_collect_ws_files(norm_dir, 0, &files, &coverage, NULL); }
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
    if (more) { mnai_page_key(snapshot, skip + (uint64_t)count, key); mnai_buf_puts(jb, ",\"has_more\":true,\"next_cursor\":\""); mnai_buf_puts(jb, key); mnai_buf_putc(jb, '"'); }
    else { mnai_buf_puts(jb, ",\"has_more\":false"); }
    mnai_buf_putc(jb, '}');
    return jb->bad ? -1 : 0;
}
/* Keep proposals in the original raw .stg format. A revision is addressed by
 * path and proposal, so installing it before the payload cannot rebind the
 * previous edit. A retry of the same bytes must match its original base. */
enum { MNAI_REVIEW_LIMIT = -11, MNAI_BASE_UNAVAILABLE = -12, MNAI_STALE = -13, MNAI_BAD_PROPOSAL = -14 };
typedef struct { bool present; size_t bytes; char sha[65]; } mnai_revision_t;
static const char *mnai_edit_error(int rc) {
    switch (rc) {
        case MNAI_REVIEW_LIMIT: return "ERR_REVIEW_SIZE_LIMIT";
        case MNAI_BASE_UNAVAILABLE: return "ERR_BASE_UNAVAILABLE";
        case MNAI_STALE: return "ERR_STALE_REVISION";
        case MNAI_BAD_PROPOSAL: return "ERR_INVALID_PROPOSAL";
        default: return "DENY";
    }
}
static int mnai_edit_path(const char *rel, char sp[512]) {
    if (mnai_is_path_denied(rel) || mnai_is_internal_rel(rel) || mnai_has_symlink(rel) ||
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
/* The byte spelling used for revision evidence must match the directory
 * entry, even if the host resolves alternate case or normalization. */
static bool mnai_exact_stage_leaf(const char *path) {
    mnai_slist_t leaves={0};
    bool found=false;
    if (mnai_list_dir_names(".mnai-stage",&leaves)) {
        for (size_t i=0;i<leaves.n;++i) {
            if (!strcmp(leaves.v[i],path+sizeof(".mnai-stage/")-1)) { found=true; break; }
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
    /* Existing files may exceed the proposal limit. Bound the line index and
     * display memory while covering the complete permitted base. */
    size_t limit = proposal ? MNAI_MAX_READ_BYTES : 1024U * 1024U;
    uint8_t *buf = mnai_raw_read_nofollow(p, limit, &rev->bytes);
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
/* Different spellings can identify the same existing file on the host,
 * including canonically equivalent Unicode names and hard links. */
#ifdef _WIN32
typedef BY_HANDLE_FILE_INFORMATION mnai_file_id;
static bool mnai_file_identity(const char *p, mnai_file_id *id) {
    wchar_t wp[1024];
    if (!mnai_u8_to_w(p, wp, 1024U)) { return false; }
    HANDLE fd=CreateFileW(wp,0,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,
                          OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    if (fd==INVALID_HANDLE_VALUE) { return false; }
    bool ok=GetFileInformationByHandle(fd,id)!=0;
    CloseHandle(fd);
    return ok;
}
static bool mnai_same_id(mnai_file_id a, mnai_file_id b) {
    return a.dwVolumeSerialNumber==b.dwVolumeSerialNumber &&
           a.nFileIndexHigh==b.nFileIndexHigh && a.nFileIndexLow==b.nFileIndexLow;
}
#else
typedef struct stat mnai_file_id;
static bool mnai_file_identity(const char *p, mnai_file_id *id) { return lstat(p,id)==0; }
static bool mnai_same_id(mnai_file_id a, mnai_file_id b) { return a.st_dev==b.st_dev && a.st_ino==b.st_ino; }
#endif
static bool mnai_unique_target(const char *rel) {
    if (!mnai_pal_is_dir(".mnai-stage")) { return true; }
    mnai_file_id self, other;
    if (!mnai_file_identity(rel,&self)) { return false; }
    mnai_slist_t leaves={0};
    bool ok=mnai_list_dir_names(".mnai-stage",&leaves);
    for (size_t i=0;ok && i<leaves.n;++i) {
        char p[256];
        if (!mnai_stage_decode_leaf(leaves.v[i],p) || !strcmp(p,rel) ||
            mnai_is_internal_rel(p) || mnai_has_symlink(p)) { continue; }
        if (mnai_file_identity(p,&other) && mnai_same_id(self,other)) { ok=false; }
    }
    mnai_slist_free(&leaves);
    return ok;
}
static int mnai_commit_stage(const char *rel, const char *sp, const char *content, size_t n, const mnai_revision_t *base,
                             const mnai_revision_t *previous, const char *metadata, const char *binding) {
    /* Serialize publishers while checking both revisions. Readers can always
     * recover the correct sidecar from the bytes of the raw proposal. */
    if (!mnai_ensure_stage_dir()) { return -1; }
#ifdef _WIN32
    HANDLE lock = CreateFileW(L".mnai-stage\\.mnai-lock", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (lock == INVALID_HANDLE_VALUE) { return GetLastError() == ERROR_SHARING_VIOLATION ? MNAI_STALE : -1; }
#else
    int lock = open(".mnai-stage", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (lock < 0) { return -1; }
    if (flock(lock, LOCK_EX | LOCK_NB) != 0) { close(lock); return MNAI_STALE; }
#endif
    int rc = base->present && !mnai_unique_target(rel) ? MNAI_STALE : mnai_revision_check(sp,true,previous);
    if (rc == 0) { rc = mnai_revision_check(rel, false, base); }
    if (rc == 0) {
        rc = mnai_revision_binding(metadata, binding);
        if (rc == 1) { rc = mnai_publish(metadata, (const uint8_t *)binding, strlen(binding), false); }
    }
    if (rc == 0) { rc = mnai_revision_check(sp, true, previous); }
    if (rc == 0) { rc = mnai_revision_check(rel, false, base); }
    if (rc == 0 && mnai_revision_binding(metadata, binding) != 0) { rc = MNAI_STALE; }
    if (rc == 0) { rc = mnai_publish(sp, (const uint8_t *)content, n, previous->present); }
#ifdef _WIN32
    (void)CloseHandle(lock);
#else
    (void)close(lock);
#endif
    return rc;
}
static int mnai_op_stage(const char *rel, const char *content, size_t clen, bool dry_run, mnai_buf_t *jb) {
    char sp[512], metadata[160], binding[160], hx[65];
    if (clen > MNAI_MAX_READ_BYTES) { return MNAI_REVIEW_LIMIT; }
    int rc = mnai_edit_path(rel, sp);
    if (rc != 0) { return rc; }
    if (content == NULL || !mnai_utf8_ok((const uint8_t *)content, clen) || memchr(content, 0, clen) != NULL ||
        mnai_has_secret_prefix(content, clen)) { return -2; }
    mnai_revision_t base = {0}, previous = {0};
    rc = mnai_revision_read(rel, false, &base, NULL);
    if (rc == 0) { rc = mnai_revision_read(sp, true, &previous, NULL); }
    if (rc != 0) { return rc; }
    mnai_sha256_hex((const uint8_t *)content, clen, hx);
    if (base.present && !mnai_unique_target(rel)) { return MNAI_STALE; }
    mnai_revision_path(rel, hx, metadata);
    mnai_revision_text(&base, hx, binding);
    rc = mnai_revision_binding(metadata, binding);
    if (rc < 0) { return rc; }
    if (rc == 1 && previous.present && strcmp(hx, previous.sha) == 0) { return MNAI_BAD_PROPOSAL; }
    mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"path\":\""); mnai_buf_json_esc(jb, rel, strlen(rel));
    mnai_buf_puts(jb, dry_run ? "\",\"staged\":false,\"dry_run\":true,\"bytes\":" : "\",\"staged\":true,\"dry_run\":false,\"bytes\":");
    mnai_buf_u64(jb, (uint64_t)clen);
    mnai_buf_puts(jb, ",\"sha256\":\""); mnai_buf_puts(jb, hx); mnai_buf_putc(jb, '"');
    mnai_revision_fields(jb, &base, hx); mnai_buf_putc(jb, '}');
    if (jb->bad) { return -1; }
    return dry_run ? 0 : mnai_commit_stage(rel, sp, content, clen, &base, &previous, metadata, binding);
}

typedef struct { const char *p; size_t n; } mnai_slice_t;
static mnai_slice_t *mnai_split_lines(const char *s, size_t n, size_t *out_cnt) {
    size_t cap = 16U, cnt = 0U;
    mnai_slice_t *v = (mnai_slice_t *)malloc(cap * sizeof(mnai_slice_t));
    if (v == NULL) { *out_cnt = 0U; return NULL; }
    for (size_t pos = 0U; pos < n;) {
        size_t e = pos;
        while (e < n && s[e] != '\n') { ++e; }
        size_t le = (e > pos && s[e - 1U] == '\r') ? (e - 1U) : e;
        if (cnt == cap) {
            cap *= 2U; mnai_slice_t *nv = (mnai_slice_t *)realloc(v, cap * sizeof(mnai_slice_t));
            if (nv == NULL) { free(v); *out_cnt = 0U; return NULL; }
            v = nv;
        }
        v[cnt].p = s + pos; v[cnt].n = le - pos; ++cnt;
        pos = (e < n) ? (e + 1U) : e;
    }
    *out_cnt = cnt; return v;
}
static bool mnai_slice_eq(mnai_slice_t a, mnai_slice_t b) { return a.n == b.n && (a.n == 0U || memcmp(a.p, b.p, a.n) == 0); }
/* The printable hunk uses normalized lines. Compare the original line
 * terminators separately so an EOF or CRLF-only edit remains visible. */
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
static int mnai_op_diff(const char *rel, mnai_buf_t *jb) {
    char sp[512], metadata[160], binding[160];
    int rc = mnai_edit_path(rel, sp);
    if (rc != 0) { return rc; }
    mnai_revision_t base = {0}, proposal = {0};
    uint8_t *stg = NULL, *live_raw = NULL;
    rc = mnai_revision_read(sp, true, &proposal, &stg);
    if (rc != 0) { return rc; }
    if (!proposal.present) {
        mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"path\":\""); mnai_buf_json_esc(jb, rel, strlen(rel));
        mnai_buf_puts(jb, "\",\"has_staged\":false,\"changed\":false,\"diff\":\"\"}");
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
    bool same = base.present && ln == sn && (sn == 0U || memcmp(live_raw, stg, sn) == 0);
    bool eol_changed = base.present && mnai_eol_changed(live_raw, ln, stg, sn);
    mnai_buf_t live_red; mnai_buf_init(&live_red); bool lwas = false; size_t lcnt_tmp = 0U;
    if (base.present) { mnai_redact_bytes((const char *)live_raw, ln, &lwas, &lcnt_tmp, &live_red); free(live_raw); }
    if (live_red.bad) { free(stg); mnai_buf_free(&live_red); return -1; }
    const char *lp = (live_red.d != NULL) ? live_red.d : "";
    size_t lsz = live_red.n;
    bool hidden = lwas && !same && lsz == sn && (sn == 0U || memcmp(lp, stg, sn) == 0);
    mnai_buf_t df; mnai_buf_init(&df);
    if (!same) {
        size_t nl = 0U, ns = 0U;
        mnai_slice_t *al = mnai_split_lines(lp, lsz, &nl), *as = mnai_split_lines((const char *)stg, sn, &ns);
        if (al == NULL || as == NULL) { free(al); free(as); free(stg); mnai_buf_free(&live_red); mnai_buf_free(&df); return -1; }
        size_t pre = 0U, suf = 0U;
        while (pre < nl && pre < ns && mnai_slice_eq(al[pre], as[pre])) { ++pre; }
        while (suf < (nl - pre) && suf < (ns - pre) && mnai_slice_eq(al[nl - 1U - suf], as[ns - 1U - suf])) { ++suf; }
        /* Keep three lines of context. Omit only byte-identical outer spans,
         * including their terminators. Never trim a redacted base. */
        size_t skip = !lwas && pre > 3U ? pre - 3U : 0U;
        size_t tail = !lwas && suf > 3U ? suf - 3U : 0U;
        if (skip != 0U) {
            size_t a = (size_t)(al[skip].p - lp);
            size_t b = (size_t)(as[skip].p - (const char *)stg);
            if (a != b || memcmp(lp, stg, a) != 0) { skip = 0U; }
        }
        if (tail != 0U) {
            const char *a = al[nl - tail].p, *b = as[ns - tail].p;
            size_t na = lsz - (size_t)(a - lp), nb = sn - (size_t)(b - (const char *)stg);
            if (na != nb || memcmp(a, b, na) != 0) { tail = 0U; }
        }
        mnai_buf_puts(&df, "--- a/"); mnai_buf_puts(&df, rel); mnai_buf_puts(&df, "\n+++ b/"); mnai_buf_puts(&df, rel);
        mnai_buf_puts(&df, "\n@@ -"); mnai_buf_u64(&df, (uint64_t)(skip + 1U));
        mnai_buf_putc(&df, ','); mnai_buf_u64(&df, (uint64_t)(nl - skip - tail));
        mnai_buf_puts(&df, " +"); mnai_buf_u64(&df, (uint64_t)(skip + 1U));
        mnai_buf_putc(&df, ','); mnai_buf_u64(&df, (uint64_t)(ns - skip - tail));
        mnai_buf_puts(&df, " @@\n");
        for (size_t i = skip; i < pre; ++i) { mnai_buf_putc(&df, ' '); mnai_buf_put(&df, al[i].p, al[i].n); mnai_buf_putc(&df, '\n'); }
        size_t ml = nl - pre - suf, ms = ns - pre - suf;
        if (ml > 0U && ms > 0U && ml <= 64U && ms <= 64U) {
            size_t cols = ms + 1U;
            uint16_t *dp = (uint16_t *)calloc((ml + 1U) * cols, sizeof(uint16_t));
            if (dp != NULL) {
                for (size_t i = ml; i > 0U; --i) {
                    for (size_t j = ms; j > 0U; --j) {
                        if (mnai_slice_eq(al[pre + i - 1U], as[pre + j - 1U])) { dp[(i - 1U) * cols + (j - 1U)] = (uint16_t)(dp[i * cols + j] + 1U); }
                        else { uint16_t u = dp[i * cols + (j - 1U)], v = dp[(i - 1U) * cols + j]; dp[(i - 1U) * cols + (j - 1U)] = (u >= v) ? u : v; }
                    }
                }
                size_t i = 0U, j = 0U;
                while (i < ml && j < ms) {
                    if (mnai_slice_eq(al[pre + i], as[pre + j])) { mnai_buf_putc(&df, ' '); mnai_buf_put(&df, al[pre + i].p, al[pre + i].n); mnai_buf_putc(&df, '\n'); ++i; ++j; }
                    else if (dp[(i + 1U) * cols + j] >= dp[i * cols + (j + 1U)]) { mnai_buf_putc(&df, '-'); mnai_buf_put(&df, al[pre + i].p, al[pre + i].n); mnai_buf_putc(&df, '\n'); ++i; }
                    else { mnai_buf_putc(&df, '+'); mnai_buf_put(&df, as[pre + j].p, as[pre + j].n); mnai_buf_putc(&df, '\n'); ++j; }
                }
                while (i < ml) { mnai_buf_putc(&df, '-'); mnai_buf_put(&df, al[pre + i].p, al[pre + i].n); mnai_buf_putc(&df, '\n'); ++i; }
                while (j < ms) { mnai_buf_putc(&df, '+'); mnai_buf_put(&df, as[pre + j].p, as[pre + j].n); mnai_buf_putc(&df, '\n'); ++j; }
                free(dp);
            } else {
                for (size_t i = 0U; i < ml; ++i) { mnai_buf_putc(&df, '-'); mnai_buf_put(&df, al[pre + i].p, al[pre + i].n); mnai_buf_putc(&df, '\n'); }
                for (size_t j = 0U; j < ms; ++j) { mnai_buf_putc(&df, '+'); mnai_buf_put(&df, as[pre + j].p, as[pre + j].n); mnai_buf_putc(&df, '\n'); }
            }
        } else {
            for (size_t i = 0U; i < ml; ++i) { mnai_buf_putc(&df, '-'); mnai_buf_put(&df, al[pre + i].p, al[pre + i].n); mnai_buf_putc(&df, '\n'); }
            for (size_t j = 0U; j < ms; ++j) { mnai_buf_putc(&df, '+'); mnai_buf_put(&df, as[pre + j].p, as[pre + j].n); mnai_buf_putc(&df, '\n'); }
        }
        for (size_t k = 0U; k < suf - tail; ++k) { mnai_buf_putc(&df, ' '); mnai_buf_put(&df, al[nl - suf + k].p, al[nl - suf + k].n); mnai_buf_putc(&df, '\n'); }
        free(al); free(as);
    }
    free(stg); mnai_buf_free(&live_red);
    if (df.bad) { mnai_buf_free(&df); return -1; }
    mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"path\":\""); mnai_buf_json_esc(jb, rel, strlen(rel));
    mnai_buf_puts(jb, same ? "\",\"has_staged\":true,\"changed\":false" : "\",\"has_staged\":true,\"changed\":true");
    mnai_buf_puts(jb, !base.present ? ",\"change\":\"create\"" : same ? ",\"change\":\"none\"" : ",\"change\":\"modify\"");
    mnai_revision_fields(jb, &base, proposal.sha);
    mnai_buf_puts(jb, lwas ? ",\"redacted\":true" : ",\"redacted\":false");
    mnai_buf_puts(jb, hidden ? ",\"masked_change\":true" : ",\"masked_change\":false");
    mnai_buf_puts(jb, eol_changed ? ",\"eol_changed\":true" : ",\"eol_changed\":false");
    mnai_buf_puts(jb, ",\"diff\":\"");
    mnai_buf_json_esc(jb, df.d != NULL ? df.d : "", df.n);
    mnai_buf_puts(jb, "\"}");
    mnai_buf_free(&df);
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
static int mnai_snapshot(mnai_buf_t *cf_out, size_t *wc, size_t *sc, char ws_hx[65], char st_hx[65], const char *scope_dir, const char *exclude_seg, bool ignore_symlinks, size_t *omitted_sym, mnai_buf_t *eb) {
    mnai_coverage_t coverage={0};
    if (omitted_sym != NULL) { *omitted_sym = 0U; }
    if (mnai_pal_is_symlink(".mnai-stage")) { mnai_ckpt_err_json(eb, "stage_symlink", &coverage); return -2; }
    char norm_scope[256] = {0};
    if (scope_dir != NULL && scope_dir[0] != '\0' && strcmp(scope_dir, ".") != 0) {
        if (strchr(scope_dir, '\\')) { mnai_ckpt_err_json(eb, "invalid_scope", &coverage); return -2; }
        size_t dn = strlen(scope_dir);
        while (dn > 0U && scope_dir[dn - 1U] == '/') { --dn; }
        if (dn == 0U || dn >= sizeof(norm_scope)) { mnai_ckpt_err_json(eb, "invalid_scope", &coverage); return -2; }
        memcpy(norm_scope, scope_dir, dn); norm_scope[dn] = '\0';
        if (!strcmp(norm_scope, ".")) { norm_scope[0] = '\0'; }
        else if (mnai_is_path_denied(norm_scope) || mnai_is_internal_rel(norm_scope) || mnai_has_symlink(norm_scope) || !mnai_pal_is_dir(norm_scope)) { mnai_ckpt_err_json(eb, "invalid_scope", &coverage); return -2; }
    }
    mnai_slist_t files = {0};
    mnai_collect_ws_files(norm_scope,0,&files,&coverage,exclude_seg);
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
    if (mnai_pal_is_dir(".mnai-stage")) {
        mnai_slist_t leaves = {0};
        bool valid=mnai_list_dir_names(".mnai-stage",&leaves);
        for (size_t i=0;valid && i<leaves.n;++i) {
            char rel[256], sp[512];
            const char *leaf=leaves.v[i];
            if (!strcmp(leaf,"checkpoint.json") || !strncmp(leaf,"r_",2) || !strcmp(leaf,".mnai-lock")) { continue; }
            valid=mnai_stage_decode_leaf(leaf,rel) && !mnai_is_internal_rel(rel) &&
                  mnai_stage_encode_rel(rel,sp) && !strcmp(sp+sizeof(".mnai-stage/")-1,leaf) &&
                  mnai_slist_push(&srels,rel);
        }
        mnai_slist_free(&leaves);
        if (!valid) { mnai_slist_free(&srels); return -1; }
    }
    if (srels.n > 1U) { qsort(srels.v, srels.n, sizeof(char *), mnai_cmp_cstr); }
    mnai_buf_t sman; mnai_buf_init(&sman); size_t scnt = 0U;
    for (size_t i = 0U; i < srels.n; ++i) {
        char sp[512]; size_t sn = 0U;
        if (!mnai_stage_encode_rel(srels.v[i], sp)) { sman.bad=true; break; }
        uint8_t *sb = mnai_raw_read_nofollow(sp, MNAI_MAX_READ_BYTES, &sn);
        if (sb == NULL) { sman.bad=true; break; }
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
    *cf_out=cf; *wc=wcnt; *sc=scnt;
    return 0;
}
static int mnai_op_checkpoint_ex(const char *scope_dir, const char *exclude_seg, bool ignore_symlinks, mnai_buf_t *jb, mnai_buf_t *eb) {
    size_t wcnt=0,scnt=0,osym1=0,osym2=0;
    char ws_hx[65],st_hx[65],cp_hx[65];
    mnai_buf_t cf, confirm;
    int rc1 = mnai_snapshot(&cf,&wcnt,&scnt,ws_hx,st_hx,scope_dir,exclude_seg,ignore_symlinks,&osym1,eb);
    if (rc1 != 0) { return rc1; }
    int rc2 = mnai_snapshot(&confirm,&wcnt,&scnt,ws_hx,st_hx,scope_dir,exclude_seg,ignore_symlinks,&osym2,eb);
    if (rc2 != 0) { mnai_buf_free(&cf); return rc2; }
    bool stable=cf.n==confirm.n && osym1==osym2 && !memcmp(cf.d,confirm.d,cf.n);
    mnai_buf_free(&confirm);
    if (!stable || !mnai_ensure_stage_dir() || mnai_raw_write_nofollow(".mnai-stage/checkpoint.json", (const uint8_t *)cf.d, cf.n) != 0) {
        mnai_coverage_t ec={0}; mnai_ckpt_err_json(eb, stable ? "stage_write_failed" : "unstable_snapshot", &ec);
        mnai_buf_free(&cf); return -1;
    }
    mnai_sha256_hex((const uint8_t *)cf.d, cf.n, cp_hx);
    mnai_buf_free(&cf);

    mnai_buf_puts(jb, "{\"status\":\"ALLOW\",\"workspace_files\":"); mnai_buf_u64(jb, (uint64_t)wcnt);
    mnai_buf_puts(jb, ",\"workspace_sha256\":\""); mnai_buf_puts(jb, ws_hx);
    mnai_buf_puts(jb, "\",\"staged_count\":"); mnai_buf_u64(jb, (uint64_t)scnt);
    mnai_buf_puts(jb, ",\"staged_sha256\":\""); mnai_buf_puts(jb, st_hx);
    mnai_buf_puts(jb, "\",\"checkpoint_path\":\".mnai-stage/checkpoint.json\",\"checkpoint_sha256\":\"");
    mnai_buf_puts(jb, cp_hx); mnai_buf_putc(jb, '"');
    if (osym1 > 0U) { mnai_buf_puts(jb, ",\"omitted_symlinks\":"); mnai_buf_u64(jb, (uint64_t)osym1); }
    mnai_buf_putc(jb, '}');
    return jb->bad ? -1 : 0;
}
static int mnai_op_checkpoint(mnai_buf_t *jb) { return mnai_op_checkpoint_ex("", NULL, false, jb, NULL); }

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
    size_t fn = 0U; uint8_t *raw = mnai_raw_read_nofollow(rel, 0x3FFFFFFFU, &fn);
    if (raw == NULL) { *out_exit = 1; return -1; }
    bool dirty = mnai_has_secret_prefix((const char *)raw, fn);
    char hx[65]; mnai_sha256_hex(raw, fn, hx); free(raw);
    *out_exit = dirty ? 2 : 0;
    if (jb != NULL) {
        mnai_buf_puts(jb, dirty ? "{\"status\":\"BLOCKED\",\"verdict\":\"BLOCKED\",\"clean\":false,\"reason\":\"secret_detected\",\"path\":\"" : "{\"status\":\"ALLOW\",\"verdict\":\"CLEAN\",\"clean\":true,\"path\":\"");
        mnai_buf_json_esc(jb, rel, strlen(rel));
        mnai_buf_puts(jb, "\",\"sha256\":\""); mnai_buf_puts(jb, hx); mnai_buf_puts(jb, "\"}");
    }
    return 0;
}

int mnai_selftest(void) {
    char hx[65], idb[64], jb[256];
    char ep[5] = {'.', 'e', 'n', 'v', '\0'}, ep2[9] = {'p', 'r', 'o', 'd', '.', 'e', 'n', 'v', '\0'};
    char tk[13] = {'t', 'o', 'k', '=', 'g', 'h', 'p', '_', '1', '2', '3', '4', '\0'};
    char skt[12] = {'k', '=', 's', 'k', '-', 'a', 'b', 'c', '1', '2', '3', '\0'};
    mnai_sha256_hex((const uint8_t *)"abc", 3U, hx);
    if (strcmp(hx, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") != 0) { return 1; }
    for (unsigned int m = 0U; m < 64U; ++m) { if (mnai_eval_tool_gate((m & 1U) != 0U, (m & 2U) != 0U, (m & 4U) != 0U, (m & 8U) != 0U, (m & 16U) != 0U, (m & 32U) != 0U) != (m == 63U)) { return 1; } }
    if (!mnai_is_allowed_mcp_tool("workspace_read") || !mnai_is_allowed_mcp_tool("workspace_list") || !mnai_is_allowed_mcp_tool("workspace_diff") || !mnai_is_allowed_mcp_tool("workspace_checkpoint") || !mnai_is_allowed_mcp_tool("workspace_guard_scan") || mnai_is_allowed_mcp_tool("bash")) { return 1; }
    if (mnai_is_path_denied("src/main.c") || mnai_is_path_denied("v1..v2/x.c") || !mnai_is_path_denied(ep) || !mnai_is_path_denied(ep2) || !mnai_is_path_denied("../x") || !mnai_is_path_denied("/abs") || !mnai_is_path_denied("\\unc\\s") || !mnai_is_path_denied(":ads") || !mnai_is_path_denied("C:\\x")) { return 1; }
    if (mnai_has_secret_prefix("clean des" "k-1 tas" "k-2", 19U) || !mnai_has_secret_prefix(tk, 12U) || !mnai_has_secret_prefix(skt, 11U)) { return 1; }
    if (!mnai_extract_json_id("{\"id\" : 9007199254740991}", idb) || strcmp(idb, "9007199254740991") != 0) { return 1; }
    if (mnai_json_get_str("{\"path\" : \"src/a.c\"}", "\"path\"", jb, sizeof(jb)) != 1 || strcmp(jb, "src/a.c") != 0 || mnai_json_get_str("{\"path\":\"unterm}", "\"path\"", jb, sizeof(jb)) >= 0) { return 1; }
    if (mnai_budget_zone(8U, 16U, 20U) != 0U || mnai_budget_zone(16U, 16U, 20U) != 1U || mnai_budget_zone(20U, 16U, 20U) != 2U) { return 1; }
    uint8_t *pk = NULL; size_t pkn = 0U, un = 0U; const uint8_t *up = NULL;
    if (mnai_store_pack((const uint8_t *)"hello\n", 6U, &pk, &pkn) != 0 || mnai_store_unpack(pk, pkn, &up, &un) != 0 || un != 6U || memcmp(up, "hello\n", 6U) != 0) { free(pk); return 1; }
    pk[40] ^= 1U;
    if (mnai_store_unpack(pk, pkn, &up, &un) == 0) { free(pk); return 1; }
    free(pk);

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
    if (!fail && (mnai_op_stage("note.txt", c_stg, strlen(c_stg), true, &ob) != 0 || mnai_pal_is_dir(".mnai-stage"))) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail && (mnai_op_stage("note.txt", c_stg, strlen(c_stg), false, &ob) != 0 || mnai_op_stage("note.txt", c_sec, strlen(c_sec), false, &ob) == 0)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail && (mnai_op_diff("note.txt", &ob) != 0 || strstr(ob.d, "-beta") == NULL || strstr(ob.d, "+gamma") == NULL)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail && (mnai_op_read("sec.txt", &ob) != 0 || strstr(ob.d, "[REDACTED]") == NULL || mnai_has_secret_prefix(ob.d, ob.n))) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail && (mnai_op_read_range("note.txt", 2ULL, 2ULL, &ob) != 0 || strstr(ob.d, "beta") == NULL || strstr(ob.d, "alpha") != NULL || strstr(ob.d, "\"total_lines\":2") == NULL)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail && (mnai_search_page("alpha", "", NULL, false, &ob) != 0 || strstr(ob.d, "note.txt") == NULL)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail && (mnai_search_page("alpha", "", NULL, true, &ob) != 0 || strstr(ob.d, "\"compact\":true") == NULL || strstr(ob.d, "note.txt") == NULL)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail) {
        mnai_buf_t big; mnai_buf_init(&big);
        for (unsigned int bi = 0U; bi < 1050U; ++bi) { mnai_buf_puts(&big, bi == 1000U ? "MNAI_STREAM_ANCHOR_72K line payload padding 0123456789abcdef0123456789\n" : "ordinary streaming test line padding 0123456789abcdef0123456789abcdef0\n"); }
        if (big.bad || big.n <= MNAI_MAX_READ_BYTES || mnai_raw_write_nofollow("big.txt", (const uint8_t *)big.d, big.n) != 0) { fail = 1; }
        mnai_buf_free(&big);
        if (!fail && (mnai_search_page("MNAI_STREAM_ANCHOR_72K", "big.txt", NULL, true, &ob) != 0 || strstr(ob.d, "big.txt") == NULL || strstr(ob.d, "\"skipped_files\":0") == NULL || strstr(ob.d, "\"complete\":true") == NULL)) { fail = 1; }
        mnai_buf_free(&ob); mnai_buf_init(&ob);
        if (!fail && (mnai_op_list("", NULL, &ob) != 0 || strstr(ob.d, "big.txt") == NULL || strstr(ob.d, "note.txt") == NULL || strstr(ob.d, "\"lines\":1050") == NULL)) { fail = 1; }
        mnai_buf_free(&ob); mnai_buf_init(&ob);
        (void)unlink("big.txt");
    }
    int g1 = -1, g2 = -1, g3 = -1;
    if (!fail && (mnai_op_guard("note.txt", &ob, &g1) != 0 || g1 != 0)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail && (mnai_op_guard("sec.txt", &ob, &g2) != 0 || g2 != 2)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
    if (!fail && (mnai_op_guard(ep, &ob, &g3) != 0 || g3 != 2)) { fail = 1; }
    mnai_buf_free(&ob); mnai_buf_init(&ob);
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

static void mnai_mcp_err(const char *id_s, int code, const char *msg) {
    printf("{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":%d,\"message\":\"%s\"}}\n", id_s, code, msg);
}
static int mnai_mcp_serve(bool allow_stage, bool read_only, bool raw_parity) {
    char ln[4096]; uint64_t calls = 0ULL;
    for (;;) {
        size_t n = 0U; int ch = 0; bool over = false, has_nul = false;
        while ((ch = fgetc(stdin)) != EOF && ch != '\n') {
            if (ch == 0) { has_nul = true; }
            if (n < MNAI_MAX_FRAME_LEN) { ln[n++] = (char)ch; } else { over = true; }
        }
        if (ch == EOF && n == 0U && !over && !has_nul) { break; }
        ln[n] = '\0';
        if (over || has_nul || !mnai_utf8_ok((const uint8_t *)ln,n)) { ++calls; mnai_mcp_err("null", -32001, "DENY"); fflush(stdout); continue; }
        char id_s[64], mth[64] = {0}; bool id_ok = mnai_extract_json_id(ln, id_s); int mrc = mnai_json_get_str(ln, "\"method\"", mth, sizeof(mth));
        if (!id_ok || (id_s[0]=='"' && !mnai_end_string(id_s)) || mrc < 0) { ++calls; mnai_mcp_err("null", -32600, "DENY"); fflush(stdout); continue; }
        if (!strcmp(mth,"initialize") || !strcmp(mth,"tools/list") || !strcmp(mth,"ping")) {
            unsigned int seen=0;
            const char *end=mnai_call_object(mnai_skip_ws(ln),0,&seen,true);
            if (!end || *mnai_skip_ws(end) || (seen & ~J_PARAMS)!=(J_RPC|J_ID|J_METHOD)) {
                mnai_mcp_err(id_s,-32600,"INVALID_REQUEST"); fflush(stdout); continue;
            }
        }
        if (strcmp(mth, "initialize") == 0) {
            printf("{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"protocolVersion\":\"2025-11-25\",\"supportedVersions\":[\"2026-07-28\",\"2025-11-25\"],\"serverInfo\":{\"name\":\"mnai\",\"version\":\"%s\"},\"capabilities\":{\"tools\":{}}}}\n", id_s, MNAI_VERSION);
        } else if (strcmp(mth, "ping") == 0) {
            printf("{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{}}\n", id_s);
        } else if (strcmp(mth, "tools/list") == 0) {
            const char *ro_ann = "{\"readOnlyHint\":true,\"destructiveHint\":false,\"idempotentHint\":true,\"openWorldHint\":false}";
            const char *rw_ann = "{\"readOnlyHint\":false,\"destructiveHint\":false,\"idempotentHint\":false,\"openWorldHint\":false}";
            if (read_only) {
                printf("{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"tools\":[{\"name\":\"workspace_read\",\"description\":\"Read a UTF-8 workspace file with secret redaction and SHA-256 digest; optional 1-based start_line/end_line slices files up to 16 MiB.\",\"annotations\":%s,\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"start_line\":{\"type\":\"integer\",\"minimum\":1},\"end_line\":{\"type\":\"integer\",\"minimum\":1}},\"required\":[\"path\"],\"additionalProperties\":false}},{\"name\":\"workspace_search\",\"description\":\"Stream-search UTF-8 workspace files (up to 16 MiB, directory or single file) with explicit coverage/omission stats and pagination; set compact:true to group hits by file.\",\"annotations\":%s,\"inputSchema\":{\"type\":\"object\",\"properties\":{\"pattern\":{\"type\":\"string\"},\"path\":{\"type\":\"string\"},\"cursor\":{\"type\":\"string\"},\"compact\":{\"type\":\"boolean\"}},\"required\":[\"pattern\"],\"additionalProperties\":false}},{\"name\":\"workspace_list\",\"description\":\"List jailed workspace files (sorted paths, byte sizes, line counts, UTF-8 status, SHA-256 digests) with deterministic pagination.\",\"annotations\":%s,\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"cursor\":{\"type\":\"string\"}},\"additionalProperties\":false}},{\"name\":\"workspace_diff\",\"description\":\"Compute a byte-exact, secret-redacted unified diff between live file and staged proposal.\",\"annotations\":%s,\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"],\"additionalProperties\":false}},{\"name\":\"workspace_guard_scan\",\"description\":\"Scan a workspace file for secret tokens or denied paths and return a SHA-256 verdict.\",\"annotations\":%s,\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"],\"additionalProperties\":false}}]}}\n", id_s, ro_ann, ro_ann, ro_ann, ro_ann, ro_ann);
            } else {
                printf("{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"tools\":[{\"name\":\"workspace_read\",\"description\":\"Read a UTF-8 workspace file with secret redaction and SHA-256 digest; optional 1-based start_line/end_line slices files up to 16 MiB.\",\"annotations\":%s,\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"start_line\":{\"type\":\"integer\",\"minimum\":1},\"end_line\":{\"type\":\"integer\",\"minimum\":1}},\"required\":[\"path\"],\"additionalProperties\":false}},{\"name\":\"workspace_search\",\"description\":\"Stream-search UTF-8 workspace files (up to 16 MiB, directory or single file) with explicit coverage/omission stats and pagination; set compact:true to group hits by file.\",\"annotations\":%s,\"inputSchema\":{\"type\":\"object\",\"properties\":{\"pattern\":{\"type\":\"string\"},\"path\":{\"type\":\"string\"},\"cursor\":{\"type\":\"string\"},\"compact\":{\"type\":\"boolean\"}},\"required\":[\"pattern\"],\"additionalProperties\":false}},{\"name\":\"workspace_list\",\"description\":\"List jailed workspace files (sorted paths, byte sizes, line counts, UTF-8 status, SHA-256 digests) with deterministic pagination.\",\"annotations\":%s,\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"cursor\":{\"type\":\"string\"}},\"additionalProperties\":false}},{\"name\":\"workspace_stage_edit\",\"description\":\"Stage a proposed file edit under .mnai-stage/ without modifying the live file; requires dry_run boolean.\",\"annotations\":%s,\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"content\":{\"type\":\"string\"},\"dry_run\":{\"type\":\"boolean\"}},\"required\":[\"path\",\"content\",\"dry_run\"],\"additionalProperties\":false}},{\"name\":\"workspace_diff\",\"description\":\"Compute a byte-exact, secret-redacted unified diff between live file and staged proposal.\",\"annotations\":%s,\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"],\"additionalProperties\":false}},{\"name\":\"workspace_checkpoint\",\"description\":\"Record a deterministic SHA-256 workspace and staging snapshot under .mnai-stage/checkpoint.json.\",\"annotations\":%s,\"inputSchema\":{\"type\":\"object\",\"properties\":{},\"required\":[],\"additionalProperties\":false}},{\"name\":\"workspace_guard_scan\",\"description\":\"Scan a workspace file for secret tokens or denied paths and return a SHA-256 verdict.\",\"annotations\":%s,\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"],\"additionalProperties\":false}}]}}\n", id_s, ro_ann, ro_ann, ro_ann, rw_ann, ro_ann, rw_ann, ro_ann);
            }
        } else if (strcmp(mth, "tools/call") == 0) {
            char tn[64] = {0}, tp[256] = {0};
            int nrc = mnai_json_get_str(ln, "\"name\"", tn, sizeof(tn));
            int prc = mnai_json_get_str(ln, "\"path\"", tp, sizeof(tp));
            ++calls;
            if (nrc!=1 || !mnai_valid_call(ln,tn)) {
                mnai_mcp_err(id_s,-32602,"INVALID_ARGUMENTS"); fflush(stdout); continue;
            }
            bool is_guard = (nrc == 1 && strcmp(tn, "workspace_guard_scan") == 0);
            bool is_search = (nrc == 1 && strcmp(tn, "workspace_search") == 0);
            bool is_list = (nrc == 1 && strcmp(tn, "workspace_list") == 0);
            bool is_ckpt = (nrc == 1 && (strcmp(tn, "workspace_checkpoint") == 0 || strcmp(tn, "session_checkpoint") == 0));
            bool path_ok = false, sym_ok = false;
            if (is_ckpt) {
                path_ok = (prc == 0); sym_ok = !mnai_pal_is_symlink(".mnai-stage");
            } else if (is_search || is_list) {
                if (prc==1) {
                    size_t length=strlen(tp);
                    while (length>1 && tp[length-1]=='/') { tp[--length]='\0'; }
                }
                if (prc == 0 || (prc == 1 && (tp[0] == '\0' || strcmp(tp, ".") == 0))) { path_ok = true; sym_ok = true; }
                else if (prc == 1) { path_ok = !mnai_is_path_denied(tp) && !mnai_is_internal_rel(tp); sym_ok = !mnai_has_symlink(tp); }
            } else if (is_guard) {
                path_ok = (prc == 1 && !mnai_is_escape_only(tp) && !mnai_is_internal_rel(tp));
                sym_ok = (prc == 1 && !mnai_has_symlink(tp));
            } else {
                path_ok = (prc == 1 && !mnai_is_path_denied(tp) && !mnai_is_internal_rel(tp));
                sym_ok = (prc == 1 && !mnai_has_symlink(tp));
            }
            bool frame_clean = !mnai_has_secret_prefix(ln, n);
            bool under_cap = mnai_budget_zone(calls, MNAI_SOFT_CALL_LIMIT, MNAI_HARD_CALL_LIMIT) < 2U;
            bool dry=mnai_json_bool(ln,"\"dry_run\"");
            bool confirmed=read_only ? (!is_ckpt && strcmp(tn,"workspace_stage_edit")!=0) : (strcmp(tn,"workspace_stage_edit")!=0 || dry || allow_stage);
            if (!mnai_eval_tool_gate(nrc == 1 && mnai_is_allowed_mcp_tool(tn), path_ok, sym_ok, frame_clean, under_cap, confirmed)) {
                mnai_mcp_err(id_s, -32001, "DENY"); fflush(stdout); continue;
            }
            mnai_buf_t res; mnai_buf_init(&res); int orc = -2;
            if (strcmp(tn, "workspace_read") == 0) {
                uint64_t sl = 0ULL, el = 0ULL;
                int slrc = mnai_json_u64(ln, "\"start_line\"", &sl);
                int elrc = mnai_json_u64(ln, "\"end_line\"", &el);
                orc = (slrc >= 0 && elrc >= 0) ? mnai_op_read_range(tp, sl, el, &res) : -2;
            } else if (is_search) {
                char q[257] = {0};
                int qrc = mnai_json_get_str(ln, "\"pattern\"", q, sizeof(q));
                if (qrc == 0) { qrc = mnai_json_get_str(ln, "\"query\"", q, sizeof(q)); }
                if (qrc == 0) { qrc = mnai_json_get_str(ln, "\"pat\"", q, sizeof(q)); }
                char cpage[96]={0};
                int crc=mnai_json_get_str(ln,"\"cursor\"",cpage,sizeof(cpage));
                bool compact=mnai_json_bool(ln,"\"compact\"");
                orc = (qrc==1 && crc>=0) ? mnai_search_page(q,tp,crc==1 ? cpage : NULL,compact,&res) : -2;
            } else if (is_list) {
                char cpage[96]={0};
                int crc=mnai_json_get_str(ln,"\"cursor\"",cpage,sizeof(cpage));
                orc = (crc>=0) ? mnai_op_list(tp,crc==1 ? cpage : NULL,&res) : -2;
            } else if (strcmp(tn, "workspace_stage_edit") == 0) {
                char *cb = (char *)malloc(MNAI_MAX_FRAME_LEN + 2U);
                if (cb != NULL) {
                    int crc = mnai_json_get_str(ln, "\"content\"", cb, MNAI_MAX_FRAME_LEN + 1U);

                    orc = (crc == 1) ? mnai_op_stage(tp, cb, strlen(cb), dry, &res) : -2;
                    free(cb);
                }
            } else if (strcmp(tn, "workspace_diff") == 0) { orc = mnai_op_diff(tp, &res); }
            else if (is_ckpt) { orc = mnai_op_checkpoint(&res); }
            else if (is_guard) { int gex = 0; orc = mnai_op_guard(tp, &res, &gex); }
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
                    if (!wrap.bad && wrap.d != NULL) { (void)fwrite(wrap.d, 1U, wrap.n, stdout); } else { mnai_mcp_err(id_s, -32001, "INTERNAL_ERROR"); }
                    mnai_buf_free(&wrap);
                }
            } else {
                const char *msg = is_ckpt ? "INCOMPLETE_OR_UNSTABLE_CHECKPOINT" :
                    orc==-1 ? "IO_OR_NOT_FOUND" : orc==-15 ? "READ_LIMIT" : mnai_edit_error(orc);
                mnai_mcp_err(id_s, orc==-1 ? -32002 : -32001, msg);
            }
            mnai_buf_free(&res);
        } else if (strcmp(id_s,"null") != 0) { mnai_mcp_err(id_s,-32601,"METHOD_NOT_FOUND"); }
        fflush(stdout);
    }
    return 0;
}

int main(int argc, char **argv) {
#ifdef _WIN32
    mnai_set_binary_stdio(true, true);
    (void)mnai_win_utf8_argv(&argc, &argv);
#endif
    if (argc > 0 && argv[0] != NULL && argv[0][0] == '.' && (argv[0][1] == '/' || argv[0][1] == '\\') && argv[0][2] != '\0' && strchr(argv[0] + 2, '/') == NULL && strchr(argv[0] + 2, '\\') == NULL) { g_mnai_self_leaf = argv[0] + 2; }
    const char *c = (argc > 1) ? argv[1] : "help";
    if (strcmp(c, "help") == 0 || strcmp(c, "--help") == 0 || strcmp(c, "-h") == 0) { printf("mnai %s (Machine-Native AI Toolkit, Apache-2.0)\ncode-slice FILE FIRST LAST | transcript-slice FILE FIRST LAST (1-based, inclusive)\nread | search | list | stage | diff | guard | fold | unfold | ctx-meter | selftest\n", MNAI_VERSION); return 0; }
    if (strcmp(c, "version") == 0 || strcmp(c, "--version") == 0) { printf("mnai %s\n", MNAI_VERSION); return 0; }
    if (strcmp(c, "selftest") == 0) { return mnai_selftest(); }
    if (strcmp(c, "jail-shim") == 0 || strcmp(c, "jail_shim") == 0) { fprintf(stderr, "DENY_EMPTY_CWD_JAIL\n"); return 126; }
    if (strcmp(c, "mcp-tools") == 0 || strcmp(c, "mcp_tools") == 0) { printf("{\"jsonrpc\":\"2.0\",\"tools\":[\"workspace_read\",\"workspace_search\",\"workspace_list\",\"workspace_stage_edit\",\"workspace_diff\",\"workspace_checkpoint\",\"workspace_guard_scan\"]}\n"); return 0; }
    if (strcmp(c, "mcp-serve") == 0 || strcmp(c, "mcp_serve") == 0) {
        bool allow_stage = false, read_only = false, raw_parity = false;
        const char *ws_dir = NULL;
        for (int k = 2; k < argc; ++k) {
            if (!strcmp(argv[k], "--allow-stage") && !allow_stage && !read_only) { allow_stage = true; }
            else if (!strcmp(argv[k], "--read-only") && !read_only && !allow_stage) { read_only = true; }
            else if (!strcmp(argv[k], "--raw-parity") && !raw_parity) { raw_parity = true; }
            else if (!strcmp(argv[k], "--workspace") && ws_dir == NULL && k + 1 < argc) { ws_dir = argv[++k]; }
            else { return 2; }
        }
        if (ws_dir != NULL) {
            size_t wn = strlen(ws_dir);
            if (wn == 0U || wn >= 1024U || !mnai_utf8_ok((const uint8_t *)ws_dir, wn)) { fprintf(stderr, "ERR_WORKSPACE\n"); return 2; }
            for (size_t wi = 0U; wi < wn; ++wi) { unsigned char wc = (unsigned char)ws_dir[wi]; if (wc < 32U || wc == 127U) { fprintf(stderr, "ERR_WORKSPACE\n"); return 2; } }
            if (!mnai_pal_chdir(ws_dir)) { fprintf(stderr, "ERR_WORKSPACE\n"); return 2; }
            g_mnai_self_leaf = NULL;
        }
        return mnai_mcp_serve(allow_stage, read_only, raw_parity);
    }
    if (strcmp(c, "meter") == 0 || strcmp(c, "ctx_meter") == 0 || strcmp(c, "ctx-meter") == 0) {
        uint64_t v = 0ULL;
        if (!mnai_parse_u64((argc > 2) ? argv[2] : "", &v)) { fprintf(stderr, "INVALID_CALL_COUNT\n"); return 2; }
        unsigned int z = mnai_budget_zone(v, MNAI_SOFT_CALL_LIMIT, MNAI_HARD_CALL_LIMIT);
        printf("%s\n", (z == 0U) ? "GREEN" : ((z == 1U) ? "WARN_SOFT_CLIFF" : "BLOCK_HARD_CAP")); return (z == 2U) ? 1 : 0;
    }
    if (strcmp(c, "read") == 0) {
        const char *rel = NULL; uint64_t sl = 0ULL, el = 0ULL;
        for (int k = 2; k < argc; ++k) {
            if (!strcmp(argv[k], "--start-line") && sl == 0ULL && k + 1 < argc) { if (!mnai_parse_u64(argv[++k], &sl) || sl == 0ULL) { fprintf(stderr, "ERR_ARGS\n"); return 2; } }
            else if (!strcmp(argv[k], "--end-line") && el == 0ULL && k + 1 < argc) { if (!mnai_parse_u64(argv[++k], &el) || el == 0ULL) { fprintf(stderr, "ERR_ARGS\n"); return 2; } }
            else if ((argv[k][0] == '-' && argv[k][1] == '-') || rel != NULL) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
            else { rel = argv[k]; }
        }
        if (rel == NULL) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        mnai_buf_t b; mnai_buf_init(&b); int rc = mnai_op_read_range(rel, sl, el, &b);
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
        mnai_buf_free(&b); fprintf(stderr, "%s\n",rc==-15 ? "ERR_READ_LIMIT" : "DENY"); return (rc == -2) ? 2 : 1;
    }
    if (strcmp(c, "grep") == 0 || strcmp(c, "search") == 0) {
        if (argc < 3) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        const char *dir=NULL, *cursor=NULL; bool compact=false;
        for (int k=3; k<argc; ++k) {
            if (!strcmp(argv[k],"--compact") && !compact) { compact=true; }
            else if (!strcmp(argv[k],"--cursor") && cursor==NULL && k+1<argc) { cursor=argv[++k]; }
            else if (argv[k][0]=='-' || dir!=NULL) { return 2; }
            else { dir=argv[k]; }
        }
        mnai_buf_t b; mnai_buf_init(&b); int rc=mnai_search_page(argv[2],dir ? dir : "",cursor,compact,&b);
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
        mnai_buf_free(&b); fprintf(stderr, "DENY\n"); return 2;
    }
    if (strcmp(c, "list") == 0) {
        const char *dir=NULL, *cursor=NULL;
        for (int k=2; k<argc; ++k) {
            if (!strcmp(argv[k],"--cursor") && cursor==NULL && k+1<argc) { cursor=argv[++k]; }
            else if (argv[k][0]=='-' || dir!=NULL) { return 2; }
            else { dir=argv[k]; }
        }
        mnai_buf_t b; mnai_buf_init(&b); int rc=mnai_op_list(dir ? dir : "",cursor,&b);
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
        mnai_buf_free(&b); fprintf(stderr, "DENY\n"); return 2;
    }
    if (strcmp(c, "stage") == 0) {
        bool dry = false; const char *rel = NULL, *cnt = NULL;
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "--dry-run") == 0 && !dry) { dry = true; }
            else if (argv[i][0]=='-' && rel==NULL) { return 2; }
            else if (strcmp(argv[i],"--dry-run")==0) { return 2; }
            else if (rel == NULL) { rel = argv[i]; }
            else if (cnt == NULL) { cnt = argv[i]; }
            else { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        }
        if (rel == NULL || cnt == NULL) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        mnai_buf_t b; mnai_buf_init(&b); int rc = mnai_op_stage(rel, cnt, strlen(cnt), dry, &b);
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
        mnai_buf_free(&b); fprintf(stderr, "%s\n", mnai_edit_error(rc)); return 2;
    }
    if (strcmp(c, "diff") == 0) {
        if (argc != 3) { fprintf(stderr, "ERR_ARGS\n"); return 2; }
        mnai_buf_t b; mnai_buf_init(&b); int rc = mnai_op_diff(argv[2], &b);
        if (rc == 0 && b.d != NULL) { printf("%s\n", b.d); mnai_buf_free(&b); return 0; }
        mnai_buf_free(&b); fprintf(stderr, "%s\n", mnai_edit_error(rc)); return (rc == -2) ? 2 : 1;
    }
    if (strcmp(c, "guard") == 0) {
        bool as_json=argc==4 && !strcmp(argv[2],"--json");
        if (argc!=3 && !as_json) { return 2; }
        mnai_buf_t b; mnai_buf_init(&b); int gex = 2; int rc = mnai_op_guard(argv[as_json ? 3 : 2], &b, &gex);
        if (as_json) {
            if (rc==0 && b.d && !b.bad) { printf("%s\n",b.d); } else { gex=rc==-1 ? 1 : 2; }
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
            if (!strcmp(argv[k], "--workspace") && !saw_ws) { saw_ws = true; }
            else if (!strcmp(argv[k], "--ignore-symlinks") && !ignore_sym) { ignore_sym = true; }
            else if (!strcmp(argv[k], "--exclude") && exclude_seg == NULL && k + 1 < argc) { exclude_seg = argv[++k]; }
            else if (!strcmp(argv[k], "--scope") && scope_dir[0] == '\0' && k + 1 < argc) { scope_dir = argv[++k]; }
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
        if (argc < 3 || argc > 4 || argv[2][0]=='-' || (argc==4 && argv[3][0]=='-')) { return 2; }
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
        if (argc<3 || argc>4 || argv[2][0]=='-' || (argc==4 && argv[3][0]=='-')) { return 2; }
        mnai_set_binary_stdio(true, true);
        size_t rn = 0U, pn = 0U; const uint8_t *pay = NULL; uint8_t *raw = (mnai_is_path_denied(argv[2]) || mnai_is_internal_rel(argv[2])) ? NULL :
            mnai_raw_read_nofollow(argv[2],MNAI_PAYLOAD_MAX+40U,&rn);
        if (raw == NULL || mnai_store_unpack(raw, rn, &pay, &pn) != 0) { free(raw); return 1; }
        int rc = (argc > 3) ? mnai_write_file(argv[3], pay, pn) : ((fwrite(pay, 1U, pn, stdout) == pn) ? 0 : 1); fflush(stdout); free(raw); return rc;
    }
    if (strcmp(c, "code_slice") == 0 || strcmp(c, "code-slice") == 0 || strcmp(c, "transcript_slice") == 0 || strcmp(c, "transcript-slice") == 0) {
        uint64_t first = 0U, last = 0U;
        if (argc != 5 || !mnai_parse_u64(argv[3], &first) || !mnai_parse_u64(argv[4], &last) || first == 0U || last < first) {
            fprintf(stderr, "EXPECTED_FILE_FIRST_LAST\n"); return 2;
        }
        const char *path = argv[2];
        if (mnai_is_path_denied(path) || mnai_is_internal_rel(path) || mnai_has_symlink(path)) { return 2; }
        size_t n = 0U;
        uint8_t *raw = mnai_raw_read_nofollow(path, 16U * 1024U * 1024U, &n);
        if (raw == NULL) { fprintf(stderr, "UNREADABLE_OR_OVERSIZED\n"); return 1; }
        if (memchr(raw, 0, n) != NULL || !mnai_utf8_ok(raw, n)) { free(raw); fprintf(stderr, "INVALID_TEXT\n"); return 1; }
        size_t start = 0U, end = 0U;
        uint64_t line = 0U;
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
        if (argc!=3) { return 2; }
        mnai_set_binary_stdio(true, true);
        size_t n = 0U; uint8_t *b = (argc > 2) ? mnai_read_file(argv[2], &n) : NULL;
        if (b == NULL) { return 1; }
        size_t len=0;
        for (size_t i=0;i<n;++i) {
            if (b[i]=='\r' && i+1<n && b[i+1]=='\n') { continue; }
            b[len++]=b[i];
        }
        if (memchr(b,0,len) || !mnai_utf8_ok(b,len) || mnai_has_secret_prefix((const char *)b,len)) { free(b); return 2; }
        bool ok=fwrite(b,1,len,stdout)==len && fflush(stdout)==0;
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
