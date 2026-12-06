/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include "session_device.c"

int main(void)
{
    device_init(0, NULL);
    project_save_go(0);
    assert(proj_ok(&proj_slot[0]));

    unsigned reads = host_fl_reads, writes = host_nflog;
    assert(!st_save(OBJ_PROJECT0, &proj_slot[0], sizeof proj_slot[0]));
    reads = host_fl_reads - reads;
    printf("Unchanged project: %u NOR reads, %u erase/program operations\n", reads, host_nflog - writes);
    assert(reads == 3 && host_nflog == writes);
    return 0;
}
