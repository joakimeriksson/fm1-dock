/* SPDX-License-Identifier: GPL-3.0-only */
/* The generated RGB565 bitmaps, kept behind small accessors so the module can
 * refer to them without exposing the arrays. */
#include <stdint.h>

#include "kr1_assets.h"
#include "kr_notes.h"

const uint16_t *kr1_note_straight(uint32_t *w, uint32_t *h)
{
    *w = KR_NOTE_STRAIGHT_W;
    *h = KR_NOTE_STRAIGHT_H;
    return kr_note_straight;
}

const uint16_t *kr1_note_swung(uint32_t *w, uint32_t *h)
{
    *w = KR_NOTE_SWUNG_W;
    *h = KR_NOTE_SWUNG_H;
    return kr_note_swung;
}
