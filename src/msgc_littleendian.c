/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_littleendian.c
 * Description: Little-endian fields
 */

#include "msgc_littleendian.h"

/*******************************************************************************
** Public services
*******************************************************************************/
uint16_t msgc_ReadLittleEndian16(const uint8_t* source)
{
   return (uint16_t)(source[0] | ((uint16_t)source[1] << 8));
}

void msgc_WriteLittleEndian16(uint8_t* destination, uint16_t value)
{
   destination[0] = (uint8_t)value;
   destination[1] = (uint8_t)(value >> 8);
}

uint32_t msgc_ReadLittleEndian32(const uint8_t* source)
{
   uint32_t value = source[0];
   value |= (uint32_t)source[1] << 8;
   value |= (uint32_t)source[2] << 16;
   value |= (uint32_t)source[3] << 24;

   return value;
}

void msgc_WriteLittleEndian32(uint8_t* destination, uint32_t value)
{
   destination[0] = (uint8_t)value;
   destination[1] = (uint8_t)(value >> 8);
   destination[2] = (uint8_t)(value >> 16);
   destination[3] = (uint8_t)(value >> 24);
}
