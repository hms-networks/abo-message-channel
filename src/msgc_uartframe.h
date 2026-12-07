/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_uartframe.h
 * Description: UART frame: COBS, CRC and frame type around a segment
 */

#ifndef MSGC_UARTFRAME_H
#define MSGC_UARTFRAME_H

#include <stdbool.h>
#include <stdint.h>

#include "msgc/msgc_internaltypes.h"
#include "msgc/msgc_status.h"

/*******************************************************************************
** Constants
*******************************************************************************/
/** @brief Frame types. */
#define MSGC_UARTFRAME_TYPE_SEGMENT (0x01u)
#define MSGC_UARTFRAME_TYPE_IO      (0x02u) /**< Reserved for I/O datagrams. */

/** @brief The byte that ends a frame. */
#define MSGC_UARTFRAME_DELIMITER (0x00u)

/** @brief Bytes of the delimiter, the final 0x00. */
#define MSGC_UARTFRAME_DELIMITER_SIZE (1u)

/** @brief Bytes a frame adds to its content before COBS: the type and the CRC. */
#define MSGC_UARTFRAME_OVERHEAD (3u)

/** @brief Maximum number of bytes in a COBS block. */
#define MSGC_UARTFRAME_COBS_BLOCK_MAX (254u)

/** @brief Bytes of the code byte that leads each COBS block. */
#define MSGC_UARTFRAME_COBS_CODE_SIZE (1u)

/** @brief Longest segment whose frame length fits a uint16_t. COBS leaves 254 of every 255 bytes for data. */
#define MSGC_UARTFRAME_SEGMENT_LENGTH_MAX                                                                             \
   ((((uint32_t)UINT16_MAX - MSGC_UARTFRAME_DELIMITER_SIZE) * MSGC_UARTFRAME_COBS_BLOCK_MAX /                         \
     (MSGC_UARTFRAME_COBS_BLOCK_MAX + MSGC_UARTFRAME_COBS_CODE_SIZE)) -                                               \
    MSGC_UARTFRAME_OVERHEAD)

/*******************************************************************************
** Types
*******************************************************************************/
/** @brief Kind of result from msgc_UartFrameDecode(). */
typedef enum msgc_UartFrameDecodedKind
{
   MSGC_UARTFRAME_DECODED_NONE = 0, /**< All bytes consumed, no frame completed. */
   MSGC_UARTFRAME_DECODED_SEGMENT,  /**< A valid frame of type 0x01. */
   MSGC_UARTFRAME_DECODED_DISCARDED /**< A frame to discard without an ACK. */
} msgc_UartFrameDecodedKind_t;

/** @brief Result of msgc_UartFrameDecode(). */
typedef struct msgc_UartFrameDecoded
{
   msgc_UartFrameDecodedKind_t kind;
   const uint8_t* segment; /**< With ::MSGC_UARTFRAME_DECODED_SEGMENT; valid until the next call. */
   uint16_t segmentLength;
} msgc_UartFrameDecoded_t;

/*******************************************************************************
** Services
*******************************************************************************/
/** @brief Initialise the decoder of one UART.
 *
 *  Call at startup, and again when the UART is reconfigured.
 *
 *  @param[out] decoder The decoder.
 *  @param[in] buffer Holds the frame being received.
 *  @param[in] bufferSize At least msgc_UartFrameGetMaxFrameLength(maxSegmentLength) - 1.
 *  @param[in] maxSegmentLength Longer segments are discarded. At most ::MSGC_UARTFRAME_SEGMENT_LENGTH_MAX.
 *
 *  @return ::MSGC_Status_t indicating success or failure.
 */
MSGC_Status_t msgc_UartFrameInit(msgc_UartFrameDecoder_t* decoder,
                                 uint8_t* buffer,
                                 uint16_t bufferSize,
                                 uint16_t maxSegmentLength);

/** @brief Decode bytes until a frame completes or the bytes run out.
 *
 *  Call again with the bytes not consumed until the kind of result is ::MSGC_UARTFRAME_DECODED_NONE.
 *
 *  @param[in,out] decoder The decoder.
 *  @param[in] bytes Received bytes.
 *  @param[in] length Number of bytes.
 *  @param[out] consumed Number of bytes used.
 *  @param[out] result The frame, if one completed.
 *
 *  @return ::MSGC_Status_t indicating success or failure.
 */
MSGC_Status_t msgc_UartFrameDecode(msgc_UartFrameDecoder_t* decoder,
                                   const uint8_t* bytes,
                                   uint16_t length,
                                   uint16_t* consumed,
                                   msgc_UartFrameDecoded_t* result);

/** @brief Encode a frame: type, content and CRC, COBS encoded and followed by the delimiter.
 *
 *  @param[in] type Frame type.
 *  @param[in] content The content, a segment for ::MSGC_UARTFRAME_TYPE_SEGMENT.
 *  @param[in] contentLength Content length, at most ::MSGC_UARTFRAME_SEGMENT_LENGTH_MAX.
 *  @param[out] frame Where the frame goes.
 *  @param[in] frameSize Bytes available, at least msgc_UartFrameGetMaxFrameLength(contentLength).
 *  @param[out] frameLength Length of the frame.
 *
 *  @return ::MSGC_Status_t indicating success or failure.
 */
MSGC_Status_t msgc_UartFrameEncode(uint8_t type,
                                   const uint8_t* content,
                                   uint16_t contentLength,
                                   uint8_t* frame,
                                   uint16_t frameSize,
                                   uint16_t* frameLength);

/** @brief Get the length of a frame holding a segment of maximum length, delimiter included.
 *
 *  @param[in] maxSegmentLength Maximum segment length, at most ::MSGC_UARTFRAME_SEGMENT_LENGTH_MAX.
 *
 *  @return Length in bytes.
 */
uint16_t msgc_UartFrameGetMaxFrameLength(uint16_t maxSegmentLength);

#endif
