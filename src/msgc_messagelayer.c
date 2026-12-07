/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_messagelayer.c
 * Description: Message layer, the service side of a channel (msgc.h)
 *
 * Finds the messages of each stream from their Size field and passes them on
 * whole. A message stays in the receive queue of its stream until it has been
 * handled; consuming it then returns its credit. A request goes to its
 * service, a response to the response callback when it matches one of our
 * pending requests.
 *
 * A service that cannot answer yet, as its send queue is full or the requester
 * has given no initial credit for the stream, returns MSGC_STATUS_ERR_NO_SPACE
 * or MSGC_STATUS_ERR_NOT_OPEN: the request stays in the queue and is passed to
 * it again on the next MSGC_Process(). The stream waits meanwhile; the other
 * streams do not.
 *
 * The link side calls msgc_MessageEnterError() and the stream layer's link-side
 * functions. What they share with this side is in channel->critical, read and
 * written only in a critical section. No callback runs inside one.
 *
 * On invalid content, MSGC_Process() puts the channel in the error state. The
 * link side reads it with msgc_MessageIsInError() and puts the transport layer
 * in the error state in its own task.
 */

#include <stddef.h>
#include "msgc/msgc.h"
#include "msgc/msgc_port.h"
#include "msgc_littleendian.h"
#include "msgc_messagelayer.h"
#include "msgc_streamlayer.h"

/*******************************************************************************
** Constants
*******************************************************************************/
/* Message header: a UINT16 with Type in bits 15-14 and Size, the body length, in bits 13-0. */
#define MSGC_MESSAGE_TYPE_SHIFT   (14u)
#define MSGC_MESSAGE_SIZE_MASK    (0x3FFFu)
#define MSGC_MESSAGE_TYPE_COMMAND (0u)

/* Bit 0 of a stream number: set on the streams the host sends requests on. */
#define MSGC_MESSAGE_HOST_REQUEST_STREAM_BIT (1u)

/* Command header: the start of the body of a command message. Offsets count from the start of the message. */
#define MSGC_MESSAGE_COMMAND_SIZE_MIN  (MSGC_MESSAGE_COMMAND_HEADER_SIZE - MSGC_MESSAGE_HEADER_SIZE)
#define MSGC_MESSAGE_OFFSET_SOURCE_ID  (2u)
#define MSGC_MESSAGE_OFFSET_SERVICE    (3u)
#define MSGC_MESSAGE_OFFSET_COMMAND    (4u)
#define MSGC_MESSAGE_OFFSET_ERROR_CODE (5u)
#define MSGC_MESSAGE_OFFSET_HANDLE     (6u)

/* Get Version response payload: the protocol version, then a mask with bit n set for each message type n supported. */
#define MSGC_MESSAGE_PROTOCOL_VERSION (1u)
#define MSGC_MESSAGE_SUPPORTED_TYPES  (1u << MSGC_MESSAGE_TYPE_COMMAND)

/* Get Stream Configuration response payload: Configuration ID UINT32, groups 4 x UINT8, host receive buffers
 * 15 x UINT16. */
#define MSGC_MESSAGE_OFFSET_CONFIGURATION_ID   (0u)
#define MSGC_MESSAGE_OFFSET_GROUPS             (4u)
#define MSGC_MESSAGE_OFFSET_HOST_BUFFERS       (8u)
#define MSGC_MESSAGE_HOST_BUFFER_SIZE          (2u)
#define MSGC_MESSAGE_STREAM_CONFIGURATION_SIZE \
   (MSGC_MESSAGE_OFFSET_HOST_BUFFERS + (MSGC_MESSAGE_HOST_BUFFER_SIZE * MSGC_STREAM_NUMBER_PROTOCOL_MAX))

/*******************************************************************************
** Private services
*******************************************************************************/
/** @brief Return true for a stream that carries data, 1 to MSGC_PORT_STREAM_NUMBER_MAX. */
static bool isDataStream(uint8_t stream)
{
   return (stream > MSGC_STREAM_CONTROL) && (stream < MSGC_STREAM_COUNT);
}

/** @brief Return true for a stream we send requests on: odd on the host, even on the device. */
static bool isOwnRequestStream(const MSGC_State_t* channel, uint8_t stream)
{
   return ((stream & MSGC_MESSAGE_HOST_REQUEST_STREAM_BIT) != 0) == channel->isHost;
}

/** @brief Return the command field of a command: the E and C bits and the code. */
static uint8_t getCommandField(const MSGC_Command_t* command)
{
   uint8_t commandField = command->code;

   if (command->isError) {
      commandField = (uint8_t)(commandField | MSGC_MESSAGE_COMMAND_E);
   }

   if (command->isRequest) {
      commandField = (uint8_t)(commandField | MSGC_MESSAGE_COMMAND_C);
   }

   return commandField;
}

/** @brief Write the header of a command message with payloadLength bytes of payload. */
static void writeCommandHeader(uint8_t* header, const MSGC_Command_t* command, uint16_t payloadLength)
{
   uint16_t size = (uint16_t)(MSGC_MESSAGE_COMMAND_HEADER_SIZE - MSGC_MESSAGE_HEADER_SIZE + payloadLength);

   msgc_WriteLittleEndian16(header, (uint16_t)((MSGC_MESSAGE_TYPE_COMMAND << MSGC_MESSAGE_TYPE_SHIFT) | size));
   header[MSGC_MESSAGE_OFFSET_SOURCE_ID] = command->sourceId;
   header[MSGC_MESSAGE_OFFSET_SERVICE] = command->service;
   header[MSGC_MESSAGE_OFFSET_COMMAND] = getCommandField(command);
   header[MSGC_MESSAGE_OFFSET_ERROR_CODE] = command->errorCode;
   msgc_WriteLittleEndian16(&header[MSGC_MESSAGE_OFFSET_HANDLE], command->handle);
}

/** @brief Read the header fields of a command message. */
static void readCommandHeader(const uint8_t* header, MSGC_Command_t* command)
{
   uint8_t commandField = header[MSGC_MESSAGE_OFFSET_COMMAND];

   command->sourceId = header[MSGC_MESSAGE_OFFSET_SOURCE_ID];
   command->service = header[MSGC_MESSAGE_OFFSET_SERVICE];
   command->code = (uint8_t)(commandField & MSGC_MESSAGE_CODE_MASK);
   command->isRequest = (commandField & MSGC_MESSAGE_COMMAND_C) != 0;
   command->isError = (commandField & MSGC_MESSAGE_COMMAND_E) != 0;
   command->errorCode = header[MSGC_MESSAGE_OFFSET_ERROR_CODE];
   command->handle = msgc_ReadLittleEndian16(&header[MSGC_MESSAGE_OFFSET_HANDLE]);
}

/** @brief Return the longest message the send queue of a stream takes, 0 while the stream is not open.
 *
 *  Call it inside a critical section.
 */
static uint16_t getMessageLengthMaxCritical(const MSGC_State_t* channel, uint8_t stream)
{
   uint16_t initialCredit = msgc_StreamGetTxInitialCreditCritical(&channel->critical.streams, stream);
   uint16_t bufferSize = msgc_StreamGetTxBufferSize(&channel->critical.streams, stream);

   return (initialCredit < bufferSize) ? initialCredit : bufferSize;
}

/** @brief Return the longest payload a command message of messageLength bytes can carry. */
static uint16_t getPayloadLengthMax(uint16_t messageLength)
{
   uint16_t payloadLength;

   if (messageLength < MSGC_MESSAGE_COMMAND_HEADER_SIZE) {
      return 0;
   }

   payloadLength = (uint16_t)(messageLength - MSGC_MESSAGE_COMMAND_HEADER_SIZE);

   return (payloadLength > MSGC_PAYLOAD_MAX) ? MSGC_PAYLOAD_MAX : payloadLength;
}

/** @brief Write a command message to a send queue, all or nothing. */
static MSGC_Status_t writeCommand(MSGC_State_t* channel,
                                  const MSGC_Command_t* command,
                                  const uint8_t* payload,
                                  uint16_t payloadLength)
{
   uint8_t header[MSGC_MESSAGE_COMMAND_HEADER_SIZE];
   uint16_t length = (uint16_t)(MSGC_MESSAGE_COMMAND_HEADER_SIZE + payloadLength);
   MSGC_Status_t status = MSGC_STATUS_OK;
   MSGC_PORT_DECLARE_CRITICAL();

   if (!isDataStream(command->stream) || ((payload == NULL) && (payloadLength > 0)) ||
       (payloadLength > MSGC_PAYLOAD_MAX)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   writeCommandHeader(header, command, payloadLength);

   MSGC_PORT_ENTER_CRITICAL();

   if (channel->critical.isInError) {
      status = MSGC_STATUS_ERR_ERROR_STATE;
   } else if (msgc_StreamGetTxInitialCreditCritical(&channel->critical.streams, command->stream) == 0) {
      status = MSGC_STATUS_ERR_NOT_OPEN;
   } else if (length > getMessageLengthMaxCritical(channel, command->stream)) {
      status = MSGC_STATUS_ERR_TOO_LONG;
   } else if (length > msgc_StreamGetTxAvailableSizeCritical(&channel->critical.streams, command->stream)) {
      status = MSGC_STATUS_ERR_NO_SPACE;
   } else {
      (void)msgc_StreamWriteCritical(&channel->critical.streams, command->stream, header, sizeof(header));
      (void)msgc_StreamWriteCritical(&channel->critical.streams, command->stream, payload, payloadLength);
   }

   MSGC_PORT_EXIT_CRITICAL();

   if (status != MSGC_STATUS_OK) {
      return status;
   }

   if (command->isRequest) {
      MSGC_PORT_COUNTER_ADD(channel->statistics.requestsSent, 1u);
   } else {
      MSGC_PORT_COUNTER_ADD(channel->statistics.responsesSent, 1u);

      if (command->isError) {
         MSGC_PORT_COUNTER_ADD(channel->statistics.errorResponsesSent, 1u);
      }
   }

   return MSGC_STATUS_OK;
}

/** @brief Return true for a send status after which a request stays in its queue, to be passed again later. */
static bool mustKeepRequest(MSGC_Status_t status)
{
   return (status == MSGC_STATUS_ERR_NO_SPACE) || (status == MSGC_STATUS_ERR_NOT_OPEN);
}

/** @brief Send an error response from the message layer itself. */
static MSGC_Status_t answerError(MSGC_State_t* channel, const MSGC_Command_t* request, uint8_t errorCode)
{
   MSGC_Status_t status = MSGC_SendErrorResponse(channel, request, errorCode, NULL, 0);

   return mustKeepRequest(status) ? MSGC_STATUS_ERR_NO_SPACE : MSGC_STATUS_OK;
}

/** @brief Answer a Get Version request. */
static MSGC_Status_t answerGetVersion(MSGC_State_t* channel, const MSGC_Command_t* request)
{
   static const uint8_t version[] = { MSGC_MESSAGE_PROTOCOL_VERSION, MSGC_MESSAGE_SUPPORTED_TYPES };
   MSGC_Status_t status = MSGC_SendResponse(channel, request, MSGC_HANDLE_NONE, version, sizeof(version));

   return mustKeepRequest(status) ? MSGC_STATUS_ERR_NO_SPACE : MSGC_STATUS_OK;
}

/** @brief Answer a Get Stream Configuration request. Only the device has one to give. */
static MSGC_Status_t answerGetStreamConfiguration(MSGC_State_t* channel, const MSGC_Command_t* request)
{
   const MSGC_StreamConfiguration_t* configuration = channel->streamConfiguration;
   uint8_t payload[MSGC_MESSAGE_STREAM_CONFIGURATION_SIZE];
   MSGC_Status_t status;
   uint8_t index;

   if (configuration == NULL) {
      return answerError(channel, request, MSGC_ERROR_COMMAND_NOT_SUPPORTED);
   }

   msgc_WriteLittleEndian32(&payload[MSGC_MESSAGE_OFFSET_CONFIGURATION_ID], configuration->configurationId);
   MSGC_PORT_COPY_MEMORY(&payload[MSGC_MESSAGE_OFFSET_GROUPS], configuration->groups, MSGC_STREAM_CONFIGURATION_GROUPS);

   for (index = 0; index < MSGC_STREAM_NUMBER_PROTOCOL_MAX; index++) {
      msgc_WriteLittleEndian16(&payload[MSGC_MESSAGE_OFFSET_HOST_BUFFERS + (MSGC_MESSAGE_HOST_BUFFER_SIZE * index)],
                               configuration->hostReceiveBuffers[index]);
   }

   status = MSGC_SendResponse(channel, request, MSGC_HANDLE_NONE, payload, sizeof(payload));

   return mustKeepRequest(status) ? MSGC_STATUS_ERR_NO_SPACE : MSGC_STATUS_OK;
}

/** @brief Handle a request for the message channel service. */
static MSGC_Status_t handleChannelService(MSGC_State_t* channel, const MSGC_Command_t* request)
{
   switch (request->code) {
      case MSGC_COMMAND_GET_VERSION:
         return answerGetVersion(channel, request);
      case MSGC_COMMAND_GET_STREAM_CONFIGURATION:
         return answerGetStreamConfiguration(channel, request);
      default:
         return answerError(channel, request, MSGC_ERROR_COMMAND_NOT_SUPPORTED);
   }
}

/** @brief Return the service with a number, else NULL. */
static const MSGC_Service_t* findService(const MSGC_State_t* channel, uint8_t number)
{
   uint8_t index;

   for (index = 0; index < channel->serviceCount; index++) {
      if (channel->services[index].number == number) {
         return &channel->services[index];
      }
   }

   return NULL;
}

/** @brief Handle a request. */
static MSGC_Status_t handleRequest(MSGC_State_t* channel, const MSGC_Command_t* request)
{
   const MSGC_Service_t* service;
   MSGC_Status_t status;

   if (request->code == MSGC_COMMAND_RESERVED) {
      return answerError(channel, request, MSGC_ERROR_COMMAND_NOT_SUPPORTED);
   }

   if (request->service == MSGC_SERVICE_CHANNEL) {
      return handleChannelService(channel, request);
   }

   service = findService(channel, request->service);

   if (service == NULL) {
      return answerError(channel, request, MSGC_ERROR_SERVICE_NOT_SUPPORTED);
   }

   status = service->requestCallback(service->context, channel, request);

   return mustKeepRequest(status) ? MSGC_STATUS_ERR_NO_SPACE : MSGC_STATUS_OK;
}

/** @brief Return the pending request on stream with sourceId, NULL when there is none. */
static MSGC_PendingRequest_t* findPendingRequest(const MSGC_State_t* channel, uint8_t stream, uint8_t sourceId)
{
   uint8_t index;

   for (index = 0; index < channel->pendingRequestSlotCount; index++) {
      MSGC_PendingRequest_t* pending = &channel->critical.pendingRequestSlots[index];

      if (pending->isUsed && (pending->stream == stream) && (pending->sourceId == sourceId)) {
         return pending;
      }
   }

   return NULL;
}

/** @brief Return the size field of a message header: the bytes after the header. */
static uint16_t getMessageSize(uint16_t header)
{
   return (uint16_t)(header & MSGC_MESSAGE_SIZE_MASK);
}

/** @brief Return true when a message header has the command type. */
static bool isCommandMessage(uint16_t header)
{
   return (header >> MSGC_MESSAGE_TYPE_SHIFT) == MSGC_MESSAGE_TYPE_COMMAND;
}

/** @brief Return true when a message fits a receive buffer of capacity bytes, and a command holds its fields. */
static bool isMessageHeaderValid(uint16_t header, uint16_t capacity)
{
   uint16_t size = getMessageSize(header);

   return ((uint32_t)MSGC_MESSAGE_HEADER_SIZE + size <= capacity) &&
          (!isCommandMessage(header) || (size >= MSGC_MESSAGE_COMMAND_SIZE_MIN));
}

/** @brief Pass a response to the response callback if it matches a pending request, else discard it. */
static void handleResponse(MSGC_State_t* channel, const MSGC_Command_t* response)
{
   MSGC_PendingRequest_t* pending;
   MSGC_PORT_DECLARE_CRITICAL();

   MSGC_PORT_ENTER_CRITICAL();
   pending = findPendingRequest(channel, response->stream, response->sourceId);

   if (pending != NULL) {
      pending->isUsed = false;
   }

   MSGC_PORT_EXIT_CRITICAL();

   if (pending == NULL) {
      MSGC_PORT_COUNTER_ADD(channel->statistics.responsesDiscarded, 1u);
      return;
   }

   MSGC_PORT_COUNTER_ADD(channel->statistics.responsesReceived, 1u);

   if (response->isError) {
      MSGC_PORT_COUNTER_ADD(channel->statistics.errorResponsesReceived, 1u);
   }

   if (channel->responseCallback != NULL) {
      channel->responseCallback(channel->responseContext, response);
   }
}

/** @brief Return true for a request on one of our request streams, or a response on one of the peer's. */
static bool isOnWrongStream(const MSGC_State_t* channel, const MSGC_Command_t* command)
{
   return command->isRequest == isOwnRequestStream(channel, command->stream);
}

/** @brief Handle a whole command message in the buffer.
 *
 *  Returns ::MSGC_STATUS_ERR_NO_SPACE to keep it, ::MSGC_STATUS_ERR_INVALID_CONTENT for one on the wrong stream or
 *  with both E and C set.
 */
static MSGC_Status_t handleCommand(MSGC_State_t* channel, uint8_t stream, uint16_t length)
{
   const uint8_t* message = channel->messageBuffer;
   MSGC_Command_t command;

   readCommandHeader(message, &command);
   command.stream = stream;

   if (isOnWrongStream(channel, &command) || (command.isRequest && command.isError)) {
      return MSGC_STATUS_ERR_INVALID_CONTENT;
   }

   command.payload = &message[MSGC_MESSAGE_COMMAND_HEADER_SIZE];
   command.payloadLength = (uint16_t)(length - MSGC_MESSAGE_COMMAND_HEADER_SIZE);

   if (!command.isRequest) {
      handleResponse(channel, &command);
      return MSGC_STATUS_OK;
   }

   if (handleRequest(channel, &command) == MSGC_STATUS_ERR_NO_SPACE) {
      return MSGC_STATUS_ERR_NO_SPACE;
   }

   MSGC_PORT_COUNTER_ADD(channel->statistics.requestsReceived, 1u);

   return MSGC_STATUS_OK;
}

/** @brief Copy the next whole message of a stream to the message buffer, without removing it from the stream.
 *
 *  *length is 0 while the message is not complete. Returns ::MSGC_STATUS_ERR_INVALID_CONTENT for an invalid header.
 */
static MSGC_Status_t peekMessage(MSGC_State_t* channel, uint8_t stream, uint16_t* length)
{
   uint16_t capacity = msgc_StreamGetRxBufferSize(&channel->critical.streams, stream);
   uint8_t bytes[MSGC_MESSAGE_HEADER_SIZE];
   uint16_t available;
   uint16_t header;
   MSGC_Status_t status = MSGC_STATUS_OK;
   MSGC_PORT_DECLARE_CRITICAL();

   *length = 0;

   MSGC_PORT_ENTER_CRITICAL();
   available = msgc_StreamGetRxAvailableLengthCritical(&channel->critical.streams, stream);

   if (available >= MSGC_MESSAGE_HEADER_SIZE) {
      (void)msgc_StreamPeekCritical(&channel->critical.streams, stream, 0, bytes, sizeof(bytes));
      header = msgc_ReadLittleEndian16(bytes);

      if (!isMessageHeaderValid(header, capacity)) {
         status = MSGC_STATUS_ERR_INVALID_CONTENT;
      } else if (available >= MSGC_MESSAGE_HEADER_SIZE + getMessageSize(header)) {
         *length = (uint16_t)(MSGC_MESSAGE_HEADER_SIZE + getMessageSize(header));
         (void)msgc_StreamPeekCritical(&channel->critical.streams, stream, 0, channel->messageBuffer, *length);
      }
   }

   MSGC_PORT_EXIT_CRITICAL();

   return status;
}

/** @brief Consume a handled message. */
static void consumeMessage(MSGC_State_t* channel, uint8_t stream, uint16_t length)
{
   MSGC_PORT_DECLARE_CRITICAL();

   MSGC_PORT_ENTER_CRITICAL();
   (void)msgc_StreamConsumeCritical(&channel->critical.streams, stream, length);
   MSGC_PORT_EXIT_CRITICAL();
}

/** @brief Handle the complete messages of one stream. */
static MSGC_Status_t processStream(MSGC_State_t* channel, uint8_t stream)
{
   while (1) {
      uint16_t length;
      MSGC_Status_t status = peekMessage(channel, stream, &length);

      if (status != MSGC_STATUS_OK) {
         return status;
      }

      if (length == 0) {
         break;
      }

      if (isCommandMessage(msgc_ReadLittleEndian16(channel->messageBuffer))) {
         status = handleCommand(channel, stream, length);

         if (status == MSGC_STATUS_ERR_INVALID_CONTENT) {
            return status;
         }

         if (status == MSGC_STATUS_ERR_NO_SPACE) {
            break;
         }
      } else {
         MSGC_PORT_COUNTER_ADD(channel->statistics.messagesDiscarded, 1u);
      }

      consumeMessage(channel, stream, length);
   }

   return MSGC_STATUS_OK;
}

/** @brief Return a Source ID no pending request on the stream uses. */
static uint8_t allocateSourceId(MSGC_State_t* channel, uint8_t stream)
{
   do {
      channel->nextSourceId++;
   } while (findPendingRequest(channel, stream, channel->nextSourceId) != NULL);

   return channel->nextSourceId;
}

/** @brief Reserve a free pending request for request->stream, and set the Source ID of the request.
 *
 *  Returns NULL when none is free.
 */
static MSGC_PendingRequest_t* reservePendingRequest(MSGC_State_t* channel, MSGC_Command_t* request)
{
   MSGC_PendingRequest_t* pending = NULL;
   uint8_t index;
   MSGC_PORT_DECLARE_CRITICAL();

   MSGC_PORT_ENTER_CRITICAL();

   for (index = 0; (index < channel->pendingRequestSlotCount) && (pending == NULL); index++) {
      if (!channel->critical.pendingRequestSlots[index].isUsed) {
         pending = &channel->critical.pendingRequestSlots[index];
      }
   }

   if (pending != NULL) {
      request->sourceId = allocateSourceId(channel, request->stream);
      pending->isUsed = true;
      pending->stream = request->stream;
      pending->sourceId = request->sourceId;
   }

   MSGC_PORT_EXIT_CRITICAL();

   return pending;
}

/** @brief Return true for a configuration that MSGC_Init() accepts. */
static bool isConfigValid(const MSGC_Config_t* config)
{
   uint8_t streamNumber;
   uint8_t index;

   if ((config->messageBuffer == NULL) || (((uintptr_t)config->messageBuffer % MSGC_MESSAGE_BUFFER_ALIGNMENT) != 0u) ||
       ((config->services == NULL) && (config->serviceCount > 0)) ||
       ((config->pendingRequestSlots == NULL) && (config->pendingRequestSlotCount > 0)) ||
       (config->isHost && (config->streamConfiguration != NULL))) {
      return false;
   }

   for (streamNumber = MSGC_STREAM_FIRST; streamNumber < MSGC_STREAM_COUNT; streamNumber++) {
      if (config->streams[streamNumber].rxBufferSize > config->messageBufferSize) {
         return false;
      }
   }

   for (index = 0; index < config->serviceCount; index++) {
      if ((config->services[index].number == MSGC_SERVICE_CHANNEL) ||
          (config->services[index].requestCallback == NULL)) {
         return false;
      }
   }

   return true;
}

/*******************************************************************************
** Public services
*******************************************************************************/
MSGC_Status_t msgc_MessageEnterError(MSGC_State_t* channel)
{
   MSGC_PORT_DECLARE_CRITICAL();

   if (channel == NULL) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   MSGC_PORT_ENTER_CRITICAL();
   channel->critical.isInError = true;
   MSGC_PORT_EXIT_CRITICAL();

   return MSGC_STATUS_OK;
}

bool msgc_MessageIsInError(const MSGC_State_t* channel)
{
   bool isInError;
   MSGC_PORT_DECLARE_CRITICAL();

   if (channel == NULL) {
      return false;
   }

   MSGC_PORT_ENTER_CRITICAL();
   isInError = channel->critical.isInError;
   MSGC_PORT_EXIT_CRITICAL();

   return isInError;
}

MSGC_Status_t MSGC_Init(MSGC_State_t* channel, const MSGC_Config_t* config)
{
   if ((channel == NULL) || (config == NULL) || !isConfigValid(config)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   /* No link binding is attached yet, so channel->critical needs no critical section. */
   MSGC_PORT_SET_MEMORY(channel, 0, sizeof(*channel));

   if (msgc_StreamInit(&channel->critical.streams, config->streams) != MSGC_STATUS_OK) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   channel->isHost = config->isHost;
   channel->services = config->services;
   channel->serviceCount = config->serviceCount;
   channel->responseCallback = config->responseCallback;
   channel->responseContext = config->responseContext;
   channel->messageBuffer = config->messageBuffer;
   channel->pendingRequestSlotCount = config->pendingRequestSlotCount;
   channel->streamConfiguration = config->streamConfiguration;
   channel->critical.pendingRequestSlots = config->pendingRequestSlots;

   if (channel->pendingRequestSlotCount > 0) {
      MSGC_PORT_SET_MEMORY(channel->critical.pendingRequestSlots,
                           0,
                           channel->pendingRequestSlotCount * sizeof(channel->critical.pendingRequestSlots[0]));
   }

   return MSGC_STATUS_OK;
}

MSGC_Status_t MSGC_Process(MSGC_State_t* channel)
{
   uint8_t stream;

   if (channel == NULL) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   if (msgc_MessageIsInError(channel)) {
      return MSGC_STATUS_OK;
   }

   for (stream = MSGC_STREAM_FIRST; stream < MSGC_STREAM_COUNT; stream++) {
      if (processStream(channel, stream) == MSGC_STATUS_ERR_INVALID_CONTENT) {
         (void)msgc_MessageEnterError(channel);
         break;
      }
   }

   return MSGC_STATUS_OK;
}

MSGC_Status_t MSGC_SendRequest(MSGC_State_t* channel,
                               uint8_t stream,
                               uint8_t service,
                               uint8_t code,
                               uint16_t handle,
                               const uint8_t* payload,
                               uint16_t payloadLength,
                               uint8_t* sourceId)
{
   MSGC_PendingRequest_t* pending;
   MSGC_Command_t request;
   MSGC_Status_t status;
   MSGC_PORT_DECLARE_CRITICAL();

   if ((channel == NULL) || (sourceId == NULL) || (code == MSGC_COMMAND_RESERVED) || (code > MSGC_MESSAGE_CODE_MASK) ||
       !isDataStream(stream) || !isOwnRequestStream(channel, stream)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   MSGC_PORT_SET_MEMORY(&request, 0, sizeof(request));
   request.stream = stream;
   request.service = service;
   request.code = code;
   request.isRequest = true;
   request.handle = handle;
   pending = reservePendingRequest(channel, &request);

   if (pending == NULL) {
      return MSGC_STATUS_ERR_NO_SPACE;
   }

   status = writeCommand(channel, &request, payload, payloadLength);

   if (status == MSGC_STATUS_OK) {
      *sourceId = request.sourceId;
   } else {
      MSGC_PORT_ENTER_CRITICAL();
      pending->isUsed = false;
      MSGC_PORT_EXIT_CRITICAL();
   }

   return status;
}

uint16_t MSGC_GetPayloadMax(const MSGC_State_t* channel, uint8_t stream)
{
   uint16_t lengthMax;
   MSGC_PORT_DECLARE_CRITICAL();

   if (channel == NULL) {
      return 0;
   }

   MSGC_PORT_ENTER_CRITICAL();
   lengthMax = getMessageLengthMaxCritical(channel, stream);
   MSGC_PORT_EXIT_CRITICAL();

   return getPayloadLengthMax(lengthMax);
}

uint16_t MSGC_GetPayloadAvailable(const MSGC_State_t* channel, uint8_t stream)
{
   uint16_t lengthMax;
   uint16_t available;
   MSGC_PORT_DECLARE_CRITICAL();

   if (channel == NULL) {
      return 0;
   }

   MSGC_PORT_ENTER_CRITICAL();
   lengthMax = getMessageLengthMaxCritical(channel, stream);
   available = msgc_StreamGetTxAvailableSizeCritical(&channel->critical.streams, stream);
   MSGC_PORT_EXIT_CRITICAL();

   return getPayloadLengthMax((available < lengthMax) ? available : lengthMax);
}

bool MSGC_CheckResponseSpace(MSGC_State_t* channel,
                             const MSGC_Command_t* request,
                             uint32_t payloadLength,
                             MSGC_Status_t* status)
{
   if (status == NULL) {
      return false;
   }

   if ((channel == NULL) || (request == NULL)) {
      *status = MSGC_STATUS_ERR_INVALID_PARAM;
      return false;
   }

   if (payloadLength > MSGC_GetPayloadMax(channel, request->stream)) {
      *status = MSGC_SendErrorResponse(channel, request, MSGC_ERROR_RESPONSE_TOO_LONG, NULL, 0);
      return false;
   }

   if (payloadLength > MSGC_GetPayloadAvailable(channel, request->stream)) {
      *status = MSGC_STATUS_ERR_NO_SPACE;
      return false;
   }

   *status = MSGC_STATUS_OK;
   return true;
}

MSGC_Status_t MSGC_SendResponse(MSGC_State_t* channel,
                                const MSGC_Command_t* request,
                                uint16_t handle,
                                const uint8_t* payload,
                                uint16_t payloadLength)
{
   MSGC_Command_t response;
   MSGC_Status_t status;

   if ((channel == NULL) || (request == NULL)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   response = *request;
   response.isRequest = false;
   response.isError = false;
   response.errorCode = MSGC_ERROR_NONE;
   response.handle = handle;
   status = writeCommand(channel, &response, payload, payloadLength);

   if (status != MSGC_STATUS_ERR_TOO_LONG) {
      return status;
   }

   status = MSGC_SendErrorResponse(channel, request, MSGC_ERROR_RESPONSE_TOO_LONG, NULL, 0);

   return (status == MSGC_STATUS_OK) ? MSGC_STATUS_ERR_TOO_LONG : status;
}

MSGC_Status_t MSGC_SendErrorResponse(MSGC_State_t* channel,
                                     const MSGC_Command_t* request,
                                     uint8_t errorCode,
                                     const uint8_t* payload,
                                     uint16_t payloadLength)
{
   MSGC_Command_t response;

   if ((channel == NULL) || (request == NULL) || (errorCode == MSGC_ERROR_NONE)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   response = *request;
   response.isRequest = false;
   response.isError = true;
   response.errorCode = errorCode;
   response.handle = request->handle;

   return writeCommand(channel, &response, payload, payloadLength);
}

MSGC_Status_t MSGC_GetStatistics(const MSGC_State_t* channel, MSGC_Statistics_t* statistics)
{
   MSGC_PORT_DECLARE_CRITICAL();

   if ((channel == NULL) || (statistics == NULL)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   /* Only the service side writes channel->statistics; the critical section makes the copy one snapshot. */
   MSGC_PORT_ENTER_CRITICAL();
   *statistics = channel->statistics;
   MSGC_PORT_EXIT_CRITICAL();

   return MSGC_STATUS_OK;
}

MSGC_Status_t MSGC_GetStreamStatistics(const MSGC_State_t* channel, MSGC_StreamStatistics_t* statistics)
{
   MSGC_PORT_DECLARE_CRITICAL();

   if ((channel == NULL) || (statistics == NULL)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   MSGC_PORT_ENTER_CRITICAL();
   *statistics = channel->critical.streams.statistics;
   MSGC_PORT_EXIT_CRITICAL();

   return MSGC_STATUS_OK;
}
