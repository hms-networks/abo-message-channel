/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_streamlayer.h
 * Description: Stream layer: carries the bytes of up to 15 streams over one
 *              link, with priority and credit per stream
 */

#ifndef MSGC_STREAMLAYER_H
#define MSGC_STREAMLAYER_H

#include <stdbool.h>
#include <stdint.h>

#include "msgc/msgc.h"
#include "msgc/msgc_internaltypes.h"
#include "msgc/msgc_status.h"
#include "msgc_streamblock.h"

/*******************************************************************************
** Constants
*******************************************************************************/
/** @brief Size of a control record. */
#define MSGC_STREAM_RECORD_SIZE (4u)

/** @brief Control record types. */
#define MSGC_STREAM_RECORD_INITIAL_CREDIT (1u)
#define MSGC_STREAM_RECORD_CREDIT         (2u)

/*******************************************************************************
** Types
*******************************************************************************/
/*******************************************************************************
** Services
*******************************************************************************/
/** @brief Initialise the streams of a link: empty queues and no credit.
 *
 *  @param[out] state Stream state.
 *  @param[in] config Buffers per stream, indexed by stream number. Entry 0 must be all zero, and stream 1 must have
 *                    both buffers.
 *
 *  @return ::MSGC_Status_t indicating success or failure.
 */
MSGC_Status_t msgc_StreamInit(msgc_StreamState_t* state, const MSGC_StreamBuffers_t config[MSGC_STREAM_COUNT]);

/** @brief Fill a SYN segment with a control block of INITIAL CREDIT records, stream 1 first.
 *
 *  A ::msgc_TransportFillCallback_t. Records that do not fit are sent by msgc_StreamFillData().
 *
 *  @param[in,out] context The ::msgc_StreamState_t.
 *  @param[out] blocks Where the stream blocks go.
 *  @param[in] bufferSize Size of the blocks buffer, at least 6 for stream 1.
 *
 *  @return Bytes written.
 */
uint16_t msgc_StreamFillSyn(void* context, uint8_t* blocks, uint16_t bufferSize);

/** @brief Fill a data segment: pending control records first, then data in order of stream number.
 *
 *  A ::msgc_TransportFillCallback_t. What it writes counts as sent.
 *
 *  @param[in,out] context The ::msgc_StreamState_t.
 *  @param[out] blocks Where the stream blocks go.
 *  @param[in] bufferSize Size of the blocks buffer.
 *
 *  @return Bytes written, 0 when there is nothing to send.
 */
uint16_t msgc_StreamFillData(void* context, uint8_t* blocks, uint16_t bufferSize);

/** @brief Receive the stream blocks of a segment.
 *
 *  @param[in,out] state Stream state.
 *  @param[in] blocks The stream blocks.
 *  @param[in] length Length of the stream blocks, padding included.
 *  @param[in] isSyn The blocks come from a SYN segment.
 *
 *  @return ::MSGC_STATUS_ERR_INVALID_CONTENT for content that breaks the protocol, else ::MSGC_Status_t.
 */
MSGC_Status_t msgc_StreamReceive(msgc_StreamState_t* state, const uint8_t* blocks, uint16_t length, bool isSyn);

/** @brief Write bytes to the send queue of a stream, all or nothing.
 *
 *  @param[in,out] state Stream state.
 *  @param[in] streamNumber Stream number, 1 to MSGC_PORT_STREAM_NUMBER_MAX.
 *  @param[in] data The bytes.
 *  @param[in] length Number of bytes.
 *
 *  @return ::MSGC_STATUS_ERR_INVALID_PARAM for an invalid stream or data, ::MSGC_STATUS_ERR_NO_SPACE when the bytes do
 *          not fit, else ::MSGC_STATUS_OK.
 */
MSGC_Status_t msgc_StreamWrite(msgc_StreamState_t* state, uint8_t streamNumber, const uint8_t* data, uint16_t length);

/** @brief As msgc_StreamWrite(), inside a critical section the caller has entered with MSGC_PORT_ENTER_CRITICAL(). */
MSGC_Status_t msgc_StreamWriteCritical(msgc_StreamState_t* state,
                                       uint8_t streamNumber,
                                       const uint8_t* data,
                                       uint16_t length);

/** @brief Get the size of the send queue that msgc_StreamWrite() can fill now.
 *
 *  @param[in] state Stream state.
 *  @param[in] streamNumber Stream number, 1 to MSGC_PORT_STREAM_NUMBER_MAX.
 *
 *  @return Number of bytes, 0 for an invalid stream.
 */
uint16_t msgc_StreamGetTxAvailableSize(const msgc_StreamState_t* state, uint8_t streamNumber);

/** @brief As msgc_StreamGetTxAvailableSize(), inside a critical section the caller has entered with
 *         MSGC_PORT_ENTER_CRITICAL().
 */
uint16_t msgc_StreamGetTxAvailableSizeCritical(const msgc_StreamState_t* state, uint8_t streamNumber);

/** @brief Get the initial credit the peer has given for a stream, inside a critical section the caller has entered
 *         with MSGC_PORT_ENTER_CRITICAL().
 *
 *  @param[in] state Stream state.
 *  @param[in] streamNumber Stream number, 1 to MSGC_PORT_STREAM_NUMBER_MAX.
 *
 *  @return Number of bytes, 0 before the peer has given it or for an invalid stream.
 */
uint16_t msgc_StreamGetTxInitialCreditCritical(const msgc_StreamState_t* state, uint8_t streamNumber);

/** @brief Get the size of the receive buffer of a stream, which is the initial credit we give for it.
 *
 *  @param[in] state Stream state.
 *  @param[in] streamNumber Stream number, 1 to MSGC_PORT_STREAM_NUMBER_MAX.
 *
 *  @return Number of bytes, 0 for an invalid stream.
 */
uint16_t msgc_StreamGetRxBufferSize(const msgc_StreamState_t* state, uint8_t streamNumber);

/** @brief Get the size of the send buffer of a stream.
 *
 *  @param[in] state Stream state.
 *  @param[in] streamNumber Stream number, 1 to MSGC_PORT_STREAM_NUMBER_MAX.
 *
 *  @return Number of bytes, 0 for an invalid stream.
 */
uint16_t msgc_StreamGetTxBufferSize(const msgc_StreamState_t* state, uint8_t streamNumber);

/** @brief Get the length of the received data not yet consumed, for msgc_StreamPeek() and msgc_StreamConsume().
 *
 *  @param[in] state Stream state.
 *  @param[in] streamNumber Stream number, 1 to MSGC_PORT_STREAM_NUMBER_MAX.
 *
 *  @return Number of bytes, 0 for an invalid stream.
 */
uint16_t msgc_StreamGetRxAvailableLength(const msgc_StreamState_t* state, uint8_t streamNumber);

/** @brief As msgc_StreamGetRxAvailableLength(), inside a critical section the caller has entered with
 *         MSGC_PORT_ENTER_CRITICAL().
 */
uint16_t msgc_StreamGetRxAvailableLengthCritical(const msgc_StreamState_t* state, uint8_t streamNumber);

/** @brief Peek at received bytes of a stream without consuming them.
 *
 *  @param[in] state Stream state.
 *  @param[in] streamNumber Stream number, 1 to MSGC_PORT_STREAM_NUMBER_MAX.
 *  @param[in] offset Offset from the oldest byte not consumed.
 *  @param[out] data Where the bytes go.
 *  @param[in] length Number of bytes; offset + length at most msgc_StreamGetRxAvailableLength().
 *
 *  @return ::MSGC_STATUS_ERR_INVALID_PARAM for an invalid stream or data, or when offset + length exceeds the received
 *          data, else ::MSGC_STATUS_OK.
 */
MSGC_Status_t msgc_StreamPeek(const msgc_StreamState_t* state,
                              uint8_t streamNumber,
                              uint16_t offset,
                              uint8_t* data,
                              uint16_t length);

/** @brief As msgc_StreamPeek(), inside a critical section the caller has entered with MSGC_PORT_ENTER_CRITICAL(). */
MSGC_Status_t msgc_StreamPeekCritical(const msgc_StreamState_t* state,
                                      uint8_t streamNumber,
                                      uint16_t offset,
                                      uint8_t* data,
                                      uint16_t length);

/** @brief Consume received bytes of a stream and return their credit to the peer.
 *
 *  @param[in,out] state Stream state.
 *  @param[in] streamNumber Stream number, 1 to MSGC_PORT_STREAM_NUMBER_MAX.
 *  @param[in] length Number of bytes, at most msgc_StreamGetRxAvailableLength().
 *
 *  @return ::MSGC_STATUS_ERR_INVALID_PARAM for an invalid stream or a length that exceeds the received data, else
 *          ::MSGC_STATUS_OK.
 */
MSGC_Status_t msgc_StreamConsume(msgc_StreamState_t* state, uint8_t streamNumber, uint16_t length);

/** @brief As msgc_StreamConsume(), inside a critical section the caller has entered with MSGC_PORT_ENTER_CRITICAL(). */
MSGC_Status_t msgc_StreamConsumeCritical(msgc_StreamState_t* state, uint8_t streamNumber, uint16_t length);

#endif
