/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_port.c
 * Description: Default implementations of the port macros
 */

#include <stdbool.h>

#include "msgc/msgc_port.h"

#ifdef MSGC_PORT_DEFAULT_CRC16
/*******************************************************************************
** Constants
*******************************************************************************/
#define MSGC_CRC16_POLYNOMIAL (0x1021u)
#define MSGC_CRC16_TOP_BIT    (0x8000u)

/*******************************************************************************
** Public services
*******************************************************************************/
uint16_t MSGC_PORT_CalculateCrc16(uint16_t crc, const uint8_t* data, uint16_t length)
{
   uint16_t index;

   for (index = 0; index < length; index++) {
      uint8_t bit;

      crc = (uint16_t)(crc ^ (uint16_t)((uint16_t)data[index] << 8));

      for (bit = 0; bit < 8; bit++) {
         bool isTopBitSet = (crc & MSGC_CRC16_TOP_BIT) != 0;

         crc = (uint16_t)(crc << 1);

         if (isTopBitSet) {
            crc = (uint16_t)(crc ^ MSGC_CRC16_POLYNOMIAL);
         }
      }
   }

   return crc;
}
#endif
