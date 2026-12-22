/* SPDX-License-Identifier: Apache-2.0 */
#ifndef MNAI_H
#define MNAI_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define MNAI_VERSION "0.8.0"
#define MNAI_SOFT_CALL_LIMIT 16U
#define MNAI_HARD_CALL_LIMIT 20U
#define MNAI_MAX_PATH_LEN 255U
#define MNAI_MAX_FRAME_LEN 65536U
#define MNAI_MAX_READ_BYTES 65536U
#define MNAI_DEFAULT_SOFT_CAP_BYTES 3584U
#define MNAI_MAX_REVIEW_BYTES (1024U * 1024U)
#define MNAI_MAX_DIAG_BYTES (4U * 1024U * 1024U)
#define MNAI_MAX_DIAG_LINES 65536U
#define MNAI_MAX_SEARCH_BYTES (16U * 1024U * 1024U)
#define MNAI_MAX_SEARCH_HITS 64U
#define MNAI_MAX_SEARCH_BATCH 8U
#define MNAI_MAX_REGEX_STATES 384U
#define MNAI_MAX_REGEX_CAPTURES 8U
#define MNAI_MAX_REGEX_STEPS 4000000ULL
#define MNAI_CALC_MAX_STEPS 24U
#define MNAI_CALC_MAX_RECORDS 100000U
#define MNAI_CALC_MAX_GROUPS 16384U
#define MNAI_CALC_MAX_OPS 2000000ULL
#define MNAI_CALC_MAX_REGEX_STEPS 8000000ULL
#define MNAI_MAX_TOPK_ROWS 1024U
#define MNAI_MAX_LIST_ENTRIES 128U
#define MNAI_MAX_BATCH_ITEMS 16U
#define MNAI_MAX_BATCH_OPS 16U
#define MNAI_MAX_REF_ITEMS 32U
#define MNAI_MAX_EDIT_ITEMS 64U
#define MNAI_MAX_CONTEXT_LINES 20U
void mnai_sha256(const uint8_t *data, size_t len, uint8_t out32[32]);
void mnai_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]);
bool mnai_eval_tool_gate(bool a, bool b, bool c, bool d, bool e, bool f);
bool mnai_is_allowed_mcp_tool(const char *name);
bool mnai_is_allowed_compact_mcp_tool(const char *name, bool read_only);
bool mnai_is_path_denied(const char *path);
bool mnai_has_secret_prefix(const char *text, size_t len);
unsigned int mnai_budget_zone(uint64_t calls, uint64_t soft_limit, uint64_t max_limit);
int mnai_selftest(void);
#endif
