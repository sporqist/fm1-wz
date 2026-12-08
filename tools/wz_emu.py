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
# the packages the checkpoints below were taken from, 2026-12-08: (open LLVM release build, JieLi fallback build). Both
# make the same frames and the same audio; compare them with tools/wz_emu_diff.py
REFERENCE = ("13254887874bef98cec277c10513b41bf34ece78b529c2e9cf9aff8789d99270",
             "dbad52b3d781ea55d154c1b3ba1433e7a4ae654e827958dea577cab1145ed730")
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
        "splash": (12, "37e6ca815fd2066d6e19cde235b018d59907235e936fd08ef104d583bae95e82"),
        "tracks": (80, "5bec1c8b3cca6f56def04410cb389c0d53de5fccfedfe57b7e82b02e51525501"),
        "play": (118, "782f7a4a97de2b9d380481998d6a37b48505ebaba3cf08a28ad730e36d2a7126"),
        "advance": (136, "eb6b1587a1fcbc5c42f6f8ce7362b4e74d6dd0adba5a7697d238e55d5570493b"),
        "menu": (225, "f0ebbd4864d14a16bbee97f55f35827b32f3e4dd0347867f93aa548c4885ed56"),
        "select-bt": (251, "1e6df252dce8b87d6c53892f8cfd33df3540137c9e536d5daf6e82202d93ce8d"),
        "select-recovery": (300, "625e9938fecfcfbfbf1beb0315bce268888b36f4f3bcd0214553c8c58098cf79"),
        "no-backup": (345, "76940d7c8ea1bfb62a2a6de0913b7d5bae2cd037587e612455baf958123b8b91"),
        "return": (390, "83e84bfcdcbb7326e325da2a0186eb739ef76511675b64269cdb494460966e96"),
    },
    "4e14c0b504bc21853a028ae4efa154623e825382050604191cb8b549fd33eaca",
)
# Session is the first item on the Wi-Fi panel. Use single detents to
# separate navigation from the emulator's burst-input timing experiment.
WIFI_REFERENCE = ("d84c0c8604b850f8edc1cf0e238aadfdba814a83e122cf829b976f68dcfc2738",
                  "c8cb68105df053f8634f4603bc832fdc3ba4539dd10e29f015e16924eb12285a")
WIFI_NORMAL = (
    11962,
    "500:pot:512,1400:C4@110,1570:C4^,1700:PLAY,1820:PLAY^,2300:PLAY,2420:PLAY^,2750:HOME,3500:HOME^,"
    "3700:e0:+1,3840:e0:+1,3980:e0:+1,4120:e0:+1,4450:e2:-1,4850:e0:-1,4990:e0:-1,5130:e0:-1,"
    "5270:e0:-1,5700:OCTUP,5820:OCTUP^,6200:e0:+1,6340:e0:+1,6480:e0:+1,6620:e0:+1,7060:OCTUP,"
    "7180:OCTUP^,7720:HOME,7880:HOME^,8280:e6:+1,8800:HOME,8960:HOME^,9420:HOME,10200:HOME^,"
    "10500:e0:+1,10640:e0:+1,10780:e0:+1,11200:OCTUP,11330:OCTUP^",
    {
        "splash": (12, "37e6ca815fd2066d6e19cde235b018d59907235e936fd08ef104d583bae95e82"),
        "tracks": (80, "200e3197cd156a47be55a4491439178f94a76e94e899e8def6affb5eb80f1585"),
        "play": (118, "41d8c1306d32efe6023d0535c7783ed775e04e629a72cb2f99dfdf8b593053a4"),
        "advance": (136, "8364bd7ce4d224b3e1603ad2b790fa6cbc9c093f70364cb98d5fff8b9864a98c"),
        "menu": (225, "50c357717dbc05316843f3a4ad9f0e6bb7d975af4b08e7a7603873161c2f1052"),
        "color": (294, "f409bc45d9de2b37095fe61c6816f079dd950122b8979d14a86cbad9e58942e2"),
        "session": (381, "b14623ff1c8ca3cd4ddde3aff108fc54c4fb61f1a0c3d7e11a6d43d73e6fb68e"),
        "recovery": (435, "516fb02f23d097506d6c24fd68dca3546a47807978ea167a754429dea9e46eed"),
        "empty": (465, "19911534aee6ffcd0318a5b23539abf7305e488c2e043566073759819cb17a92"),
        "back": (506, "bb3e4340eb3f1d48c382ac439e92e810886ecdb0ed0bb5502f130a5e1b8b0ae5"),
        "sounds": (541, "541cd8881d24dfb994146bc0ade0566aaef2c36b76f116ad4e5160cd4c2d8d85"),
        "deskmenu": (689, "8bd9b0a0c344b4797c0d859dd1265b9c30c92df2febcd47b2ad180da3e83bd4f"),
        "mixer": (732, "80a3d497865525a308fea14409ade52d12da735ae1c430482f2967aaef4974e0"),
    },
    "bc97af3bb25598d3a793d8c2130e00a0cbc36f432a1f10f1d691f8888df882ec",   # (was 84a846ae..., before the LCD waits were timed)
)

SAFE = (
    2300, "0:SEQ,1300:SEQ^,1400:PLAY,1500:PLAY^,1600:C4@100,1850:C4^",
    {"safe": (136, "e699947255a51217c72eaa818d6a8d81df0f0e5b5ddd97625355c61a6a695382")},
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
