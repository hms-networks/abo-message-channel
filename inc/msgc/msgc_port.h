/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_port.h
 * Description: What the library takes from the platform
 *
 * The library requires C99 (stdint.h, stdbool.h) and an 8-bit char, for
 * uint8_t.
 *
 * Each MSGC_PORT_ macro has a default in standard C. A project replaces any of
 * them by defining it in its own header, named by MSGC_PORT_CONFIG_FILE:
 *
 *    #define MSGC_PORT_CONFIG_FILE "myport.h"
 *
 * in a header included before msgc_port.h or on the command line, and in myport.h:
 *
 *    #define MSGC_PORT_COPY_MEMORY(d, s, n) MyCopy(d, s, n)
 */

#ifndef MSGC_PORT_H
#define MSGC_PORT_H

#ifdef MSGC_PORT_CONFIG_FILE
#include MSGC_PORT_CONFIG_FILE
#endif

#include <stddef.h>
#include <stdint.h>

/*******************************************************************************
** Port macros
*******************************************************************************/
/** @brief Continue a CRC-16/CCITT-FALSE over data: polynomial 0x1021, not reflected, start value 0xFFFF. */
#ifndef MSGC_PORT_CALCULATE_CRC16
#define MSGC_PORT_DEFAULT_CRC16
#define MSGC_PORT_CALCULATE_CRC16(crc, data, length) MSGC_PORT_CalculateCrc16((crc), (data), (length))
#endif

/** @brief Copy memory, as memcpy(). */
#ifndef MSGC_PORT_COPY_MEMORY
#include <string.h>
#define MSGC_PORT_COPY_MEMORY(destination, source, length) memcpy((destination), (source), (length))
#endif

/** @brief Set memory, as memset(). */
#ifndef MSGC_PORT_SET_MEMORY
#include <string.h>
#define MSGC_PORT_SET_MEMORY(destination, value, length) memset((destination), (value), (length))
#endif

/** @brief Critical section for when calls to the library are made from more than one task.
 *
 *  MSGC_PORT_DECLARE_CRITICAL() declares what it needs, such as a saved interrupt state, at the start of a function.
 *  MSGC_PORT_ENTER_CRITICAL() and MSGC_PORT_EXIT_CRITICAL() enclose short sections that call nothing outside the
 *  library; a mutex also works when neither side runs in an interrupt. Leave all three empty when every call to the
 *  library is made from one task.
 */
#ifndef MSGC_PORT_DECLARE_CRITICAL
#define MSGC_PORT_DECLARE_CRITICAL()
#endif

#ifndef MSGC_PORT_ENTER_CRITICAL
#define MSGC_PORT_ENTER_CRITICAL()
#endif

#ifndef MSGC_PORT_EXIT_CRITICAL
#define MSGC_PORT_EXIT_CRITICAL()
#endif

/** @brief Largest window a link can be initialised with, 1 to 63 data segments. Each link holds 8 bytes per segment
 *         of it.
 */
#ifndef MSGC_PORT_WINDOW_SEGMENTS_MAX
#define MSGC_PORT_WINDOW_SEGMENTS_MAX (63u)
#endif

#if (MSGC_PORT_WINDOW_SEGMENTS_MAX < 1) || (MSGC_PORT_WINDOW_SEGMENTS_MAX > 63)
#error "MSGC_PORT_WINDOW_SEGMENTS_MAX must be 1 to 63"
#endif

/** @brief Highest stream number a link uses, 1 to 15. Each link holds 40 bytes, on a 32-bit CPU, for each stream
 *         number up to it, the control stream 0 included. A stream above it has no buffers.
 */
#ifndef MSGC_PORT_STREAM_NUMBER_MAX
#define MSGC_PORT_STREAM_NUMBER_MAX (15u)
#endif

#if (MSGC_PORT_STREAM_NUMBER_MAX < 1) || (MSGC_PORT_STREAM_NUMBER_MAX > 15)
#error "MSGC_PORT_STREAM_NUMBER_MAX must be 1 to 15"
#endif

/** @brief Add to a counter that another task may read.
 *
 *  Define with a critical section where a 32-bit store is more than one access.
 */
#ifndef MSGC_PORT_COUNTER_ADD
#define MSGC_PORT_COUNTER_ADD(counter, amount) ((counter) += (amount))
#endif

/*******************************************************************************
** Default implementations
*******************************************************************************/
#ifdef MSGC_PORT_DEFAULT_CRC16
/** @brief Continue a CRC-16/CCITT-FALSE over data, bit by bit.
 *
 *  @param[in] crc 0xFFFF to start, else the result for the preceding data.
 *  @param[in] data The data.
 *  @param[in] length Number of bytes.
 *
 *  @return The CRC.
 */
#ifdef __cplusplus
extern "C"
{
#endif
uint16_t MSGC_PORT_CalculateCrc16(uint16_t crc, const uint8_t* data, uint16_t length);
#ifdef __cplusplus
}
#endif
#endif

#endif
