/* SPDX-License-Identifier: GPL-3.0-only */
#include "drum_host.h"

static void dump_param(const param_desc_t *d)
{
    const char *label = param_label(d);
    const char *const *names = param_names(d);
    printf("%s %u %u %d %d %d %d\n", label ? label : "", (unsigned)d->fmt,
           (unsigned)d->unit_code, d->min, d->max, d->def, (int)knob_in(d, 0));
    if (names) {
        for (int j = 0; d->fmt == F_ENUM ? j <= d->max : names[j] != NULL; j++)
            puts(names[j]);
    }
}

/* Compare the complete output of this program in packed and original builds. */
int main(void)
{
    for (unsigned i = 0; i < 128; ++i) {
        if (lr_hz_x100(i) != LR_HZ_X100[i] || effect_hz_x100(i) != LFO_HZ_X100[i])
            return 1;
    }
    for (unsigned model = 0; model < NMODELS; model++) {
        const dmodel_t *m = &DMODELS[model];
#if FELUCCA_PACK_MODEL_EDITS
        const char *name = N_MODEL[model];
#else
        const char *name = m->name;
#endif
        printf("%s %u %u %u %u %u\n", name, (unsigned)m->voices, (unsigned)m->choke,
               (unsigned)m->weight, m->glide != NULL, m->gate != NULL);
        for (unsigned i = 0; i < 8; i++)
            dump_param(model_edit(m, i));
    }
    for (unsigned i = 0; i < P_COUNT; i++)
        dump_param(&TP[i]);
    for (unsigned i = 0; i < G_COUNT; i++)
        dump_param(&GP[i]);
    for (unsigned i = 0; i < sizeof GP_ACT / sizeof GP_ACT[0]; i++)
        dump_param(&GP_ACT[i]);
    for (unsigned i = 0; i < 3; i++)
        for (unsigned j = 0; j < 3; j++)
            dump_param(&INS_DESC[i][j]);
    dump_param(&RS_CHORD_DESC);
    return 0;
}
