// SPDX-License-Identifier: GPL-3.0-only
// Exchange datagrams in memory between the FM-1 Link engine and the
// official Ableton discovery codec. No multicast sockets or shared projects.
#include <algorithm>
#include <cassert>
#include <chrono>
#include <iostream>
#include <ableton/link/NodeState.hpp>
#include <ableton/discovery/v1/Messages.hpp>
extern "C" {
#include "link.h"
}

using namespace ableton::link;
using namespace std::chrono_literals;
namespace wire = ableton::discovery::v1;

struct Capture {
    wire::MessageBuffer buf{};
    uint32_t count = 0;
    static int send(void *ctx, uint32_t ip, uint16_t, const uint8_t *p, uint32_t n) {
        auto &c = *static_cast<Capture *>(ctx);
        if (ip == LK_MCAST_IP) {
            assert(n <= c.buf.size());
            std::copy_n(p, n, c.buf.begin());
            c.count = n;
        }
        return 1;
    }
    NodeState decode() {
        auto end = buf.begin() + count;
        auto [header, data] = wire::parseMessageHeader<NodeId>(buf.begin(), end);
        assert(header.messageType == wire::kAlive);
        return NodeState::fromPayload(header.ident, data, end);
    }
};

int main() {
    Capture outbound;
    lk_node clock{};
    lk_cfg cfg{0xc0a80401, 20809, Capture::send, &outbound};
    lk_init(&clock, &cfg, 12, 500000);
    lk_enable(&clock, 1, 0);
    lk_poll(&clock, 0);
    auto peer = outbound.decode();
    assert(peer.timeline.tempo.bpm() == 120 && !peer.startStopState.isPlaying);
    // The peer has already adopted the instrument's session and clock.
    // Discovery, RTT estimation and drift are tested separately by fm1-base.
    peer.nodeId[0] ^= 1;
    auto deliver = [&](int64_t now) {
        wire::MessageBuffer buf{};
        auto end = wire::aliveMessage(peer.nodeId, 3, toPayload(peer), buf.begin());
        lk_rx(&clock, now, 0xc0a80402, 20810, buf.data(), end - buf.begin());
    };
    peer.timeline = Timeline{Tempo{150.}, Beats{4.}, 2000000us};
    peer.startStopState = StartStopState{true, Beats{4.}, 2000000us};
    deliver(2000100);
    assert(lk_peers(&clock) == 1 && lk_mpb(&clock) == 400000);
    assert(lk_playing(&clock) && lk_play_beat(&clock) == 4000000);
    int64_t worst = 0;
    for (int64_t t = 2000000; t <= 4000000; t += 1000) {
        auto expected = peer.timeline.toBeats(std::chrono::microseconds{t}).microBeats();
        worst = std::max(worst, std::abs(expected - lk_beat_at(&clock, t)));
    }
    assert(worst <= 1);
    lk_set_tempo(&clock, 600000, 4000000);
    lk_set_playing(&clock, 0, 9000000, 4000000);
    deliver(4000001); // delayed previous state must not roll either change back
    lk_poll(&clock, 4500000);
    auto back = outbound.decode();
    assert(back.timeline.tempo.bpm() == 100 && !back.startStopState.isPlaying);
    assert(back.timeline.toBeats(4000000us).microBeats() == 9000000);
    assert(back.startStopState.beats.microBeats() == 9000000);
    lk_poll(&clock, 7100000);
    assert(lk_peers(&clock) == 0 && !lk_playing(&clock) && lk_mpb(&clock) == 600000);
    std::cout << "Link wire round-trip 120/150/100 BPM, start, stop, stale peer and expiry passed. "
              << "Max error over 2001 samples = " << worst << " microbeats. "
              << "Host lk_node = " << sizeof(clock) << " bytes.\n";
}
