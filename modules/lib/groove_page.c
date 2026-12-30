/* SPDX-License-Identifier: GPL-3.0-only */
/* The groove's page (groove_page.h). The main loop's only: it changes a scene a byte at a time, which the audio
 * interrupt reads at the next row. */
#include "groove_page.h"

#define S gr_song
#define NONE 0xFFu
#define C_BG 0x0000u
#define C_WHITE 0xFFFFu
#define C_DIM HB_RGB(110, 110, 120)
#define C_OFF HB_RGB(40, 40, 48)
#define C_HI HB_RGB(44, 40, 72)
#define C_RUN HB_RGB(110, 220, 120)
#define C_WAIT HB_RGB(255, 210, 80)
static const uint16_t COL[5] = {HB_RGB(255, 200, 40), HB_RGB(240, 150, 90), HB_RGB(110, 170, 240), HB_RGB(110, 210, 140),
                                HB_RGB(190, 150, 240)};
static const hb_host_t *H;
static const tr_cb_t *CB;
static uint8_t has[GR_TRACKS];
uint8_t gp_tr;
static uint8_t scene, song_mode, mutes;
static int32_t live;
static const char *say;
static uint32_t say_t, key_top, key_row[GR_TRACKS], key_foot;

static int32_t clampi(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }
static uint32_t mix(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }
static char *put(char *o, const char *s) { while (*s) *o++ = *s++; *o = 0; return o; }
static char *num(char *o, int32_t v, uint32_t sign)
{
    char b[4];
    uint32_t n = 0, u = (uint32_t)(v < 0 ? -v : v);
    if (v < 0) *o++ = '-'; else if (sign && v) *o++ = '+';
    do { b[n++] = (char)('0' + u % 10u); u /= 10u; } while (u && n < 4u);
    while (n) *o++ = b[--n];
    *o = 0;
    return o;
}
static void say_it(const char *s) { say = s; say_t = H->ms() | 1u; }

/* which ids are note clips and which FX clips: as the scenes use them */
static uint32_t used_as(uint32_t id, uint32_t fx)
{
    for (uint32_t i = 0; i < GR_SCENES; i++)
        for (uint32_t t = 0; t < GR_TRACKS; t++)
            if ((fx ? S.scene[i].fx[t] : S.scene[i].note[t]) == id) return 1;
    return 0;
}
static uint32_t drums_use(uint32_t id)          /* a clip the unpitched tracks play */
{
    for (uint32_t i = 0; i < GR_SCENES; i++)
        for (uint32_t t = GR_PITCHED; t < GR_TRACKS; t++) if (S.scene[i].note[t] == id) return 1;
    return 0;
}
static uint8_t next_clip(uint32_t id, int32_t arg, uint32_t fx)   /* the next one of its kind (0: none, at the start) */
{
    int32_t d = arg < 0 ? -1 : 1, at = (int32_t)id;
    while (arg) {
        int32_t i = at + d;
        while (i > 0 && i <= (int32_t)GR_CLIPS && !(used_as((uint32_t)i, fx) &&
               (fx || drums_use((uint32_t)i) == (gp_tr >= GR_PITCHED)))) i += d;
        if (i < 0 || i > (int32_t)GR_CLIPS) break;
        at = i;
        arg -= d;
    }
    return (uint8_t)at;
}
static uint32_t empty_scene(uint32_t s)
{
    for (uint32_t t = 0; t < GR_TRACKS; t++) if (S.scene[s].note[t] || S.scene[s].fx[t]) return 0;
    for (uint32_t i = 0; i < S.n_chain; i++) if (S.chain[i].scene == s) return 0;
    return 1;
}
static void go(void)                            /* this scene next, or now */
{
    song_mode = 0;
    if (gr_run) gr_queue(scene); else gr_loop_scene(scene);
}
static void tell_keys(void) { if (has[gp_tr] != NONE && HB_HOST_HAS(H, key_ch)) H->key_ch(has[gp_tr]); }

static void button(uint32_t id)
{
    gr_pos_t p;
    uint32_t i;
    gr_where(&p);
    switch (id) {
    case HB_BTN_PLAY:
        if (gr_run) gr_halt(); else if (song_mode) gr_play(0); else gr_loop_scene(scene);
        break;
    case HB_BTN_SEQ:
        song_mode ^= 1u;
        if (!gr_run) break;
        if (!song_mode) { scene = p.scene; gr_queue(scene); break; }
        for (i = 0; i < S.n_chain && S.chain[i].scene != p.scene; i++) ;   /* (on from the scene playing) */
        gr_queue_song(i < S.n_chain ? (i + 1u) % S.n_chain : 0u);
        break;
    case HB_BTN_GLO: go(); break;
    case HB_BTN_ARP: mutes ^= (uint8_t)(1u << gp_tr); gr_mute(mutes); break;
    case HB_BTN_EDIT: mutes = 0; live = 0; gr_mute(0); gr_transpose(0); break;
    case HB_BTN_FX:
        for (i = 0; i < GR_SCENES && !empty_scene(i); i++) ;
        if (i == GR_SCENES) { say_it("NO FREE SCENE"); break; }
        S.scene[i] = S.scene[scene];
        scene = (uint8_t)i;
        if (!song_mode && gr_run) gr_queue(scene);
        say_it("SCENE COPIED");
        break;
    case HB_BTN_ENV:
        if (S.n_chain >= GR_CHAIN) { say_it("SONG FULL"); break; }
        S.chain[S.n_chain] = (gr_entry_t){scene, 1, 0, 0};
        S.n_chain++;
        say_it("ADDED TO SONG");
        break;
    case HB_BTN_SAVE: say_it(CB->save && !CB->save(&S, sizeof S) ? "SAVED" : "NOT SAVED"); break;
    default: break;
    }
}
void gp_ui(uint32_t ev, int32_t arg)
{
    uint32_t id = HB_EV_ID(ev);
    gr_scene_t *s = &S.scene[scene];
    if (HB_EV_KIND(ev) == HB_EV_BTN_DOWN) { button(id); return; }
    if (HB_EV_KIND(ev) != HB_EV_ENC) return;
    switch (id) {
    case HB_ENC_PRESETS: {
        int32_t to = scene, d = arg < 0 ? -1 : 1;
        for (; arg; arg -= d) {                 /* (past the scenes nothing is in) */
            int32_t i = to + d;
            while (i >= 0 && i < (int32_t)GR_SCENES && empty_scene((uint32_t)i)) i += d;
            if (i < 0 || i >= (int32_t)GR_SCENES) break;
            to = i;
        }
        if (to == scene) break;
        scene = (uint8_t)to;
        if (gr_run && !song_mode) gr_queue(scene);
        break; }
    case HB_ENC_SELECT: gp_tr = (uint8_t)clampi((int32_t)gp_tr + arg, 0, (int32_t)GR_TRACKS - 1); tell_keys(); break;
    case HB_ENC_ALGORITHM: S.bpm = (uint8_t)clampi((int32_t)S.bpm + arg, 40, 240); break;
    case HB_ENC_KNOB1: s->note[gp_tr] = next_clip(s->note[gp_tr], arg, 0); gr_let_go(gp_tr); break;
    case HB_ENC_KNOB2: s->fx[gp_tr] = next_clip(s->fx[gp_tr], arg, 1); break;
    case HB_ENC_KNOB3: if (gp_tr < GR_PITCHED) s->semi[gp_tr] = (int8_t)clampi(s->semi[gp_tr] + arg, -48, 48); break;
    case HB_ENC_KNOB4: live = clampi(live + arg, -24, 24); gr_transpose(live); break;
    default: break;
    }
}

static uint32_t strikes(const gr_clip_t *c, uint32_t r)   /* 0 nothing, 1 a note, 2 an accent */
{
    uint32_t v = c->note[r].vel ? c->note[r].vel : S.vel;
    if (!c->note[r].n[0] || c->note[r].n[0] == TR_OFF) return 0;
    return v >= 100u ? 2u : 1u;
}
static void draw_top(const gr_pos_t *p, uint32_t full)
{
    char t[24], *o;
    uint32_t q = gr_run && p->next != NONE ? p->next : NONE, h = mix(mix(mix(mix(mix(2166136261u, scene), song_mode), gr_run), q), S.bpm);
    h = mix(mix(mix(h, p->entry), S.n_chain), gr_run ? p->scene : NONE);
    uint32_t fine = gr_timing();
    h = mix(h, fine);
    if (!full && h == key_top) return;
    key_top = h;
    H->cv_begin(240, 40, C_BG);
    o = put(t, "SCENE ");
    num(o, (int32_t)scene + 1, 0);
    H->cv_text(4, 0, 1, t, C_WHITE);
    num(put(t, song_mode ? "SONG " : "LOOP "), song_mode ? (int32_t)p->entry + 1 : (int32_t)(gr_run ? p->scene : scene) + 1, 0);
    H->cv_text(164, 0, 0, t, gr_run ? C_RUN : C_DIM);
    if (q != NONE) num(put(t, "NEXT "), (int32_t)q + 1, 0); else {
        o = num(put(t, "BPM "), S.bpm, 0);
        if (fine < 100u && S.bpm < 240u) {
            *o++ = '.'; *o++ = (char)('0' + fine / 10u); *o++ = (char)('0' + fine % 10u); *o = 0;
        }
    }
    H->cv_text(164, 18, 0, t, q != NONE ? C_WAIT : C_DIM);
    H->cv_blit(0, 0);
}
static void draw_track(uint32_t tr, const gr_pos_t *p, uint32_t full)
{
    const gr_scene_t *s = &S.scene[scene];
    static const gr_clip_t none;
    const gr_clip_t *c = s->note[tr] ? &S.clip[s->note[tr] - 1u] : &none;
    uint32_t on = gr_run && p->scene == scene, off = (p->muted >> tr & 1u) != 0, r, h;
    char t[24], *o;
    h = mix(mix(mix(mix(2166136261u, scene), s->note[tr]), s->fx[tr]), tr == gp_tr);
    h = mix(mix(mix(h, tr < GR_PITCHED ? (uint8_t)s->semi[tr] : 0u), off), on ? p->row : NONE);
    if (!full && h == key_row[tr]) return;
    key_row[tr] = h;
    H->cv_begin(240, 34, tr == gp_tr ? C_HI : C_BG);
    H->cv_text(4, 0, 0, has[tr] == NONE ? "-" : CB->name(tr), off || has[tr] == NONE ? C_DIM : COL[tr % 5u]);
    o = put(t, "CLIP ");
    if (s->note[tr]) o = num(o, s->note[tr], 0); else o = put(o, "-");
    if (s->fx[tr]) o = num(put(o, " FX "), s->fx[tr], 0);
    H->cv_text(4, 17, 0, t, C_DIM);
    for (r = 0; r < GR_ROWS; r++) {
        uint32_t k = strikes(c, r), x = 100u + r * 8u + r / 4u * 2u;
        if (r >= s->len) break;
        if (on && r == p->row) H->cv_rect((int32_t)x - 1, 1, 8, 15, C_WHITE);
        H->cv_rect((int32_t)x, k == 2u ? 2 : k ? 5 : 11, 6, k == 2u ? 13 : k ? 10 : 4, off ? C_OFF : k ? COL[tr % 5u] : C_OFF);
    }
    if (off) H->cv_text(196, 17, 0, "MUTE", C_WAIT);
    else if (tr < GR_PITCHED && s->semi[tr]) { num(t, s->semi[tr], 1); H->cv_text(204, 17, 0, t, C_WHITE); }
    H->cv_blit(0, 42 + 35 * (int32_t)tr);
}
void gp_draw(uint32_t full)
{
    gr_pos_t p;
    char t[32], *o;
    uint32_t h, tr;
    gr_where(&p);
    if (song_mode && gr_run) scene = p.scene;   /* (the song: the page follows it) */
    if (say && H->ms() - say_t > 1500u) say = 0;
    draw_top(&p, full);
    for (tr = 0; tr < GR_TRACKS; tr++) draw_track(tr, &p, full);
    h = mix(mix(2166136261u, (uint32_t)(live + 64)), (uint32_t)(uintptr_t)say);
    if (!full && h == key_foot) return;
    key_foot = h;
    H->cv_begin(240, 20, C_BG);
    if (say) H->cv_text(4, 2, 0, say, C_WAIT);
    else {
        o = put(t, "TRANSPOSE ");
        num(o, live, 1);
        H->cv_text(4, 2, 0, t, live ? C_WAIT : C_DIM);
    }
    H->cv_blit(0, 220);
}
uint32_t gp_buttons(uint32_t *lit)
{
    *lit = (gr_run ? 1u << HB_BTN_PLAY : 0u) | (song_mode ? 1u << HB_BTN_SEQ : 0u) | (mutes >> gp_tr & 1u ? 1u << HB_BTN_ARP : 0u);
    return 1u << HB_BTN_PLAY | 1u << HB_BTN_SEQ | 1u << HB_BTN_GLO | 1u << HB_BTN_ARP | 1u << HB_BTN_FX | 1u << HB_BTN_ENV |
           1u << HB_BTN_SAVE | (mutes || live ? 1u << HB_BTN_EDIT : 0u);
}
void gp_init(const hb_host_t *h, const tr_cb_t *cb, const uint8_t *ch)
{
    uint8_t c[GR_TRACKS];
    H = h; CB = cb;
    for (uint32_t i = 0; i < GR_TRACKS; i++) { has[i] = ch[i]; c[i] = ch[i] == NONE ? (uint8_t)i : ch[i]; }
    gr_init(h, cb, c);
    gp_tr = 0; scene = 0; song_mode = 1; mutes = 0; live = 0; say = 0;
}
