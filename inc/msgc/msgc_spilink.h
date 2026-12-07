/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_spilink.h
 * Description: Carries a channel (msgc.h) in the message channel area of a
 *              cyclic SPI frame: one segment per frame, an ACK in every
 *              segment, retransmission counted in frames
 *
 * The SPI driver builds and checks the frame. Per cycle it passes the received
 * area with MSGC_SPILINK_ReceiveFrame(), or reports a discarded frame with
 * MSGC_SPILINK_DiscardFrame(), then writes the area of the next frame with
 * MSGC_SPILINK_ComposeFrame(). It calls MSGC_SPILINK_ComposeFrame() once per
 * transfer, also after a frame it does not report. Call all three from one
 * task.
 */

#ifndef MSGC_SPILINK_H
#define MSGC_SPILINK_H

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
/** @brief Smallest message channel area: a SYN with an initial credit for three streams. */
#define MSGC_SPILINK_AREA_SIZE_MIN (16u)

/** @brief Range of MSGC_SPILINK_Config_t::transmitLag. */
#define MSGC_SPILINK_TRANSMIT_LAG_MIN (1u)
#define MSGC_SPILINK_TRANSMIT_LAG_MAX (4u)

/** @brief Frames received after a data segment is sent, within which its ACK must arrive. */
#define MSGC_SPILINK_RETRANSMIT_FRAMES (3u)

/*******************************************************************************
** Public types
*******************************************************************************/
/** @brief Wakes the task that calls MSGC_Process(): stream data or credit has arrived.
 *
 *  @param[in] context Context in ::MSGC_SPILINK_Callbacks_t.
 */
typedef void (*MSGC_SPILINK_WakeCallback_t)(void* context);

/** @brief Callbacks of a link. */
typedef struct MSGC_SPILINK_Callbacks
{
   MSGC_SPILINK_WakeCallback_t wakeProcess; /**< May be NULL when MSGC_Process() runs every cycle. */
   void* context;                           /**< Passed to each callback. */
} MSGC_SPILINK_Callbacks_t;

/** @brief Settings of the SPI link. */
typedef struct MSGC_SPILINK_Config
{
   uint16_t areaSize; /**< Size of the message channel area, the same in both directions. */

   /** Calls of MSGC_SPILINK_ComposeFrame() from the composition of a frame until its transfer has taken place, where
    *  the wait for its ACK starts: 1 for a master that composes right before each transfer, 2 for a slave that
    *  composes while the next transfer is armed. */
   uint8_t transmitLag;
} MSGC_SPILINK_Config_t;

/** @brief Memory of a link. */
typedef struct MSGC_SPILINK_Buffers
{
   /** Copies of unacknowledged segments: windowSegments * (areaSize - MSGC_TRANSPORT_HEADER_SIZE). */
   uint8_t* retransmitBuffer;
   uint32_t retransmitBufferSize;

   /** Number of data segments that may be unacknowledged at a time (the window), 1 to MSGC_PORT_WINDOW_SEGMENTS_MAX. */
   uint8_t windowSegments;
} MSGC_SPILINK_Buffers_t;

/** @brief Counters of an SPI link. Each counts from MSGC_SPILINK_Init() and wraps. */
typedef struct MSGC_SPILINK_Statistics
{
   MSGC_TransportStatistics_t transport;
   uint32_t framesComposed;  /**< Frames composed with MSGC_SPILINK_ComposeFrame(), one per transfer. */
   uint32_t framesReceived;  /**< Frames received with MSGC_SPILINK_ReceiveFrame(). */
   uint32_t framesDiscarded; /**< Frames discarded with MSGC_SPILINK_DiscardFrame(). */
   uint32_t retransmissions; /**< Retransmissions started because no ACK came within the frames allowed. */
} MSGC_SPILINK_Statistics_t;

/** @brief State of one SPI link. The fields are internal. */
typedef struct MSGC_SPILINK_State
{
   MSGC_SPILINK_Config_t config;
   MSGC_State_t* channel;
   MSGC_SPILINK_Callbacks_t callbacks;
   msgc_TransportState_t transport;
   bool isPeerLost;

   /** Frames received or discarded, which the retransmission rule counts. */
   uint32_t countedFrames;

   /** Data segments composed and not yet carried by a transfer, in a ring of MSGC_SPILINK_TRANSMIT_LAG_MAX slots. */
   struct
   {
      uint8_t nextSlot; /**< Slot of the next composed segment. */
      bool isData[MSGC_SPILINK_TRANSMIT_LAG_MAX];
      uint8_t seq[MSGC_SPILINK_TRANSMIT_LAG_MAX];
   } pending;

   MSGC_SPILINK_Statistics_t statistics; /**< transport is taken from the transport layer when read. */
} MSGC_SPILINK_State_t;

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
 *
 *  @return ::MSGC_STATUS_ERR_INVALID_PARAM for a NULL pointer or an invalid configuration or buffers, else
 *          ::MSGC_STATUS_OK.
 */
MSGC_Status_t MSGC_SPILINK_Init(MSGC_SPILINK_State_t* link,
                                const MSGC_SPILINK_Config_t* config,
                                MSGC_State_t* channel,
                                const MSGC_SPILINK_Buffers_t* buffers,
                                const MSGC_SPILINK_Callbacks_t* callbacks);

/** @brief Handle the message channel area of a frame that passed the driver's checks and whose sequence counter has
 *  advanced.
 *
 *  @param[in,out] link Link state.
 *  @param[in] area The area, MSGC_SPILINK_Config_t::areaSize bytes.
 *
 *  @return ::MSGC_STATUS_ERR_INVALID_PARAM for a NULL pointer, else ::MSGC_STATUS_OK.
 */
MSGC_Status_t MSGC_SPILINK_ReceiveFrame(MSGC_SPILINK_State_t* link, const uint8_t* area);

/** @brief Count a frame the driver discarded for its CRC, its layout ID or its length. A frame whose sequence counter
 *  has not advanced is not reported.
 *
 *  @param[in,out] link Link state.
 *
 *  @return ::MSGC_STATUS_ERR_INVALID_PARAM for a NULL pointer, else ::MSGC_STATUS_OK.
 */
MSGC_Status_t MSGC_SPILINK_DiscardFrame(MSGC_SPILINK_State_t* link);

/** @brief Write the message channel area of a newly composed frame: a SYN in the synchronisation phase, a pure ACK in
 *  the error state, else a retransmission, new data or a pure ACK. The bytes after the segment are zero.
 *
 *  @param[in,out] link Link state.
 *  @param[out] area The area, MSGC_SPILINK_Config_t::areaSize bytes.
 *
 *  @return ::MSGC_STATUS_ERR_INVALID_PARAM for a NULL pointer, else ::MSGC_STATUS_OK.
 */
MSGC_Status_t MSGC_SPILINK_ComposeFrame(MSGC_SPILINK_State_t* link, uint8_t* area);

/** @brief Report whether the driver has lost the peer. The link is down while it is.
 *
 *  @param[in,out] link Link state.
 *  @param[in] isLost true while the peer is lost.
 */
void MSGC_SPILINK_SetPeerLost(MSGC_SPILINK_State_t* link, bool isLost);

/** @brief Check whether the link is up: synchronised, the peer not lost, and not in the error state.
 *
 *  @param[in] link Link state.
 *
 *  @return true when the link is up.
 */
bool MSGC_SPILINK_IsLinkUp(const MSGC_SPILINK_State_t* link);

/** @brief Copy the link and transport counters as a consistent snapshot.
 *
 *  @param[in] link Link state.
 *  @param[out] statistics The counters.
 *
 *  @return ::MSGC_STATUS_ERR_INVALID_PARAM for a NULL pointer, else ::MSGC_STATUS_OK.
 */
MSGC_Status_t MSGC_SPILINK_GetStatistics(const MSGC_SPILINK_State_t* link, MSGC_SPILINK_Statistics_t* statistics);

#ifdef __cplusplus
}
#endif

#endif
