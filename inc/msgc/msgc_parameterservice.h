/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_parameterservice.h
 * Description: Payloads of the parameter service
 *
 * Reads and writes the payloads of Get and Set. Knows nothing of the
 * parameters: a value is copied as bytes, in the parameter's own byte order.
 * Each entry starts on a 4-byte boundary of the payload.
 */

#ifndef MSGC_PARAMETERSERVICE_H
#define MSGC_PARAMETERSERVICE_H

#include <stdint.h>

#include "msgc/msgc_status.h"

#ifdef __cplusplus
extern "C"
{
#endif

/*******************************************************************************
** Constants
*******************************************************************************/
/** @brief Service number of the parameter service. */
#define MSGC_PARAMETERSERVICE_SERVICE (1u)

/** @brief Commands. */
#define MSGC_PARAMETERSERVICE_COMMAND_GET (0x01u)
#define MSGC_PARAMETERSERVICE_COMMAND_SET (0x02u)

/** @brief Status of one parameter. A receiver handles a status it does not know as ERROR_OTHER. */
#define MSGC_PARAMETERSERVICE_STATUS_OK             (0x00u)
#define MSGC_PARAMETERSERVICE_STATUS_NOT_FOUND      (0x01u)
#define MSGC_PARAMETERSERVICE_STATUS_ACCESS_DENIED  (0x02u)
#define MSGC_PARAMETERSERVICE_STATUS_REQUESTER_OWNS (0x03u)
#define MSGC_PARAMETERSERVICE_STATUS_INVALID_SIZE   (0x04u)
#define MSGC_PARAMETERSERVICE_STATUS_BELOW_MIN      (0x05u)
#define MSGC_PARAMETERSERVICE_STATUS_ABOVE_MAX      (0x06u)
#define MSGC_PARAMETERSERVICE_STATUS_INVALID_VALUE  (0x07u)
#define MSGC_PARAMETERSERVICE_STATUS_STATE_CONFLICT (0x08u)
#define MSGC_PARAMETERSERVICE_STATUS_ERROR_OTHER    (0xFFu)

/** @brief Size of a PARAMETER# in a Get request. */
#define MSGC_PARAMETERSERVICE_PARAMETER_SIZE (4u)

/** @brief Offset of the value in an entry of a Get response and of a Set request. */
#define MSGC_PARAMETERSERVICE_GET_RESPONSE_VALUE_OFFSET (4u)
#define MSGC_PARAMETERSERVICE_SET_REQUEST_VALUE_OFFSET  (8u)

/*******************************************************************************
** Public types
*******************************************************************************/
/** @brief One entry of a Get response. */
typedef struct MSGC_PARAMETERSERVICE_GetResponseEntry
{
   uint8_t status;
   uint16_t valueSize;   /**< The sender writes 0 when status is not OK. */
   const uint8_t* value; /**< In the payload. */
} MSGC_PARAMETERSERVICE_GetResponseEntry_t;

/** @brief One entry of a Set request. */
typedef struct MSGC_PARAMETERSERVICE_SetRequestEntry
{
   uint32_t parameter;
   uint16_t valueSize;
   const uint8_t* value; /**< In the payload. */
} MSGC_PARAMETERSERVICE_SetRequestEntry_t;

/*******************************************************************************
** Public services: client, which writes requests and reads responses
*******************************************************************************/
/** @brief Write a parameter of a Get request.
 *
 *  @param[out] payload The request payload.
 *  @param[in] index Index of the parameter, from 0.
 *  @param[in] parameter The PARAMETER#.
 */
void MSGC_PARAMETERSERVICE_WriteGetRequestParameter(uint8_t* payload, uint16_t index, uint32_t parameter);

/** @brief Read the Get response entry at an offset.
 *
 *  @param[in] payload The response payload.
 *  @param[in] payloadLength Payload length.
 *  @param[in] offset Offset of the entry: 0 for the first, then the returned next offset.
 *  @param[out] entry The entry.
 *  @param[out] nextOffset Offset of the next entry.
 *
 *  @return ::MSGC_STATUS_ERR_INVALID_PARAM for a NULL pointer, ::MSGC_STATUS_ERR_INVALID_CONTENT when the entry does
 *          not fit the payload, else ::MSGC_STATUS_OK.
 */
MSGC_Status_t MSGC_PARAMETERSERVICE_ReadGetResponseEntry(const uint8_t* payload,
                                                         uint16_t payloadLength,
                                                         uint16_t offset,
                                                         MSGC_PARAMETERSERVICE_GetResponseEntry_t* entry,
                                                         uint16_t* nextOffset);

/** @brief Calculate the size of a Set request entry.
 *
 *  @param[in] valueSize Size of the value.
 *
 *  @return Size of the entry, with the value padded to a 4-byte boundary.
 */
uint32_t MSGC_PARAMETERSERVICE_CalculateSetRequestEntrySize(uint16_t valueSize);

/** @brief Write a Set request entry.
 *
 *  @param[out] entry The entry, MSGC_PARAMETERSERVICE_CalculateSetRequestEntrySize() bytes.
 *  @param[in] parameter The parameter.
 *  @param[in] value The value; NULL for zeros, for a caller that writes the value itself.
 *  @param[in] valueSize Size of the value.
 *
 *  @return Size of the entry.
 */
uint32_t MSGC_PARAMETERSERVICE_WriteSetRequestEntry(uint8_t* entry,
                                                    uint32_t parameter,
                                                    const uint8_t* value,
                                                    uint16_t valueSize);

/*******************************************************************************
** Public services: server, which reads requests and writes responses
*******************************************************************************/
/** @brief Count the parameters of a Get request.
 *
 *  @param[in] payload The request payload.
 *  @param[in] payloadLength Payload length.
 *  @param[out] count Number of parameters.
 *
 *  @return ::MSGC_STATUS_ERR_INVALID_PARAM for a NULL pointer, ::MSGC_STATUS_ERR_INVALID_CONTENT for an empty list or
 *          a length that is not a multiple of 4, else ::MSGC_STATUS_OK.
 */
MSGC_Status_t MSGC_PARAMETERSERVICE_CountGetRequestParameters(const uint8_t* payload,
                                                              uint16_t payloadLength,
                                                              uint16_t* count);

/** @brief Read a parameter of a Get request.
 *
 *  @param[in] payload The request payload.
 *  @param[in] index Index of the parameter, below the count from MSGC_PARAMETERSERVICE_CountGetRequestParameters().
 *
 *  @return The PARAMETER#.
 */
uint32_t MSGC_PARAMETERSERVICE_ReadGetRequestParameter(const uint8_t* payload, uint16_t index);

/** @brief Calculate the size of a Get response entry.
 *
 *  @param[in] valueSize Size of the value, 0 when status is not OK.
 *
 *  @return Size of the entry, with the value padded to a 4-byte boundary.
 */
uint32_t MSGC_PARAMETERSERVICE_CalculateGetResponseEntrySize(uint16_t valueSize);

/** @brief Write the header and padding of a Get response entry.
 *
 *  The caller writes the value at entry + ::MSGC_PARAMETERSERVICE_GET_RESPONSE_VALUE_OFFSET, before or after this call.
 *
 *  @param[out] entry The entry, MSGC_PARAMETERSERVICE_CalculateGetResponseEntrySize() bytes.
 *  @param[in] status Status of the parameter.
 *  @param[in] valueSize Size of the value, 0 when status is not OK.
 *
 *  @return Size of the entry.
 */
uint32_t MSGC_PARAMETERSERVICE_WriteGetResponseEntry(uint8_t* entry, uint8_t status, uint16_t valueSize);

/** @brief Count the entries of a Set request.
 *
 *  @param[in] payload The request payload.
 *  @param[in] payloadLength Payload length.
 *  @param[out] count Number of entries.
 *
 *  @return ::MSGC_STATUS_ERR_INVALID_PARAM for a NULL pointer, ::MSGC_STATUS_ERR_INVALID_CONTENT for an empty list or
 *          one whose length does not match its entries, else ::MSGC_STATUS_OK.
 */
MSGC_Status_t MSGC_PARAMETERSERVICE_CountSetRequestEntries(const uint8_t* payload,
                                                           uint16_t payloadLength,
                                                           uint16_t* count);

/** @brief Read the Set request entry at an offset.
 *
 *  @param[in] payload The request payload.
 *  @param[in] payloadLength Payload length.
 *  @param[in] offset Offset of the entry: 0 for the first, then the returned next offset.
 *  @param[out] entry The entry.
 *  @param[out] nextOffset Offset of the next entry.
 *
 *  @return ::MSGC_STATUS_ERR_INVALID_PARAM for a NULL pointer, ::MSGC_STATUS_ERR_INVALID_CONTENT when the entry does
 *          not fit the payload, else ::MSGC_STATUS_OK.
 */
MSGC_Status_t MSGC_PARAMETERSERVICE_ReadSetRequestEntry(const uint8_t* payload,
                                                        uint16_t payloadLength,
                                                        uint16_t offset,
                                                        MSGC_PARAMETERSERVICE_SetRequestEntry_t* entry,
                                                        uint16_t* nextOffset);

/** @brief Calculate the size of a Set response.
 *
 *  @param[in] count Number of entries in the Set request.
 *
 *  @return Size of the response, one status byte per entry.
 */
uint32_t MSGC_PARAMETERSERVICE_CalculateSetResponseSize(uint16_t count);

#ifdef __cplusplus
}
#endif

#endif
