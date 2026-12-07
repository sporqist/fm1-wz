// SPDX-License-Identifier: GPL-3.0-only
import { BTN, ENC, HeldSet, KEYS, KEYBOARD } from './controls.js';
import { productOf } from './fm1pkg.js';
import { demoScript } from './demos.js';

const byId = id => document.getElementById(id);
const select = byId('firmware'), power = byId('power'), pause = byId('pause');
const cover = byId('cover'), status = byId('state'), level = byId('level');
const lcd = byId('lcd').getContext('2d', { alpha: false });
const picture = lcd.createImageData(240, 240);
const palette = new Uint32Array(65536);
for (let p = 0; p < palette.length; p++) {
  palette[p] = 0xff000000 | (Math.round((p & 31) * 255 / 31) << 16) |
    (Math.round(((p >> 5) & 63) * 255 / 63) << 8) | Math.round((p >> 11) * 255 / 31);
}
const pixels = new Uint32Array(picture.data.buffer);
const parts = new Map(), holds = new HeldSet();
const physicalButtons = [2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 0, 1];
const physicalEncoders = [0, 1, 6, 2, 3, 4, 5];
const limit = 8 * 1024 * 1024;
let catalogue = [], local = null, machine = null, wasm = null;
const selected = () => select.value === 'local' ? local : catalogue.find(fw => fw.id === select.value);
const message = text => { if (status.textContent !== text) status.textContent = text; };
const post = data => machine?.node?.port.postMessage(data);

function releaseAll() {
  for (const id of holds.releaseAll()) {
    post({ type: 'key', id, down: false });
    parts.get(id)?.classList.remove('pressed');
  }
}
function press(id, down, source) {
  if (!machine?.ready || machine.context.state !== 'running') return;
  const changed = down ? holds.press(id, source) : holds.release(id, source);
  if (!changed) return;
  parts.get(id).classList.toggle('pressed', down);
  post({ type: 'key', id, down });
}
function keyButton(label, id) {
  const button = document.createElement('button');
  button.type = 'button';
  button.textContent = label;
  button.dataset.id = id;
  parts.set(id, button);
  button.onpointerdown = e => {
    if (e.button !== 0) return;
    button.setPointerCapture(e.pointerId);
    press(id, true, e.pointerId);
  };
  button.onlostpointercapture = e => press(id, false, e.pointerId);
  // A focused hardware key is playable with the keyboard and assistive activation.
  button.onclick = e => {
    if (e.detail !== 0) return;
    const source = Symbol();
    press(id, true, source);
    setTimeout(() => press(id, false, source), 95);
  };
  return button;
}
for (const [i, b] of BTN.entries()) byId('buttons').append(keyButton(b.label, physicalButtons[i]));
for (const [i, e] of ENC.entries()) byId('encoder').add(new Option(e.label, physicalEncoders[i]));
for (const notes of [KEYS.slice(0, 12), KEYS.slice(12)]) {
  const bank = document.createElement('div'), whites = notes.filter(k => !k.black).length;
  bank.className = 'bank';
  bank.style.flexGrow = whites;
  let whiteIndex = 0;
  for (const key of notes) {
    const b = keyButton(key.name, 14 + key.n);
    b.className = key.black ? 'black' : 'white';
    if (key.black) {
      b.setAttribute('aria-label', key.name);
      b.textContent = '';
      b.style.left = (100 * whiteIndex / whites) + '%';
      b.style.width = (72 / whites) + '%';
    } else whiteIndex++;
    bank.append(b);
  }
  byId('keys').append(bank);
}

function turn(clicks) {
  if (machine?.ready && machine.context.state === 'running') post({ type: 'enc', enc: Number(byId('encoder').value), clicks });
}
byId('minus').onclick = () => turn(-1);
byId('plus').onclick = () => turn(1);
byId('master').oninput = e => { if (machine?.ready) post({ type: 'pot', value: Number(e.target.value) }); };
function computerKey(e, down) {
  const key = KEYBOARD[e.code];
  const id = key && (key.kind === 'key' ? 14 + key.id : physicalButtons[key.id]);
  if (!down) {
    if (key && holds.holds(id, e.code)) press(id, false, e.code);
    return;
  }
  if (e.ctrlKey || e.metaKey || e.altKey || !machine?.ready || e.target.closest('input,select,summary,a,textarea')) return;
  if (e.target.closest('button') && ['Space', 'Enter'].includes(e.code)) return;
  if (e.code === 'ArrowUp' || e.code === 'ArrowDown') {
    e.preventDefault();
    turn(e.code === 'ArrowUp' ? 1 : -1);
    return;
  }
  if (!key) return;
  e.preventDefault();
  if (!e.repeat) press(id, true, e.code);
}
addEventListener('keydown', e => computerKey(e, true));
addEventListener('keyup', e => computerKey(e, false));
addEventListener('blur', releaseAll);
document.addEventListener('visibilitychange', () => { if (document.hidden) releaseAll(); });

function stop(text = 'Powered off') {
  releaseAll();
  const old = machine;
  machine = null;
  if (old) {
    old.controller.abort();
    clearTimeout(old.timeout);
    old.node?.port.close();
    old.node?.disconnect();
    old.context.close().catch(() => {});
  }
  for (const b of parts.values()) b.classList.remove('lit', 'pressed');
  power.textContent = 'Start firmware';
  pause.hidden = true;
  byId('demo').disabled = false;
  level.value = 0;
  cover.hidden = false;
  message(text);
}
function pick() {
  stop();
  const fw = selected();
  byId('description').textContent = fw.description;
  byId('guide').textContent = fw.guide;
  byId('source').href = fw.source || 'https://github.com/sporqist/fm1-wz';
  byId('source').hidden = !fw.source;
  byId('demo-option').hidden = !fw.demo;
  power.disabled = false;
}
select.onchange = pick;
byId('file').onchange = e => {
  const file = e.target.files[0];
  e.target.value = '';
  if (!file) return;
  if (file.size < 960 || file.size > limit || !/\.fwsc$/i.test(file.name)) {
    message('Choose an FM-1 .fwsc file up to 8 MiB');
    return;
  }
  local = { id: 'local', name: file.name, file, description: 'Local FM-1 package · runs on this device', guide: 'Use the panel as you would on the hardware. This copy of the flash lasts for this run.' };
  if (/^Wanderzirkus-FM1-WZ(?:26(?:-WIFI)?|1\.0-RC1)\.fwsc$/i.test(file.name)) {
    local.demo = 'pads';
    local.guide = 'The demo presses HOME and plays the drum pads. When it finishes, tap F3, G3 and A3 to play.';
  }
  select.querySelector('[value=local]')?.remove();
  select.add(new Option(file.name, 'local'));
  select.value = 'local';
  pick();
};

async function fetchBytes(path, signal) {
  const response = await fetch(path, { signal });
  if (!response.ok) throw new Error('Download failed (HTTP ' + response.status + ')');
  return response.arrayBuffer();
}
async function loadPackage(fw, signal) {
  const bytes = fw.file ? await fw.file.arrayBuffer() : await fetchBytes(fw.url, signal);
  if (bytes.byteLength > limit || !/^FM-1(?:_|$)/.test(productOf(new Uint8Array(bytes)))) throw new Error('Choose a firmware package for the FM-1');
  if (fw.sha256) {
    const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', bytes));
    const hash = Array.from(digest, b => b.toString(16).padStart(2, '0')).join('');
    if (hash !== fw.sha256) throw new Error('Package differs from this catalogue version');
  }
  return bytes;
}
function buttonsForAudio(run) {
  if (!run.ready) return;
  const playing = run.context.state === 'running';
  pause.textContent = playing ? 'Pause' : 'Resume';
  if (!playing) { releaseAll(); level.value = 0; }
  message(playing ? 'Running' : 'Paused');
}
function received(run, m) {
  if (machine !== run) return;
  if (m.type === 'error') { stop(m.message); return; }
  if (m.type === 'booted') {
    if (m.board !== 0) { stop('This package needs a different device panel'); return; }
    run.ready = true;
    power.textContent = 'Power off';
    pause.hidden = false;
    post({ type: 'pot', value: Number(byId('master').value) });
    buttonsForAudio(run);
    power.blur();
  }
  if (m.type !== 'frame') return;
  if (m.halted) { stop('The emulated CPU halted'); return; }
  if (m.lcd) {
    for (let i = 0; i < pixels.length; i++) pixels[i] = palette[m.lcd[i]];
    lcd.putImageData(picture, 0, 0);
    cover.hidden = true;
    clearTimeout(run.timeout);
  }
  for (const [id, b] of parts) b.classList.toggle('lit', m.leds[id] > 0.1);
  run.analyser.getFloatTimeDomainData(run.wave);
  let peak = 0;
  for (const v of run.wave) peak = Math.max(peak, Math.abs(v));
  level.value = Math.max(peak, level.value * 0.91);
}
async function start() {
  const fw = selected();
  let run;
  try {
    if (!window.isSecureContext || !window.AudioContext) throw new Error('Open the app over HTTPS or localhost to play audio');
    const context = new AudioContext({ sampleRate: 44100, latencyHint: 'playback' });
    run = { context, controller: new AbortController(), ready: false };
    machine = run;
    if (navigator.audioSession) {
      try { navigator.audioSession.type = 'playback'; } catch { /* optional system routing */ }
    }
    message('Loading firmware…');
    power.textContent = 'Cancel';
    byId('demo').disabled = true;
    const signal = run.controller.signal;
    if (!context.audioWorklet) throw new Error('This browser needs AudioWorklet support');
    run.timeout = setTimeout(() => { if (machine === run) stop('Boot timed out. Start again to retry.'); }, 30000);
    const [module, pkg] = await Promise.all([
      wasm || fetchBytes('vm/fm1_web.wasm', signal), loadPackage(fw, signal),
      context.resume(), context.audioWorklet.addModule('vm/worklet.js'),
    ]);
    if (machine !== run) return;
    wasm = module;
    run.node = new AudioWorkletNode(context, 'fm1', { numberOfInputs: 0, outputChannelCount: [2] });
    run.analyser = context.createAnalyser();
    run.analyser.fftSize = 1024;
    run.wave = new Float32Array(run.analyser.fftSize);
    run.node.connect(run.analyser).connect(context.destination);
    run.node.port.onmessage = e => received(run, e.data);
    run.node.onprocessorerror = () => { if (machine === run) stop('Audio engine stopped. Start again to retry.'); };
    context.onstatechange = () => { if (machine === run) buttonsForAudio(run); };
    const script = byId('demo').checked && demoScript(fw.demo);
    post({ type: 'boot', seq: 1, wasm: module, package: pkg, mhz: fw.mhz || 120,
      script: script ? new TextEncoder().encode(script) : null });
  } catch (e) {
    if (!run || machine === run) stop(e.message);
  }
}
power.onclick = () => { if (machine) stop(); else start(); };
pause.onclick = async () => {
  const run = machine;
  if (!run?.ready) return;
  releaseAll();
  try {
    if (run.context.state === 'running') await run.context.suspend();
    else await run.context.resume();
  } catch (e) { if (machine === run) message(e.message); }
};

try {
  const r = await fetch('catalog.json', { cache: 'no-cache' });
  if (!r.ok) throw new Error('HTTP ' + r.status);
  catalogue = await r.json();
  for (const fw of catalogue) select.add(new Option(fw.name, fw.id));
  select.disabled = false;
  pick();
} catch (e) { message('Library unavailable · ' + e.message); }
