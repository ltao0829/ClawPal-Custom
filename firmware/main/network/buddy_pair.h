#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Wireless 6-digit PIN pairing using ECDH (secp256r1) + AES-256-GCM.
 * The pairing window opens ONLY when tapped on the physical display and closes
 * after 120 seconds, 3 wrong PIN guesses, or one successful pairing. */

typedef void (*buddy_pair_done_cb_t)(int slot, const char *host_name, const char *new_token);

void buddy_pair_init(const char *device_id, const char *board_id, buddy_pair_done_cb_t on_done);

/* Start a 120-second pairing window and output the 6-digit PIN. */
bool buddy_pair_start(char out_pin[7]);

/* Cancel any active pairing window and wipe ephemeral keys. */
void buddy_pair_cancel(void);

bool buddy_pair_is_active(void);

/* Poll state for the on-screen PIN dialog. */
void buddy_pair_status(bool *active, char pin_out[7], uint32_t *remaining_s, uint8_t *attempts_left);

/* Handle POST /pair/exchange. Returns HTTP status code and writes JSON reply to out_json. */
int buddy_pair_exchange(const char *body, size_t body_len, char *out_json, size_t out_cap);

/* Handle POST /pair/finish. Saves host slot, invokes on_done, closes window. */
int buddy_pair_finish(const char *body, size_t body_len, int8_t active_wifi, char *out_json, size_t out_cap);
