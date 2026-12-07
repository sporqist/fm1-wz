/* SPDX-License-Identifier: GPL-3.0-only */
/* Three independently scaled envelopes in the existing drum voice pool.
 * A short pitch drop on the body follows the click decay even with CLICK muted. */
static void layer_trigger(track_t *t, dvoice_t *v)
{
    const int16_t *p = &t->p[P_E0];
    v->inc[0] = inc_tune(HZ(110), dm_tune(t));
    v->inc[1] = HZ(1800);
    v->inc[2] = v->inc[0] / 64u * (uint32_t)p[6];
    v->env[0] = p[1] * (ENV1 / 128);
    v->env[1] = ENV1;
    v->env[2] = p[3] * (ENV1 / 128);
    v->x[0] = p[2] * 128;
    v->k[0] = dk(p[4]);
    v->k[1] = dk(16);
    v->k[2] = dk(p[5]);
}

static void layer_render(track_t *t, dvoice_t *v, int32_t *out, uint32_t n)
{
    (void)t;
    for (unsigned i = 0; i < n; ++i) {
        int32_t attack = env_q15(v->env[1]);
        int32_t body = mulq15(sine_i(v->ph[0]), env_q15(v->env[0]));
        int32_t click = mulq15(sine_i(v->ph[1]), mulq15(attack, v->x[0]));
        int32_t noise = dnoise(v);
        int32_t bright = (noise - v->x[1]) / 2;
        v->x[1] = noise;
        v->ph[0] += v->inc[0] + (v->inc[2] >> 9) * (unsigned)(attack >> 6);
        v->ph[1] += v->inc[1];
        int32_t sum = body + click + mulq15(bright, env_q15(v->env[2]));
        dm_put(v, out, i, clamp(sum, -65535, 65535));
        env_step(v, 0);
        env_step(v, 1);
        env_step(v, 2);
    }
    if (v->env[0] < ENV_END && v->env[1] < ENV_END && v->env[2] < ENV_END)
        dm_end(v);
}

#define DM_LAYER_DEF {"LAYER", 1, 0, {PD("TUNE", F_SEMI, -24, 24, -12), PD("BODY", F_INT, 0, 127, 120), \
    PD("CLICK", F_INT, 0, 127, 38), PD("NOISE", F_INT, 0, 127, 2), PD("DECAY", F_INT, 0, 127, 84), \
    PD("NDEC", F_INT, 0, 127, 26), PD("DROP", F_INT, 0, 127, 112), PD("-", F_INT, 0, 0, 0)}, layer_trigger, layer_render}
