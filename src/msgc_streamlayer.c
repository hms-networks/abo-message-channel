/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_streamlayer.c
 * Description: Stream layer
 *
 * Carries the bytes of streams 1 to MSGC_PORT_STREAM_NUMBER_MAX in stream
 * blocks. Each stream has a send queue and a receive queue in the caller's
 * buffers. The transport layer pulls segment content through
 * msgc_StreamFillSyn() and msgc_StreamFillData(), and passes received stream
 * blocks to msgc_StreamReceive(). The message layer writes to the send queues
 * and peeks at and consumes the receive queues.
 *
 * Every call runs in a critical section, so the message layer and the link
 * binding may call from different tasks when the port defines it.
 *
 * Credit in both directions:
 *    tx.availableCredit    bytes we may still send, given by the peer
 *    rx.advertisedCredit   bytes the peer may still send, given by us
 *
 * The receive queue of a stream is as large as the initial credit, so the peer
 * can never overfill it. Consuming bytes returns their credit in a CREDIT
 * record. Whatever goes into a segment counts as delivered, as the transport
 * layer retransmits it until it is acknowledged.
 */

#include <stddef.h>
#include "msgc/msgc_port.h"
#include "msgc_streamlayer.h"
#include "msgc_littleendian.h"

/*******************************************************************************
** Types
*******************************************************************************/
/** @brief A control record. */
typedef struct msgc_StreamRecord
{
   uint8_t type;
   uint8_t streamNumber;
   uint16_t value;
} msgc_StreamRecord_t;

/*******************************************************************************
** Private services
*******************************************************************************/
/** @brief Return the data of a received stream block. */
static const uint8_t* getBlockData(const uint8_t* block)
{
   return &block[MSGC_STREAM_BLOCK_HEADER_SIZE];
}

/** @brief Return where the data of a stream block being written goes. */
static uint8_t* getBlockDataToFill(uint8_t* block)
{
   return &block[MSGC_STREAM_BLOCK_HEADER_SIZE];
}

/** @brief Return true for a stream that carries data, 1 to MSGC_PORT_STREAM_NUMBER_MAX. */
static bool isDataStream(uint8_t streamNumber)
{
   return (streamNumber > MSGC_STREAM_CONTROL) && (streamNumber < MSGC_STREAM_COUNT);
}

/** @brief Get the size of a ring not holding data. */
static uint16_t getRingAvailableSize(const msgc_StreamRing_t* ring)
{
   return (uint16_t)(ring->size - ring->length);
}

/** @brief Append bytes that fit in the available size of a ring. */
static void pushRing(msgc_StreamRing_t* ring, const uint8_t* data, uint16_t length)
{
   uint16_t tail = (uint16_t)(((uint32_t)ring->head + ring->length) % ring->size);
   uint16_t firstLength = (uint16_t)(ring->size - tail);

   if (firstLength > length) {
      firstLength = length;
   }

   MSGC_PORT_COPY_MEMORY(&ring->buffer[tail], data, firstLength);
   MSGC_PORT_COPY_MEMORY(ring->buffer, &data[firstLength], (size_t)(length - firstLength));
   ring->length = (uint16_t)(ring->length + length);
}

/** @brief Copy bytes of a ring, starting offset bytes after the oldest one. */
static void peekRing(const msgc_StreamRing_t* ring, uint16_t offset, uint8_t* data, uint16_t length)
{
   uint16_t start = (uint16_t)(((uint32_t)ring->head + offset) % ring->size);
   uint16_t firstLength = (uint16_t)(ring->size - start);

   if (firstLength > length) {
      firstLength = length;
   }

   MSGC_PORT_COPY_MEMORY(data, &ring->buffer[start], firstLength);
   MSGC_PORT_COPY_MEMORY(&data[firstLength], ring->buffer, (size_t)(length - firstLength));
}

/** @brief Remove the oldest bytes of a ring. */
static void popRing(msgc_StreamRing_t* ring, uint16_t length)
{
   ring->head = (uint16_t)(((uint32_t)ring->head + length) % ring->size);
   ring->length = (uint16_t)(ring->length - length);
}

/** @brief Write a control record. */
static void writeRecord(uint8_t* record, uint8_t type, uint8_t streamNumber, uint16_t value)
{
   record[0] = type;
   record[1] = streamNumber;
   msgc_WriteLittleEndian16(&record[2], value);
}

/** @brief Read a control record. */
static msgc_StreamRecord_t readRecord(const uint8_t* record)
{
   msgc_StreamRecord_t fields;

   fields.type = record[0];
   fields.streamNumber = record[1];
   fields.value = msgc_ReadLittleEndian16(&record[2]);

   return fields;
}

/** @brief Write an INITIAL CREDIT record and give the peer the credit. */
static void writeInitialCredit(msgc_Stream_t* stream, uint8_t streamNumber, uint8_t* record)
{
   writeRecord(record, MSGC_STREAM_RECORD_INITIAL_CREDIT, streamNumber, stream->rx.queue.size);
   stream->rx.isInitialCreditPending = false;
   stream->rx.advertisedCredit = stream->rx.queue.size;
}

/** @brief Return true when one more control record fits after length bytes of records. */
static bool hasRoomForRecord(uint16_t recordsSize, uint16_t length)
{
   return (uint16_t)(recordsSize - length) >= MSGC_STREAM_RECORD_SIZE;
}

/** @brief Write the pending control records that fit, as a control block. Returns the bytes written. */
static uint16_t fillControlBlock(msgc_StreamState_t* state, uint8_t* blocks, uint16_t bufferSize, bool withCredit)
{
   uint16_t length = 0;
   uint8_t* records = getBlockDataToFill(blocks);
   uint16_t recordsSize;
   uint8_t streamNumber;

   if (bufferSize < msgc_GetBlockLength(MSGC_STREAM_RECORD_SIZE)) {
      return 0;
   }

   recordsSize = (uint16_t)(bufferSize - MSGC_STREAM_BLOCK_HEADER_SIZE);

   for (streamNumber = MSGC_STREAM_FIRST; streamNumber < MSGC_STREAM_COUNT; streamNumber++) {
      msgc_Stream_t* stream = &state->streams[streamNumber];

      if (stream->rx.isInitialCreditPending && hasRoomForRecord(recordsSize, length)) {
         writeInitialCredit(stream, streamNumber, &records[length]);
         length = (uint16_t)(length + MSGC_STREAM_RECORD_SIZE);
      }
   }

   for (streamNumber = MSGC_STREAM_FIRST; streamNumber < MSGC_STREAM_COUNT; streamNumber++) {
      msgc_Stream_t* stream = &state->streams[streamNumber];

      if (withCredit && (stream->rx.creditToReturn > 0) && hasRoomForRecord(recordsSize, length)) {
         writeRecord(&records[length], MSGC_STREAM_RECORD_CREDIT, streamNumber, stream->rx.creditToReturn);
         stream->rx.advertisedCredit = (uint16_t)(stream->rx.advertisedCredit + stream->rx.creditToReturn);
         stream->rx.creditToReturn = 0;
         length = (uint16_t)(length + MSGC_STREAM_RECORD_SIZE);
      }
   }

   if (length == 0) {
      return 0;
   }

   msgc_WriteBlockHeader(blocks, MSGC_STREAM_CONTROL, length);

   return msgc_GetBlockLength(length);
}

/** @brief Return true when a stream has data queued and credit to send it with. */
static bool canSendData(const msgc_Stream_t* stream)
{
   return stream->tx.hasInitialCredit && (stream->tx.availableCredit > 0) && (stream->tx.queue.length > 0);
}

/** @brief Return the data length of the next data block: what is queued, within credit, room and block size. */
static uint16_t getNextDataLength(const msgc_Stream_t* stream, uint16_t room)
{
   uint16_t length = room;

   if (length > stream->tx.queue.length) {
      length = stream->tx.queue.length;
   }

   if (length > stream->tx.availableCredit) {
      length = stream->tx.availableCredit;
   }

   if (length > MSGC_STREAM_BLOCK_LENGTH_MAX) {
      length = MSGC_STREAM_BLOCK_LENGTH_MAX;
   }

   return length;
}

/** @brief Write data blocks of one stream, as far as data, credit and the buffer allow. Returns the bytes written. */
static uint16_t fillDataBlocks(msgc_StreamState_t* state, uint8_t streamNumber, uint8_t* blocks, uint16_t bufferSize)
{
   msgc_Stream_t* stream = &state->streams[streamNumber];
   uint16_t written = 0;

   while (canSendData(stream) && ((uint16_t)(bufferSize - written) > MSGC_STREAM_BLOCK_HEADER_SIZE)) {
      uint16_t left = (uint16_t)(bufferSize - written);
      uint16_t length = getNextDataLength(stream, (uint16_t)(left - MSGC_STREAM_BLOCK_HEADER_SIZE));

      msgc_WriteBlockHeader(&blocks[written], streamNumber, length);
      peekRing(&stream->tx.queue, 0, getBlockDataToFill(&blocks[written]), length);
      popRing(&stream->tx.queue, length);
      stream->tx.availableCredit = (uint16_t)(stream->tx.availableCredit - length);
      MSGC_PORT_COUNTER_ADD(state->statistics.bytesSent, length);
      written = (uint16_t)(written + msgc_GetBlockLength(length));
   }

   return written;
}

/** @brief Count a credit wait when a stream with queued data has run out of credit. */
static void updateCreditWait(msgc_StreamState_t* state, msgc_Stream_t* stream)
{
   bool isWaiting = stream->tx.hasInitialCredit && (stream->tx.availableCredit == 0) && (stream->tx.queue.length > 0);

   if (isWaiting && !stream->tx.isWaitingForCredit) {
      MSGC_PORT_COUNTER_ADD(state->statistics.creditWaits, 1u);
   }

   stream->tx.isWaitingForCredit = isWaiting;
}

/** @brief Return true for an INITIAL CREDIT record: at least the minimum, and only once outside a SYN. */
static bool isInitialCreditValid(const msgc_Stream_t* stream, uint16_t value, bool isSyn)
{
   return (value >= MSGC_INITIAL_CREDIT_MIN) && (isSyn || !stream->tx.hasInitialCredit);
}

/** @brief Return true for a CREDIT record: after the initial credit, and not above what is used of it. */
static bool isCreditValid(const msgc_Stream_t* stream, uint16_t value)
{
   return stream->tx.hasInitialCredit && (value <= stream->tx.initialCredit - stream->tx.availableCredit);
}

/** @brief Apply an INITIAL CREDIT or CREDIT record, and ignore any other. Returns false for invalid content. */
static bool applyRecord(msgc_StreamState_t* state, const msgc_StreamRecord_t* record, bool isSyn)
{
   msgc_Stream_t* stream;

   if (!isDataStream(record->streamNumber)) {
      return true;
   }

   stream = &state->streams[record->streamNumber];

   if (record->type == MSGC_STREAM_RECORD_INITIAL_CREDIT) {
      if (!isInitialCreditValid(stream, record->value, isSyn)) {
         return false;
      }

      stream->tx.hasInitialCredit = true;
      stream->tx.initialCredit = record->value;
      stream->tx.availableCredit = record->value;
   } else if (record->type == MSGC_STREAM_RECORD_CREDIT) {
      if (!isCreditValid(stream, record->value)) {
         return false;
      }

      stream->tx.availableCredit = (uint16_t)(stream->tx.availableCredit + record->value);
   }

   if (stream->tx.availableCredit > 0) {
      stream->tx.isWaitingForCredit = false;
   }

   return true;
}

/** @brief Apply the records of a control block. Returns false for invalid content. */
static bool receiveControlBlock(msgc_StreamState_t* state, const uint8_t* records, uint16_t length, bool isSyn)
{
   uint16_t offset;

   if ((length % MSGC_STREAM_RECORD_SIZE) != 0) {
      return false;
   }

   for (offset = 0; offset < length; offset = (uint16_t)(offset + MSGC_STREAM_RECORD_SIZE)) {
      msgc_StreamRecord_t record = readRecord(&records[offset]);

      if (!applyRecord(state, &record, isSyn)) {
         return false;
      }
   }

   return true;
}

/** @brief Put the data of a stream block in the receive queue. Returns false for invalid content. */
static bool receiveDataBlock(msgc_Stream_t* stream, const uint8_t* data, uint16_t length)
{
   if ((length > stream->rx.advertisedCredit) || (length > getRingAvailableSize(&stream->rx.queue))) {
      return false;
   }

   pushRing(&stream->rx.queue, data, length);
   stream->rx.advertisedCredit = (uint16_t)(stream->rx.advertisedCredit - length);

   return true;
}

/** @brief Return the stream of a valid data stream number, else NULL. */
static msgc_Stream_t* getStream(msgc_StreamState_t* state, uint8_t streamNumber)
{
   if ((state == NULL) || !isDataStream(streamNumber)) {
      return NULL;
   }

   return &state->streams[streamNumber];
}

/** @brief Return the stream of a valid data stream number, else NULL, for read-only access. */
static const msgc_Stream_t* getConstStream(const msgc_StreamState_t* state, uint8_t streamNumber)
{
   if ((state == NULL) || !isDataStream(streamNumber)) {
      return NULL;
   }

   return &state->streams[streamNumber];
}

/** @brief Apply a received control block, or queue a data block. Returns false for invalid content. */
static bool receiveBlock(msgc_StreamState_t* state,
                         uint8_t streamNumber,
                         const uint8_t* data,
                         uint16_t length,
                         bool isSyn)
{
   msgc_Stream_t* stream;

   if (streamNumber == MSGC_STREAM_CONTROL) {
      return receiveControlBlock(state, data, length, isSyn);
   }

   stream = getStream(state, streamNumber);

   if ((stream == NULL) || !receiveDataBlock(stream, data, length)) {
      return false;
   }

   MSGC_PORT_COUNTER_ADD(state->statistics.bytesReceived, length);

   return true;
}

/** @brief Return true when every buffer with a size has a pointer, and a receive buffer holds at least the minimum
 *         initial credit.
 */
static bool isStreamConfigValid(const MSGC_StreamBuffers_t* config)
{
   if (((config->rxBufferSize > 0) && (config->rxBuffer == NULL)) ||
       ((config->txBufferSize > 0) && (config->txBuffer == NULL))) {
      return false;
   }

   return (config->rxBufferSize == 0) || (config->rxBufferSize >= MSGC_INITIAL_CREDIT_MIN);
}

/** @brief Return true for buffers msgc_StreamInit() accepts: none on the control stream, both on stream 1. */
static bool isConfigValid(const MSGC_StreamBuffers_t config[MSGC_STREAM_COUNT])
{
   uint8_t streamNumber;

   if ((config[MSGC_STREAM_CONTROL].rxBufferSize != 0) || (config[MSGC_STREAM_CONTROL].txBufferSize != 0) ||
       (config[MSGC_STREAM_FIRST].rxBufferSize == 0) || (config[MSGC_STREAM_FIRST].txBufferSize == 0)) {
      return false;
   }

   for (streamNumber = MSGC_STREAM_FIRST; streamNumber < MSGC_STREAM_COUNT; streamNumber++) {
      if (!isStreamConfigValid(&config[streamNumber])) {
         return false;
      }
   }

   return true;
}

/*******************************************************************************
** Public services
*******************************************************************************/
MSGC_Status_t msgc_StreamInit(msgc_StreamState_t* state, const MSGC_StreamBuffers_t config[MSGC_STREAM_COUNT])
{
   uint8_t streamNumber;

   if ((state == NULL) || (config == NULL) || !isConfigValid(config)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   MSGC_PORT_SET_MEMORY(state, 0, sizeof(*state));

   for (streamNumber = MSGC_STREAM_FIRST; streamNumber < MSGC_STREAM_COUNT; streamNumber++) {
      msgc_Stream_t* stream = &state->streams[streamNumber];

      stream->rx.queue.buffer = config[streamNumber].rxBuffer;
      stream->rx.queue.size = config[streamNumber].rxBufferSize;
      stream->tx.queue.buffer = config[streamNumber].txBuffer;
      stream->tx.queue.size = config[streamNumber].txBufferSize;
      stream->rx.isInitialCreditPending = stream->rx.queue.size > 0;
   }

   return MSGC_STATUS_OK;
}

uint16_t msgc_StreamFillSyn(void* context, uint8_t* blocks, uint16_t bufferSize)
{
   msgc_StreamState_t* state = (msgc_StreamState_t*)context;
   uint16_t written;
   uint8_t streamNumber;
   MSGC_PORT_DECLARE_CRITICAL();

   if ((state == NULL) || (blocks == NULL)) {
      return 0;
   }

   MSGC_PORT_ENTER_CRITICAL();

   for (streamNumber = MSGC_STREAM_FIRST; streamNumber < MSGC_STREAM_COUNT; streamNumber++) {
      msgc_Stream_t* stream = &state->streams[streamNumber];

      stream->rx.isInitialCreditPending = stream->rx.queue.size > 0;
   }

   written = fillControlBlock(state, blocks, bufferSize, false);

   MSGC_PORT_EXIT_CRITICAL();

   return written;
}

uint16_t msgc_StreamFillData(void* context, uint8_t* blocks, uint16_t bufferSize)
{
   msgc_StreamState_t* state = (msgc_StreamState_t*)context;
   uint16_t written;
   uint8_t streamNumber;
   MSGC_PORT_DECLARE_CRITICAL();

   if ((state == NULL) || (blocks == NULL)) {
      return 0;
   }

   MSGC_PORT_ENTER_CRITICAL();

   written = fillControlBlock(state, blocks, bufferSize, true);

   for (streamNumber = MSGC_STREAM_FIRST; streamNumber < MSGC_STREAM_COUNT; streamNumber++) {
      uint16_t available = (uint16_t)(bufferSize - written);

      written = (uint16_t)(written + fillDataBlocks(state, streamNumber, &blocks[written], available));
      updateCreditWait(state, &state->streams[streamNumber]);
   }

   MSGC_PORT_EXIT_CRITICAL();

   return written;
}

MSGC_Status_t msgc_StreamReceive(msgc_StreamState_t* state, const uint8_t* blocks, uint16_t length, bool isSyn)
{
   MSGC_Status_t status = MSGC_STATUS_OK;
   uint16_t offset = 0;
   MSGC_PORT_DECLARE_CRITICAL();

   if ((state == NULL) || (blocks == NULL)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   MSGC_PORT_ENTER_CRITICAL();

   while ((status == MSGC_STATUS_OK) && ((uint16_t)(length - offset) >= MSGC_STREAM_BLOCK_HEADER_SIZE)) {
      const uint8_t* block = &blocks[offset];
      uint16_t header = msgc_ReadLittleEndian16(block);
      uint16_t dataLength = msgc_GetBlockDataLength(header);
      uint8_t streamNumber = msgc_GetBlockStreamNumber(header);
      const uint8_t* data = getBlockData(block);

      if (dataLength == 0) {
         break;
      }

      if ((msgc_GetBlockLength(dataLength) > length - offset) ||
          !receiveBlock(state, streamNumber, data, dataLength, isSyn)) {
         status = MSGC_STATUS_ERR_INVALID_CONTENT;
      }

      offset = (uint16_t)(offset + msgc_GetBlockLength(dataLength));
   }

   MSGC_PORT_EXIT_CRITICAL();

   return status;
}

MSGC_Status_t msgc_StreamWrite(msgc_StreamState_t* state, uint8_t streamNumber, const uint8_t* data, uint16_t length)
{
   MSGC_Status_t status;
   MSGC_PORT_DECLARE_CRITICAL();

   MSGC_PORT_ENTER_CRITICAL();
   status = msgc_StreamWriteCritical(state, streamNumber, data, length);
   MSGC_PORT_EXIT_CRITICAL();

   return status;
}

MSGC_Status_t msgc_StreamWriteCritical(msgc_StreamState_t* state,
                                       uint8_t streamNumber,
                                       const uint8_t* data,
                                       uint16_t length)
{
   msgc_Stream_t* stream = getStream(state, streamNumber);

   if ((stream == NULL) || ((data == NULL) && (length > 0))) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   if (length > getRingAvailableSize(&stream->tx.queue)) {
      return MSGC_STATUS_ERR_NO_SPACE;
   }

   if (length > 0) {
      pushRing(&stream->tx.queue, data, length);
   }

   return MSGC_STATUS_OK;
}

uint16_t msgc_StreamGetTxAvailableSize(const msgc_StreamState_t* state, uint8_t streamNumber)
{
   uint16_t size;
   MSGC_PORT_DECLARE_CRITICAL();

   MSGC_PORT_ENTER_CRITICAL();
   size = msgc_StreamGetTxAvailableSizeCritical(state, streamNumber);
   MSGC_PORT_EXIT_CRITICAL();

   return size;
}

uint16_t msgc_StreamGetTxAvailableSizeCritical(const msgc_StreamState_t* state, uint8_t streamNumber)
{
   const msgc_Stream_t* stream = getConstStream(state, streamNumber);

   return (stream == NULL) ? 0 : getRingAvailableSize(&stream->tx.queue);
}

uint16_t msgc_StreamGetTxInitialCreditCritical(const msgc_StreamState_t* state, uint8_t streamNumber)
{
   const msgc_Stream_t* stream = getConstStream(state, streamNumber);

   return ((stream == NULL) || !stream->tx.hasInitialCredit) ? 0 : stream->tx.initialCredit;
}

uint16_t msgc_StreamGetRxBufferSize(const msgc_StreamState_t* state, uint8_t streamNumber)
{
   const msgc_Stream_t* stream = getConstStream(state, streamNumber);

   return (stream == NULL) ? 0 : stream->rx.queue.size;
}

uint16_t msgc_StreamGetTxBufferSize(const msgc_StreamState_t* state, uint8_t streamNumber)
{
   const msgc_Stream_t* stream = getConstStream(state, streamNumber);

   return (stream == NULL) ? 0 : stream->tx.queue.size;
}

uint16_t msgc_StreamGetRxAvailableLength(const msgc_StreamState_t* state, uint8_t streamNumber)
{
   uint16_t length;
   MSGC_PORT_DECLARE_CRITICAL();

   MSGC_PORT_ENTER_CRITICAL();
   length = msgc_StreamGetRxAvailableLengthCritical(state, streamNumber);
   MSGC_PORT_EXIT_CRITICAL();

   return length;
}

uint16_t msgc_StreamGetRxAvailableLengthCritical(const msgc_StreamState_t* state, uint8_t streamNumber)
{
   const msgc_Stream_t* stream = getConstStream(state, streamNumber);

   return (stream == NULL) ? 0 : stream->rx.queue.length;
}

MSGC_Status_t msgc_StreamPeek(const msgc_StreamState_t* state,
                              uint8_t streamNumber,
                              uint16_t offset,
                              uint8_t* data,
                              uint16_t length)
{
   MSGC_Status_t status;
   MSGC_PORT_DECLARE_CRITICAL();

   MSGC_PORT_ENTER_CRITICAL();
   status = msgc_StreamPeekCritical(state, streamNumber, offset, data, length);
   MSGC_PORT_EXIT_CRITICAL();

   return status;
}

MSGC_Status_t msgc_StreamPeekCritical(const msgc_StreamState_t* state,
                                      uint8_t streamNumber,
                                      uint16_t offset,
                                      uint8_t* data,
                                      uint16_t length)
{
   const msgc_Stream_t* stream = getConstStream(state, streamNumber);

   if ((stream == NULL) || ((data == NULL) && (length > 0)) ||
       ((uint32_t)offset + length > stream->rx.queue.length)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   if (length > 0) {
      peekRing(&stream->rx.queue, offset, data, length);
   }

   return MSGC_STATUS_OK;
}

MSGC_Status_t msgc_StreamConsume(msgc_StreamState_t* state, uint8_t streamNumber, uint16_t length)
{
   MSGC_Status_t status;
   MSGC_PORT_DECLARE_CRITICAL();

   MSGC_PORT_ENTER_CRITICAL();
   status = msgc_StreamConsumeCritical(state, streamNumber, length);
   MSGC_PORT_EXIT_CRITICAL();

   return status;
}

MSGC_Status_t msgc_StreamConsumeCritical(msgc_StreamState_t* state, uint8_t streamNumber, uint16_t length)
{
   msgc_Stream_t* stream = getStream(state, streamNumber);

   if ((stream == NULL) || (length > stream->rx.queue.length)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   if (length > 0) {
      popRing(&stream->rx.queue, length);
      stream->rx.creditToReturn = (uint16_t)(stream->rx.creditToReturn + length);
   }

   return MSGC_STATUS_OK;
}
