/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_transportlayer.c
 * Description: Transport layer
 *
 * Numbers, acknowledges and retransmits the data segments of one link. The
 * module does no I/O: the link binding gets each segment to send from
 * msgc_TransportCompose(), passes each received one to
 * msgc_TransportReceive(), and decides when to retransmit. A segment holds
 * stream blocks; this module reads only their headers.
 *
 * A data segment stays in retransmitBuffer until it is acknowledged.
 * The buffer is split into windowSegments slots of maxSegmentDataSize bytes.
 * A slot holds the stream blocks of one unacknowledged data segment, and
 * tx.slots[] holds, for each slot, their length and the mark of the latest
 * transmission. The slots form a ring: tx.headSlot is the oldest, a new data
 * segment goes tx.unackedSegments slots after it, and an ACK moves
 * tx.headSlot forward.
 *
 *    retransmitBuffer, windowSegments = 4
 *    +-----------+-----------+-----------+-----------+
 *    |  slot 0   |  slot 1   |  slot 2   |  slot 3   |
 *    |  SEQ 9    |  (free)   |  SEQ 7    |  SEQ 8    |
 *    +-----------+-----------+-----------+-----------+
 *                              ^ tx.headSlot = 2, tx.unackedSegments = 3
 */

#include <stddef.h>
#include "msgc/msgc_port.h"
#include "msgc_transportlayer.h"
#include "msgc_littleendian.h"
#include "msgc_streamblock.h"

/*******************************************************************************
** Private services
*******************************************************************************/
/** @brief Return a - b modulo 128. */
static uint8_t seqDiff(uint8_t a, uint8_t b)
{
   return (uint8_t)((uint8_t)(a - b) & MSGC_TRANSPORT_NUMBER_MASK);
}

/** @brief Return the data of a received segment. */
static const uint8_t* getSegmentData(const uint8_t* segment)
{
   return &segment[MSGC_TRANSPORT_HEADER_SIZE];
}

/** @brief Return where the data of a segment being composed goes. */
static uint8_t* getSegmentDataToFill(uint8_t* segment)
{
   return &segment[MSGC_TRANSPORT_HEADER_SIZE];
}

/** @brief Return the data length of a segment of segmentLength bytes. */
static uint16_t getSegmentDataLength(uint16_t segmentLength)
{
   return (uint16_t)(segmentLength - MSGC_TRANSPORT_HEADER_SIZE);
}

/** @brief Return the length of a segment with dataLength bytes of data, its header included. */
static uint16_t getSegmentLength(uint16_t dataLength)
{
   return (uint16_t)(MSGC_TRANSPORT_HEADER_SIZE + dataLength);
}

/** @brief Return the segment data stored in a slot of retransmitBuffer. */
static uint8_t* getSlotData(const msgc_TransportState_t* state, uint8_t slot)
{
   return &state->retransmitBuffer[(uint32_t)slot * state->maxSegmentDataSize];
}

/** @brief Return the stream block header at the start of block, 0 when fewer than two bytes are left. */
static uint16_t readBlockHeader(const uint8_t* block, uint16_t left)
{
   if (left < MSGC_STREAM_BLOCK_HEADER_SIZE) {
      return 0;
   }

   return msgc_ReadLittleEndian16(block);
}

/** @brief Return true when a segment holds at least one stream block. */
static bool hasBlocks(const uint8_t* segment, uint16_t length)
{
   uint16_t header = readBlockHeader(getSegmentData(segment), getSegmentDataLength(length));

   return msgc_GetBlockDataLength(header) != 0;
}

/** @brief Return true when a SYN holds one control block and nothing else. */
static bool isSynContentValid(const uint8_t* segment, uint16_t length)
{
   const uint8_t* block = getSegmentData(segment);
   uint16_t left = getSegmentDataLength(length);
   uint16_t header = readBlockHeader(block, left);
   uint16_t blockLength = msgc_GetBlockLength(msgc_GetBlockDataLength(header));

   if ((msgc_GetBlockDataLength(header) == 0) || (msgc_GetBlockStreamNumber(header) != MSGC_STREAM_CONTROL) ||
       (blockLength > left)) {
      return false;
   }

   left = (uint16_t)(left - blockLength);
   block = &block[blockLength];

   return msgc_GetBlockDataLength(readBlockHeader(block, left)) == 0;
}

/** @brief Hand the stream blocks of a received segment to the link binding. */
static void setReceivedBlocks(msgc_TransportRx_t* rx, const uint8_t* segment, uint16_t length)
{
   rx->blocks = getSegmentData(segment);
   rx->blocksLength = getSegmentDataLength(length);
}

/** @brief Return the slot in retransmitBuffer of an unacknowledged data segment, index 0 for the oldest. */
static uint8_t slotOf(const msgc_TransportState_t* state, uint8_t index)
{
   return (uint8_t)((state->tx.headSlot + index) % state->windowSegments);
}

/** @brief Write a segment header. byte1 is the ACK with G, or the ACK field of a SYN. */
static void writeHeader(uint8_t* segment, bool syn, uint8_t seq, uint8_t byte1)
{
   segment[0] = (uint8_t)((syn ? MSGC_TRANSPORT_SYN : 0u) | (seq & MSGC_TRANSPORT_NUMBER_MASK));
   segment[1] = byte1;
}

/** @brief Reset the sequence state for the synchronisation phase. */
static void enterSync(msgc_TransportState_t* state)
{
   state->linkState = MSGC_TRANSPORT_LINK_SYN_SENT;
   state->tx.retransmitState = MSGC_TRANSPORT_RETRANSMIT_NONE;
   state->tx.nextSeq = 0;
   state->rx.expectedSeq = 0;
   state->rx.lastAccepted = MSGC_TRANSPORT_ACK_BEFORE_DATA;
   state->rx.gapAcksOwed = 0;
   state->rx.plainAcksOwed = 0;
   state->tx.highestAck = MSGC_TRANSPORT_ACK_BEFORE_DATA;
   state->tx.recoverSeq = 0;
   state->tx.headSlot = 0;
   state->tx.unackedSegments = 0;
   state->tx.retransmitNext = 0;
}

/** @brief Enter the error state, once. */
static void enterError(msgc_TransportState_t* state)
{
   if (state->linkState != MSGC_TRANSPORT_LINK_ERROR) {
      state->linkState = MSGC_TRANSPORT_LINK_ERROR;
      MSGC_PORT_COUNTER_ADD(state->statistics.protocolErrors, 1u);
   }
}

/** @brief Return true when a segment reports a gap: the G bit is set. */
static bool reportsGap(const uint8_t* segment)
{
   return (segment[1] & MSGC_TRANSPORT_GAP) != 0;
}

/** @brief Return true when data segments sent are not yet acknowledged. */
static bool hasUnackedSegments(const msgc_TransportState_t* state)
{
   return state->tx.unackedSegments > 0;
}

/** @brief Return true when windowSegments data segments await their ACK. */
static bool isWindowFull(const msgc_TransportState_t* state)
{
   return state->tx.unackedSegments >= state->windowSegments;
}

/** @brief Return true while a retransmission is under way, go-back-N or recovery. */
static bool isRetransmitting(const msgc_TransportState_t* state)
{
   return state->tx.retransmitState != MSGC_TRANSPORT_RETRANSMIT_NONE;
}

/** @brief Return true when seq lies ahead of the expected one, within a window: a segment before it is missing. */
static bool isAfterGap(const msgc_TransportState_t* state, uint8_t seq)
{
   uint8_t ahead = seqDiff(seq, state->rx.expectedSeq);

   return (ahead >= 1) && (ahead <= MSGC_TRANSPORT_WINDOW_MAX);
}

/** @brief Count a discarded data segment that is owed a pure ACK. Stops at UINT8_MAX: the ACK is cumulative, so a
 *  segment beyond that only loses a repetition. */
static void countAckOwed(uint8_t* count)
{
   if (*count < UINT8_MAX) {
      (*count)++;
   }
}

/** @brief Write a pure ACK with the current ACK, and G when gap is set. */
static void writePureAck(msgc_TransportState_t* state, uint8_t* segment, bool gap)
{
   writeHeader(segment, false, state->tx.nextSeq, (uint8_t)((gap ? MSGC_TRANSPORT_GAP : 0u) | state->rx.lastAccepted));

   if (state->linkState == MSGC_TRANSPORT_LINK_OPEN_ANSWER_SYN) {
      state->linkState = MSGC_TRANSPORT_LINK_OPEN;
   }
}

/** @brief Return true when ack lies from highestAck to the last segment sent, modulo 128. */
static bool isAckOfSentSegment(const msgc_TransportState_t* state, uint8_t ack)
{
   uint8_t lastSent = seqDiff(state->tx.nextSeq, 1);

   return seqDiff(ack, state->tx.highestAck) <= seqDiff(lastSent, state->tx.highestAck);
}

/** @brief Handle an ACK equal to highestAck: with G set, it asks for a fast retransmit. */
static void handleRepeatedAck(const msgc_TransportState_t* state,
                              const uint8_t* segment,
                              bool isPureAck,
                              msgc_TransportRx_t* rx)
{
   if (isPureAck && reportsGap(segment) && hasUnackedSegments(state) && !isRetransmitting(state)) {
      rx->events |= MSGC_TRANSPORT_RX_FAST_RETRANSMIT;
   }
}

/** @brief Free the slots of the data segments that ack covers. Returns how many were freed. */
static uint8_t releaseAckedSlots(msgc_TransportState_t* state, uint8_t ack)
{
   uint8_t released = seqDiff(ack, state->tx.highestAck);
   uint8_t index;

   for (index = 0; index < released; index++) {
      state->tx.slots[slotOf(state, index)].isSent = false;
   }

   state->tx.headSlot = slotOf(state, released);
   state->tx.unackedSegments = (uint8_t)(state->tx.unackedSegments - released);

   return released;
}

/** @brief In a go-back-N, skip the released segments that were not yet sent again. */
static void skipAckedRetransmissions(msgc_TransportState_t* state, uint8_t released)
{
   if (state->tx.retransmitState != MSGC_TRANSPORT_RETRANSMIT_GO_BACK_N) {
      return;
   }

   if (state->tx.retransmitNext > released) {
      state->tx.retransmitNext = (uint8_t)(state->tx.retransmitNext - released);
   } else {
      state->tx.retransmitNext = 0;
   }

   if (state->tx.retransmitNext >= state->tx.unackedSegments) {
      state->tx.retransmitState = MSGC_TRANSPORT_RETRANSMIT_RECOVERY;
   }
}

/** @brief End the retransmission when the released segments include the last one sent as it started. */
static void endRetransmissionWhenRecovered(msgc_TransportState_t* state, uint8_t released)
{
   if (isRetransmitting(state) && (seqDiff(state->tx.recoverSeq, state->tx.highestAck) <= released)) {
      state->tx.retransmitState = MSGC_TRANSPORT_RETRANSMIT_NONE;
   }
}

/** @brief Handle the ACK of a segment without SYN. */
static void handleAck(msgc_TransportState_t* state, const uint8_t* segment, bool isPureAck, msgc_TransportRx_t* rx)
{
   uint8_t ack = (uint8_t)(segment[1] & MSGC_TRANSPORT_NUMBER_MASK);
   uint8_t released;

   if (!isAckOfSentSegment(state, ack)) {
      return;
   }

   if (ack == state->tx.highestAck) {
      handleRepeatedAck(state, segment, isPureAck, rx);
      return;
   }

   released = releaseAckedSlots(state, ack);
   skipAckedRetransmissions(state, released);
   endRetransmissionWhenRecovered(state, released);

   state->tx.highestAck = ack;
   rx->events |= MSGC_TRANSPORT_RX_ACK_ADVANCED;
}

/** @brief Handle a SYN segment. */
static void handleSyn(msgc_TransportState_t* state, const uint8_t* segment, uint16_t length, msgc_TransportRx_t* rx)
{
   bool ack = (segment[1] & MSGC_TRANSPORT_NUMBER_MASK) != 0;

   if (!isSynContentValid(segment, length) || (!ack && !msgc_TransportIsSynchronising(state))) {
      enterError(state);
      rx->events |= MSGC_TRANSPORT_RX_PROTOCOL_ERROR;
      return;
   }

   if (!msgc_TransportIsSynchronising(state)) {
      state->linkState = MSGC_TRANSPORT_LINK_OPEN_ANSWER_SYN;
      return;
   }

   state->linkState = MSGC_TRANSPORT_LINK_SYN_RECEIVED;
   rx->events |= MSGC_TRANSPORT_RX_SYN;
   setReceivedBlocks(rx, segment, length);

   if (ack) {
      state->linkState = MSGC_TRANSPORT_LINK_OPEN_ANSWER_SYN;
      rx->events |= MSGC_TRANSPORT_RX_SYNC_LEFT;
   }
}

/** @brief Build the next unacknowledged data segment of a go-back-N. */
static MSGC_Status_t composeRetransmit(msgc_TransportState_t* state,
                                       uint8_t* segment,
                                       uint16_t bufferSize,
                                       msgc_TransportTx_t* tx)
{
   uint8_t slot = slotOf(state, state->tx.retransmitNext);

   if (bufferSize < getSegmentLength(state->tx.slots[slot].length)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   tx->seq = seqDiff(state->tx.highestAck, (uint8_t)(MSGC_TRANSPORT_SEQ_MODULO - 1u - state->tx.retransmitNext));
   writeHeader(segment, false, tx->seq, state->rx.lastAccepted);
   MSGC_PORT_COPY_MEMORY(getSegmentDataToFill(segment), getSlotData(state, slot), state->tx.slots[slot].length);

   state->tx.retransmitNext++;
   MSGC_PORT_COUNTER_ADD(state->statistics.dataSegmentsRetransmitted, 1u);

   if (state->tx.retransmitNext >= state->tx.unackedSegments) {
      state->tx.retransmitState = MSGC_TRANSPORT_RETRANSMIT_RECOVERY;
   }

   state->linkState = MSGC_TRANSPORT_LINK_OPEN;

   tx->kind = MSGC_TRANSPORT_SEGMENT_RETRANSMIT;
   tx->length = getSegmentLength(state->tx.slots[slot].length);

   return MSGC_STATUS_OK;
}

/** @brief Build a data segment with new stream blocks, if the window and fillData allow. */
static void composeNewData(msgc_TransportState_t* state, uint8_t* segment, uint16_t bufferSize, msgc_TransportTx_t* tx)
{
   uint16_t blocks;
   uint8_t slot;

   if (isWindowFull(state)) {
      return;
   }

   /* A data segment must fit in a slot of retransmitBuffer. */
   if (bufferSize > getSegmentLength(state->maxSegmentDataSize)) {
      bufferSize = getSegmentLength(state->maxSegmentDataSize);
   }

   blocks = state->fillCallbacks.fillData(
      state->fillCallbacks.context, getSegmentDataToFill(segment), getSegmentDataLength(bufferSize));

   /* No stream has data to send. */
   if (blocks == 0) {
      return;
   }

   slot = slotOf(state, state->tx.unackedSegments);

   tx->seq = state->tx.nextSeq;
   writeHeader(segment, false, tx->seq, state->rx.lastAccepted);
   MSGC_PORT_COPY_MEMORY(getSlotData(state, slot), getSegmentDataToFill(segment), blocks);

   state->tx.slots[slot].length = blocks;
   state->tx.slots[slot].isSent = false;
   state->tx.unackedSegments++;
   state->tx.nextSeq = seqDiff(state->tx.nextSeq, (uint8_t)(MSGC_TRANSPORT_SEQ_MODULO - 1u));
   state->linkState = MSGC_TRANSPORT_LINK_OPEN;
   MSGC_PORT_COUNTER_ADD(state->statistics.dataSegmentsSent, 1u);

   tx->kind = MSGC_TRANSPORT_SEGMENT_NEW_DATA;
   tx->length = getSegmentLength(blocks);
}

/*******************************************************************************
** Public services
*******************************************************************************/
MSGC_Status_t msgc_TransportInit(msgc_TransportState_t* state,
                                 uint8_t* retransmitBuffer,
                                 uint16_t maxSegmentDataSize,
                                 uint8_t windowSegments,
                                 const msgc_TransportFillCallbacks_t* fillCallbacks)
{
   if ((state == NULL) || (retransmitBuffer == NULL) || (fillCallbacks == NULL) || (fillCallbacks->fillSyn == NULL) ||
       (fillCallbacks->fillData == NULL) || (maxSegmentDataSize == 0) || (windowSegments == 0) ||
       (windowSegments > MSGC_PORT_WINDOW_SEGMENTS_MAX)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   state->retransmitBuffer = retransmitBuffer;
   state->maxSegmentDataSize = maxSegmentDataSize;
   state->windowSegments = windowSegments;
   state->fillCallbacks = *fillCallbacks;
   MSGC_PORT_SET_MEMORY(&state->statistics, 0, sizeof(state->statistics));

   enterSync(state);

   return MSGC_STATUS_OK;
}

MSGC_Status_t msgc_TransportEnterError(msgc_TransportState_t* state)
{
   if (state == NULL) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   enterError(state);

   return MSGC_STATUS_OK;
}

MSGC_Status_t msgc_TransportReceive(msgc_TransportState_t* state,
                                    const uint8_t* segment,
                                    uint16_t length,
                                    msgc_TransportRx_t* rx)
{
   bool isPureAck;
   uint8_t seq;

   if ((state == NULL) || (segment == NULL) || (rx == NULL) || (length < MSGC_TRANSPORT_HEADER_SIZE)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   rx->events = 0;
   rx->blocks = NULL;
   rx->blocksLength = 0;

   if (msgc_TransportIsInError(state)) {
      return MSGC_STATUS_OK;
   }

   if ((segment[0] & MSGC_TRANSPORT_SYN) != 0) {
      handleSyn(state, segment, length, rx);
      return MSGC_STATUS_OK;
   }

   if (state->linkState == MSGC_TRANSPORT_LINK_SYN_SENT) {
      return MSGC_STATUS_OK;
   }

   if (state->linkState == MSGC_TRANSPORT_LINK_SYN_RECEIVED) {
      state->linkState = MSGC_TRANSPORT_LINK_OPEN;
      rx->events |= MSGC_TRANSPORT_RX_SYNC_LEFT;
   }

   isPureAck = !hasBlocks(segment, length);

   handleAck(state, segment, isPureAck, rx);

   if (isPureAck) {
      return MSGC_STATUS_OK;
   }

   seq = (uint8_t)(segment[0] & MSGC_TRANSPORT_NUMBER_MASK);

   if (seq == state->rx.expectedSeq) {
      state->rx.lastAccepted = seq;
      state->rx.expectedSeq = seqDiff(seq, (uint8_t)(MSGC_TRANSPORT_SEQ_MODULO - 1u));
      rx->events |= MSGC_TRANSPORT_RX_DATA;
      setReceivedBlocks(rx, segment, length);
      MSGC_PORT_COUNTER_ADD(state->statistics.dataSegmentsAccepted, 1u);
      return MSGC_STATUS_OK;
   }

   rx->events |= MSGC_TRANSPORT_RX_DISCARDED;

   if (isAfterGap(state, seq)) {
      rx->events |= MSGC_TRANSPORT_RX_GAP;
      countAckOwed(&state->rx.gapAcksOwed);
      MSGC_PORT_COUNTER_ADD(state->statistics.gapsDiscarded, 1u);
   } else {
      countAckOwed(&state->rx.plainAcksOwed);
      MSGC_PORT_COUNTER_ADD(state->statistics.duplicatesDiscarded, 1u);
   }

   return MSGC_STATUS_OK;
}

MSGC_Status_t msgc_TransportCompose(msgc_TransportState_t* state,
                                    uint8_t* segment,
                                    uint16_t bufferSize,
                                    bool allowPureAck,
                                    msgc_TransportTx_t* tx)
{
   uint16_t blocks;

   if ((state == NULL) || (segment == NULL) || (tx == NULL) || (bufferSize < MSGC_TRANSPORT_HEADER_SIZE)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   tx->kind = MSGC_TRANSPORT_SEGMENT_NONE;
   tx->seq = 0;
   tx->length = 0;

   if (msgc_TransportIsInError(state)) {
      if (allowPureAck) {
         writePureAck(state, segment, false);
         tx->kind = MSGC_TRANSPORT_SEGMENT_PURE_ACK;
         tx->length = MSGC_TRANSPORT_HEADER_SIZE;
      }

      return MSGC_STATUS_OK;
   }

   if (msgc_TransportIsSynchronising(state)) {
      writeHeader(segment, true, 0, (state->linkState == MSGC_TRANSPORT_LINK_SYN_RECEIVED) ? 1u : 0u);
      blocks = state->fillCallbacks.fillSyn(
         state->fillCallbacks.context, getSegmentDataToFill(segment), getSegmentDataLength(bufferSize));
      tx->kind = MSGC_TRANSPORT_SEGMENT_SYN;
      tx->length = getSegmentLength(blocks);
      return MSGC_STATUS_OK;
   }

   if (state->tx.retransmitState == MSGC_TRANSPORT_RETRANSMIT_GO_BACK_N) {
      return composeRetransmit(state, segment, bufferSize, tx);
   }

   composeNewData(state, segment, bufferSize, tx);

   if ((tx->kind == MSGC_TRANSPORT_SEGMENT_NONE) &&
       (allowPureAck || (state->linkState == MSGC_TRANSPORT_LINK_OPEN_ANSWER_SYN))) {
      writePureAck(state, segment, false);
      tx->kind = MSGC_TRANSPORT_SEGMENT_PURE_ACK;
      tx->length = MSGC_TRANSPORT_HEADER_SIZE;
   }

   return MSGC_STATUS_OK;
}

MSGC_Status_t msgc_TransportComposeDiscardAck(msgc_TransportState_t* state, uint8_t* segment)
{
   if ((state == NULL) || (segment == NULL)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   if (msgc_TransportIsSynchronising(state) || msgc_TransportIsInError(state) ||
       !msgc_TransportIsDiscardAckOwed(state)) {
      return MSGC_STATUS_ERR_INVALID_STATE;
   }

   if (state->rx.gapAcksOwed > 0) {
      state->rx.gapAcksOwed--;
      writePureAck(state, segment, true);
   } else {
      state->rx.plainAcksOwed--;
      writePureAck(state, segment, false);
   }

   return MSGC_STATUS_OK;
}

bool msgc_TransportIsDiscardAckOwed(const msgc_TransportState_t* state)
{
   return (state != NULL) && ((state->rx.gapAcksOwed > 0) || (state->rx.plainAcksOwed > 0));
}

MSGC_Status_t msgc_TransportMarkSent(msgc_TransportState_t* state, uint8_t seq, uint32_t mark)
{
   uint8_t index;
   uint8_t slot;

   if (state == NULL) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   index = seqDiff(seq, seqDiff(state->tx.highestAck, (uint8_t)(MSGC_TRANSPORT_SEQ_MODULO - 1u)));

   if (index >= state->tx.unackedSegments) {
      return MSGC_STATUS_OK;
   }

   slot = slotOf(state, index);
   state->tx.slots[slot].sentMark = mark;
   state->tx.slots[slot].isSent = true;

   return MSGC_STATUS_OK;
}

bool msgc_TransportGetOldestMark(const msgc_TransportState_t* state, uint32_t* mark)
{
   if ((state == NULL) || (mark == NULL) || !hasUnackedSegments(state) || !state->tx.slots[state->tx.headSlot].isSent) {
      return false;
   }

   *mark = state->tx.slots[state->tx.headSlot].sentMark;

   return true;
}

MSGC_Status_t msgc_TransportPrepareRetransmit(msgc_TransportState_t* state)
{
   uint8_t index;

   if (state == NULL) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   if (!hasUnackedSegments(state)) {
      return MSGC_STATUS_OK;
   }

   for (index = 0; index < state->tx.unackedSegments; index++) {
      state->tx.slots[slotOf(state, index)].isSent = false;
   }

   state->tx.retransmitState = MSGC_TRANSPORT_RETRANSMIT_GO_BACK_N;
   state->tx.retransmitNext = 0;
   state->tx.recoverSeq = seqDiff(state->tx.nextSeq, 1);

   return MSGC_STATUS_OK;
}

bool msgc_TransportIsSynchronising(const msgc_TransportState_t* state)
{
   return (state != NULL) && ((state->linkState == MSGC_TRANSPORT_LINK_SYN_SENT) ||
                              (state->linkState == MSGC_TRANSPORT_LINK_SYN_RECEIVED));
}

bool msgc_TransportIsInError(const msgc_TransportState_t* state)
{
   return (state != NULL) && (state->linkState == MSGC_TRANSPORT_LINK_ERROR);
}

bool msgc_TransportIsRetransmitPending(const msgc_TransportState_t* state)
{
   return (state != NULL) && (state->tx.retransmitState == MSGC_TRANSPORT_RETRANSMIT_GO_BACK_N);
}

uint8_t msgc_TransportGetUnackedSegments(const msgc_TransportState_t* state)
{
   if (state == NULL) {
      return 0;
   }

   return state->tx.unackedSegments;
}
