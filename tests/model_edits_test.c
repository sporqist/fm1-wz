/* SPDX-License-Identifier: GPL-3.0-only */
#include "drum_host.h"

/* Compare the complete output of this program in packed and original builds. */
int main(void)
{
    for (unsigned model = 0; model < NMODELS; model++) {
        const dmodel_t *m = &DMODELS[model];
        printf("%s %u %u %u %u %u\n", m->name, (unsigned)m->voices, (unsigned)m->choke,
               (unsigned)m->weight, m->glide != NULL, m->gate != NULL);
        for (unsigned i = 0; i < 8; i++) {
            const param_desc_t *d = model_edit(m, i);
            printf("%s %u %u %d %d %d %d\n", d->label, (unsigned)d->fmt,
                   (unsigned)d->unit_code, d->min, d->max, d->def, (int)knob_in(d, 0));
            if (d->fmt == F_ENUM) {
                for (int j = 0; j <= d->max; j++)
                    puts(d->names[j]);
            }
        }
    }
    return 0;
}
