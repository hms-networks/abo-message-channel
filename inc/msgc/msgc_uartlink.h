/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_uartlink.h
 * Description: Carries a channel (msgc.h) over a UART: frames segments, sends
 *              ACKs, retransmits and supervises the link
 *
 * The link reads received bytes, sends frames and wakes MSGC_Process() through
 * the callbacks in MSGC_UARTLINK_Callbacks_t, and only from within
 * MSGC_UARTLINK_Process(). Call it every ms from one task or the main loop. An
 * interrupt leaves its bytes for readBytes and the end of a frame for
 * isFrameSent.
 */

#ifndef MSGC_UARTLINK_H
#define MSGC_UARTLINK_H

#include <stdbool.h>
#include <stdint.h>

#include "msgc/msgc.h"
#include "msgc/msgc_internaltypes.h"
#include "msgc/msgc_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/*******************************************************************************
** Constants
*******************************************************************************/
/** @brief Range of the maximum segment length. */
#define MSGC_UARTLINK_SEGMENT_LENGTH_MIN (64u)
#define MSGC_UARTLINK_SEGMENT_LENGTH_MAX (256u)

/** @brief Bits per character: 8 data bits, a start bit and either one stop bit (N1) or two bits (N2, O1, E1). */
#define MSGC_UARTLINK_BITS_PER_CHARACTER_N1    (10u)
#define MSGC_UARTLINK_BITS_PER_CHARACTER_OTHER (11u)

/** @brief Bytes of segment header in each segment, not available for stream blocks. */
#define MSGC_UARTLINK_SEGMENT_HEADER_SIZE (MSGC_TRANSPORT_HEADER_SIZE)

/*******************************************************************************
** Public types
*******************************************************************************/
/** @brief Returns the next run of received bytes without blocking, and counts them as read.
 *
 *  @param[in] context Context in ::MSGC_UARTLINK_Callbacks_t.
 *  @param[out] bytes The bytes. Unchanged until the next call.
 *
 *  @return Number of bytes; 0 when all received bytes are read.
 */
typedef uint16_t (*MSGC_UARTLINK_ReadCallback_t)(void* context, const uint8_t** bytes);

/** @brief Starts sending a frame without blocking.
 *
 *  @param[in] context Context in ::MSGC_UARTLINK_Callbacks_t.
 *  @param[in] frame The frame. Unchanged until isFrameSent has returned true.
 *  @param[in] length Frame length.
 *
 *  @return true when sending started, false to be asked again later.
 */
typedef bool (*MSGC_UARTLINK_SendCallback_t)(void* context, const uint8_t* frame, uint16_t length);

/** @brief Returns true, once, when the last byte of the frame being sent has left.
 *
 *  @param[in] context Context in ::MSGC_UARTLINK_Callbacks_t.
 *
 *  @return true when the frame has been sent since the previous call.
 */
typedef bool (*MSGC_UARTLINK_FrameSentCallback_t)(void* context);

/** @brief Wakes the task that calls MSGC_Process(): stream data or credit has arrived.
 *
 *  @param[in] context Context in ::MSGC_UARTLINK_Callbacks_t.
 */
typedef void (*MSGC_UARTLINK_WakeCallback_t)(void* context);

/** @brief Callbacks of a link: the UART driver and the task that calls MSGC_Process(). */
typedef struct MSGC_UARTLINK_Callbacks
{
   MSGC_UARTLINK_ReadCallback_t readBytes;
   MSGC_UARTLINK_SendCallback_t sendFrame;
   MSGC_UARTLINK_FrameSentCallback_t isFrameSent;
   MSGC_UARTLINK_WakeCallback_t wakeProcess; /**< May be NULL when MSGC_Process() runs every ms. */
   void* context;                            /**< Passed to each callback. */
} MSGC_UARTLINK_Callbacks_t;

/** @brief Settings of the UART link. */
typedef struct MSGC_UARTLINK_Config
{
   uint32_t bitRate;
   uint8_t bitsPerCharacter; /**< ::MSGC_UARTLINK_BITS_PER_CHARACTER_N1 or _OTHER. */
   uint16_t maxSegmentLength;
   uint8_t ackTimeMs;        /**< T_ack: longest time from receiving a data segment to sending its ACK. */
   uint16_t keepaliveTimeMs; /**< T_keepalive: idle time after which a keepalive (a single 0x00) is sent. */
   uint16_t deadTimeMs;      /**< T_dead: time without a received byte after which the link is down. */
   uint8_t retryLimit;       /**< N_retry: retransmissions without an ACK after which the link is down. */
} MSGC_UARTLINK_Config_t;

/** @brief Memory of a link. */
typedef struct MSGC_UARTLINK_Buffers
{
   /** Copies of unacknowledged segments: windowSegments * (maxSegmentLength - MSGC_UARTLINK_SEGMENT_HEADER_SIZE). */
   uint8_t* retransmitBuffer;
   uint16_t retransmitBufferSize;
   /** Number of data segments that may be unacknowledged at a time (the window), 1 to MSGC_PORT_WINDOW_SEGMENTS_MAX. */
   uint8_t windowSegments;
   /** At least MSGC_UARTLINK_GetMaxFrameLength(maxSegmentLength) - 1 bytes; the delimiter is not stored. */
   uint8_t* decoderBuffer;
   uint16_t decoderBufferSize;
   uint8_t* frameBuffer; /**< At least MSGC_UARTLINK_GetMaxFrameLength(maxSegmentLength) bytes. */
   uint16_t frameBufferSize;
} MSGC_UARTLINK_Buffers_t;

/** @brief Counters of a UART link. Each counts from MSGC_UARTLINK_Init() and wraps, except longestAckTimeMs. */
typedef struct MSGC_UARTLINK_Statistics
{
   MSGC_TransportStatistics_t transport;
   uint32_t bytesSent; /**< Keepalives included. */
   uint32_t bytesReceived;
   uint32_t framesSent;      /**< Frames with a segment. */
   uint32_t framesReceived;  /**< Frames that passed the checks. */
   uint32_t framesDiscarded; /**< Frames whose CRC, type or length is wrong. */
   uint32_t retransmissionTimeouts;
   uint32_t fastRetransmissions;
   uint32_t deadTimeouts;       /**< Link down: no byte received for T_dead. */
   uint32_t retryLimitsReached; /**< Link down: N_retry retransmissions without an ACK. */
   uint32_t longestAckTimeMs;   /**< Longest time from the end of a data segment's transmission to its ACK. */
} MSGC_UARTLINK_Statistics_t;

/** @brief State of one UART link. The fields are internal. Times are in ms on a clock that may wrap. */
typedef struct MSGC_UARTLINK_State
{
   MSGC_UARTLINK_Config_t config;
   uint32_t retransmissionTimeoutMs; /**< RTO, from MSGC_UARTLINK_CalculateRetransmissionTimeout(). */
   MSGC_State_t* channel;
   MSGC_UARTLINK_Callbacks_t callbacks;
   msgc_TransportState_t transport;
   msgc_UartFrameDecoder_t decoder;
   bool isLinkUp;

   /** Receiving. */
   struct
   {
      uint32_t lastByteTime; /**< For T_dead. */
      bool isAckPending;     /**< An accepted data segment awaits an ACK. */
      uint32_t ackPendingTime;
   } rx;

   /** Transmitting. */
   struct
   {
      uint8_t* frame;
      uint16_t frameSize;
      uint16_t frameLength;           /**< A composed frame the send callback has not taken yet. */
      bool isFrameInFlight;           /**< Sending; isFrameSent has not returned true yet. */
      uint32_t lastFrameTime;         /**< End of the latest frame, for T_keepalive. */
      uint32_t lastSynTime;           /**< End of the latest SYN, for SYN repetition. */
      bool isSynPending;              /**< A SYN is to be sent without waiting for RTO. */
      uint8_t retries;                /**< Retransmissions since the ACK last advanced, at most N_retry. */
      bool isRetryLimitReached;       /**< RTO ran out after N_retry retransmissions; cleared by an ACK. */
      msgc_TransportTx_t lastSegment; /**< The segment in the frame being sent. */
      uint8_t segment[MSGC_UARTLINK_SEGMENT_LENGTH_MAX];
   } tx;

   MSGC_UARTLINK_Statistics_t statistics; /**< transport is taken from the transport layer when read. */
} MSGC_UARTLINK_State_t;

/*******************************************************************************
** Public services
*******************************************************************************/
/** @brief Initialise a link and attach it to an initialised channel.
 *
 *  @param[out] link Link state.
 *  @param[in] config Settings of the link.
 *  @param[in,out] channel The channel the link carries.
 *  @param[in] buffers Memory of the link.
 *  @param[in] callbacks Callbacks of the link.
 *  @param[in] now Current time in ms.
 *
 *  @return ::MSGC_Status_t indicating success or failure.
 */
MSGC_Status_t MSGC_UARTLINK_Init(MSGC_UARTLINK_State_t* link,
                                 const MSGC_UARTLINK_Config_t* config,
                                 MSGC_State_t* channel,
                                 const MSGC_UARTLINK_Buffers_t* buffers,
                                 const MSGC_UARTLINK_Callbacks_t* callbacks,
                                 uint32_t now);

/** @brief Handle the end of the frame being sent and the received bytes, and run the timers. May send a SYN, a
 *  retransmission, new data, an ACK or a keepalive. Call every ms.
 *
 *  @param[in,out] link Link state.
 *  @param[in] now Current time in ms.
 *
 *  @return ::MSGC_Status_t indicating success or failure.
 */
MSGC_Status_t MSGC_UARTLINK_Process(MSGC_UARTLINK_State_t* link, uint32_t now);

/** @brief Check whether the link is up: a byte has arrived within T_dead and N_retry has not run out since the last
 *  ACK. Down in the error state.
 *
 *  @param[in] link Link state.
 *
 *  @return true when the link is up.
 */
bool MSGC_UARTLINK_IsLinkUp(const MSGC_UARTLINK_State_t* link);

/** @brief Copy the link and transport counters as a consistent snapshot.
 *
 *  @param[in] link Link state.
 *  @param[out] statistics The counters.
 *
 *  @return ::MSGC_Status_t indicating success or failure.
 */
MSGC_Status_t MSGC_UARTLINK_GetStatistics(const MSGC_UARTLINK_State_t* link, MSGC_UARTLINK_Statistics_t* statistics);

/** @brief Get the length of a frame holding a segment of maximum length, delimiter included.
 *
 *  @param[in] maxSegmentLength Maximum segment length.
 *
 *  @return Length in bytes.
 */
uint16_t MSGC_UARTLINK_GetMaxFrameLength(uint16_t maxSegmentLength);

/** @brief Calculate RTO: T_ack + 2 * t_frame + 1 ms, rounded up to whole ms.
 *
 *  @param[in] config Settings of the link.
 *
 *  @return RTO in ms.
 */
uint32_t MSGC_UARTLINK_CalculateRetransmissionTimeout(const MSGC_UARTLINK_Config_t* config);

#ifdef __cplusplus
}
#endif

#endif
