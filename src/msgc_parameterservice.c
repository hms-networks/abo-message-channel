/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_parameterservice.c
 * Description: Payloads of the parameter service
 */

#include <stdbool.h>
#include <stddef.h>

#include "msgc/msgc_parameterservice.h"
#include "msgc/msgc_port.h"
#include "msgc_littleendian.h"

/*******************************************************************************
** Constants
*******************************************************************************/
/* Get response entry: Status UINT8 | Reserved UINT8 | Size UINT16 | Value | zero padding to a multiple of 4. */
#define GET_RESPONSE_ENTRY_STATUS_OFFSET   (0u)
#define GET_RESPONSE_ENTRY_RESERVED_OFFSET (1u)
#define GET_RESPONSE_ENTRY_SIZE_OFFSET     (2u)

/* Set request entry: Parameter UINT32 | Size UINT16 | Reserved UINT16 | Value | zero padding to a multiple of 4. */
#define SET_REQUEST_ENTRY_PARAMETER_OFFSET (0u)
#define SET_REQUEST_ENTRY_SIZE_OFFSET      (4u)

/* Set response: Status UINT8 per entry. */
#define SET_RESPONSE_STATUS_SIZE (1u)

#define ALIGNMENT (4u)

/*******************************************************************************
** Private services
*******************************************************************************/
/** @brief Return length rounded up to a multiple of ALIGNMENT. */
static uint32_t getPaddedLength(uint32_t length)
{
   return (length + (ALIGNMENT - 1u)) & ~(uint32_t)(ALIGNMENT - 1u);
}

/** @brief Check whether an entry of a header and a value of valueSize bytes, from offset, is within the payload. */
static bool isEntryWithinPayload(uint16_t payloadLength, uint16_t offset, uint32_t headerSize, uint16_t valueSize)
{
   return ((uint32_t)offset + headerSize + getPaddedLength(valueSize)) <= payloadLength;
}

/*******************************************************************************
** Public services: client, which writes requests and reads responses
*******************************************************************************/
void MSGC_PARAMETERSERVICE_WriteGetRequestParameter(uint8_t* payload, uint16_t index, uint32_t parameter)
{
   msgc_WriteLittleEndian32(&payload[(uint32_t)index * MSGC_PARAMETERSERVICE_PARAMETER_SIZE], parameter);
}

MSGC_Status_t MSGC_PARAMETERSERVICE_ReadGetResponseEntry(const uint8_t* payload,
                                                         uint16_t payloadLength,
                                                         uint16_t offset,
                                                         MSGC_PARAMETERSERVICE_GetResponseEntry_t* entry,
                                                         uint16_t* nextOffset)
{
   uint16_t valueSize;

   if ((payload == NULL) || (entry == NULL) || (nextOffset == NULL)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   if (!isEntryWithinPayload(payloadLength, offset, MSGC_PARAMETERSERVICE_GET_RESPONSE_VALUE_OFFSET, 0u)) {
      return MSGC_STATUS_ERR_INVALID_CONTENT;
   }

   valueSize = msgc_ReadLittleEndian16(&payload[offset + GET_RESPONSE_ENTRY_SIZE_OFFSET]);

   if (!isEntryWithinPayload(payloadLength, offset, MSGC_PARAMETERSERVICE_GET_RESPONSE_VALUE_OFFSET, valueSize)) {
      return MSGC_STATUS_ERR_INVALID_CONTENT;
   }

   entry->status = payload[offset + GET_RESPONSE_ENTRY_STATUS_OFFSET];
   entry->valueSize = valueSize;
   entry->value = &payload[offset + MSGC_PARAMETERSERVICE_GET_RESPONSE_VALUE_OFFSET];
   *nextOffset = (uint16_t)(offset + MSGC_PARAMETERSERVICE_CalculateGetResponseEntrySize(valueSize));

   return MSGC_STATUS_OK;
}

uint32_t MSGC_PARAMETERSERVICE_CalculateSetRequestEntrySize(uint16_t valueSize)
{
   return MSGC_PARAMETERSERVICE_SET_REQUEST_VALUE_OFFSET + getPaddedLength(valueSize);
}

uint32_t MSGC_PARAMETERSERVICE_WriteSetRequestEntry(uint8_t* entry,
                                                    uint32_t parameter,
                                                    const uint8_t* value,
                                                    uint16_t valueSize)
{
   uint32_t entrySize = MSGC_PARAMETERSERVICE_CalculateSetRequestEntrySize(valueSize);

   MSGC_PORT_SET_MEMORY(entry, 0, entrySize);
   msgc_WriteLittleEndian32(&entry[SET_REQUEST_ENTRY_PARAMETER_OFFSET], parameter);
   msgc_WriteLittleEndian16(&entry[SET_REQUEST_ENTRY_SIZE_OFFSET], valueSize);
   if ((value != NULL) && (valueSize > 0u)) {
      MSGC_PORT_COPY_MEMORY(&entry[MSGC_PARAMETERSERVICE_SET_REQUEST_VALUE_OFFSET], value, valueSize);
   }

   return entrySize;
}

/*******************************************************************************
** Public services: server, which reads requests and writes responses
*******************************************************************************/
MSGC_Status_t MSGC_PARAMETERSERVICE_CountGetRequestParameters(const uint8_t* payload,
                                                              uint16_t payloadLength,
                                                              uint16_t* count)
{
   if (((payload == NULL) && (payloadLength > 0u)) || (count == NULL)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   if ((payloadLength == 0u) || ((payloadLength % MSGC_PARAMETERSERVICE_PARAMETER_SIZE) != 0u)) {
      return MSGC_STATUS_ERR_INVALID_CONTENT;
   }

   *count = (uint16_t)(payloadLength / MSGC_PARAMETERSERVICE_PARAMETER_SIZE);

   return MSGC_STATUS_OK;
}

uint32_t MSGC_PARAMETERSERVICE_ReadGetRequestParameter(const uint8_t* payload, uint16_t index)
{
   return msgc_ReadLittleEndian32(&payload[(uint32_t)index * MSGC_PARAMETERSERVICE_PARAMETER_SIZE]);
}

uint32_t MSGC_PARAMETERSERVICE_CalculateGetResponseEntrySize(uint16_t valueSize)
{
   return MSGC_PARAMETERSERVICE_GET_RESPONSE_VALUE_OFFSET + getPaddedLength(valueSize);
}

uint32_t MSGC_PARAMETERSERVICE_WriteGetResponseEntry(uint8_t* entry, uint8_t status, uint16_t valueSize)
{
   uint32_t entrySize = MSGC_PARAMETERSERVICE_CalculateGetResponseEntrySize(valueSize);
   uint32_t valueEnd = MSGC_PARAMETERSERVICE_GET_RESPONSE_VALUE_OFFSET + valueSize;

   entry[GET_RESPONSE_ENTRY_STATUS_OFFSET] = status;
   entry[GET_RESPONSE_ENTRY_RESERVED_OFFSET] = 0u;
   msgc_WriteLittleEndian16(&entry[GET_RESPONSE_ENTRY_SIZE_OFFSET], valueSize);
   MSGC_PORT_SET_MEMORY(&entry[valueEnd], 0, entrySize - valueEnd);

   return entrySize;
}

MSGC_Status_t MSGC_PARAMETERSERVICE_CountSetRequestEntries(const uint8_t* payload,
                                                           uint16_t payloadLength,
                                                           uint16_t* count)
{
   MSGC_PARAMETERSERVICE_SetRequestEntry_t entry;
   uint16_t offset = 0u;
   uint16_t entries = 0u;

   if (((payload == NULL) && (payloadLength > 0u)) || (count == NULL)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   if (payloadLength == 0u) {
      return MSGC_STATUS_ERR_INVALID_CONTENT;
   }

   while (offset < payloadLength) {
      if (MSGC_PARAMETERSERVICE_ReadSetRequestEntry(payload, payloadLength, offset, &entry, &offset) !=
          MSGC_STATUS_OK) {
         return MSGC_STATUS_ERR_INVALID_CONTENT;
      }

      entries++;
   }

   *count = entries;

   return MSGC_STATUS_OK;
}

MSGC_Status_t MSGC_PARAMETERSERVICE_ReadSetRequestEntry(const uint8_t* payload,
                                                        uint16_t payloadLength,
                                                        uint16_t offset,
                                                        MSGC_PARAMETERSERVICE_SetRequestEntry_t* entry,
                                                        uint16_t* nextOffset)
{
   uint16_t valueSize;

   if ((payload == NULL) || (entry == NULL) || (nextOffset == NULL)) {
      return MSGC_STATUS_ERR_INVALID_PARAM;
   }

   if (!isEntryWithinPayload(payloadLength, offset, MSGC_PARAMETERSERVICE_SET_REQUEST_VALUE_OFFSET, 0u)) {
      return MSGC_STATUS_ERR_INVALID_CONTENT;
   }

   valueSize = msgc_ReadLittleEndian16(&payload[offset + SET_REQUEST_ENTRY_SIZE_OFFSET]);

   if (!isEntryWithinPayload(payloadLength, offset, MSGC_PARAMETERSERVICE_SET_REQUEST_VALUE_OFFSET, valueSize)) {
      return MSGC_STATUS_ERR_INVALID_CONTENT;
   }

   entry->parameter = msgc_ReadLittleEndian32(&payload[offset + SET_REQUEST_ENTRY_PARAMETER_OFFSET]);
   entry->valueSize = valueSize;
   entry->value = &payload[offset + MSGC_PARAMETERSERVICE_SET_REQUEST_VALUE_OFFSET];
   *nextOffset = (uint16_t)(offset + MSGC_PARAMETERSERVICE_CalculateSetRequestEntrySize(valueSize));

   return MSGC_STATUS_OK;
}

uint32_t MSGC_PARAMETERSERVICE_CalculateSetResponseSize(uint16_t count)
{
   return (uint32_t)count * SET_RESPONSE_STATUS_SIZE;
}
