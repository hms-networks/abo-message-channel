/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_messagelayer.h
 * Description: Message layer: the wire format of messages, and the error state
 *              of the channel. Its public functions are in msgc.h.
 */

#ifndef MSGC_MESSAGELAYER_H
#define MSGC_MESSAGELAYER_H

#include <stdbool.h>
#include <stdint.h>

#include "msgc/msgc.h"
#include "msgc/msgc_status.h"

/*******************************************************************************
** Constants
*******************************************************************************/
/** @brief Size of the message header. */
#define MSGC_MESSAGE_HEADER_SIZE (2u)

/** @brief Size of the message header and the command header. The payload starts here. */
#define MSGC_MESSAGE_COMMAND_HEADER_SIZE (8u)

/** @brief Maximum body length. */
#define MSGC_MESSAGE_SIZE_MAX (16383u)

/** @brief Command field bits. */
#define MSGC_MESSAGE_COMMAND_E (0x80u)
#define MSGC_MESSAGE_COMMAND_C (0x40u)
#define MSGC_MESSAGE_CODE_MASK (0x3Fu)

/*******************************************************************************
** Services
*******************************************************************************/
/** @brief Put the channel in the error state, on invalid content found by the link side.
 *
 *  MSGC_Process() then processes nothing, and nothing more can be sent.
 *
 *  @param[in,out] channel The channel.
 *
 *  @return ::MSGC_Status_t indicating success or failure.
 */
MSGC_Status_t msgc_MessageEnterError(MSGC_State_t* channel);

/** @brief Check whether the channel is in the error state.
 *
 *  The link side calls it in its own task, and puts the transport layer in the error state when it returns true.
 *
 *  @param[in] channel The channel.
 *
 *  @return true in the error state.
 */
bool msgc_MessageIsInError(const MSGC_State_t* channel);

#endif
