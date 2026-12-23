#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Stores the latest standby photo JPEG (owned by Clock app, kept in PSRAM). */
bool buddy_clock_app_set_photo(uint32_t id, uint8_t *jpeg, size_t length);
