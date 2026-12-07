// SPDX-License-Identifier: GPL-3.0-only
// Optional local synthesis for the screen studies. Audio starts from the Sound button.
import {bassTiming} from './note-trace.js';
import {bassCutoff} from './material.js';

export function audition() {
  let context, output, noise, bass;
  async function enable() {
    if (!context) {
      const Audio = window.AudioContext || window.webkitAudioContext;
      context = new Audio(); output = context.createGain(); output.gain.value=.45;output.connect(context.destination);
      noise=context.createBuffer(1,context.sampleRate,context.sampleRate);
      let seed=317;const data=noise.getChannelData(0);
      for(let i=0;i<data.length;i++){seed=(Math.imul(seed,1664525)+1013904223)>>>0;data[i]=seed/2147483648-1;}
    }
    await context.resume();
  }
  function release(){
    if(!bass)return;
    const now=context.currentTime;
    bass.amp.gain.cancelScheduledValues(now);bass.amp.gain.setTargetAtTime(0,now,bassTiming.release/1000);bass.osc.stop(now+.19);bass=null;
  }
  function bend(timbre,force){
    if(!bass)return;
    bass.filter.frequency.setTargetAtTime(bassCutoff(timbre),context.currentTime,.018);
    bass.amp.gain.setTargetAtTime(.33*force,context.currentTime,.012);
  }
  function note(timbre,force,held){
    if(context?.state!=='running')return;
    release();const now=context.currentTime,osc=context.createOscillator(),amp=context.createGain(),filter=context.createBiquadFilter();
    osc.type='sawtooth';osc.frequency.value=110;filter.type='lowpass';filter.Q.value=1.5;filter.frequency.value=bassCutoff(timbre);
    amp.gain.setValueAtTime(.0001,now);amp.gain.linearRampToValueAtTime(.33*force,now+bassTiming.attack/1000);
    osc.connect(filter).connect(amp).connect(output);osc.onended=()=>{osc.disconnect();filter.disconnect();amp.disconnect();};osc.start();
    if(held)bass={osc,amp,filter};else{amp.gain.setTargetAtTime(.0001,now+bassTiming.stab/1000,bassTiming.release/1000);osc.stop(now+.32);}
  }
  function hit(decay,force){
    if(context?.state!=='running')return;
    const now=context.currentTime,body=context.createOscillator(),wires=context.createBufferSource(),hp=context.createBiquadFilter();
    body.frequency.setValueAtTime(230,now);body.frequency.exponentialRampToValueAtTime(186,now+.03);
    wires.buffer=noise;wires.loop=true;hp.type='highpass';hp.frequency.value=1100+force*1700;
    for(const [source,level,life] of [[body,.46*force,.055],[wires,.5*force,decay/1000]]){
      const gain=context.createGain(),end=now+4*life;
      (source===wires?source.connect(hp):source).connect(gain).connect(output);
      gain.gain.setValueAtTime(level,now);gain.gain.setTargetAtTime(0,now,life);gain.gain.setTargetAtTime(0,end,.003);
      source.onended=()=>{source.disconnect();gain.disconnect();if(source===wires)hp.disconnect();};source.start(now);source.stop(end+.02);
    }
  }
  async function disable(){release();if(context){const old=context;context=undefined;await old.close();}}
  return {enable,disable,note,hit,bend,release};
}
