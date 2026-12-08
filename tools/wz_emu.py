#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Check packaged WZ26 or Wi-Fi panel workflows and SAFE START with pinned fm1-emu."""
import argparse
import array
from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import wave

from PIL import Image
from fm1_install import HS_QUERY, parse_identity, product_of

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/emu0"
SOURCE = OUT / "fm1-emu"
REV = "badaa012777a7d395c7af4a254abedffe622556c"
# the packages the checkpoints below were taken from, 2026-12-08 (repinned for 1.2.0): (open LLVM release build, JieLi fallback build). Both
# make the same frames and the same audio; compare them with tools/wz_emu_diff.py
REFERENCE = ("35bb7ec3b62f18c2e485dbe2a66a1020fd59c8c740e0faf4ef02d38540715b94",
             "3e55e2cf7b757385d885fc86721b084dfb2e8cca7976d8e4a381e2955e219dea")
PACKAGE = ROOT / "build/headphone-session-wz26-llvm/Wanderzirkus-FM1-WZ26.fwsc"
PPM = b"P6\n240 240\n255\n"
SIZE = len(PPM) + 240 * 240 * 3
RATE = 44118  # fm1-live --record timebase, distinct from nominal USB audio

# Each checked frame was inspected at the named panel state. Hash the complete
# upstream PPM and raw PCM, never the output of a PNG or WAV encoder. The splash
# is checked at 192 ms: the LCD's power-on waits are timed (lcd.c), not a counted
# loop, so it shows from ~150 ms with either compiler (the reference: 128-656 ms).
NORMAL = (
    6350,
    "500:pot:512,1400:C4@110,1570:C4^,1700:PLAY,1820:PLAY^,2300:PLAY,2420:PLAY^,"
    "2750:HOME,3500:HOME^,3700:e0:+8,4150:OCTUP,4250:OCTUP^,4500:e0:+9,"
    "5030:OCTUP,5140:OCTUP^,5790:HOME,5920:HOME^",
    {
        "splash": (12, "85677615798edc2a251420ff11bb85cab5e4f7efc3596ba7af9006297a003ddd"),
        "tracks": (80, "ae4df6c5b031a5e695ce7842d92163184c29799b728c6ce4eed3a339afa78f8f"),
        "play": (118, "99b68eb0098aa490fb5b8cfb2434acce8b8967d1587bc23a9efddb30e816aa66"),
        "advance": (136, "a28dcf0fb76f7ecd8a66c824c484a17063303f0f84d0ad06b2c93f7d82807ca0"),
        "menu": (225, "1d590f543fd937933ff89faa3ee09c0e0a0d92d25d0962dbdb2eccab6af0b81e"),
        "select-bt": (251, "b2b9b3c76829f5cae0d828b36383f4f268152a73eddcce7966e3b0850b60d1bb"),
        "select-recovery": (300, "dd34eb9448f13e60c7a0aede8cddfabd67c5670805b522dcce1ed0770b671556"),
        "no-backup": (345, "4b8cc3b047c1bd396f4d1f030c254bfb2c17e2b09c98292d2260f580809c0d88"),
        "return": (390, "3129174872b7a1be38cac5378e0b34eba18cec09649b7598706acf01f56fa1cd"),
    },
    "4e14c0b504bc21853a028ae4efa154623e825382050604191cb8b549fd33eaca",
)
# Session is the first item on the Wi-Fi panel. Use single detents to
# separate navigation from the emulator's burst-input timing experiment.
WIFI_REFERENCE = ("09202505504ae95411f92f8d57080a845d415a979b474b3e7d88d9ef7572a4f8",
                  "7e8df0e223cf94e9426ab1b09a492d0e1f6b6c1c92a12d69ed2d064e672e0fa7")
WIFI_NORMAL = (
    11962,
    "500:pot:512,1400:C4@110,1570:C4^,1700:PLAY,1820:PLAY^,2300:PLAY,2420:PLAY^,2750:HOME,3500:HOME^,"
    "3700:e0:+1,3840:e0:+1,3980:e0:+1,4120:e0:+1,4450:e2:-1,4850:e0:-1,4990:e0:-1,5130:e0:-1,"
    "5270:e0:-1,5700:OCTUP,5820:OCTUP^,6200:e0:+1,6340:e0:+1,6480:e0:+1,6620:e0:+1,7060:OCTUP,"
    "7180:OCTUP^,7720:HOME,7880:HOME^,8280:e6:+1,8800:HOME,8960:HOME^,9420:HOME,10200:HOME^,"
    "10500:e0:+1,10640:e0:+1,10780:e0:+1,11200:OCTUP,11330:OCTUP^",
    {
        "splash": (12, "85677615798edc2a251420ff11bb85cab5e4f7efc3596ba7af9006297a003ddd"),
        "tracks": (80, "eba9be25758042f0fd8d74841fc50c891ab982bc3e867a75061e6e8bb9f646de"),
        "play": (118, "9c0934fa1c38af96d800d69aabada936883c6e2442566e8989209033da2a4648"),
        "advance": (136, "198df5191bcca7dd7a0f7d5cb83a327abd2e043df3b0156185787ed807b589c9"),
        "menu": (225, "0fe267a951a78c5ec8776946162a110620b058180e85cd7a9fd3a203ab22da70"),
        "color": (294, "fa59738a75f4ee1ce008c2d219a4f2299abd48e501f65e6d833fbcded5e8a1a5"),
        "session": (381, "b14623ff1c8ca3cd4ddde3aff108fc54c4fb61f1a0c3d7e11a6d43d73e6fb68e"),
        "recovery": (435, "516fb02f23d097506d6c24fd68dca3546a47807978ea167a754429dea9e46eed"),
        "empty": (465, "19911534aee6ffcd0318a5b23539abf7305e488c2e043566073759819cb17a92"),
        "back": (506, "bb3e4340eb3f1d48c382ac439e92e810886ecdb0ed0bb5502f130a5e1b8b0ae5"),
        "sounds": (541, "541cd8881d24dfb994146bc0ade0566aaef2c36b76f116ad4e5160cd4c2d8d85"),
        "deskmenu": (689, "cb0bd19dbd5abe431b397bff1d50473405cac9a571f09af780a67fa68386af48"),
        "mixer": (732, "80a3d497865525a308fea14409ade52d12da735ae1c430482f2967aaef4974e0"),
    },
    "bc97af3bb25598d3a793d8c2130e00a0cbc36f432a1f10f1d691f8888df882ec",   # (was 84a846ae..., before the LCD waits were timed)
)

SAFE = (
    2300, "0:SEQ,1300:SEQ^,1400:PLAY,1500:PLAY^,1600:C4@100,1850:C4^",
    {"safe": (136, "a1a49ae409e089a64074b0b969722ee934aec2a68a103379c08641f12127408c")},
    "2c151675ba70fe1f7aaf558dac8d123a5e7eab58bc464d13d35855ed1ffa7b0f",
)


def build(fetch):
    git = ["git", "-C", SOURCE, "-c", "core.autocrlf=false", "-c", "core.filemode=false"]
    if not (SOURCE / ".git").exists():
        if not fetch:
            sys.exit("Missing fm1-emu. Use --fetch once to obtain pinned sources.")
        SOURCE.mkdir(exist_ok=True)
        if any(SOURCE.iterdir()):
            sys.exit(f"Refusing to populate nonempty {SOURCE}")
        subprocess.run([*git, "init", "-q"], check=True)
        subprocess.run([*git, "fetch", "--depth=1", "https://github.com/joakimeriksson/fm1-emu.git", REV],
                       check=True)
        subprocess.run([*git, "checkout", "--detach", REV], check=True)
    if subprocess.check_output([*git, "rev-parse", "HEAD"], text=True).strip() != REV:
        sys.exit(f"Wrong fm1-emu commit. Expected {REV}.")
    subprocess.run([*git, "diff", "--exit-code", "HEAD", "--"], check=True)
    target = SOURCE / "target"
    subprocess.run(["cargo", "build", "--locked", "--release", "--target-dir", target, "-p", "fm1-live"],
                   check=True, cwd=SOURCE)
    return target / "release" / ("fm1-live.exe" if os.name == "nt" else "fm1-live")


def capture(exe, package, folder, fixture):
    ms, script, checkpoints, expected_audio = fixture
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("FM1_")}
    env["FM1_BENCH_KEYS"] = script
    folder.mkdir()
    (folder / "work").mkdir()
    differences = []
    screens = {}
    with tempfile.TemporaryFile(dir=folder) as stream, (folder / "trace.log").open("wb") as log:
        subprocess.run([exe, "--fwsc", package, "--mhz", "240", "--shot", str(ms),
                        "--record", "-", "--lcd-only"], env=env, cwd=folder,
                       stdout=stream, stderr=log, check=True, timeout=120)
        count, remainder = divmod(stream.tell(), SIZE)
        if remainder or count != (ms + 15) // 16:
            raise ValueError(f"Unexpected LCD recording length in {folder}")
        for name, (index, expected) in checkpoints.items():
            stream.seek(index * SIZE)
            ppm = stream.read(SIZE)
            if not ppm.startswith(PPM):
                raise ValueError(f"Missing 240x240 PPM at frame {index}")
            digest = sha256(ppm).hexdigest()
            if digest != expected:
                differences.append(name)
            Image.frombytes("RGB", (240, 240), ppm[len(PPM):]).save(folder / f"{name}.png")
            screens[name] = dict(ms=index * 16, ppm_sha256=digest, png=f"{name}.png")
    raw = (folder / "work/audio.raw").read_bytes()
    if not raw or len(raw) % 4:
        raise ValueError(f"Incomplete stereo recording in {folder}")
    samples = array.array("h", raw)
    if sys.byteorder == "big":
        samples.byteswap()
    peak = max(map(abs, samples))
    with wave.open(str(folder / "audio.wav"), "wb") as wav:
        wav.setparams((2, 2, RATE, 0, "NONE", "NONE"))
        wav.writeframes(raw)
    digest = sha256(raw).hexdigest()
    if digest != expected_audio:
        differences.append("audio")
    return dict(duration_ms=ms, script=script, frames=count, screens=screens, pcm_sha256=digest,
                wav="audio.wav", rate=RATE, stereo_frames=len(raw) // 4, peak=peak, differences=differences)


def safe_identity(exe, package, folder):
    # Separate boot so the virtual USB host cannot affect the baseline clocks.
    # Only send the installer's identity request to the emulator's virtual bus.
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("FM1_")}
    env.update(FM1_BENCH_KEYS=SAFE[1], FM1_USB_SEND="1800:" + HS_QUERY.hex())
    (folder / "work").mkdir(parents=True)
    result = subprocess.run([exe, "--fwsc", package, "--mhz", "240", "--shot", "2600",
                             "--lcd-only", "--usb"], cwd=folder, env=env, check=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120)
    (folder / "trace.log").write_bytes(result.stdout)
    expected = product_of(package.read_bytes())
    for line in result.stdout.decode(errors="replace").splitlines():
        if "usb in:" in line:
            identity = parse_identity(bytes.fromhex(line.partition("usb in:")[2]))
            if identity:
                return dict(expected=expected, reply=identity.text, matches=identity.text == expected)
    return dict(expected=expected, reply=None, matches=False)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fetch", action="store_true", help="download pinned emulator if missing")
    parser.add_argument("--package", type=Path)
    parser.add_argument("--wifi", action="store_true", help="exercise the Wi-Fi Session, Recovery, Sounds and Mixer pages")
    parser.add_argument("--observe", action="store_true", help="allow another image and record differences only")
    args = parser.parse_args()
    default = ROOT / "build/headphone-session-wz1.0-rc1-llvm/Wanderzirkus-FM1-WZ1.0-RC1.fwsc" if args.wifi else PACKAGE
    package = (args.package or default).resolve(strict=True)
    expected = WIFI_REFERENCE if args.wifi else REFERENCE
    digest = sha256(package.read_bytes()).hexdigest()
    if digest not in expected and not args.observe:
        sys.exit("Wrong reference hash. Use --observe to capture another build without certifying it.")
    OUT.mkdir(parents=True, exist_ok=True)
    exe = build(args.fetch)
    folder = Path(tempfile.mkdtemp(dir=OUT, prefix="capture-"))
    print(folder, flush=True)
    runs = {name: capture(exe, package, folder / name, case)
            for name, case in (("normal", WIFI_NORMAL if args.wifi else NORMAL), ("safe", SAFE))}
    usb = safe_identity(exe, package, folder / "usb")
    passed = digest in expected and usb["matches"] and not any(r["differences"] for r in runs.values())
    status = "observation" if args.observe else ("pass" if passed else "fail")
    report = dict(package_sha256=digest, emulator=REV, mhz=240, status=status, runs=runs, usb=usb)
    (folder / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    for name, r in runs.items():
        print(name, r["frames"], "LCD frames,", r["stereo_frames"], "stereo frames, peak", r["peak"],
              "differences", r["differences"])
    print("SAFE START USB", usb)
    print(status)
    return int(status == "fail")


if __name__ == "__main__":
    sys.exit(main())
