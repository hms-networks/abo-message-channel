/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_streamblock.h
 * Description: Stream block header: stream number and data length. Internal to
 *              the library.
 */

#ifndef MSGC_STREAMBLOCK_H
#define MSGC_STREAMBLOCK_H

#include <stdint.h>

/*******************************************************************************
** Constants
*******************************************************************************/
/** @brief The control stream. */
#define MSGC_STREAM_CONTROL (0u)

/** @brief Size of a stream block header. */
#define MSGC_STREAM_BLOCK_HEADER_SIZE (2u)

/** @brief Maximum number of data bytes in one stream block. */
#define MSGC_STREAM_BLOCK_LENGTH_MAX (4095u)

/*******************************************************************************
** Services
*******************************************************************************/
/** @brief Return the stream number in a stream block header. */
uint8_t msgc_GetBlockStreamNumber(uint16_t header);

/** @brief Return the data length in a stream block header. */
uint16_t msgc_GetBlockDataLength(uint16_t header);

/** @brief Return the length of a stream block with dataLength bytes of data, its header included. */
uint16_t msgc_GetBlockLength(uint16_t dataLength);

/** @brief Write a stream block header. */
void msgc_WriteBlockHeader(uint8_t* block, uint8_t streamNumber, uint16_t dataLength);

#endif
