/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * EDIDs for fake monitors on real connectors: ordinary ones and the odd
 * ones monitors and TVs really send.
 */

#ifndef POLO_HW_EDID_H
#define POLO_HW_EDID_H

#include <stddef.h>
#include <stdint.h>

enum hw_edid_kind {
	HW_EDID_1080P,
	HW_EDID_4K,
	HW_EDID_OVER_TMDS,
	HW_EDID_VGA_ONLY,
	HW_EDID_NO_PREFERRED,
	HW_EDID_INTERLACED,
	HW_EDID_FILM,
	HW_EDID_NTSC,
	HW_EDID_120HZ,
	HW_EDID_HDR_420,
	HW_EDID_NO_SIZE,
	HW_EDID_TINY,
	HW_EDID_TV_MANY_MODES,
	HW_EDID_KINDS
};

const char *
hw_edid_name(enum hw_edid_kind kind);

/* Fills edid (room for 256 bytes) and returns its length, 128 or 256. */
size_t
hw_edid_build(enum hw_edid_kind kind, uint32_t serial, uint8_t *edid);

#endif
