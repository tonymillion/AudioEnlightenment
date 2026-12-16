// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include <stdint.h>

void crc16Reset(uint16_t *crc);
void crc16UpdateBytes(uint16_t *crc, const uint8_t *data, uint32_t length);
void crc16UpdateBits(uint16_t *crc, uint32_t value, uint32_t numBits);

static inline bool crc16Verify(uint16_t computed, uint16_t expected)
{
    return computed == expected;
}
