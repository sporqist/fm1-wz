# SPDX-License-Identifier: GPL-3.0-only
"""Checks for firmware/src/ble/vendor_trim.c (docs/experiments/vendor-trim.md).

The stubs stand in for these archive members. The trim holds only while none
of them is extracted and no unreachable stub survives LTO."""
import re

SOURCE = "firmware/src/ble/vendor_trim.c"
MEMBERS = {
    "btstack.a": ["bip.c.o", "iap_profile.c.o", "pan.c.o", "bnep.c.o", "spp_profile.c.o",
                  "spp_update_profile.c.o", "opp.c.o", "obex.c.o", "vCard.c.o", "tws_host.c.o"],
    "btctrler.a": ["local_media_sync.c.o", "tws_ble_link.c.o", "tws_ci_data.c.o", "tws_data_forwarding.c.o",
                   "tws_event.c.o", "tws_le_acc.c.o", "tws_le_link.c.o", "tws_link.c.o", "tws_ll_adv.c.o",
                   "tws_ll_scan.c.o", "tws_low_latency.c.o", "tws_media_sync.c.o", "tws_pair.c.o",
                   "tws_power_balance.c.o", "tws_sniff.c.o", "tws_sync_call.c.o", "tws_task.c.o", "tws_tx_sync.c.o"],
}


def errors(linker_map, symbols):
    """linker_map: fit.map text; symbols: the nm-style listing of fit.elf (build.app_image)."""
    included = linker_map.split("Archive member included to satisfy reference by file (symbol)", 1)[-1]
    included = re.split(r"\n(?:Allocating common symbols|Discarded input sections|Memory Configuration)", included)[0]
    found = set(re.findall(r"/(\w+\.a)\(([^)]+)\)", included))
    out = [f"vendor trim: {archive}({member}) linked" for archive, names in MEMBERS.items()
           for member in names if (archive, member) in found]
    if re.search(r"\swz_trim_unreachable$", symbols, re.M):
        out.append("vendor trim: an unreachable stub is still called (wz_trim_unreachable linked)")
    return out
