/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments
 * Drum machine fork: 2026 DEADACTIVE */
/* The drum model table. New models are appended at the end (projects store model numbers), in the enum, DMODELS and N_MODEL (same order). */
#include "dm_dsp.c"
#include "phys_dsp.c"          /* PHYS: the modal core (upstream 1.0, MIT DaisySP) */
#include "dm_sample.c"
#include "dm_kick.c"
#include "dm_snare.c"
#include "dm_metal.c"
#include "dm_perc.c"
#include "dm_layer.c"
#include "dm_memb.c"           /* MEMB: a struck drum head (PHYS) */
#include "dm_fm.c"             /* FM: 2-operator FM percussion */
#include "dm_ktrx.c"           /* KTRX: a measured digital sine kick */
#include "dm_sdtrx.c"          /* SDTRX: a measured digital snare */
#include "dm_xttrx.c"          /* XTTRX, XCTRX: a measured digital tom and conga */
#include "dm_trxn.c"           /* CPTRX, MATRX: measured digital noise voices (clap, maracas) */
#include "dm_rstrx.c"          /* RSTRX: a measured digital rim shot */
#include "dm_trxm.c"           /* CHTRX OHTRX CYTRX: measured digital hats and cymbal (one metal bank) */
#include "dm_trxcb.c"          /* CBTRX: a measured digital cowbell */
#include "dm_cltrx.c"          /* CLTRX: measured digital claves */
#include "dm_b2trx.c"          /* B2TRX: a measured digital bass drum 2 */
#include "dm_bdefm.c"          /* BDEFM, XTEFM: a measured FM bass drum and FM tom (one voice) */
#include "dm_efmn.c"           /* SDEFM CPEFM RSEFM: measured FM noise voices (snare, clap, rim) */
#include "dm_efmm.c"           /* CBEFM HHEFM CYEFM: measured FM cowbell, hat, cymbal */
#include "dm_acid.c"           /* ACID: a 303-style bass line */

enum { DM_K808, DM_K909, DM_S808, DM_S909, DM_C808, DM_C909, DM_HATC, DM_HATO, DM_CYMB, DM_COWB, DM_TOM, DM_CONGA, DM_RIM, DM_CLAVE, DM_SMPL, DM_KBOOM, DM_KPUNC, DM_SSNAP, DM_SCRAK, DM_HMETL, DM_HNOIS, DM_MEMB, DM_FM, DM_ACID, DM_KTRX, DM_SDTRX, DM_XTTRX, DM_XCTRX, DM_CPTRX, DM_RSTRX, DM_CBTRX, DM_CHTRX, DM_OHTRX, DM_CYTRX, DM_MATRX, DM_CLTRX, DM_B2TRX, DM_BDEFM, DM_SDEFM, DM_XTEFM, DM_CPEFM, DM_RSEFM, DM_CBEFM, DM_HHEFM, DM_CYEFM, DM_LAYER, NMODELS };
#if FELUCCA_PACK_MODEL_EDITS
#include "felucca_model_edits.h"
#define DM_DEF(model) model ## _INDEX_DEF
#else
#define DM_DEF(model) model ## _DEF
#endif
static const dmodel_t DMODELS[NMODELS] = {
    DM_DEF(DM_K808), DM_DEF(DM_K909), DM_DEF(DM_S808), DM_DEF(DM_S909), DM_DEF(DM_C808), DM_DEF(DM_C909),
    DM_DEF(DM_HATC), DM_DEF(DM_HATO), DM_DEF(DM_CYMB), DM_DEF(DM_COWB), DM_DEF(DM_TOM), DM_DEF(DM_CONGA),
    DM_DEF(DM_RIM), DM_DEF(DM_CLAVE), DM_DEF(DM_SMPL), DM_DEF(DM_KBOOM), DM_DEF(DM_KPUNC), DM_DEF(DM_SSNAP),
    DM_DEF(DM_SCRAK), DM_DEF(DM_HMETL), DM_DEF(DM_HNOIS), DM_DEF(DM_MEMB), DM_DEF(DM_FM), DM_DEF(DM_ACID),
    DM_DEF(DM_KTRX), DM_DEF(DM_SDTRX), DM_DEF(DM_XTTRX), DM_DEF(DM_XCTRX), DM_DEF(DM_CPTRX), DM_DEF(DM_RSTRX),
    DM_DEF(DM_CBTRX), DM_DEF(DM_CHTRX), DM_DEF(DM_OHTRX), DM_DEF(DM_CYTRX), DM_DEF(DM_MATRX), DM_DEF(DM_CLTRX),
    DM_DEF(DM_B2TRX), DM_DEF(DM_BDEFM), DM_DEF(DM_SDEFM), DM_DEF(DM_XTEFM), DM_DEF(DM_CPEFM), DM_DEF(DM_RSEFM),
    DM_DEF(DM_CBEFM), DM_DEF(DM_HHEFM), DM_DEF(DM_CYEFM), DM_DEF(DM_LAYER),
};
#undef DM_DEF

static const param_desc_t *model_edit(const dmodel_t *m, unsigned i)
{
#if FELUCCA_PACK_MODEL_EDITS
    return &MODEL_EDITS[m->edit[i]];
#else
    return &m->edit[i];
#endif
}
static const char *const N_MODEL[NMODELS] = {"K808", "K909", "S808", "S909", "C808", "C909", "HATC", "HATO", "CYMB", "COWB", "TOM", "CONGA", "RIM", "CLAVE", "SAMPL", "BOOM", "PUNCH", "SNAP", "CRACK", "METAL", "HISS", "SKIN", "FM", "ACID", "BDTRX", "SDTRX", "TMTRX", "CGTRX", "CPTRX", "RSTRX", "CBTRX", "CHTRX", "OHTRX", "CYTRX", "SHTRX", "CLTRX", "B2TRX", "BDEFM", "SDEFM", "TMEFM", "CPEFM", "RSEFM", "CBEFM", "HHEFM", "CYEFM", "LAYER"};
