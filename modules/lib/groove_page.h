/* SPDX-License-Identifier: GPL-3.0-only */
/* The groove's page (groove_page.c): scenes played live. For a module with groove.c, as tracker.h's tr_ui / tr_draw.
 *
 *   PRESETS (K4)   the scene shown; looping scenes, it is the next to play
 *   SELECT (K2)    the track (its part: the keys)     ALGORITHM (K3)  the tempo
 *   KNOB1 (K5)     its note clip in this scene        KNOB2 (K6)      its FX clip
 *   KNOB3 (K7)     its transpose in this scene        KNOB4 (K8)      the live transpose, every track but the drums
 *   PLAY           play / stop                        SEQ             the song, or scenes round and round
 *   GLO (GLOBE)    this scene next                    ARP             the track muted / back
 *   FX             the scene copied to a free one     ENV (CHORD)     the scene added to the song's end
 *   EDIT (PARA)    no live transpose, no mutes        SAVE (BT)       the song to flash
 * A clip is only picked here, never written: what a scene shares with another stays as it is. */
#ifndef GROOVE_PAGE_H
#define GROOVE_PAGE_H
#include "groove.h"
extern uint8_t gp_tr;                           /* the track the page is on */
void gp_init(const hb_host_t *h, const tr_cb_t *cb, const uint8_t *ch);   /* gr_init too; ch 0xFF: no part on the track */
void gp_ui(uint32_t ev, int32_t arg);
void gp_draw(uint32_t full);
uint32_t gp_buttons(uint32_t *lit);             /* as tr_buttons */
#endif
