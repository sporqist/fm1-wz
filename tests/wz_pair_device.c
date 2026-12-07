/* SPDX-License-Identifier: GPL-3.0-only */
/* Observe the same read-before-write guard the native step keys use. */
#include "session_device.c"

int pair_grid_writable(void)
{
    unsigned count, mask;
    return ws_native_grid(song.sel, ui.bank, &count, &mask) && count;
}

int pair_step_queued(unsigned track)
{
    for (unsigned i = 0; i < live.count; ++i)
        if (live.note[i].action == LIVE_STEP && live.note[i].track == track)
            return 1;
    return 0;
}
