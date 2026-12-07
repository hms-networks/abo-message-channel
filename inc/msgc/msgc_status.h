/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_status.h
 * Description: Status codes returned by the library
 */

#ifndef MSGC_STATUS_H
#define MSGC_STATUS_H

/*******************************************************************************
** Public types
*******************************************************************************/
/** @brief Status codes returned by the library. */
typedef enum MSGC_Status
{
   MSGC_STATUS_OK = 0,                  /**< Operation succeeded. */
   MSGC_STATUS_ERR_INVALID_PARAM = 1,   /**< An argument breaks the function's contract. */
   MSGC_STATUS_ERR_INVALID_STATE = 2,   /**< Not allowed in the current state. */
   MSGC_STATUS_ERR_NO_SPACE = 3,        /**< The data does not fit; nothing was written. */
   MSGC_STATUS_ERR_INVALID_CONTENT = 4, /**< Received content breaks the protocol. */
   MSGC_STATUS_ERR_NOT_OPEN = 5,        /**< The peer has given no initial credit for the stream. */
   MSGC_STATUS_ERR_ERROR_STATE = 6,     /**< The channel is in the error state, which only a reset leaves. */
   MSGC_STATUS_ERR_TOO_LONG = 7,        /**< The message is longer than the peer's initial credit for the stream. */
} MSGC_Status_t;

#endif
