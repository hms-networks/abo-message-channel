/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_internaltypes.h
 * Description: State of the layers inside the library
 *
 * Defined here only so that the public state types can be declared
 * statically. Only the library reads or writes these fields.
 */

#ifndef MSGC_INTERNALTYPES_H
#define MSGC_INTERNALTYPES_H

#include <stdbool.h>
#include <stdint.h>

#include "msgc/msgc_port.h"
#include "msgc/msgc_statistics.h"

#ifdef __cplusplus
extern "C"
{
#endif

/*******************************************************************************
** Constants
*******************************************************************************/
/** @brief Maximum number of unacknowledged data segments the protocol allows,
 *         regardless of what the local window is.
 */
#define MSGC_TRANSPORT_WINDOW_MAX (63u)

/** @brief Size of the segment header. */
#define MSGC_TRANSPORT_HEADER_SIZE (2u)

/** @brief Number of streams a link holds: the control stream 0 and streams 1 to MSGC_PORT_STREAM_NUMBER_MAX. */
#define MSGC_STREAM_COUNT (MSGC_PORT_STREAM_NUMBER_MAX + 1u)

/*******************************************************************************
** Transport layer
*******************************************************************************/
/** @brief Writes stream blocks for a segment. Returns the bytes written, 0 when there is nothing to send. */
typedef uint16_t (*msgc_TransportFillCallback_t)(void* context, uint8_t* blocks, uint16_t bufferSize);

/** @brief Callbacks that write the stream blocks of a segment. */
typedef struct msgc_TransportFillCallbacks
{
   msgc_TransportFillCallback_t fillSyn;  /**< Control block with the initial credit. */
   msgc_TransportFillCallback_t fillData; /**< Stream blocks of new data. */
   void* context;                         /**< Passed to both callbacks. */
} msgc_TransportFillCallbacks_t;

/** @brief Kind of segment built by msgc_TransportCompose(). */
typedef enum msgc_TransportSegmentKind
{
   MSGC_TRANSPORT_SEGMENT_NONE = 0, /**< Nothing was built. */
   MSGC_TRANSPORT_SEGMENT_SYN,
   MSGC_TRANSPORT_SEGMENT_PURE_ACK,
   MSGC_TRANSPORT_SEGMENT_NEW_DATA,   /**< A data segment sent for the first time. */
   MSGC_TRANSPORT_SEGMENT_RETRANSMIT, /**< A data segment sent again. */
} msgc_TransportSegmentKind_t;

/** @brief Segment built by msgc_TransportCompose(). */
typedef struct msgc_TransportTx
{
   msgc_TransportSegmentKind_t kind; /**< What was built. */
   uint8_t seq;                      /**< SEQ, for data segments. */
   uint16_t length;                  /**< Segment length, 0 when nothing was built. */
} msgc_TransportTx_t;

/** @brief Synchronisation state of a link. */
typedef enum msgc_TransportLinkState
{
   MSGC_TRANSPORT_LINK_SYN_SENT = 0,    /**< Sends SYN with ACK 0 until the peer's SYN is received. */
   MSGC_TRANSPORT_LINK_SYN_RECEIVED,    /**< Sends SYN with ACK 1 until a segment without SYN is received. */
   MSGC_TRANSPORT_LINK_OPEN_ANSWER_SYN, /**< A SYN with ACK 1 was received; the next segment sent has no SYN. */
   MSGC_TRANSPORT_LINK_OPEN,            /**< Data flows. */
   MSGC_TRANSPORT_LINK_ERROR,           /**< Invalid content was found; only a reset leaves it. */
} msgc_TransportLinkState_t;

/** @brief Retransmission state of a link. */
typedef enum msgc_TransportRetransmitState
{
   MSGC_TRANSPORT_RETRANSMIT_NONE = 0,  /**< New data is sent. */
   MSGC_TRANSPORT_RETRANSMIT_GO_BACK_N, /**< The unacknowledged data segments are sent again, oldest first. */
   MSGC_TRANSPORT_RETRANSMIT_RECOVERY,  /**< All sent again; no fast retransmit until recoverSeq is acknowledged. */
} msgc_TransportRetransmitState_t;

/** @brief State of the transport layer of one link. Used by the link side only, without critical sections. */
typedef struct msgc_TransportState
{
   /** Copies of the unacknowledged data segments, for retransmission: windowSegments * maxSegmentDataSize bytes. */
   uint8_t* retransmitBuffer;
   uint16_t maxSegmentDataSize; /**< Maximum number of stream block bytes in one data segment. */
   uint8_t windowSegments;      /**< Maximum number of unacknowledged data segments. */
   msgc_TransportFillCallbacks_t fillCallbacks;

   msgc_TransportLinkState_t linkState;

   /** Data segments sent. */
   struct
   {
      msgc_TransportRetransmitState_t retransmitState;
      uint8_t nextSeq;
      uint8_t highestAck;
      uint8_t recoverSeq; /**< Last SEQ sent when the retransmission started. */
      uint8_t headSlot;   /**< Slot of the oldest unacknowledged data segment. */
      uint8_t unackedSegments;
      uint8_t retransmitNext; /**< Next segment to send again in go-back-N; 0 is the oldest unacknowledged. */

      /** One per slot of retransmitBuffer. */
      struct
      {
         uint32_t sentMark; /**< Mark from the latest msgc_TransportMarkSent() call. */
         uint16_t length;
         bool isSent; /**< msgc_TransportMarkSent() was called since it was composed; sentMark is valid. */
      } slots[MSGC_PORT_WINDOW_SEGMENTS_MAX];
   } tx;

   /** Data segments received. */
   struct
   {
      uint8_t expectedSeq;
      uint8_t lastAccepted;  /**< SEQ of the last accepted data segment; sent as ACK. */
      uint8_t gapAcksOwed;   /**< Data segments discarded after a gap, owed a pure ACK with G. */
      uint8_t plainAcksOwed; /**< Other discarded data segments, owed a pure ACK without G. */
   } rx;

   MSGC_TransportStatistics_t statistics;
} msgc_TransportState_t;

/*******************************************************************************
** Stream layer
*******************************************************************************/
/** @brief Ring of bytes in a caller's buffer. */
typedef struct msgc_StreamRing
{
   uint8_t* buffer;
   uint16_t size;
   uint16_t head; /**< Index of the oldest byte. */
   uint16_t length;
} msgc_StreamRing_t;

/** @brief State of one stream. */
typedef struct msgc_Stream
{
   /** Bytes sent. */
   struct
   {
      msgc_StreamRing_t queue;
      bool hasInitialCredit; /**< The peer has given an INITIAL CREDIT. */
      uint16_t initialCredit;
      uint16_t availableCredit; /**< Data bytes that may still be sent. */
      bool isWaitingForCredit;  /**< Data is queued and no credit is left. */
   } tx;

   /** Bytes received. */
   struct
   {
      msgc_StreamRing_t queue;
      bool isInitialCreditPending; /**< The INITIAL CREDIT has not gone into a segment yet. */
      uint16_t advertisedCredit;   /**< Data bytes the peer may still send. */
      uint16_t creditToReturn;     /**< Consumed bytes not yet returned in a CREDIT record. */
   } rx;
} msgc_Stream_t;

/** @brief State of the streams of one link, shared by the link side and the service side: read and write it only
 *         in a critical section. Entry 0, the control stream, holds no data.
 */
typedef struct msgc_StreamState
{
   msgc_Stream_t streams[MSGC_STREAM_COUNT];
   MSGC_StreamStatistics_t statistics;
} msgc_StreamState_t;

/*******************************************************************************
** UART frame
*******************************************************************************/
/** @brief Collects the bytes of one frame until its delimiter. */
typedef struct msgc_UartFrameDecoder
{
   uint8_t* buffer;           /**< The encoded bytes of the frame being received, before the delimiter. */
   /** At least msgc_UartFrameGetMaxFrameLength(maxSegmentLength) - 1; the delimiter is not stored. */
   uint16_t bufferSize;
   uint16_t length;           /**< Bytes of buffer in use. */
   bool isOverflow;           /**< The frame did not fit; skip to the next delimiter. */
   uint16_t maxSegmentLength; /**< From the configuration; a longer segment is discarded. */
} msgc_UartFrameDecoder_t;

#ifdef __cplusplus
}
#endif

#endif
