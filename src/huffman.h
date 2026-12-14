// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include "bitstream.h"

bool HuffmanDecode2(uint32_t TableNum, int * px, int * py, bitstream & br);
bool HuffmanDecode4(uint32_t TableNum, int * px, int * py, int * pv, int * pw, bitstream & br);

bool HuffmanDecode4_32(int * pv, int * pw, int * px, int * py, bitstream & br);
bool HuffmanDecode4_33(int * pv, int * pw, int * px, int * py, bitstream & br);