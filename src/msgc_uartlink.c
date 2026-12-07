/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_uartlink.c
 * Description: UART link binding
 *
 * Binds the transport layer to a UART, and the transport layer to the streams
 * of the channel it carries.
 *
 * In each Process() the link sends the next frame, unless one is in flight. It
 * picks:
 *    synchronisation phase   a SYN, at once on a peer's SYN, else every RTO
 *    discarded segment       a pure ACK, with G after a gap, one per segment
 *    otherwise               the transport layer's choice: retransmission, new
 *                            data, or a pure ACK once T_ack is about to run out
 *    nothing to send         a single 0x00 after T_keepalive
 *
 * Process() retransmits the oldest data segment RTO after the end of its
 * latest transmission, and reports the link down after N_retry retransmissions
 * without an ACK or T_dead without a byte. A link down changes nothing else:
 * the link goes on retransmitting, and is up again on a byte or an ACK.
 *
 * On invalid content, found here or by MSGC_Process(), the link enters the
 * error state and sends nothing more, not even a keepalive.
 */

#include <stddef.h>

#include "msgc/msgc_port.h"
#include "msgc/msgc_uartlink.h"
#include "msgc_arithmetic.h"
#include "msgc_messagelayer.h"
#include "msgc_streamlayer.h"
#include "msgc_transportlayer.h"
#include "msgc_uartframe.h"

/*******************************************************************************
** Constants
*******************************************************************************/
#define MSGC_UARTLINK_MS_PER_SECOND (1000u)
#define MSGC_UARTLINK_RTO_MARGIN_MS (1u)

/*******************************************************************************
** Private services
*******************************************************************************/
/** @brief Return the time from start to now, on a clock that may wrap. */
static uint32_t getElapsedTime(uint32_t start, uint32_t now)
{
   return now - start;
}

/** @brief Put the transport layer and the channel in the error state. */
static void enterError(MSGC_UARTLINK_State_t* link)
{
   (void)msgc_TransportEnterError(&link->transport);
   (void)msgc_MessageEnterError(link->channel);
}

/** @brief Retransmit; once N_retry retransmissions have had no ACK, note that the retry limit is reached. */
static void retransmit(MSGC_UARTLINK_State_t* link)
{
   if (link->tx.retries >= link->config.retryLimit) {
      link->tx.isRetryLimitReached = true;
   } else {
      link->tx.retries++;
   }

   (void)msgc_TransportPrepareRetransmit(&link->transport);
}

/** @brief Note how long the oldest unacknowledged data segment waited for its ACK. */
static void noteAckTime(MSGC_UARTLINK_State_t* link, uint32_t ackTimeMs)
{
   MSGC_PORT_DECLARE_CRITICAL();

   if (ackTimeMs > link->statistics.longestAckTimeMs) {
      MSGC_PORT_ENTER_CRITICAL();
      link->statistics.longestAckTimeMs = ackTimeMs;
      MSGC_PORT_EXIT_CRITICAL();
   }
}

/** @brief Return true when the transport layer reported event, one of MSGC_TRANSPORT_RX_. */
static bool hasEvent(const msgc_TransportRx_t* rx, uint16_t event)
{
   return (rx->events & event) != 0;
}

/** @brief Wake the task that calls MSGC_Process(), if a wake callback is given. */
static void wakeProcess(const MSGC_UARTLINK_State_t* link)
{
   if (link->callbacks.wakeProcess != NULL) {
      link->callbacks.wakeProcess(link->callbacks.context);
   }
}

/** @brief Pass received stream blocks to the stream layer and wake MSGC_Process(). Returns false when they break the
 *  protocol. */
static bool passBlocksToStreams(MSGC_UARTLINK_State_t* link, const msgc_TransportRx_t* rx)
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

/** @brief Handle an ACK of new data: the peer is alive, and its wait for the oldest segment is noted. */
static void handleAckAdvanced(MSGC_UARTLINK_State_t* link, bool isOldestSent, uint32_t oldestMark, uint32_t now)
{
   link->tx.retries = 0;
   link->tx.isRetryLimitReached = false;

   if (isOldestSent) {
      noteAckTime(link, getElapsedTime(oldestMark, now));
   }
}

/** @brief Handle a segment that passed the frame checks. */
static void receiveSegment(MSGC_UARTLINK_State_t* link, const uint8_t* segment, uint16_t length, uint32_t now)
{
   msgc_TransportRx_t rx;
   uint32_t oldestMark;
   /* Taken before receiving: an ACK frees the slot that holds it. */
   bool isOldestSent = msgc_TransportGetOldestMark(&link->transport, &oldestMark);

   if (msgc_TransportReceive(&link->transport, segment, length, &rx) != MSGC_STATUS_OK) {
      return;
   }

   if (hasEvent(&rx, MSGC_TRANSPORT_RX_PROTOCOL_ERROR)) {
      (void)msgc_MessageEnterError(link->channel);
      return;
   }

   if (hasEvent(&rx, MSGC_TRANSPORT_RX_SYN)) {
      link->tx.isSynPending = true;
   }

   if (!passBlocksToStreams(link, &rx)) {
      enterError(link);
      return;
   }

   if (hasEvent(&rx, MSGC_TRANSPORT_RX_DATA) && !link->rx.isAckPending) {
      link->rx.isAckPending = true;
      link->rx.ackPendingTime = now;
   }

   if (hasEvent(&rx, MSGC_TRANSPORT_RX_ACK_ADVANCED)) {
      handleAckAdvanced(link, isOldestSent, oldestMark, now);
   }

   if (hasEvent(&rx, MSGC_TRANSPORT_RX_FAST_RETRANSMIT)) {
      MSGC_PORT_COUNTER_ADD(link->statistics.fastRetransmissions, 1u);
      retransmit(link);
   }
}

/** @brief Decode bytes from the UART and handle each segment that passes the frame checks. */
static void decodeBytes(MSGC_UARTLINK_State_t* link, const uint8_t* bytes, uint16_t length, uint32_t now)
{
   uint16_t offset = 0;

   while (offset < length) {
      msgc_UartFrameDecoded_t result;
      uint16_t consumed;

      if (msgc_UartFrameDecode(&link->decoder, &bytes[offset], (uint16_t)(length - offset), &consumed, &result) !=
          MSGC_STATUS_OK) {
         return;
      }

      offset = (uint16_t)(offset + consumed);

      if (result.kind == MSGC_UARTFRAME_DECODED_SEGMENT) {
         MSGC_PORT_COUNTER_ADD(link->statistics.framesReceived, 1u);
         receiveSegment(link, result.segment, result.segmentLength, now);
      } else if (result.kind == MSGC_UARTFRAME_DECODED_DISCARDED) {
         MSGC_PORT_COUNTER_ADD(link->statistics.framesDiscarded, 1u);
      }
   }
}

/** @brief Read all received bytes and decode them. */
static void receiveBytes(MSGC_UARTLINK_State_t* link, uint32_t now)
{
   const uint8_t* bytes = NULL;
   uint16_t length = link->callbacks.readBytes(link->callbacks.context, &bytes);

   while (length > 0) {
      link->rx.lastByteTime = now;
      MSGC_PORT_COUNTER_ADD(link->statistics.bytesReceived, length);
      decodeBytes(link, bytes, length, now);
      length = link->callbacks.readBytes(link->callbacks.context, &bytes);
   }
}

/** @brief Return true when a SYN is to be sent now: one is pending, or RTO has passed since the last. */
static bool mustSendSyn(const MSGC_UARTLINK_State_t* link, uint32_t now)
{
   return link->tx.isSynPending || (getElapsedTime(link->tx.lastSynTime, now) >= link->retransmissionTimeoutMs);
}

/** @brief Return true when an ACK is owed and T_ack runs out before the next tick. */
static bool mustSendAck(const MSGC_UARTLINK_State_t* link, uint32_t now)
{
   return link->rx.isAckPending && (getElapsedTime(link->rx.ackPendingTime, now) + 1u >= link->config.ackTimeMs);
}

/** @brief Compose a pure ACK owed for a discarded data segment. */
static void composeDiscardAck(MSGC_UARTLINK_State_t* link, msgc_TransportTx_t* tx)
{
   (void)msgc_TransportComposeDiscardAck(&link->transport, link->tx.segment);
   tx->kind = MSGC_TRANSPORT_SEGMENT_PURE_ACK;
   tx->length = MSGC_TRANSPORT_HEADER_SIZE;
}

/** @brief Compose the next segment, if one is to be sent now. */
static void composeSegment(MSGC_UARTLINK_State_t* link, uint32_t now, msgc_TransportTx_t* tx)
{
   tx->kind = MSGC_TRANSPORT_SEGMENT_NONE;
   tx->length = 0;

   if (msgc_TransportIsSynchronising(&link->transport)) {
      if (mustSendSyn(link, now)) {
         (void)msgc_TransportCompose(&link->transport, link->tx.segment, link->config.maxSegmentLength, false, tx);
         link->tx.isSynPending = false;
      }

      return;
   }

   if (msgc_TransportIsDiscardAckOwed(&link->transport)) {
      composeDiscardAck(link, tx);
   } else {
      (void)msgc_TransportCompose(
         &link->transport, link->tx.segment, link->config.maxSegmentLength, mustSendAck(link, now), tx);
   }

   if (tx->kind != MSGC_TRANSPORT_SEGMENT_NONE) {
      link->rx.isAckPending = false;
   }
}

/** @brief Compose the next frame into the frame buffer: a segment, a keepalive, or nothing. */
static void composeFrame(MSGC_UARTLINK_State_t* link, uint32_t now)
{
   msgc_TransportTx_t tx;

   composeSegment(link, now, &tx);
   link->tx.lastSegment = tx;

   if (tx.kind != MSGC_TRANSPORT_SEGMENT_NONE) {
      (void)msgc_UartFrameEncode(MSGC_UARTFRAME_TYPE_SEGMENT,
                                 link->tx.segment,
                                 tx.length,
                                 link->tx.frame,
                                 link->tx.frameSize,
                                 &link->tx.frameLength);
   } else if (getElapsedTime(link->tx.lastFrameTime, now) >= link->config.keepaliveTimeMs) {
      link->tx.frame[0] = MSGC_UARTFRAME_DELIMITER;
      link->tx.frameLength = 1;
   }
}

/** @brief Send the next frame, unless one is in flight. */
static void sendNextFrame(MSGC_UARTLINK_State_t* link, uint32_t now)
{
   if (link->tx.isFrameInFlight) {
      return;
   }

   if (link->tx.frameLength == 0) {
      composeFrame(link, now);
   }

   if ((link->tx.frameLength > 0) &&
       link->callbacks.sendFrame(link->callbacks.context, link->tx.frame, link->tx.frameLength)) {
      MSGC_PORT_COUNTER_ADD(link->statistics.bytesSent, link->tx.frameLength);

      if (link->tx.lastSegment.kind != MSGC_TRANSPORT_SEGMENT_NONE) {
         MSGC_PORT_COUNTER_ADD(link->statistics.framesSent, 1u);
      }

      link->tx.isFrameInFlight = true;
      link->tx.frameLength = 0;
   }
}

/** @brief Report the link up once synchronised, and down while no byte has been received for T_dead or the retry
 *  limit is reached; count each fall by its cause. */
static void superviseLink(MSGC_UARTLINK_State_t* link, uint32_t now)
{
   bool isPeerSilent = getElapsedTime(link->rx.lastByteTime, now) >= link->config.deadTimeMs;

   if (link->isLinkUp && isPeerSilent) {
      MSGC_PORT_COUNTER_ADD(link->statistics.deadTimeouts, 1u);
   } else if (link->isLinkUp && link->tx.isRetryLimitReached) {
      MSGC_PORT_COUNTER_ADD(link->statistics.retryLimitsReached, 1u);
   }

   link->isLinkUp = !msgc_TransportIsSynchronising(&link->transport) && !isPeerSilent && !link->tx.isRetryLimitReached;
}

/** @brief Return true when the oldest unacknowledged data segment has waited RTO since it was last sent. */
static bool isRetransmissionTimeoutReached(const MSGC_UARTLINK_State_t* link, uint32_t now)
{
   uint32_t mark;

   return !msgc_TransportIsSynchronising(&link->transport) && !msgc_TransportIsRetransmitPending(&link->transport) &&
          msgc_TransportGetOldestMark(&link->transport, &mark) &&
          (getElapsedTime(mark, now) >= link->retransmissionTimeoutMs);
}

/** @brief Note when the segment just sent left, which RTO counts from. */
static void noteSegmentSent(MSGC_UARTLINK_State_t* link, uint32_t now)
{
   switch (link->tx.lastSegment.kind) {
      case MSGC_TRANSPORT_SEGMENT_SYN:
         link->tx.lastSynTime = now;
         break;
      case MSGC_TRANSPORT_SEGMENT_NEW_DATA:
      case MSGC_TRANSPORT_SEGMENT_RETRANSMIT:
         (void)msgc_TransportMarkSent(&link->transport, link->tx.lastSegment.seq, now);
         break;
      default:
         break;
   }

   link->tx.lastSegment.kind = MSGC_TRANSPORT_SEGMENT_NONE;
}

/** @brief Ask the driver whether the frame in flight has been sent, and note its end if so. */
static void checkFrameSent(MSGC_UARTLINK_State_t* link, uint32_t now)
{
   if (!link->tx.isFrameInFlight || !link->callbacks.isFrameSent(link->callbacks.context)) {
      return;
   }

   link->tx.isFrameInFlight = false;
   link->tx.lastFrameTime = now;
   noteSegmentSent(link, now);
}

/** @brief Return true for a valid bit rate, bits per character and segment length. */
static bool isLineValid(const MSGC_UARTLINK_Config_t* config)
{
   return (config->bitRate != 0) &&
          ((config->bitsPerCharacter == MSGC_UARTLINK_BITS_PER_CHARACTER_N1) ||
           (config->bitsPerCharacter == MSGC_UARTLINK_BITS_PER_CHARACTER_OTHER)) &&
          (config->maxSegmentLength >= MSGC_UARTLINK_SEGMENT_LENGTH_MIN) &&
          (config->maxSegmentLength <= MSGC_UARTLINK_SEGMENT_LENGTH_MAX);
}

/** @brief Return true for a valid T_ack, T_keepalive, T_dead and N_retry. */
static bool isTimingValid(const MSGC_UARTLINK_Config_t* config)
{
   return (config->ackTimeMs != 0) && (config->keepaliveTimeMs != 0) && (config->deadTimeMs != 0) &&
          (config->retryLimit != 0);
}

/** @brief Return true when the retransmit and frame buffers are large enough for the segment length. */
static bool isBufferValid(const MSGC_UARTLINK_Config_t* config, const MSGC_UARTLINK_Buffers_t* buffers)
{
   return ((uint32_t)buffers->retransmitBufferSize >=
           ((uint32_t)buffers->windowSegments * (config->maxSegmentLength - MSGC_UARTLINK_SEGMENT_HEADER_SIZE))) &&
          (buffers->frameBuffer != NULL) &&
          (buffers->frameBufferSize >= MSGC_UARTLINK_GetMaxFrameLength(config->maxSegmentLength));
}

/** @brief Return true for a configuration and buffers that MSGC_UARTLINK_Init() accepts. */
static bool isConfigValid(const MSGC_UARTLINK_Config_t* config, const MSGC_UARTLINK_Buffers_t* buffers)
{
   return isLineValid(config) && isTimingValid(config) && isBufferValid(config, buffers);
}

/*******************************************************************************
** Public services
*******************************************************************************/
MSGC_Status_t MSGC_UARTLINK_Init(MSGC_UARTLINK_State_t* link,
                                 const MSGC_UARTLINK_Config_t* config,
                                 MSGC_State_t* channel,
                                 const MSGC_UARTLINK_Buffers_t* buffers,
                                 const MSGC_UARTLINK_Callbacks_t* callbacks,
                                 uint32_t now)
{
   msgc_TransportFillCallbacks_t fillCallbacks;

   if ((link == NULL) || (config == NULL) || (channel == NULL) || (buffers == NULL) || (callbacks == NULL) ||
       (callbacks->readBytes == NULL) || (callbacks->sendFrame == NULL) || (callbacks->isFrameSent == NULL) ||
       !isConfigValid(config, buffers)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   MSGC_PORT_SET_MEMORY(link, 0, sizeof(*link));

   fillCallbacks.fillSyn = msgc_StreamFillSyn;
   fillCallbacks.fillData = msgc_StreamFillData;
   fillCallbacks.context = &channel->critical.streams;

   if ((msgc_TransportInit(&link->transport,
                           buffers->retransmitBuffer,
                           (uint16_t)(config->maxSegmentLength - MSGC_UARTLINK_SEGMENT_HEADER_SIZE),
                           buffers->windowSegments,
                           &fillCallbacks) != MSGC_STATUS_OK) ||
       (msgc_UartFrameInit(
           &link->decoder, buffers->decoderBuffer, buffers->decoderBufferSize, config->maxSegmentLength) !=
        MSGC_STATUS_OK)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   link->config = *config;
   link->retransmissionTimeoutMs = MSGC_UARTLINK_CalculateRetransmissionTimeout(config);
   link->channel = channel;
   link->callbacks = *callbacks;
   link->rx.lastByteTime = now;
   link->tx.frame = buffers->frameBuffer;
   link->tx.frameSize = buffers->frameBufferSize;
   link->tx.lastFrameTime = now;
   link->tx.lastSynTime = now;
   link->tx.isSynPending = true;

   return MSGC_STATUS_OK;
}

MSGC_Status_t MSGC_UARTLINK_Process(MSGC_UARTLINK_State_t* link, uint32_t now)
{
   if (link == NULL) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   checkFrameSent(link, now);

   if (msgc_MessageIsInError(link->channel)) {
      (void)msgc_TransportEnterError(&link->transport);
   }

   receiveBytes(link, now);

   if (msgc_TransportIsInError(&link->transport)) {
      link->isLinkUp = false;
      return MSGC_STATUS_OK;
   }

   if (isRetransmissionTimeoutReached(link, now)) {
      MSGC_PORT_COUNTER_ADD(link->statistics.retransmissionTimeouts, 1u);
      retransmit(link);
   }

   superviseLink(link, now);
   sendNextFrame(link, now);

   return MSGC_STATUS_OK;
}

bool MSGC_UARTLINK_IsLinkUp(const MSGC_UARTLINK_State_t* link)
{
   MSGC_PORT_DECLARE_CRITICAL();
   bool isLinkUp;

   if (link == NULL) {
      return false;
   }

   MSGC_PORT_ENTER_CRITICAL();
   isLinkUp = link->isLinkUp;
   MSGC_PORT_EXIT_CRITICAL();

   return isLinkUp;
}

MSGC_Status_t MSGC_UARTLINK_GetStatistics(const MSGC_UARTLINK_State_t* link, MSGC_UARTLINK_Statistics_t* statistics)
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

uint16_t MSGC_UARTLINK_GetMaxFrameLength(uint16_t maxSegmentLength)
{
   return msgc_UartFrameGetMaxFrameLength(maxSegmentLength);
}

uint32_t MSGC_UARTLINK_CalculateRetransmissionTimeout(const MSGC_UARTLINK_Config_t* config)
{
   uint32_t twoFramesBits;
   uint32_t twoFramesMs;

   if ((config == NULL) || (config->bitRate == 0)) {
      return 0;
   }

   twoFramesBits = 2u * msgc_UartFrameGetMaxFrameLength(config->maxSegmentLength) * config->bitsPerCharacter;
   twoFramesMs = msgc_DivCeil(twoFramesBits * MSGC_UARTLINK_MS_PER_SECOND, config->bitRate);

   return config->ackTimeMs + twoFramesMs + MSGC_UARTLINK_RTO_MARGIN_MS;
}
