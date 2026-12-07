/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_spilink.c
 * Description: SPI link binding
 *
 * Binds the transport layer to the message channel area of an SPI frame, and
 * the transport layer to the streams of the channel it carries.
 *
 * Every composed frame carries one segment, which fills the area:
 *    synchronisation phase   a SYN
 *    error state             a pure ACK
 *    otherwise               a retransmission, new data, or a pure ACK
 *
 * A data segment counts as sent when the transfer that carries it has taken
 * place, transmitLag calls of MSGC_SPILINK_ComposeFrame() after its
 * composition. Its ACK must arrive within the MSGC_SPILINK_RETRANSMIT_FRAMES
 * frames received after that; frames discarded by the driver count, frames
 * whose sequence counter has not advanced do not. Otherwise the oldest
 * unacknowledged data segment and all after it are sent again.
 */

#include <stddef.h>

#include "msgc/msgc_port.h"
#include "msgc/msgc_spilink.h"
#include "msgc_messagelayer.h"
#include "msgc_streamlayer.h"
#include "msgc_transportlayer.h"

/*******************************************************************************
** Private services
*******************************************************************************/
/** @brief Put the transport layer and the channel in the error state. */
static void enterError(MSGC_SPILINK_State_t* link)
{
   (void)msgc_TransportEnterError(&link->transport);
   (void)msgc_MessageEnterError(link->channel);
}

/** @brief Return true when the transport layer reported event, one of MSGC_TRANSPORT_RX_. */
static bool hasEvent(const msgc_TransportRx_t* rx, uint16_t event)
{
   return (rx->events & event) != 0;
}

/** @brief Wake the task that calls MSGC_Process(), if a wake callback is given. */
static void wakeProcess(const MSGC_SPILINK_State_t* link)
{
   if (link->callbacks.wakeProcess != NULL) {
      link->callbacks.wakeProcess(link->callbacks.context);
   }
}

/** @brief Pass received stream blocks to the stream layer and wake MSGC_Process(). Returns false when they break the
 *  protocol. */
static bool passBlocksToStreams(MSGC_SPILINK_State_t* link, const msgc_TransportRx_t* rx)
{
   bool isSyn = hasEvent(rx, MSGC_TRANSPORT_RX_SYN);

   if (!isSyn && !hasEvent(rx, MSGC_TRANSPORT_RX_DATA)) {
      return true;
   }

   if (msgc_StreamReceive(&link->channel->critical.streams, rx->blocks, rx->blocksLength, isSyn) ==
       MSGC_STATUS_ERR_INVALID_CONTENT) {
      return false;
   }

   wakeProcess(link);
   return true;
}

/** @brief Mark the data segment composed transmitLag compositions ago as sent: its transfer has taken place. */
static void markCarriedSegmentSent(MSGC_SPILINK_State_t* link)
{
   uint8_t slot = (uint8_t)((link->pending.nextSlot + MSGC_SPILINK_TRANSMIT_LAG_MAX - link->config.transmitLag) %
                            MSGC_SPILINK_TRANSMIT_LAG_MAX);

   if (link->pending.isData[slot]) {
      (void)msgc_TransportMarkSent(&link->transport, link->pending.seq[slot], link->countedFrames);
      link->pending.isData[slot] = false;
   }
}

/** @brief Note the segment just composed, so that it is marked sent once its transfer has taken place. */
static void notePendingSegment(MSGC_SPILINK_State_t* link, const msgc_TransportTx_t* tx)
{
   uint8_t slot = link->pending.nextSlot;

   link->pending.isData[slot] =
      (tx->kind == MSGC_TRANSPORT_SEGMENT_NEW_DATA) || (tx->kind == MSGC_TRANSPORT_SEGMENT_RETRANSMIT);
   link->pending.seq[slot] = tx->seq;
   link->pending.nextSlot = (uint8_t)((slot + 1u) % MSGC_SPILINK_TRANSMIT_LAG_MAX);
}

/** @brief Return true when the oldest unacknowledged data segment has had no ACK within the frames allowed. */
static bool hasAckTimedOut(const MSGC_SPILINK_State_t* link)
{
   uint32_t mark;

   return !msgc_TransportIsSynchronising(&link->transport) && !msgc_TransportIsInError(&link->transport) &&
          !msgc_TransportIsRetransmitPending(&link->transport) &&
          msgc_TransportGetOldestMark(&link->transport, &mark) &&
          ((link->countedFrames - mark) >= MSGC_SPILINK_RETRANSMIT_FRAMES);
}

/** @brief Write zero to the bytes of the area after the segment. */
static void clearPadding(const MSGC_SPILINK_State_t* link, uint8_t* area, uint16_t segmentLength)
{
   if (segmentLength < link->config.areaSize) {
      MSGC_PORT_SET_MEMORY(&area[segmentLength], 0, (size_t)(link->config.areaSize - segmentLength));
   }
}

/** @brief Return true for a valid configuration and buffers. */
static bool isConfigValid(const MSGC_SPILINK_Config_t* config, const MSGC_SPILINK_Buffers_t* buffers)
{
   return (config->areaSize >= MSGC_SPILINK_AREA_SIZE_MIN) && (config->transmitLag >= MSGC_SPILINK_TRANSMIT_LAG_MIN) &&
          (config->transmitLag <= MSGC_SPILINK_TRANSMIT_LAG_MAX) && (buffers->retransmitBuffer != NULL) &&
          (buffers->retransmitBufferSize >=
           ((uint32_t)buffers->windowSegments * (uint32_t)(config->areaSize - MSGC_TRANSPORT_HEADER_SIZE)));
}

/*******************************************************************************
** Public services
*******************************************************************************/
MSGC_Status_t MSGC_SPILINK_Init(MSGC_SPILINK_State_t* link,
                                const MSGC_SPILINK_Config_t* config,
                                MSGC_State_t* channel,
                                const MSGC_SPILINK_Buffers_t* buffers,
                                const MSGC_SPILINK_Callbacks_t* callbacks)
{
   msgc_TransportFillCallbacks_t fillCallbacks;

   if ((link == NULL) || (config == NULL) || (channel == NULL) || (buffers == NULL) || (callbacks == NULL) ||
       !isConfigValid(config, buffers)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   MSGC_PORT_SET_MEMORY(link, 0, sizeof(*link));

   fillCallbacks.fillSyn = msgc_StreamFillSyn;
   fillCallbacks.fillData = msgc_StreamFillData;
   fillCallbacks.context = &channel->critical.streams;

   if (msgc_TransportInit(&link->transport,
                          buffers->retransmitBuffer,
                          (uint16_t)(config->areaSize - MSGC_TRANSPORT_HEADER_SIZE),
                          buffers->windowSegments,
                          &fillCallbacks) != MSGC_STATUS_OK) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   link->config = *config;
   link->channel = channel;
   link->callbacks = *callbacks;

   return MSGC_STATUS_OK;
}

MSGC_Status_t MSGC_SPILINK_ReceiveFrame(MSGC_SPILINK_State_t* link, const uint8_t* area)
{
   msgc_TransportRx_t rx;

   if ((link == NULL) || (area == NULL)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   link->countedFrames++;
   MSGC_PORT_COUNTER_ADD(link->statistics.framesReceived, 1u);

   if (msgc_MessageIsInError(link->channel)) {
      (void)msgc_TransportEnterError(&link->transport);
   }

   if (msgc_TransportReceive(&link->transport, area, link->config.areaSize, &rx) != MSGC_STATUS_OK) {
      return MSGC_STATUS_OK;
   }

   if (hasEvent(&rx, MSGC_TRANSPORT_RX_PROTOCOL_ERROR)) {
      (void)msgc_MessageEnterError(link->channel);
      return MSGC_STATUS_OK;
   }

   if (!passBlocksToStreams(link, &rx)) {
      enterError(link);
   }

   return MSGC_STATUS_OK;
}

MSGC_Status_t MSGC_SPILINK_DiscardFrame(MSGC_SPILINK_State_t* link)
{
   if (link == NULL) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   link->countedFrames++;
   MSGC_PORT_COUNTER_ADD(link->statistics.framesDiscarded, 1u);

   return MSGC_STATUS_OK;
}

MSGC_Status_t MSGC_SPILINK_ComposeFrame(MSGC_SPILINK_State_t* link, uint8_t* area)
{
   msgc_TransportTx_t tx;

   if ((link == NULL) || (area == NULL)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   if (msgc_MessageIsInError(link->channel)) {
      (void)msgc_TransportEnterError(&link->transport);
   }

   markCarriedSegmentSent(link);

   if (hasAckTimedOut(link)) {
      MSGC_PORT_COUNTER_ADD(link->statistics.retransmissions, 1u);
      (void)msgc_TransportPrepareRetransmit(&link->transport);
   }

   if (msgc_TransportCompose(&link->transport, area, link->config.areaSize, true, &tx) != MSGC_STATUS_OK) {
      tx.kind = MSGC_TRANSPORT_SEGMENT_NONE;
      tx.seq = 0;
      tx.length = 0;
   }

   clearPadding(link, area, tx.length);
   notePendingSegment(link, &tx);
   MSGC_PORT_COUNTER_ADD(link->statistics.framesComposed, 1u);

   return MSGC_STATUS_OK;
}

void MSGC_SPILINK_SetPeerLost(MSGC_SPILINK_State_t* link, bool isLost)
{
   if (link != NULL) {
      link->isPeerLost = isLost;
   }
}

bool MSGC_SPILINK_IsLinkUp(const MSGC_SPILINK_State_t* link)
{
   MSGC_PORT_DECLARE_CRITICAL();
   bool isLinkUp;

   if (link == NULL) {
      return false;
   }

   MSGC_PORT_ENTER_CRITICAL();
   isLinkUp = !link->isPeerLost && !msgc_TransportIsSynchronising(&link->transport) &&
              !msgc_TransportIsInError(&link->transport);
   MSGC_PORT_EXIT_CRITICAL();

   return isLinkUp;
}

MSGC_Status_t MSGC_SPILINK_GetStatistics(const MSGC_SPILINK_State_t* link, MSGC_SPILINK_Statistics_t* statistics)
{
   MSGC_PORT_DECLARE_CRITICAL();

   if ((link == NULL) || (statistics == NULL)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   MSGC_PORT_ENTER_CRITICAL();
   *statistics = link->statistics;
   statistics->transport = link->transport.statistics;
   MSGC_PORT_EXIT_CRITICAL();

   return MSGC_STATUS_OK;
}
