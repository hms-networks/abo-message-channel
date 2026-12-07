/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_streamblock.c
 * Description: Stream block header
 */

#include "msgc_streamblock.h"
#include "msgc_littleendian.h"

/*******************************************************************************
** Constants
*******************************************************************************/
#define MSGC_STREAM_BLOCK_LENGTH_MASK  (0x0FFFu)
#define MSGC_STREAM_BLOCK_NUMBER_SHIFT (12u)

/*******************************************************************************
** Public services
*******************************************************************************/
uint8_t msgc_GetBlockStreamNumber(uint16_t header)
{
   return (uint8_t)(header >> MSGC_STREAM_BLOCK_NUMBER_SHIFT);
}

uint16_t msgc_GetBlockDataLength(uint16_t header)
{
   return (uint16_t)(header & MSGC_STREAM_BLOCK_LENGTH_MASK);
}

uint16_t msgc_GetBlockLength(uint16_t dataLength)
{
   return (uint16_t)(MSGC_STREAM_BLOCK_HEADER_SIZE + dataLength);
}

void msgc_WriteBlockHeader(uint8_t* block, uint8_t streamNumber, uint16_t dataLength)
{
   msgc_WriteLittleEndian16(block, (uint16_t)(((uint16_t)streamNumber << MSGC_STREAM_BLOCK_NUMBER_SHIFT) | dataLength));
}
