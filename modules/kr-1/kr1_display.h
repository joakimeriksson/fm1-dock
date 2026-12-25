/* SPDX-License-Identifier: GPL-3.0-only */
/* KR-1's screen: the idle/main rhythm screen, the key detail view,
 * the PRESETS browse overlay and the knob focus view. The display never calls
 * libkrypton. It reads the settings for the selected rhythm and the mixer
 * values and the mailbox snapshot for the playhead, so everything it shows is
 * safe to read from the main loop while render() owns the engine. */
#ifndef KR1_DISPLAY_H
#define KR1_DISPLAY_H

#include <stdint.h>

#include "hb_module.h"
#include "kr1_mailbox.h"
#include "kr1_settings.h"

/* Which knob the focus view is showing, in the knob's own mode. */
enum {
    KR1_FOCUS_NONE = 0,
    KR1_FOCUS_SWING,
    KR1_FOCUS_MASTER,
    KR1_FOCUS_TEMPO
};

/* Transient screen state owned by the module's main loop: a held-key detail
 * view, the PRESETS browse overlay and the knob focus view. None is persisted;
 * the page is a session view and the FX mode lives in the settings record. */
typedef struct kr1_view {
    uint32_t page;                              /* 0 main, 1 VOL 1, 2 VOL 2 */
    uint32_t detail_active;
    uint32_t detail_group;                      /* 0..15 */
    uint32_t presets_active;
    uint32_t presets_index;                     /* 0..47 */
    uint32_t focus_kind;                        /* KR1_FOCUS_* */
    uint32_t variation_buttons;                 /* latched A/B/C mask */
    uint32_t menu_active;                       /* the GLO global/MIDI menu is open */
    uint32_t menu_sel;                          /* 0 MIDI, 1 SYNC, 2 CHANNEL */
    uint32_t save_notice;                       /* show the SAVED feedback note */
} kr1_view_t;

void kr1_display_reset(const hb_host_t *h);
void kr1_display_draw(const kr1_settings_t *s, const kr1_snapshot_t *snap,
                      const kr1_view_t *view, uint32_t full);

#ifdef KR1_TEST
/* Hook for the host-side display tests. */
const char *kr1_focus_label(uint32_t kind, uint32_t i);
#endif

#endif /* KR1_DISPLAY_H */
