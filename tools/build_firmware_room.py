#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Assemble a static FM-1 package emulator. Use --fetch to cache the pinned VM."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
from urllib.request import urlopen
import wave

ROOT = Path(__file__).resolve().parents[1]
APP = ROOT / "web/firmware-room"
BUILD = ROOT / "build"
VM_URL = "https://joakimeriksson.github.io/fm1-emu/fm1_web.wasm"
VM_SHA = "4b5a993a50be27742954318e2c783c944bcc0b5e7f959ab7cbf6d1d726e7a5a0"
WORKLET_SHA = "33fabc20a8b823a550ab9b2064b5904d87d5f3d6ad6eaeced90562fb0b77bd75"
LICENSE_SHA = "de303af17a9bed9ac5ab105f33ef72b3aa5c658d30132d13609db45f7fc7f257"
WZ26 = "43d42a74af23894eb5c02e4e162009830354df59ee0c9118ffc9937e434d8285"
WZ26_SOURCE = "14d2468daf7162eb58153c6865b20b6b4d280aeb"


def checked(data, expected, name):
    if hashlib.sha256(data).hexdigest() != expected:
        raise SystemExit(f"{name} differs from its pinned SHA-256")
    return data


def emulator(fetch):
    path = BUILD / "firmware-room-deps/fm1_web.wasm"
    if not path.exists():
        if not fetch:
            raise SystemExit(f"Use --fetch once or place the pinned fm1_web.wasm in {path.parent}")
        with urlopen(VM_URL, timeout=30) as response:
            data = checked(response.read(3542355), VM_SHA, "Downloaded emulator")
        path.parent.mkdir(exist_ok=True, parents=True)
        path.write_bytes(data)
    return checked(path.read_bytes(), VM_SHA, "Emulator")


def write_sources(out, revision):
    # Never include untracked working files, credentials, device logs or backups.
    if not re.fullmatch("[0-9a-f]{40}", revision):
        raise SystemExit("Invalid build report source revision")
    name = f"fm1-wz-{revision}.tar.gz"
    dest = out / "notices" / name
    if not dest.exists():
        subprocess.run(["git", "merge-base", "--is-ancestor", revision, "HEAD"], cwd=ROOT, check=True)
        subprocess.run(["git", "archive", "--format=tar.gz", "--prefix=fm1-wz/",
                        "--output", dest, revision], cwd=ROOT, check=True)
    return name


def packages(out, zip_bundle):
    for stem, label in [("wz1.0-rc1", "WZ1.0-RC1"), ("wz26-wifi", "WZ26-WIFI"), ("wz26", "WZ26")]:
        directory = BUILD / ("headphone-session-" + stem)
        package = directory / f"Wanderzirkus-FM1-{label}.fwsc"
        if not package.exists():
            continue
        data = package.read_bytes()
        report = directory / "build-report.json"
        if report.exists():
            meta = json.loads(report.read_text(encoding="utf-8"))
            if meta["package"] != package.name:
                raise SystemExit(f"{report} names a different package")
            checked(data, meta["sha256"], package.name)
            revision = meta["source_commit"] if meta["source_dirty"] is False else None
        elif stem == "wz26":
            # The released WZ26 predates the cloud build report.
            checked(data, WZ26, package.name)
            revision = WZ26_SOURCE
        else:
            raise SystemExit(f"Missing {report}")
        if revision is None and zip_bundle:
            raise SystemExit(f"{package.name} needs a clean build for a distributable source archive")
        source = "notices/" + write_sources(out, revision) if revision else None
        digest = hashlib.sha256(data).hexdigest()
        name = f"{stem}-{digest[:16]}.fwsc"
        (out / "packages" / name).write_bytes(data)
        transport = "Bluetooth" if stem == "wz26" else "Wi-Fi"
        yield dict(id=stem, name=f"{label} · Wanderzirkus",
                   description=f"Eight-track drum machine · {transport} session build for the FM-1." +
                               ("" if source else " Local preview only. Do not redistribute."),
                   guide="With the demo enabled, wait for the pads to play, then tap F3, G3 and A3. "
                         "From a normal startup, press HOME once to reach the drum pads.",
                   url="packages/" + name, sha256=digest, demo="pads", source=source)


def gallery(out, folder):
    """Re-encode only the verified native reference images and stereo samples."""
    from PIL import Image
    from wz_emu import NORMAL, SAFE, PPM, RATE, REV

    report = json.loads((folder / "report.json").read_text(encoding="utf-8"))
    if (report["status"], report["emulator"], report["package_sha256"], report["mhz"]) != ("pass", REV, WZ26, 240):
        raise SystemExit("Expected a passing 240 MHz WZ26 reference capture from tools/wz_emu.py")
    dest = out / "captures"
    dest.mkdir()
    html = ['<!doctype html><html lang="en"><meta charset="utf-8">',
            '<meta name="viewport" content="width=device-width, initial-scale=1">',
            '<title>WZ26 reference</title><link rel="stylesheet" href="../room.css">',
            '<main><p><a href="../">Return to Firmware Room</a></p><h1>WZ26 reference</h1>',
            '<p>Recorded in the 240 MHz native emulator. The interactive browser runs a separate 120 MHz demo.</p>']
    for run, fixture in (("normal", NORMAL), ("safe", SAFE)):
        html.append("<h2>" + ("Normal startup" if run == "normal" else "Safe start") + "</h2>")
        html.append('<div class="captures">')
        for label, (index, expected) in fixture[2].items():
            with Image.open(folder / run / (label + ".png")) as image:
                if image.size != (240, 240) or image.format != "PNG":
                    raise SystemExit(f"Invalid LCD capture {label}")
                rgb = image.convert("RGB").tobytes()
                checked(PPM + rgb, expected, label)
                Image.frombytes("RGB", (240, 240), rgb).save(dest / (label + ".png"))
            html.append(f'<figure><img src="{label}.png" alt="{label}" width="240" height="240">'
                        f'<figcaption>{index * 16} ms · {label.replace("-", " ")}</figcaption></figure>')
        raw = checked((folder / run / "work/audio.raw").read_bytes(), fixture[3], run)
        with wave.open(str(dest / (run + ".wav")), "wb") as wav:
            wav.setparams((2, 2, RATE, 0, "NONE", "NONE"))
            wav.writeframes(raw)
        html.append(f'</div><audio controls preload="none" src="{run}.wav"></audio>')
    (dest / "index.html").write_text("".join(html) + "</main></html>\n", encoding="utf-8")


def assemble(out, args):
    for directory in ["vm", "packages", "notices"]:
        (out / directory).mkdir()
    for name in ["room.js", "room.css", "demos.js"]:
        shutil.copyfile(APP / name, out / name)
    shutil.copyfile(ROOT / "web/sim/controls.js", out / "controls.js")
    shutil.copyfile(ROOT / "web/fm1pkg.js", out / "fm1pkg.js")
    (out / "vm/fm1_web.wasm").write_bytes(emulator(args.fetch))
    for original, target, expected in [("worklet.js", "vm/worklet.js", WORKLET_SHA),
                                       ("LICENSE", "notices/Emulator-MIT.txt", LICENSE_SHA)]:
        data = (APP / "vendor" / original).read_bytes().replace(b"\r\n", b"\n")
        (out / target).write_bytes(checked(data, expected, original))
    shutil.copyfile(ROOT / "LICENSE", out / "notices/LICENSE")
    entries = [] if args.community_only else list(packages(out, args.zip))
    notice = ""
    if entries:
        for p in [ROOT / "LICENSING.md", *sorted((ROOT / "LICENSES").glob("*.txt"))]:
            shutil.copyfile(p, out / "notices" / p.name)
        notice = '<p><a href="LICENSING.md">WZ component terms</a></p>'
        for fw in entries:
            link = fw["source"]
            if link:
                notice += f'<p><a href="../{link}">{fw["name"]} source</a></p>'
            else:
                notice += f'<p>{fw["name"]} is a local preview. Do not redistribute this build.</p>'
    html = (APP / "notices.html").read_text(encoding="utf-8")
    (out / "notices/index.html").write_text(html.replace("<!-- checkout-source -->", notice), encoding="utf-8")
    html = (APP / "index.html").read_text(encoding="utf-8")
    if not args.community_only and (APP / "design-review.html").is_file():
        shutil.copyfile(APP / "design-review.html", out / "design-review.html")
        html = html.replace("<!-- design-review -->",
                            '<a class="review-link" href="design-review.html">Design review</a>')
        directions = APP / "directions"
        if (directions / "index.html").is_file():
            (out / "directions").mkdir()
            # Only the reviewed study modules belong in a web or ZIP export.
            for file in ("index.html", "folio.css", "folio.js", "audition.js", "bass-prints.js",
                         "bass.js", "editions.js", "fields.js", "ink.js", "material.js", "note-trace.js",
                         "overview.js", "player.js", "ratings.js", "rhythm.js", "screens.js", "visual-noise.js"):
                if (directions / file).is_file():
                    shutil.copyfile(directions / file, out / "directions" / file)
    if args.capture:
        gallery(out, args.capture)
        html = html.replace("</main>", '<p><a href="captures/">WZ26 LCD and audio reference</a></p></main>')
    (out / "index.html").write_text(html, encoding="utf-8")
    entries.extend(json.loads((APP / "community.json").read_text(encoding="utf-8")))
    (out / "catalog.json").write_text(json.dumps(entries, indent=2) + "\n", encoding="utf-8")
    print(f"{len(entries)} firmwares")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fetch", action="store_true", help="download the digest-pinned VM if absent")
    parser.add_argument("--community-only", action="store_true", help="exclude local firmware packages")
    parser.add_argument("--zip", action="store_true", help="create a portable static site ZIP")
    parser.add_argument("--capture", type=Path, help="embed a passing native WZ26 capture directory")
    args = parser.parse_args()
    if args.community_only and args.capture:
        parser.error("Local WZ26 captures are excluded from the community-only site")
    BUILD.mkdir(exist_ok=True)
    out = BUILD / ("firmware-room-community" if args.community_only else "firmware-room")
    if out.is_symlink() or out.resolve().parent != BUILD.resolve():
        raise SystemExit(f"Unexpected output path {out}")
    # Assemble the ZIP only from this run, with no stale bundles or private files.
    with tempfile.TemporaryDirectory(dir=BUILD) as temp:
        stage = Path(temp) / "site"
        stage.mkdir()
        assemble(stage, args)
        if args.zip:
            name = "FM-1-Firmware-Room-Community" if args.community_only else "FM-1-Firmware-Room"
            print(shutil.make_archive(str(BUILD / name), "zip", stage))
        if out.exists():
            if not (out / "catalog.json").is_file() or not (out / "vm/worklet.js").is_file():
                raise SystemExit(f"Refusing to replace an unrecognized site at {out}")
            out.rename(Path(temp) / "old")
        try:
            stage.rename(out)
        except OSError:
            if (Path(temp) / "old").exists():
                (Path(temp) / "old").rename(out)
            raise
    print(out)


if __name__ == "__main__":
    main()
