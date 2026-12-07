/* SPDX-License-Identifier: GPL-3.0-only */
/* Reuse the two-crystal packet and audio-block simulator. */
#define FELUCCA_HEADPHONE_AUDIO 1
#define main upstream_clock_suite
#include "fmlink_test.c"
#undef main

static void drift(int direction)
{
    power_on(30 * direction, -25 * direction, 7);
    /* Cross the signed offset boundary in either direction during playback.
     * Both 24 MHz counters also wrap during the run. */
    U[0].off = (int64_t)0x80000000u - direction * (int32_t)(4u * MS);
    U[1].off = 0;
    for (int u = 0; u < 2; u++)
        U[u].next_block = clk(&U[u]) + 256u * TPS;
    run_ms(3000);
    /* Deliver PLAY itself in both runs. The raw engine has no bt_fml_frame
     * retries, so losing that one announcement would test next-bar join. */
    loss = 0;
    ui_req[0] = 1;
    run_ms(300);
    loss = 50;
    CHECK(U[0].playing && U[1].playing && U[1].f.off_ok, "both clocks start, %+d ppm", direction * 55);
    double before = max_err_ms(70000);
    down = 1;
    double outage = max_err_ms(5000);
    CHECK(!fml_linked(&U[0].f, clk(&U[0])) && !fml_linked(&U[1].f, clk(&U[1])),
          "both peers time out during the five-second outage");
    down = 0;
    double after = max_err_ms(110000);
    CHECK(before <= 2 && outage <= 2 && after <= 2, "max phase error before/during/after loss: %.3f/%.3f/%.3f ms",
          before, outage, after);
    CHECK(U[0].playing && U[1].playing && U[0].started_R < 3300 && U[1].started_R < 3300,
          "neither clock restarts");
}

static void state_order(void)
{
    fml_t guest;
    fml_init(&guest, FML_FOLLOWER);
    guest.shared = 1;
    uint8_t p[16] = {'S', 254, 7, 100};
    uint32_t t = UINT32_MAX - 2 * MS;
    fml_wr32(p + 12, spb_of(100));
    fml_rx(&guest, p, sizeof p, t);
    uint8_t stop[16] = {'S', 255, 8, 140};
    fml_wr32(stop + 12, spb_of(140));
    fml_rx(&guest, stop, sizeof stop, t + MS);
    fml_rx(&guest, p, sizeof p, t + 2 * MS);
    CHECK(guest.l_seq == 255 && !guest.l_playing && !guest.l_fresh && guest.l_run == 2 &&
          guest.l_bpm == 140 && guest.l_spb == spb_of(140), "delayed PLAY cannot undo STOP or tempo");
    p[1] = 0;
    fml_rx(&guest, p, sizeof p, t + 3 * MS);
    fml_rx(&guest, p, sizeof p, t + 4 * MS);
    CHECK(!guest.l_seq && guest.l_playing && guest.seen_at == t + 3 * MS,
          "sequence and tick wrap accepted, duplicate does not refresh liveness");
    fml_rx(&guest, stop, sizeof stop, t + 5 * MS);
    CHECK(guest.l_playing, "delayed STOP cannot undo wrapped PLAY");
    p[1] = 3;
    fml_rx(&guest, p, 12, t + 6 * MS);
    CHECK(guest.l_seq == 3 && !guest.l_spb, "legacy 12-byte STATE with two lost updates");
    t += FML_PEER_TICKS + 7 * MS;
    fml_rx(&guest, (const uint8_t *)"H", 1, t);
    fml_rx(&guest, stop, sizeof stop, t + MS);
    CHECK(!guest.l_playing && guest.l_seq == 255, "new sequence accepted after STATE silence despite HELLO");
}

static void sample_order(void)
{
    fml_t guest;
    fml_init(&guest, FML_FOLLOWER);
    uint8_t q[10] = {'Q', 42}, time[5] = {'T'};
    uint32_t t = UINT32_MAX - 350 * MS;
    /* Deliver one exchange ten times, then a delayed predecessor. */
    for (int i = 0; i < 11; i++) {
        uint32_t sent = t - (i == 10 ? 120 * MS : 0);
        fml_wr32(fml_wr32(q + 2, sent), sent + 6 * MS);
        fml_wr32(time + 1, sent + 7 * MS);
        fml_rx(&guest, q, sizeof q, t + (12 + i) * MS);
        fml_rx(&guest, time, sizeof time, t + (13 + i) * MS);
    }
    CHECK(!guest.off_ok && guest.up_n == 1 && guest.down_n == 1,
          "duplicates and delayed samples cannot fake a clock lock");
    for (int i = 1; i <= 7; i++) {
        t += 120 * MS;
        fml_wr32(fml_wr32(q + 2, t), t + 6 * MS);
        fml_wr32(time + 1, t + 7 * MS);
        fml_rx(&guest, q, sizeof q, t + 12 * MS);
        fml_rx(&guest, time, sizeof time, t + 13 * MS);
    }
    CHECK(guest.off_ok && guest.up_n == 8 && guest.down_n == 8 && !guest.off,
          "eight independent samples each way lock across timer wrap");
}

int main(void)
{
    sample_order();
    state_order();
    drift(1);
    drift(-1);
    return fails != 0;
}
