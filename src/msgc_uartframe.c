/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_uartframe.c
 * Description: UART frame
 *
 * A frame is the type, the content and a CRC-16/CCITT-FALSE, COBS encoded and
 * followed by 0x00.
 *
 * COBS removes every 0x00 and leads each block of data with a code byte: the
 * block length plus one. A block holds at most 254 bytes; code 0xFF means no
 * 0x00 follows it.
 *
 *    data      11 22 00 33
 *    encoded   03 11 22 02 33 00
 *
 *    data      11 22 33 [251 more bytes, none 0x00] 44 55 66
 *    encoded   FF 11 22 33 [251 bytes] 04 44 55 66 00
 *
 *    data      [254 bytes, none 0x00]
 *    encoded   FF [254 bytes] 00               (no empty block before the 0x00)
 *
 * The decoder collects the encoded bytes up to the delimiter and decodes them
 * in place, as the decoded frame is always shorter.
 */

#include <stddef.h>

#include "msgc/msgc_port.h"
#include "msgc_uartframe.h"
#include "msgc_littleendian.h"
#include "msgc_arithmetic.h"

/*******************************************************************************
** Constants
*******************************************************************************/
#define MSGC_UARTFRAME_CRC_INITIAL    (0xFFFFu)
#define MSGC_UARTFRAME_CRC_SIZE       (2u)
#define MSGC_UARTFRAME_COBS_CODE_FULL (0xFFu)
#define MSGC_UARTFRAME_SEGMENT_LENGTH_MIN (2u) /* Segment header. */
#define MSGC_UARTFRAME_DECODED_LENGTH_MIN (MSGC_UARTFRAME_OVERHEAD + MSGC_UARTFRAME_SEGMENT_LENGTH_MIN)

/*******************************************************************************
** Private types
*******************************************************************************/
/** @brief COBS encoder writing into a frame. */
typedef struct Encoder
{
   uint8_t* frame;
   uint16_t length;    /**< Bytes written, the pending code byte included. */
   uint16_t codeIndex; /**< Where the code byte of the current block goes. */
   uint8_t code;       /**< Block length plus one so far. */
   bool isAfterFullBlock;
} Encoder_t;

/*******************************************************************************
** Private services
*******************************************************************************/
/** @brief Start a COBS block. */
static void startBlock(Encoder_t* encoder)
{
   encoder->codeIndex = encoder->length;
   encoder->length++;
   encoder->code = 1;
}

/** @brief Close the current COBS block by writing its code byte. */
static void closeBlock(Encoder_t* encoder)
{
   encoder->frame[encoder->codeIndex] = encoder->code;
}

/** @brief Start COBS encoding into a frame. */
static void startCobs(Encoder_t* encoder, uint8_t* frame)
{
   encoder->frame = frame;
   encoder->length = 0;
   encoder->isAfterFullBlock = false;
   startBlock(encoder);
}

/** @brief COBS encode the next part of the data. */
static void encodeCobs(Encoder_t* encoder, const uint8_t* data, uint16_t length)
{
   uint16_t index;

   for (index = 0; index < length; index++) {
      encoder->isAfterFullBlock = false;

      if (data[index] == 0) {
         closeBlock(encoder);
         startBlock(encoder);
         continue;
      }

      encoder->frame[encoder->length] = data[index];
      encoder->length++;
      encoder->code++;

      if (encoder->code == MSGC_UARTFRAME_COBS_CODE_FULL) {
         closeBlock(encoder);
         startBlock(encoder);
         encoder->isAfterFullBlock = true;
      }
   }
}

/** @brief Close the last COBS block and add the delimiter. Returns the frame length. */
static uint16_t finishCobs(Encoder_t* encoder)
{
   if (encoder->isAfterFullBlock) {
      encoder->length--;
   } else {
      closeBlock(encoder);
   }

   encoder->frame[encoder->length] = MSGC_UARTFRAME_DELIMITER;

   return (uint16_t)(encoder->length + 1);
}

/** @brief Decode COBS in place. Returns false for an invalid encoding. */
static bool decodeCobs(uint8_t* buffer, uint16_t length, uint16_t* decodedLength)
{
   uint16_t in = 0;
   uint16_t out = 0;

   while (in < length) {
      uint8_t code = buffer[in];
      uint8_t index;

      in++;

      if ((code == 0) || (code - 1 > length - in)) {
         return false;
      }

      for (index = 1; index < code; index++) {
         buffer[out] = buffer[in];
         out++;
         in++;
      }

      if ((code != MSGC_UARTFRAME_COBS_CODE_FULL) && (in < length)) {
         buffer[out] = 0;
         out++;
      }
   }

   *decodedLength = out;

   return true;
}

/** @brief Return true when a decoded frame has the segment type. */
static bool isSegmentFrame(const msgc_UartFrameDecoder_t* decoder)
{
   return decoder->buffer[0] == MSGC_UARTFRAME_TYPE_SEGMENT;
}

/** @brief Return true when the segment of a decoded frame is no longer than the maximum. */
static bool isSegmentLengthValid(const msgc_UartFrameDecoder_t* decoder, uint16_t length)
{
   return length - MSGC_UARTFRAME_OVERHEAD <= decoder->maxSegmentLength;
}

/** @brief Return true when the CRC at the end of a decoded frame matches its type and content. */
static bool isCrcValid(const msgc_UartFrameDecoder_t* decoder, uint16_t length)
{
   uint16_t crc = MSGC_PORT_CALCULATE_CRC16(MSGC_UARTFRAME_CRC_INITIAL,
                                            decoder->buffer,
                                            (uint16_t)(length - MSGC_UARTFRAME_CRC_SIZE));

   return msgc_ReadLittleEndian16(&decoder->buffer[length - MSGC_UARTFRAME_CRC_SIZE]) == crc;
}

/** @brief Decode the collected frame in place, check it and find its segment. */
static void checkFrame(msgc_UartFrameDecoder_t* decoder, msgc_UartFrameDecoded_t* result)
{
   uint16_t length;

   result->kind = MSGC_UARTFRAME_DECODED_DISCARDED;

   if (!decodeCobs(decoder->buffer, decoder->length, &length) || (length < MSGC_UARTFRAME_DECODED_LENGTH_MIN)) {
      return;
   }

   if (!isSegmentFrame(decoder) || !isSegmentLengthValid(decoder, length) || !isCrcValid(decoder, length)) {
      return;
   }

   result->kind = MSGC_UARTFRAME_DECODED_SEGMENT;
   result->segment = &decoder->buffer[1];
   result->segmentLength = (uint16_t)(length - MSGC_UARTFRAME_OVERHEAD);
}

/*******************************************************************************
** Public services
*******************************************************************************/
MSGC_Status_t msgc_UartFrameInit(msgc_UartFrameDecoder_t* decoder,
                                 uint8_t* buffer,
                                 uint16_t bufferSize,
                                 uint16_t maxSegmentLength)
{
   if ((decoder == NULL) || (buffer == NULL) || (maxSegmentLength > MSGC_UARTFRAME_SEGMENT_LENGTH_MAX) ||
       (bufferSize < msgc_UartFrameGetMaxFrameLength(maxSegmentLength) - 1)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   decoder->buffer = buffer;
   decoder->bufferSize = bufferSize;
   decoder->maxSegmentLength = maxSegmentLength;
   decoder->length = 0;
   decoder->isOverflow = false;

   return MSGC_STATUS_OK;
}

MSGC_Status_t msgc_UartFrameDecode(msgc_UartFrameDecoder_t* decoder,
                                   const uint8_t* bytes,
                                   uint16_t length,
                                   uint16_t* consumed,
                                   msgc_UartFrameDecoded_t* result)
{
   uint16_t index;

   if ((decoder == NULL) || ((bytes == NULL) && (length > 0)) || (consumed == NULL) || (result == NULL)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   result->kind = MSGC_UARTFRAME_DECODED_NONE;
   result->segment = NULL;
   result->segmentLength = 0;

   for (index = 0; index < length; index++) {
      uint8_t byte = bytes[index];

      if (byte != MSGC_UARTFRAME_DELIMITER) {
         if (decoder->length < decoder->bufferSize) {
            decoder->buffer[decoder->length] = byte;
            decoder->length++;
         } else {
            decoder->isOverflow = true;
         }

         continue;
      }

      if (decoder->isOverflow) {
         result->kind = MSGC_UARTFRAME_DECODED_DISCARDED;
      } else if (decoder->length > 0) {
         checkFrame(decoder, result);
      }

      decoder->length = 0;
      decoder->isOverflow = false;

      if (result->kind != MSGC_UARTFRAME_DECODED_NONE) {
         *consumed = (uint16_t)(index + 1);
         return MSGC_STATUS_OK;
      }
   }

   *consumed = length;

   return MSGC_STATUS_OK;
}

MSGC_Status_t msgc_UartFrameEncode(uint8_t type,
                                   const uint8_t* content,
                                   uint16_t contentLength,
                                   uint8_t* frame,
                                   uint16_t frameSize,
                                   uint16_t* frameLength)
{
   Encoder_t encoder;
   uint8_t crcBytes[MSGC_UARTFRAME_CRC_SIZE];
   uint16_t crc;

   if (((content == NULL) && (contentLength > 0)) || (frame == NULL) || (frameLength == NULL) ||
       (contentLength > MSGC_UARTFRAME_SEGMENT_LENGTH_MAX) ||
       (frameSize < msgc_UartFrameGetMaxFrameLength(contentLength))) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   crc = MSGC_PORT_CALCULATE_CRC16(MSGC_UARTFRAME_CRC_INITIAL, &type, 1);
   crc = MSGC_PORT_CALCULATE_CRC16(crc, content, contentLength);
   msgc_WriteLittleEndian16(crcBytes, crc);

   startCobs(&encoder, frame);
   encodeCobs(&encoder, &type, 1);
   encodeCobs(&encoder, content, contentLength);
   encodeCobs(&encoder, crcBytes, MSGC_UARTFRAME_CRC_SIZE);
   *frameLength = finishCobs(&encoder);

   return MSGC_STATUS_OK;
}

uint16_t msgc_UartFrameGetMaxFrameLength(uint16_t maxSegmentLength)
{
   uint32_t data = (uint32_t)maxSegmentLength + MSGC_UARTFRAME_OVERHEAD;
   uint32_t codeBytes = msgc_DivCeil(data, MSGC_UARTFRAME_COBS_BLOCK_MAX); /* One per COBS block. */

   return (uint16_t)(data + codeBytes + MSGC_UARTFRAME_DELIMITER_SIZE);
}
