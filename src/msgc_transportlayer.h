/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_transportlayer.h
 * Description: Transport layer: numbers, acknowledges and retransmits segments
 *              on a link that can lose or corrupt data
 *
 * The link binding decides when to send, when to retransmit and when the link
 * is down; this module keeps the sequence state and builds and checks the
 * segments.
 *
 * Calls for one link state must not run concurrently, such as
 * msgc_TransportReceive() in an RX interrupt and msgc_TransportCompose() in a
 * TX task. The module enters no critical section.
 */

#ifndef MSGC_TRANSPORTLAYER_H
#define MSGC_TRANSPORTLAYER_H

#include <stdbool.h>
#include <stdint.h>

#include "msgc/msgc_internaltypes.h"
#include "msgc/msgc_status.h"

/*******************************************************************************
** Constants
*******************************************************************************/
/** @brief SYN bit, in byte 0 of the segment header. */
#define MSGC_TRANSPORT_SYN (0x80u)

/** @brief G bit, in byte 1: a pure ACK for a segment discarded because an earlier one is missing. */
#define MSGC_TRANSPORT_GAP (0x80u)

/** @brief Mask of SEQ in byte 0 and of ACK in byte 1. */
#define MSGC_TRANSPORT_NUMBER_MASK (0x7Fu)

/** @brief Sequence numbers count modulo this. */
#define MSGC_TRANSPORT_SEQ_MODULO (128u)

/** @brief ACK sent before any data segment has been accepted. */
#define MSGC_TRANSPORT_ACK_BEFORE_DATA (127u)

/** @brief Events reported by msgc_TransportReceive(), as bits. */
#define MSGC_TRANSPORT_RX_SYNC_LEFT       (0x0001u) /**< The synchronisation phase ended. */
#define MSGC_TRANSPORT_RX_SYN             (0x0002u) /**< Blocks hold the peer's initial credit. */
#define MSGC_TRANSPORT_RX_DATA            (0x0004u) /**< Blocks hold accepted data. */
#define MSGC_TRANSPORT_RX_DISCARDED       (0x0008u)
#define MSGC_TRANSPORT_RX_GAP             (0x0010u) /**< The discarded segment came after a missing one. */
#define MSGC_TRANSPORT_RX_ACK_ADVANCED    (0x0020u) /**< Data segments were acknowledged. */
/** A repeated pure ACK with G: retransmit now. Not reported during recovery. */
#define MSGC_TRANSPORT_RX_FAST_RETRANSMIT (0x0040u)
#define MSGC_TRANSPORT_RX_PROTOCOL_ERROR  (0x0080u) /**< Invalid content: the link entered the error state. */

/*******************************************************************************
** Types
*******************************************************************************/
/** @brief Result of msgc_TransportReceive(). */
typedef struct msgc_TransportRx
{
   uint16_t events;       /**< MSGC_TRANSPORT_RX_ bits. */
   const uint8_t* blocks; /**< Received stream blocks; set with RX_SYN and RX_DATA, else NULL. */
   uint16_t blocksLength;
} msgc_TransportRx_t;

/*******************************************************************************
** Services
*******************************************************************************/
/** @brief Initialise a link and enter the synchronisation phase.
 *
 *  @param[out] state Link state.
 *  @param[in] retransmitBuffer windowSegments * maxSegmentDataSize bytes for copies of unacknowledged data segments.
 *  @param[in] maxSegmentDataSize Maximum number of stream block bytes in one data segment.
 *  @param[in] windowSegments Maximum number of unacknowledged data segments, 1 to ::MSGC_PORT_WINDOW_SEGMENTS_MAX.
 *  @param[in] fillCallbacks Callbacks that write stream blocks.
 *
 *  @return ::MSGC_Status_t indicating success or failure.
 */
MSGC_Status_t msgc_TransportInit(msgc_TransportState_t* state,
                                 uint8_t* retransmitBuffer,
                                 uint16_t maxSegmentDataSize,
                                 uint8_t windowSegments,
                                 const msgc_TransportFillCallbacks_t* fillCallbacks);

/** @brief Enter the error state, on invalid content found by the layers above.
 *
 *  In the error state, msgc_TransportReceive() ignores every segment and msgc_TransportCompose() builds at most a pure
 *  ACK. Only a new msgc_TransportInit() leaves it.
 *
 *  @param[in,out] state Link state.
 *
 *  @return ::MSGC_Status_t indicating success or failure.
 */
MSGC_Status_t msgc_TransportEnterError(msgc_TransportState_t* state);

/** @brief Receive a segment that passed the link's integrity check.
 *
 *  @param[in,out] state Link state.
 *  @param[in] segment The segment.
 *  @param[in] length Segment length, padding included, at least ::MSGC_TRANSPORT_HEADER_SIZE.
 *  @param[out] rx The events and the stream blocks to pass on.
 *
 *  @return ::MSGC_Status_t indicating success or failure.
 */
MSGC_Status_t msgc_TransportReceive(msgc_TransportState_t* state,
                                    const uint8_t* segment,
                                    uint16_t length,
                                    msgc_TransportRx_t* rx);

/** @brief Compose the next segment.
 *
 *  A SYN in the synchronisation phase, else the answer to a SYN, a retransmission, new data or a pure ACK. In the
 *  error state, a pure ACK with allowPureAck and nothing without.
 *
 *  @param[in,out] state Link state.
 *  @param[out] segment Where the segment goes.
 *  @param[in] bufferSize Size of the segment buffer, at least ::MSGC_TRANSPORT_HEADER_SIZE. A retransmitted segment
 *             that does not fit returns ::MSGC_STATUS_ERR_INVALID_PARAM and stays to be composed.
 *  @param[in] allowPureAck Build a pure ACK when there is nothing else.
 *  @param[out] tx The kind of segment, its SEQ and its length. The bytes of segment after tx->length are left as
 *             they were; a binding with an area of fixed size, such as SPI, sets them to zero.
 *
 *  @return ::MSGC_Status_t indicating success or failure.
 */
MSGC_Status_t msgc_TransportCompose(msgc_TransportState_t* state,
                                    uint8_t* segment,
                                    uint16_t bufferSize,
                                    bool allowPureAck,
                                    msgc_TransportTx_t* tx);

/** @brief Compose a pure ACK owed for a discarded data segment, those discarded after a gap first, with G.
 *
 *  A binding that answers each discarded data segment with a pure ACK, as UART does, calls this; one that acknowledges
 *  in every frame, as SPI does, calls msgc_TransportCompose() with allowPureAck instead and leaves G clear.
 *
 *  @param[in,out] state Link state.
 *  @param[out] segment Where the segment goes, ::MSGC_TRANSPORT_HEADER_SIZE bytes.
 *
 *  @return ::MSGC_Status_t indicating success or failure; ::MSGC_STATUS_ERR_INVALID_STATE when no pure ACK is owed, in
 *  the synchronisation phase or in the error state.
 */
MSGC_Status_t msgc_TransportComposeDiscardAck(msgc_TransportState_t* state, uint8_t* segment);

/** @brief Check whether a discarded data segment is owed a pure ACK.
 *
 *  @param[in] state Link state.
 *
 *  @return true until msgc_TransportComposeDiscardAck() has composed one for each.
 */
bool msgc_TransportIsDiscardAckOwed(const msgc_TransportState_t* state);

/** @brief Mark a data segment as sent, with a time or frame count for the binding's retransmission rule.
 *
 *  @param[in,out] state Link state.
 *  @param[in] seq SEQ of the segment.
 *  @param[in] mark A time or frame count, as the binding counts.
 *
 *  @return ::MSGC_Status_t indicating success or failure.
 */
MSGC_Status_t msgc_TransportMarkSent(msgc_TransportState_t* state, uint8_t seq, uint32_t mark);

/** @brief Get the mark of the latest transmission of the oldest unacknowledged data segment.
 *
 *  @param[in] state Link state.
 *  @param[out] mark The mark.
 *
 *  @return true when there is one, false when nothing is unacknowledged or it has not gone out since it was
 *  composed.
 */
bool msgc_TransportGetOldestMark(const msgc_TransportState_t* state, uint32_t* mark);

/** @brief Prepare go-back-N: the next segments msgc_TransportCompose() builds are the unacknowledged ones, oldest
 * first.
 *
 *  @param[in,out] state Link state.
 *
 *  @return ::MSGC_Status_t indicating success or failure.
 */
MSGC_Status_t msgc_TransportPrepareRetransmit(msgc_TransportState_t* state);

/** @brief Check whether the link is in the synchronisation phase.
 *
 *  @param[in] state Link state.
 *
 *  @return true in the synchronisation phase.
 */
bool msgc_TransportIsSynchronising(const msgc_TransportState_t* state);

/** @brief Check whether the link is in the error state.
 *
 *  @param[in] state Link state.
 *
 *  @return true in the error state.
 */
bool msgc_TransportIsInError(const msgc_TransportState_t* state);

/** @brief Check whether a retransmission is prepared and not all of it composed yet.
 *
 *  @param[in] state Link state.
 *
 *  @return true from msgc_TransportPrepareRetransmit() until the last unacknowledged data segment is composed again.
 */
bool msgc_TransportIsRetransmitPending(const msgc_TransportState_t* state);

/** @brief Get the number of unacknowledged data segments.
 *
 *  @param[in] state Link state.
 *
 *  @return Number of unacknowledged data segments.
 */
uint8_t msgc_TransportGetUnackedSegments(const msgc_TransportState_t* state);

#endif
