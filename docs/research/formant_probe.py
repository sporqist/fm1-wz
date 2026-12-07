"""Reproduce the spectral fixture in melodic-synthesis-frontiers.md (requires NumPy)."""
import numpy as np

RATE = 44_100
FRAMES = 65_536
TONE_BINS = (163, 653, 1307, 2617, 5233)
TURN = 1 << 32
SINE = np.rint(32767 * np.sin(np.arange(1024) * (2 * np.pi / 1024))).astype(np.int64)


def direct(phase, breakpoint_height):
    mapped = np.where(phase < 0.5, 2 * breakpoint_height * phase,
                      breakpoint_height + 2 * (1 - breakpoint_height) * (phase - 0.5))
    return -np.cos(2 * np.pi * mapped)


def quantized_formant(phase, harmonic):
    half = TURN // 2
    phase = np.where(phase < half, (harmonic + 1) * phase,
                     (harmonic + 1) * half + (1 - harmonic) * (phase - half))
    phase = (phase + TURN // 4) % TURN
    index = phase >> 22
    fraction = (phase >> 7) & 32767
    a = SINE[index]
    b = SINE[(index + 1) % 1024]
    return -(a + (((b - a) * fraction) >> 15))


def residue_db(signal, tone_bin):
    power = np.abs(np.fft.rfft(signal)[1:]) ** 2
    harmonics = np.arange(1, power.size + 1) % tone_bin == 0
    return 10 * np.log10(power[~harmonics].sum() / power[harmonics].sum())


def main():
    print("Hz       direct dB   blend dB   Q15 blend dB   blend/direct RMS")
    for k in TONE_BINS:
        ticks = np.arange(FRAMES, dtype=np.int64) * k % FRAMES
        phase = ticks / FRAMES
        reference = direct(phase, 3.7)
        blend = 0.6 * direct(phase, 3.5) + 0.4 * direct(phase, 4.0)
        q32_phase = ticks * (TURN // FRAMES)
        first = quantized_formant(q32_phase, 6)
        second = quantized_formant(q32_phase, 7)
        fixed = first + (((second - first) * 13107) >> 15)
        level = np.sqrt(np.mean(blend ** 2) / np.mean(reference ** 2))
        print(f"{k * RATE / FRAMES:7.2f} {residue_db(reference, k):10.1f} "
              f"{residue_db(blend, k):10.1f} {residue_db(fixed, k):14.1f} {level:18.3f}")


if __name__ == "__main__":
    main()
