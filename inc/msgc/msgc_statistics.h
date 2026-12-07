/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_statistics.h
 * Description: Counters of the message, stream and transport layers
 */

#ifndef MSGC_STATISTICS_H
#define MSGC_STATISTICS_H

#include <stdint.h>

/*******************************************************************************
** Public types
*******************************************************************************/
/** @brief Message layer counters of a channel. Each counts from MSGC_Init() and wraps. */
typedef struct MSGC_Statistics
{
   uint32_t requestsSent;
   uint32_t requestsReceived;
   uint32_t responsesSent;     /**< Error responses included. */
   uint32_t responsesReceived; /**< Matched to a pending request, error responses included. */
   uint32_t errorResponsesSent;
   uint32_t errorResponsesReceived; /**< Matched to a pending request. */
   uint32_t responsesDiscarded;     /**< Matched no pending request. */
   uint32_t messagesDiscarded;      /**< Of a type other than command. */
} MSGC_Statistics_t;

/** @brief Stream layer counters of a channel, summed over its streams. Each counts from MSGC_Init() and wraps. */
typedef struct MSGC_StreamStatistics
{
   uint32_t bytesSent;     /**< Data bytes sent in stream blocks. */
   uint32_t bytesReceived; /**< Data bytes received in stream blocks. */
   uint32_t creditWaits;   /**< Times a stream with data queued ran out of credit. */
} MSGC_StreamStatistics_t;

/** @brief Transport layer counters of a link. Each counts from the link's initialisation and wraps. */
typedef struct MSGC_TransportStatistics
{
   uint32_t dataSegmentsSent; /**< First transmissions. */
   uint32_t dataSegmentsAccepted;
   uint32_t dataSegmentsRetransmitted;
   uint32_t duplicatesDiscarded; /**< Data segments discarded as already received. */
   uint32_t gapsDiscarded;       /**< Data segments discarded because an earlier one is missing. */
   uint32_t protocolErrors;      /**< Entries into the error state: 0 or 1. */
} MSGC_TransportStatistics_t;

#endif
