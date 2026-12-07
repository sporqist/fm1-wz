// SPDX-License-Identifier: GPL-3.0-only
// One sample every 20 ms, bounded to 1.5 seconds and frozen after the release.
export const bassTiming={attack:13,release:35,stab:90};
const traceStep=20,traceSize=76,tailEnd=6*bassTiming.release;
export function bassTrace(){
  const ring=new Array(traceSize);
  let origin=null,next=0,on=-Infinity,off=-Infinity,tone=0,force=0,atRelease=0;
  function reset(){origin=null;next=0;on=off=-Infinity;}
  function advance(now,includeNow){
    if(origin===null)return;
    const end=Math.min(now,off+tailEnd);
    const last=includeNow?Math.floor((end-origin)/traceStep):Math.ceil((end-origin)/traceStep)-1;
    next=Math.max(next,last-traceSize+1);
    for(;next<=last;next++){
      const time=origin+next*traceStep,age=time-on,closed=time>=off;
      const amp=closed?atRelease*Math.exp(-(time-off)/bassTiming.release):force*Math.min(1,Math.max(0,age/bassTiming.attack));
      ring[next%traceSize]={tone,amp,attack:age>=0&&age<traceStep,release:closed&&time-off<traceStep};
    }
  }
  function note(now,brightness,strength,held){
    if(origin===null||now-off>traceSize*traceStep){origin=now;next=0;}
    else advance(now,false);
    on=now;off=held?Infinity:now+bassTiming.stab;force=strength;tone=brightness;atRelease=force;
  }
  function bend(now,brightness,strength){
    if(origin===null||now>=off)return;
    advance(now,false);tone=brightness;force=strength;
  }
  function release(now){
    if(origin===null||now>=off)return;
    advance(now,false);atRelease=force*Math.min(1,(now-on)/bassTiming.attack);off=now;
  }
  function frame(now){
    if(origin===null)return null;
    advance(now,true);
    const points=Array.from({length:Math.min(next,traceSize)},(_,i)=>ring[(Math.max(0,next-traceSize)+i)%traceSize]);
    return {points,live:now<off+tailEnd,gate:now<off?'HOLD':now<off+tailEnd?'RELEASE':'LAST NOTE'};
  }
  return {reset,note,bend,release,frame};
}
// A labeled, silent example makes the selected patch inspectable before its first note.
export const sweepEnd=1220;
export function sweepTone(peak,age){return peak*(.18+.82*Math.min(1,Math.max(0,(age-140)/660)));}
export function exampleBassTrace(brightness,time=sweepEnd+tailEnd){
  const trace=bassTrace();trace.note(0,brightness*.18,.8,true);
  for(let t=traceStep;t<=Math.min(time,sweepEnd);t+=traceStep){
    trace.bend(t,sweepTone(brightness,t),.8);
  }
  if(time>=sweepEnd)trace.release(sweepEnd);
  return {...trace.frame(time),gate:'EXAMPLE',live:false};
}
