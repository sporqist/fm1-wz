"""Render real hits and encode/decode both stereo outputs between FM-Link exchanges."""
import ctypes as C
from statistics import median


class LayerBench:
    def __init__(self, panels, encoders):
        self.panels = panels
        self.encoders = encoders
        self.times = [[] for _ in range(5)]
        self.blocks = 0
        self.audio = (C.c_int32 * 512)()
        self.decoded = (C.c_int16 * (2 * 15 * 128))()
        self.energy = [0] * 5
        for panel, encoder in zip(panels, encoders):
            panel.layer_bench_render.restype = C.c_double
            encoder.endpoint_headset(44100)

    def block(self):
        for i, (panel, encoder) in enumerate(zip(self.panels, self.encoders)):
            # Rotate cases between the endpoints. Time the first 2048 frames of each hit.
            case = (self.blocks // 8 + 2*i) % 5
            if self.blocks % 8 == 0:
                panel.layer_bench_hit(case - 1)
            elapsed = panel.layer_bench_render(self.audio)
            if self.blocks >= 40:
                self.times[case].append(elapsed)
            encoder.headphone_audio_tap(self.audio, 256)
            encoder.headphone_audio_service()
            while encoder.endpoint_listen(self.decoded):
                self.energy[case] += max(self.decoded)
        self.blocks += 1

    def report(self):
        assert min(map(len, self.times)) >= 40 and all(self.energy[1:])
        for label, values in zip(("idle", "K808", "LYRKICK", "LYRTOM", "LYRSNARE"), self.times):
            print(f"{label}: {median(values):.2f} us median mixer time per 256 frames ({len(values)} blocks)")
