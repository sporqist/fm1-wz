/* SPDX-License-Identifier: GPL-3.0-only */
#include "session_device.c"

int pair_step_queued(unsigned track)
{
    for (unsigned i = 0; i < live.count; ++i)
        if (live.note[i].action == LIVE_STEP && live.note[i].track == track)
            return 1;
    return 0;
}
