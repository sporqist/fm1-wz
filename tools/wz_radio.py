#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Stage 0 radio experiments. Build and simulate offline. Never install firmware."""
import argparse
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'build/radio0'
BASE = OUT / 'fm1-base'
LINK = OUT / 'link'
PINS = {
    BASE: ('charlesvestal/fm1-base', '94bfb85395073f8816bba439e72fd1acc48c9f52'),
    BASE / 'bsp': ('hugelton/felucca-bsp', '7a9d4da25e966b7635b6282f6da87025a4568e7e'),
    OUT / 'optimist': ('w0ts/optimist', '517d1de2136f2b426257b8154dc39b7dd425068c'),
    LINK: ('Ableton/link', 'a8486ac313ad7c49942e4273eb6851f3e6b797d3'),
    LINK / 'modules/asio-standalone': ('chriskohlhoff/asio', '8806a6803cde7054c3049d3666d3ec36786568c5'),
}


def source(path, fetch):
    repo, sha = PINS[path]
    git = ['git', '-C', str(path), '-c', 'core.filemode=false', '-c', 'core.autocrlf=false']
    if not (path / '.git').exists():
        if not fetch:
            sys.exit(f'Missing {repo}. Use --fetch to download the pinned checkouts.')
        path.mkdir(parents=True, exist_ok=True)
        if any(path.iterdir()):
            sys.exit(f'Refusing to populate nonempty {path}')
        subprocess.run([*git, 'init', '-q'], check=True)
        subprocess.run([*git, 'fetch', '--depth=1', f'https://github.com/{repo}.git', sha], check=True)
        subprocess.run([*git, 'checkout', '--detach', sha], check=True)
    if subprocess.check_output([*git, 'rev-parse', 'HEAD'], text=True).strip() != sha:
        sys.exit(f'Unexpected revision in {path}. Expected {sha}.')
    if path != OUT / 'optimist':  # provenance only, never compiled
        subprocess.run([*git, 'diff', '--exit-code', '--ignore-submodules', 'HEAD', '--'], check=True)
    print(f'{repo} {sha}', flush=True)


def run(*args, cwd=ROOT, **kwargs):
    print('+', shlex.join(map(str, args)), flush=True)
    subprocess.run(args, cwd=cwd, check=True, **kwargs)


def suites():
    # The upstream sanitizer probe accepts a multi-word CC. Its simulator
    # subsequently treats CC as one executable, so keep CC a single path.
    cc = OUT / 'test-cc'
    cc.write_text('#!/bin/sh\nexec gcc -no-pie "$@"\n', encoding='utf-8')
    cc.chmod(0o755)
    env = dict(os.environ, CC=str(cc), PYTHON=sys.executable)
    env.pop('OUT', None)
    for suite in ('bt', 'wifi'):
        run('sh', f'tests/{suite}/run.sh', cwd=BASE, env=env)
    run(sys.executable, 'tools/build.py', 'tests/bta_app', '--host', cwd=BASE, env=env)
    run('tests/bta_app/build/host/bta_test_host', 'tests/bta_app/tests/bta.txt',
        'tests/bta_app/build/host', cwd=BASE, env=env)


def platform():
    """Measure the independent stacks together in a click example, without WZ."""
    if not os.environ.get('JIELI_TOOLCHAIN') or not os.environ.get('AC79_SDK'):
        sys.exit('Set JIELI_TOOLCHAIN and AC79_SDK to run platform builds')
    for audio in (False, True):
        app = OUT / ('ap-audio' if audio else 'ap-control')
        app.mkdir(exist_ok=True)
        sample = BASE / 'examples/link'
        for src in ('app.c', 'app.h', 'countdown.h', 'words.tsv'):
            shutil.copyfile(sample / src, app / src)
        config = (sample / 'fm1.toml').read_text(encoding='utf-8')
        config = config.replace('usb_audio_in = false', 'usb_audio_in = true')
        config += '\nwifi_ap = true\nbt_audio = ' + ('true' if audio else 'false') + '\n'
        (app / 'fm1.toml').write_text(config, encoding='utf-8')
        run(sys.executable, 'tools/build.py', app, cwd=BASE)


def interop():
    obj = OUT / 'lk.o'
    exe = OUT / 'interop'
    run('gcc', '-Os', '-c', BASE / 'link/link.c', '-o', obj)
    run('g++', '-std=c++17', '-O2', '-pthread', '-Wno-multichar', '-DLINK_PLATFORM_LINUX=1',
        '-I', LINK / 'include', '-I', LINK / 'modules/asio-standalone/include',
        '-I', BASE / 'link', 'tools/wz_radio_link.cpp', obj, '-o', exe)
    run(exe)
    if 'JIELI_TOOLCHAIN' in os.environ:
        # Isolate the port's code and one node, without a linker, network
        # adapter, firmware image or device. Size is pre-link, including rodata.
        tool = Path(os.environ['JIELI_TOOLCHAIN']) / 'pi32v2/bin/clang'
        target = OUT / 'lk-target.o'
        probe = OUT / 'lk-target.c'
        probe.write_text('#include "link.c"\nstruct lk_node probe_node;\n', encoding='utf-8')
        run(tool, '-target', 'pi32v2', '-mcpu=r3', '-Oz', '-fno-builtin', '-fno-common', '-I', BASE / 'link',
            '-c', probe, '-o', target)
        run('size', target)
        run('nm', '-u', target)


def schedule():
    exe = OUT / 'schedule'
    obj = OUT / 'schedule.o'
    run('gcc', '-O2', '-std=c11', '-Wall', '-Wextra', '-Werror', '-Ifirmware/third_party/libsbc/include',
        '-c', 'tools/wz_radio_sched.c', '-o', obj)
    run('gcc', '-O2', '-std=c11', '-Ifirmware/third_party/libsbc/include',
        obj, 'firmware/third_party/libsbc/src/bits.c',
        'firmware/third_party/libsbc/src/sbc.c', '-lm', '-o', exe)
    run(exe)


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--fetch', action='store_true', help='download missing pinned third-party sources')
    ap.add_argument('--only', choices=['suites', 'interop', 'schedule', 'platform'])
    options = ap.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    if options.only != 'schedule':
        for path in PINS:
            if options.only in ('suites', 'platform') and path not in (BASE, BASE / 'bsp'):
                continue
            if options.only == 'interop' and path in (BASE / 'bsp', OUT / 'optimist'):
                continue
            source(path, options.fetch)
    for task in (suites, interop, schedule, platform):
        if task is platform and options.only != 'platform':
            continue
        if not options.only or options.only == task.__name__:
            task()
