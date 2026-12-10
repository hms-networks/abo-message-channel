/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc.h
 * Description: Message channel library
 *
 * The message channel over one link: requests and responses between services
 * on both sides. A link binding carries it.
 *
 * The link side (the link binding's functions) and the service side (the
 * functions here) may run in different tasks; the library protects what they
 * share with the MSGC_PORT_ critical section macros. Calls on the same side of
 * one channel must not overlap; the caller serializes them, for example by
 * making them from one task. The functions that copy counters and the IsLinkUp
 * functions may also be called from other tasks, provided the critical section
 * macros are defined.
 */

#ifndef MSGC_H
#define MSGC_H

#include <stdbool.h>
#include <stdint.h>

#include "msgc/msgc_internaltypes.h"
#include "msgc/msgc_statistics.h"
#include "msgc/msgc_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/*******************************************************************************
** Version
*******************************************************************************/
#define MSGC_VERSION_MAJOR (0u)
#define MSGC_VERSION_MINOR (1u)
#define MSGC_VERSION_PATCH (0u)

/** @brief The version as text. */
#define MSGC_VERSION "0.1.0"

/*******************************************************************************
** Constants
*******************************************************************************/
/** @brief Maximum payload length of a command message. */
#define MSGC_PAYLOAD_MAX (16377u)

/** @brief Handle value for no handle. */
#define MSGC_HANDLE_NONE (0u)

/** @brief The first data stream, which every link has. Service 0 is answered on it. */
#define MSGC_STREAM_FIRST (1u)

/** @brief Minimum receive buffer of a stream, which is the initial credit given for it. */
#define MSGC_INITIAL_CREDIT_MIN (256u)

/** @brief Alignment of MSGC_Config_t::messageBuffer, which MSGC_Init() checks. */
#define MSGC_MESSAGE_BUFFER_ALIGNMENT (4u)

/** @brief Error codes. */
#define MSGC_ERROR_NONE                  (0x00u)
#define MSGC_ERROR_SERVICE_NOT_SUPPORTED (0x01u)
#define MSGC_ERROR_COMMAND_NOT_SUPPORTED (0x02u)
#define MSGC_ERROR_INVALID_HANDLE        (0x03u)
#define MSGC_ERROR_INVALID_LENGTH        (0x04u)
#define MSGC_ERROR_INVALID_VALUE         (0x05u)
#define MSGC_ERROR_BUSY                  (0x06u)
#define MSGC_ERROR_RESPONSE_TOO_LONG     (0x07u)
#define MSGC_ERROR_SERVICE_SPECIFIC      (0xFFu)

/** @brief The message channel service. */
#define MSGC_SERVICE_CHANNEL (0u)

/** @brief Commands: RESERVED in every service, the others of the message channel service. */
#define MSGC_COMMAND_RESERVED                 (0x00u)
#define MSGC_COMMAND_GET_VERSION              (0x01u)
#define MSGC_COMMAND_GET_STREAM_CONFIGURATION (0x02u)

/** @brief Streams the protocol allows, 1 to 15, whatever MSGC_PORT_STREAM_NUMBER_MAX is. */
#define MSGC_STREAM_NUMBER_PROTOCOL_MAX (15u)

/** @brief Places for parameter groups in a Get Stream Configuration response. */
#define MSGC_STREAM_CONFIGURATION_GROUPS (4u)

/*******************************************************************************
** Public types
*******************************************************************************/
struct MSGC_State;

/** @brief A received command message. */
typedef struct MSGC_Command
{
   uint8_t stream;
   uint8_t sourceId;
   uint8_t service;
   uint8_t code;
   bool isRequest;    /**< The C bit: true for a request. */
   bool isError;      /**< The E bit: true for an error response. */
   uint8_t errorCode; /**< Of an error response; 0 otherwise. */
   uint16_t handle;
   const uint8_t* payload; /**< Valid during the callback only. */
   uint16_t payloadLength;
} MSGC_Command_t;

/** @brief Handles a request for a service.
 *
 *  The service answers with MSGC_SendResponse() or MSGC_SendErrorResponse(), now or later from a copy of the request.
 *
 *  A service returns ::MSGC_STATUS_ERR_NO_SPACE or ::MSGC_STATUS_ERR_NOT_OPEN only before it acts on the request. A
 *  service with side effects calls MSGC_CheckResponseSpace() first; as calls on one side do not overlap, the space
 *  can only grow until its MSGC_SendResponse().
 *
 *  @param[in] context Context given in ::MSGC_Service_t.
 *  @param[in,out] channel The channel, to answer on.
 *  @param[in] request The request.
 *
 *  @return ::MSGC_STATUS_ERR_NO_SPACE, or ::MSGC_STATUS_ERR_NOT_OPEN while the requester has given no initial credit
 *          for the stream, to receive the request again later and hold up the stream until then, else
 *          ::MSGC_STATUS_OK.
 */
typedef MSGC_Status_t (*MSGC_RequestCallback_t)(void* context,
                                                struct MSGC_State* channel,
                                                const MSGC_Command_t* request);

/** @brief Handles the response to one of our requests.
 *
 *  @param[in] context Context given in ::MSGC_Config_t.
 *  @param[in] response The response.
 */
typedef void (*MSGC_ResponseCallback_t)(void* context, const MSGC_Command_t* response);

/** @brief A service we provide. */
typedef struct MSGC_Service
{
   uint8_t number; /**< 1 to 255; service 0 belongs to the message channel. */
   MSGC_RequestCallback_t requestCallback;
   void* context;
} MSGC_Service_t;

/** @brief Buffers of one stream. A size of 0 leaves that direction unused. */
typedef struct MSGC_StreamBuffers
{
   /** Received bytes until the message is handled. Its size is the initial credit: 0, or 256 to 65535. */
   uint8_t* rxBuffer;
   uint16_t rxBufferSize;
   uint8_t* txBuffer; /**< Bytes to send until they go to the link. */
   uint16_t txBufferSize;
} MSGC_StreamBuffers_t;

/** @brief One of our requests awaiting a response. The fields are internal. */
typedef struct MSGC_PendingRequest
{
   bool isUsed;
   uint8_t stream;
   uint8_t sourceId;
} MSGC_PendingRequest_t;

/** @brief What the device's configuration expects of the host, as Get Stream Configuration answers it. */
typedef struct MSGC_StreamConfiguration
{
   uint32_t configurationId; /**< 0 when the configuration has no message channel chunks. */
   /** OBJ of each parameter group the host owns on this channel, ascending, 0 in unused places. */
   uint8_t groups[MSGC_STREAM_CONFIGURATION_GROUPS];
   /** Smallest receive buffer the host gives on streams 1 to 15, index 0 for stream 1; 0 for a stream not open. */
   uint16_t hostReceiveBuffers[MSGC_STREAM_NUMBER_PROTOCOL_MAX];
} MSGC_StreamConfiguration_t;

/** @brief Configuration of a channel: its streams, services and memory. */
typedef struct MSGC_Config
{
   /** Indexed by stream number. streams[0] must be all zero; streams[1].rxBufferSize and streams[1].txBufferSize must
    *  not be 0. */
   MSGC_StreamBuffers_t streams[MSGC_STREAM_COUNT];
   bool isHost; /**< Requests go on odd streams from the host, on even streams from the device. */
   const MSGC_Service_t* services;
   uint8_t serviceCount;
   MSGC_ResponseCallback_t responseCallback; /**< May be NULL when we send no requests. */
   void* responseContext;
   /** Holds a received message during its callback; at least the largest rxBufferSize. Aligned to
    *  MSGC_MESSAGE_BUFFER_ALIGNMENT, for example a uint32_t array, so the parameter service's values can be read in
    *  place. */
   uint8_t* messageBuffer;
   uint16_t messageBufferSize;
   /** One slot for each request that may await its response at the same time. */
   MSGC_PendingRequest_t* pendingRequestSlots;
   uint8_t pendingRequestSlotCount;
   /** On the device, answers Get Stream Configuration; must stay valid. NULL on the host. */
   const MSGC_StreamConfiguration_t* streamConfiguration;
} MSGC_Config_t;

/** @brief State of a channel. The fields are internal. */
typedef struct MSGC_State
{
   /** Shared with the link side: read and write only in a critical section. */
   struct
   {
      msgc_StreamState_t streams;
      MSGC_PendingRequest_t* pendingRequestSlots; /**< From MSGC_Config_t. */
      bool isInError;                             /**< Invalid content found; only a reset leaves the error state. */
   } critical;

   bool isHost;
   const MSGC_Service_t* services;
   uint8_t serviceCount;
   MSGC_ResponseCallback_t responseCallback;
   void* responseContext;
   uint8_t* messageBuffer;
   uint8_t pendingRequestSlotCount;
   uint8_t nextSourceId;
   const MSGC_StreamConfiguration_t* streamConfiguration;
   MSGC_Statistics_t statistics;
} MSGC_State_t;

/*******************************************************************************
** Public services
*******************************************************************************/
/** @brief Initialise a channel. Then attach a link binding to it.
 *
 *  @param[out] channel The channel.
 *  @param[in] config Streams, services and memory.
 *
 *  @return ::MSGC_Status_t indicating success or failure.
 */
MSGC_Status_t MSGC_Init(MSGC_State_t* channel, const MSGC_Config_t* config);

/** @brief Process the complete messages received, stream 1 first, and call the services.
 *
 *  On invalid content, puts the channel in the error state, and processes nothing more.
 *
 *  @param[in,out] channel The channel.
 *
 *  @return ::MSGC_Status_t indicating success or failure.
 */
MSGC_Status_t MSGC_Process(MSGC_State_t* channel);

/** @brief Send a request.
 *
 *  @param[in,out] channel The channel.
 *  @param[in] stream Stream, odd on the host and even on the device.
 *  @param[in] service Service number.
 *  @param[in] code Command code, 1 to 63.
 *  @param[in] handle Handle, ::MSGC_HANDLE_NONE for none.
 *  @param[in] payload The payload.
 *  @param[in] payloadLength Payload length.
 *  @param[out] sourceId The Source ID the response will carry.
 *
 *  @return ::MSGC_STATUS_ERR_NO_SPACE when the send queue or the pending requests are full,
 *          ::MSGC_STATUS_ERR_ERROR_STATE in the error state, else ::MSGC_Status_t.
 */
MSGC_Status_t MSGC_SendRequest(MSGC_State_t* channel,
                               uint8_t stream,
                               uint8_t service,
                               uint8_t code,
                               uint16_t handle,
                               const uint8_t* payload,
                               uint16_t payloadLength,
                               uint8_t* sourceId);

/** @brief Get the longest payload a message on a stream can carry: the smaller of the peer's initial credit and the
 *         send buffer, less the headers.
 *
 *  @param[in] channel The channel.
 *  @param[in] stream Stream, 1 to MSGC_PORT_STREAM_NUMBER_MAX.
 *
 *  @return Number of bytes, 0 while the stream is not open or for an invalid stream.
 */
uint16_t MSGC_GetPayloadMax(const MSGC_State_t* channel, uint8_t stream);

/** @brief Get the longest payload a message on a stream can carry now, with the free space in its send queue.
 *
 *  @param[in] channel The channel.
 *  @param[in] stream Stream, 1 to MSGC_PORT_STREAM_NUMBER_MAX.
 *
 *  @return Number of bytes, at most MSGC_GetPayloadMax().
 */
uint16_t MSGC_GetPayloadAvailable(const MSGC_State_t* channel, uint8_t stream);

/** @brief Check that a response to a request can be sent now.
 *
 *  A response longer than MSGC_GetPayloadMax() is answered at once with ::MSGC_ERROR_RESPONSE_TOO_LONG.
 *
 *  @param[in,out] channel The channel.
 *  @param[in] request The request.
 *  @param[in] payloadLength Payload length of the response.
 *  @param[out] status What the service returns when false is returned: ::MSGC_STATUS_ERR_NO_SPACE to receive the
 *              request again later, ::MSGC_STATUS_OK when the request has been answered, else the error.
 *
 *  @return true when the response fits the send queue now.
 */
bool MSGC_CheckResponseSpace(MSGC_State_t* channel,
                             const MSGC_Command_t* request,
                             uint32_t payloadLength,
                             MSGC_Status_t* status);

/** @brief Send the response to a request.
 *
 *  A response longer than MSGC_GetPayloadMax() is replaced by an error response with ::MSGC_ERROR_RESPONSE_TOO_LONG,
 *  and ::MSGC_STATUS_ERR_TOO_LONG is returned.
 *
 *  @param[in,out] channel The channel.
 *  @param[in] request The request.
 *  @param[in] handle Handle, ::MSGC_HANDLE_NONE for none.
 *  @param[in] payload The payload.
 *  @param[in] payloadLength Payload length.
 *
 *  @return ::MSGC_STATUS_ERR_ERROR_STATE in the error state, else ::MSGC_Status_t.
 */
MSGC_Status_t MSGC_SendResponse(MSGC_State_t* channel,
                                const MSGC_Command_t* request,
                                uint16_t handle,
                                const uint8_t* payload,
                                uint16_t payloadLength);

/** @brief Send an error response to a request.
 *
 *  @param[in,out] channel The channel.
 *  @param[in] request The request.
 *  @param[in] errorCode Error code, not 0.
 *  @param[in] payload The payload, describing a service-specific error.
 *  @param[in] payloadLength Payload length.
 *
 *  @return ::MSGC_STATUS_ERR_ERROR_STATE in the error state, else ::MSGC_Status_t.
 */
MSGC_Status_t MSGC_SendErrorResponse(MSGC_State_t* channel,
                                     const MSGC_Command_t* request,
                                     uint8_t errorCode,
                                     const uint8_t* payload,
                                     uint16_t payloadLength);

/** @brief Copy the message layer counters as a consistent snapshot.
 *
 *  @param[in] channel The channel.
 *  @param[out] statistics The counters.
 *
 *  @return ::MSGC_STATUS_ERR_INVALID_PARAM when channel or statistics is NULL, else ::MSGC_STATUS_OK.
 */
MSGC_Status_t MSGC_GetStatistics(const MSGC_State_t* channel, MSGC_Statistics_t* statistics);

/** @brief Copy the stream layer counters as a consistent snapshot.
 *
 *  @param[in] channel The channel.
 *  @param[out] statistics The counters.
 *
 *  @return ::MSGC_STATUS_ERR_INVALID_PARAM when channel or statistics is NULL, else ::MSGC_STATUS_OK.
 */
MSGC_Status_t MSGC_GetStreamStatistics(const MSGC_State_t* channel, MSGC_StreamStatistics_t* statistics);

#ifdef __cplusplus
}
#endif

#endif
