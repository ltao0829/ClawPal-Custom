#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pure-C SRun4K (srun_bx1) helpers used by SRun4K campus portal login and host tests. */
bool srun_xencode(const uint8_t *msg, size_t msg_len, const char *key,
                  uint8_t *out, size_t out_cap, size_t *out_len);

bool srun_custom_base64(const uint8_t *in, size_t in_len, char *out, size_t out_cap);

void srun_hmac_md5_hex(const char *token, const char *password, char out_hex[33]);

void srun_sha1_hex(const uint8_t *data, size_t len, char out_hex[41]);

bool srun_url_encode(const char *in, char *out, size_t out_cap);

/* Build URL-encoded login query parameters (without leading '?'). */
bool srun_build_login_query(const char *username, const char *password, const char *ip,
                            const char *acid, const char *challenge,
                            char *out_query, size_t out_cap);

#ifdef __cplusplus
}
#endif
