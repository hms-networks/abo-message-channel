/*
 * SPDX-License-Identifier: LicenseRef-HMS-INT-4-Clause-1.0
 * Copyright (c) 2026 HMS Industrial Networks AB
 *
 * This file is part of the HMS Anybus ONE SDK and must only be used with
 * HMS products. See the LICENSE file in the root of the SDK for full
 * license terms.
 *
 * File:        msgc_arithmetic.h
 * Description: Integer arithmetic. Internal to the library.
 */

#ifndef MSGC_ARITHMETIC_H
#define MSGC_ARITHMETIC_H

#include <stdint.h>

/** @brief Divide, rounding up; cannot overflow. */
uint32_t msgc_DivCeil(uint32_t numerator, uint32_t denominator);

#endif
