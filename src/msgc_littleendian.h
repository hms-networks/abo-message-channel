/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_littleendian.h
 * Description: Little-endian fields at any alignment, on any processor.
 *              Internal to the library.
 */

#ifndef MSGC_LITTLEENDIAN_H
#define MSGC_LITTLEENDIAN_H

#include <stdint.h>

/** @brief Read a little-endian UINT16. */
uint16_t msgc_ReadLittleEndian16(const uint8_t* source);

/** @brief Write a little-endian UINT16. */
void msgc_WriteLittleEndian16(uint8_t* destination, uint16_t value);

/** @brief Read a little-endian UINT32. */
uint32_t msgc_ReadLittleEndian32(const uint8_t* source);

/** @brief Write a little-endian UINT32. */
void msgc_WriteLittleEndian32(uint8_t* destination, uint32_t value);

#endif
