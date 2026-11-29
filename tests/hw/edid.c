/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "edid.h"

#include <stdio.h>
#include <string.h>

struct timing {
	int clock_khz;
	int hact, hblank, hfront, hsync;
	int vact, vblank, vfront, vsync;
	int interlaced;
};

static const struct timing t1080p = { 148500, 1920, 280, 88, 44, 1080, 45, 4, 5, 0 };
static const struct timing t1080p_ntsc = { 148352, 1920, 280, 88, 44, 1080, 45, 4, 5, 0 };
static const struct timing t1080p_film = { 74176, 1920, 830, 638, 44, 1080, 45, 4, 5, 0 };
static const struct timing t1080i = { 74250, 1920, 280, 88, 44, 540, 22, 2, 5, 1 };
static const struct timing t1080p120 = { 288768, 1920, 160, 48, 32, 1080, 77, 3, 5, 0 };
static const struct timing t720p = { 74250, 1280, 370, 110, 40, 720, 30, 5, 5, 0 };
static const struct timing t480p = { 25175, 640, 160, 16, 96, 480, 45, 10, 2, 0 };
static const struct timing t4k30 = { 297000, 3840, 560, 176, 88, 2160, 90, 8, 10, 0 };
static const struct timing t4k60 = { 594000, 3840, 560, 176, 88, 2160, 90, 8, 10, 0 };

static const char *const names[HW_EDID_KINDS] = {
	"1080p", "4k30", "over-tmds", "vga-only", "no-preferred",
	"interlaced", "film", "ntsc", "120hz", "hdr-420",
	"no-size", "tiny", "tv-many-modes",
};

const char *
hw_edid_name(enum hw_edid_kind kind)
{
	return kind < HW_EDID_KINDS ? names[kind] : "?";
}

static void
detailed(uint8_t *d, const struct timing *t, int width_mm, int height_mm)
{
	int clock = t->clock_khz / 10;

	d[0] = clock & 0xff;
	d[1] = clock >> 8 & 0xff;
	d[2] = t->hact & 0xff;
	d[3] = t->hblank & 0xff;
	d[4] = (uint8_t)((t->hact >> 8) << 4 | (t->hblank >> 8));
	d[5] = t->vact & 0xff;
	d[6] = t->vblank & 0xff;
	d[7] = (uint8_t)((t->vact >> 8) << 4 | (t->vblank >> 8));
	d[8] = t->hfront & 0xff;
	d[9] = t->hsync & 0xff;
	d[10] = (uint8_t)((t->vfront & 0xf) << 4 | (t->vsync & 0xf));
	d[11] = (uint8_t)((t->hfront >> 8) << 6 | (t->hsync >> 8) << 4 |
			  (t->vfront >> 4) << 2 | (t->vsync >> 4));
	d[12] = width_mm & 0xff;
	d[13] = height_mm & 0xff;
	d[14] = (uint8_t)((width_mm >> 8) << 4 | (height_mm >> 8));
	d[17] = (uint8_t)(0x1e | (t->interlaced ? 0x80 : 0));
}

static void
text(uint8_t *d, uint8_t tag, const char *s)
{
	size_t n = strlen(s);

	memset(d, 0, 18);
	d[3] = tag;
	memset(d + 5, ' ', 13);
	if (n > 12)
		n = 12;
	memcpy(d + 5, s, n);
	d[5 + n] = '\n';
}

static void
checksum(uint8_t *block)
{
	uint8_t sum = 0;

	for (int i = 0; i < 127; i++)
		sum += block[i];
	block[127] = (uint8_t)(256 - sum);
}

static size_t
data_block(uint8_t *p, int tag, const uint8_t *payload, size_t n)
{
	p[0] = (uint8_t)(tag << 5 | n);
	memcpy(p + 1, payload, n);
	return n + 1;
}

static void
cta(uint8_t *b, enum hw_edid_kind kind)
{
	uint8_t *p = b + 4;

	memset(b, 0, 128);
	b[0] = 0x02;
	b[1] = 0x03;
	b[3] = 0x30;
	if (kind == HW_EDID_OVER_TMDS) {
		static const uint8_t vsdb[] = { 0x03, 0x0c, 0x00, 0x10, 0x00, 0x00, 165 / 5 };

		p += data_block(p, 3, vsdb, sizeof vsdb);
	} else if (kind == HW_EDID_HDR_420) {
		static const uint8_t vics[] = { 16, 4, 97 };
		static const uint8_t vsdb[] = { 0x03, 0x0c, 0x00, 0x10, 0x00, 0x00, 340 / 5 };
		static const uint8_t y420[] = { 0x0e, 97 };
		static const uint8_t hdr[] = { 0x06, 0x05, 0x01, 0x5a, 0x40, 0x10 };
		static const uint8_t colorimetry[] = { 0x05, 0xc0, 0x00 };

		p += data_block(p, 2, vics, sizeof vics);
		p += data_block(p, 3, vsdb, sizeof vsdb);
		p += data_block(p, 7, y420, sizeof y420);
		p += data_block(p, 7, hdr, sizeof hdr);
		p += data_block(p, 7, colorimetry, sizeof colorimetry);
	} else if (kind == HW_EDID_TV_MANY_MODES) {
		uint8_t vics[31];
		static const uint8_t vsdb[] = { 0x03, 0x0c, 0x00, 0x10, 0x00, 0x00, 300 / 5 };

		for (int i = 0; i < 31; i++)
			vics[i] = (uint8_t)(i + 1);
		vics[15] |= 0x80;
		p += data_block(p, 2, vics, sizeof vics);
		p += data_block(p, 3, vsdb, sizeof vsdb);
	}
	b[2] = (uint8_t)(p - b);
	checksum(b);
}

size_t
hw_edid_build(enum hw_edid_kind kind, uint32_t serial, uint8_t *edid)
{
	const char *v = "PHW";
	uint16_t id = (uint16_t)((v[0] - '@') << 10 | (v[1] - '@') << 5 | (v[2] - '@'));
	int width_mm = 527, height_mm = 296;
	const struct timing *first = &t1080p, *second = NULL;
	int extension = 0;
	char name[16];

	switch (kind) {
	case HW_EDID_4K:
		first = &t4k30;
		second = &t1080p;
		width_mm = 600;
		height_mm = 340;
		break;
	case HW_EDID_OVER_TMDS:
		first = &t4k60;
		extension = 1;
		break;
	case HW_EDID_VGA_ONLY:
		first = &t480p;
		width_mm = 304;
		height_mm = 228;
		break;
	case HW_EDID_NO_PREFERRED:
		first = &t720p;
		second = &t1080p;
		break;
	case HW_EDID_INTERLACED:
		first = &t1080i;
		break;
	case HW_EDID_FILM:
		first = &t1080p_film;
		second = &t1080p;
		break;
	case HW_EDID_NTSC:
		first = &t1080p_ntsc;
		break;
	case HW_EDID_120HZ:
		first = &t1080p120;
		second = &t1080p;
		break;
	case HW_EDID_HDR_420:
		extension = 1;
		break;
	case HW_EDID_NO_SIZE:
		width_mm = 0;
		height_mm = 0;
		break;
	case HW_EDID_TINY:
		width_mm = 10;
		height_mm = 6;
		break;
	case HW_EDID_TV_MANY_MODES:
		width_mm = 1600;
		height_mm = 900;
		extension = 1;
		break;
	default:
		break;
	}

	memset(edid, 0, 256);
	memcpy(edid, "\x00\xff\xff\xff\xff\xff\xff\x00", 8);
	edid[8] = id >> 8;
	edid[9] = id & 0xff;
	edid[10] = (uint8_t)kind;
	edid[12] = serial & 0xff;
	edid[13] = serial >> 8 & 0xff;
	edid[14] = serial >> 16 & 0xff;
	edid[15] = serial >> 24 & 0xff;
	edid[16] = 1;
	edid[17] = 34;
	edid[18] = 1;
	edid[19] = kind == HW_EDID_NO_PREFERRED ? 3 : 4;
	edid[20] = 0xa5;
	edid[21] = (uint8_t)(kind == HW_EDID_TINY ? 1 : (width_mm + 5) / 10);
	edid[22] = (uint8_t)(kind == HW_EDID_TINY ? 1 : (height_mm + 5) / 10);
	edid[23] = 120;
	edid[24] = kind == HW_EDID_NO_PREFERRED ? 0x04 : 0x06;
	if (kind == HW_EDID_VGA_ONLY)
		edid[35] = 0x20;
	for (int i = 38; i < 54; i++)
		edid[i] = 0x01;
	detailed(edid + 54, first, width_mm, height_mm);
	if (second)
		detailed(edid + 72, second, width_mm, height_mm);
	else
		text(edid + 72, 0xfe, "polo hw");
	snprintf(name, sizeof name, "hw %s", hw_edid_name(kind));
	text(edid + 90, 0xfc, name);
	text(edid + 108, 0x10, "");
	edid[126] = (uint8_t)extension;
	checksum(edid);
	if (!extension)
		return 128;
	cta(edid + 128, kind);
	return 256;
}
