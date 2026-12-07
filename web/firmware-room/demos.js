// SPDX-License-Identifier: GPL-3.0-only
// Input events are scheduled in guest milliseconds so a slow host keeps the rhythm.
export function demoScript(name) {
  if (name === 'pads') {
    const events = ['1800:HOME', '1880:HOME^'];
    const notes = ['F3', 'A3', 'G3', 'A3'];
    for (let i = 0; i < 16; i++) {
      const t = 2400 + 250 * i, note = notes[i % notes.length];
      events.push(t + ':' + note + (i % 4 === 0 ? '@120' : '@104'), (t + 60) + ':' + note + '^');
    }
    return events.join(',');
  }
  if (name === 'chord') return '1800:C4@105,1990:E4@95,2180:G4@100,2790:G4^,2820:E4^,2850:C4^,3250:D4@105,3550:F4@100,3850:A4@105,4480:A4^,4510:F4^,4540:D4^';
  return '';
}
