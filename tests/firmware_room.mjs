// SPDX-License-Identifier: GPL-3.0-only
// Run the shipped AudioWorklet with an in-process port and a 128-frame stereo device.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { runInThisContext } from 'node:vm';
import { resolve } from 'node:path';
import { demoScript } from '../web/firmware-room/demos.js';

const dir = resolve('build/firmware-room');
function checked(path, expected) {
  const data = readFileSync(path);
  assert.equal(createHash('sha256').update(data).digest('hex'), expected, path);
  return data;
}
const wasm = checked(resolve(dir, 'vm/fm1_web.wasm'), '4b5a993a50be27742954318e2c783c944bcc0b5e7f959ab7cbf6d1d726e7a5a0');
const catalogue = JSON.parse(readFileSync(resolve(dir, 'catalog.json')));
let Processor;
globalThis.sampleRate = 44100;
globalThis.AudioWorkletProcessor = class { constructor() { this.port = {}; } };
globalThis.registerProcessor = (_name, ctor) => { Processor = ctor; };
runInThisContext(checked(resolve(dir, 'vm/worklet.js'), '33fabc20a8b823a550ab9b2064b5904d87d5f3d6ad6eaeced90562fb0b77bd75').toString('utf8'));

const tests = catalogue.filter(fw => ['wz26', 'wz26-wifi', 'wz1.0-rc1'].includes(fw.id)).map(fw => [resolve(dir, fw.url), fw.demo, fw.sha256]);
const extra = process.argv.slice(2);
assert.equal(extra.length % 2, 0, 'pass pairs of .fwsc path and demo name');
for (let i = 0; i < extra.length; i += 2) tests.push(extra.slice(i, i + 2));
assert.ok(tests.length, 'build a WZ package or pass a .fwsc path and demo name');

for (const [path, name, digest] of tests) {
  const script = demoScript(name);
  assert.ok(script, 'unknown demo ' + name);
  const processor = new Processor();
  let time = 0, screens = 0, peak = 0, board = -1;
  processor.port.postMessage = m => {
    if (m.type === 'error') throw Error(m.message);
    if (m.type === 'booted') board = m.board;
    if (m.type !== 'frame') return;
    assert.equal(m.halted, 0, 'guest CPU halted');
    time = m.ms;
    if (m.lcd?.some(pixel => pixel !== m.lcd[0])) screens++;
  };
  await processor.port.onmessage({data: {type: 'boot', seq: 1, wasm, package: digest ? checked(path, digest) : readFileSync(path),
    mhz: 120, script: new TextEncoder().encode(script)}});
  assert.equal(board, 0, 'expected an FM-1');
  const output = [[new Float32Array(128), new Float32Array(128)]];
  for (let i = 0; i < 4600 && time < 6700; i++) {
    processor.process([], output);
    for (const channel of output[0]) for (const sample of channel) peak = Math.max(peak, Math.abs(sample));
  }
  console.log(path.split('/').pop(), {time, screens, peak});
  assert.ok(time >= 6700, 'guest clock advances');
  assert.ok(screens >= 2, 'firmware drew LCD frames');
  assert.ok(peak >= 0.003, 'audition produced PCM');
}
