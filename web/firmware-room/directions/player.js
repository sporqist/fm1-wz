// SPDX-License-Identifier: GPL-3.0-only
import {styles,tasks,paint,gestureNote,pattern,sweep,valueLabel} from './screens.js';
import {bassTrace,sweepTone,sweepEnd} from './note-trace.js';
import {mountRatings} from './ratings.js';
import {audition} from './audition.js';
import {pageOverview} from './overview.js';

const clamp=(n,lo,hi)=>Math.max(lo,Math.min(n,hi));
const triggerNames={drum:'Hit snare',synth:'Hold bass',stage:'Step forward',motion:'Strike step 9',patch:'Strike local'};
const hints={
  drum:'Tap with one or two fingers. Drag sideways for decay and up for a harder hit.',
  synth:'Hold the screen to sustain A2. Drag sideways for brightness, then lift to release.',
  stage:'Tap for the next step, or tap a cell on the lower strip to jump there. Use Add or Remove hit to change the pattern, then start the loop.',
  motion:'Drag up to raise the decay on step 9. Run the loop to hear the sweep return on step 10.',
  patch:'Tap the left half to hear the shared revision. Drag on the right to edit the local one. Publish on the next bar while looping.',
  link:'Rehearse pairing, project transfer, and a guest joining on the downbeat. Both units show their local headphone output.'
};

export function mountPlayer(root, preferred='orchid', browse=true, initialPage='drum',artOptions={}) {
  const ui=Object.fromEntries([...root.querySelectorAll('[data-ui]')].map(el=>[el.dataset.ui,el]));
  const values=Object.fromEntries(Object.entries(tasks).map(([id,t])=>[id,t.initial]));
  const motion=window.matchMedia('(prefers-reduced-motion: reduce)'),sound=audition();
  let theme=Object.hasOwn(styles,preferred)?preferred:'orchid', second='',scene=Object.hasOwn(tasks,initialPage)?initialPage:'drum';
  const trace=bassTrace();let previousBass=false,demo=null,settleTimer=0;
  const strikes=[], beats=[...pattern];
  const exampleHits=[{ms:0,x:.23,gain:.77},{ms:105,x:.76,gain:1}];
  const speeds={still:0,drift:1,surge:2.6};
  let visualMode=Object.hasOwn(speeds,artOptions.motion)?artOptions.motion:(motion.matches?'still':'drift');
  let chosenMotion=Object.hasOwn(speeds,artOptions.motion);
  let variation=Number(artOptions.variation);
  if(!Number.isInteger(variation)||variation<1||variation>8)variation=1;
  let fieldTime=0,fieldStamp=null,idleTimer=0,panelVisible=true;
  let doubleTimer=0,inspectMs=null;
  function hasVisualField(){
    return scene==='drum'||(scene==='synth'&&!previousBass)||(scene==='link'&&(theme==='tidal'||second==='tidal'));
  }
  function drifting(){return hasVisualField()&&inspectMs===null&&panelVisible&&!document.hidden&&speeds[visualMode]>0;}
  function advanceField(now){
    if(fieldStamp!==null)fieldTime+=Math.max(0,now-fieldStamp)*speeds[visualMode]/1000;
    fieldStamp=drifting()?now:null;
  }
  function leaveInspection(){
    inspectMs=null;ui['strike-time'].value='Live';ui['strike-scrub'].value=0;
    ui['strike-scrub'].setAttribute('aria-valuetext','Live');
  }
  function inspectedFrame(live){
    if(inspectMs===null||scene!=='drum')return live;
    const hits=[];
    for(const event of exampleHits){
      if(event.ms>inspectMs)break;
      const age=inspectMs-event.ms,power=velocity/100*event.gain*Math.exp(-age/values.drum);
      hits.push({x:event.x,age:age/1000,power});
    }
    const last=hits.at(-1);
    return {...live,hits,energy:last.power,phase:last.age,driftTime:inspectMs/1000*speeds[visualMode],active:false};
  }
  let velocity=72,focus=.48, held=false,input=null, sounding=false, auditionShared=false;
  let shared=70, revision=3,queued=null,step=9,bar=8,running=false,anchor=0,lastTick=0;
  let echoArmed=false, stroke=null, recording=false, replayStart=0, cycle=-1, cursor=0, extraCursor=0;
  let onset=-Infinity, phaseBase=0, duration=160, strength=0, frame=0,lastDraw=-Infinity;
  function cue(force,ms,carryPhase=false){
    const now=performance.now();phaseBase=carryPhase&&Number.isFinite(onset)?phaseBase+(now-onset)/1000:0;
    onset=now;strength=force;duration=ms;wake();
  }
  function strike(force,ms,position=focus){
    const time=performance.now();
    strikes.push({time,ms,force,x:position});if(strikes.length>8)strikes.shift();
    cue(force,ms);
  }
  function playSnare(force,ms,x){
    strike(force,ms,x);if(sounding)sound.hit(ms,force);
  }
  function response(now){
    const elapsed=Math.max(0,(now-onset)/1000),force=velocity/100;
    const energy=held?force:strength*Math.exp(-elapsed/(duration/1000));
    const val=values[scene],t=tasks[scene];let shape=(val-t.min)/(t.max-t.min);
    if(scene==='stage')shape=(step-1)/15;
    if(scene==='motion'&&running&&step!==9)shape=(sweep(step)-40)/200;
    const hits=[];
    if(!motion.matches)for(const h of strikes){
      const age=Math.max(0,now-h.time),power=h.force*Math.exp(-age/h.ms);
      if(power>.009)hits.push({age:age/1000,power,x:h.x});
    }
    let noteTrace=scene==='synth'?trace.frame(now):null;
    if(noteTrace&&motion.matches&&held){
      // A stationary cross-section shows the held timbre, even before two time samples exist.
      const still=bassTrace();still.note(0,values.synth,force,true);
      noteTrace={...still.frame(700),live:false,gate:'HELD TONE'};
    }
    const active=energy>.009||hits.length>0||Boolean(noteTrace?.live);
    const stepFraction=running?Math.max(0,(now-anchor)/125)%1:0;
    return {shape,force,hits,beats,stepFraction,noteTrace,previousBass,variation,driftTime:fieldTime,driftSpeed:speeds[visualMode],energy:motion.matches?(held?force:0):active?energy:0,phase:motion.matches||!active?0:phaseBase+elapsed,focus,step,bar,running,held,velocity,shared,revision,queued,auditionShared,active};
  }
  function wake(){
    clearTimeout(idleTimer);idleTimer=0;
    if(!frame&&!document.hidden)frame=requestAnimationFrame(draw);
  }
  function draw(now){
    frame=0; if(!root.isConnected||document.hidden){quiet();return;}
    advanceField(now);
    if(demo)advanceDemo(now);
    if(running)clock(now);
    if(stroke&&!recording)replay(now);
    const live=inspectedFrame(response(now));
    if(now-lastDraw>=30||(!running&&!live.active)){
      paint(ui.surface,theme,scene,values[scene],live);
      if(second)paint(ui['second-screen'],second,scene,values[scene],live);
      lastDraw=now;
    }else{wake();return;}
    if(demo||running||(stroke&&!recording)||(!motion.matches&&live.active))wake();
    else if(drifting())idleTimer=setTimeout(wake,60);
  }
  function commit(value){if(value!==shared){shared=value;revision++;}queued=null;ui.message.textContent='Shared revision '+revision+' · '+shared+' ms';}
  function beat(){
    if(held||!beats[step-1])return;
    const force=velocity/100*(step%4===1?1:.62),ms=scene==='motion'?(step===9?values.motion:sweep(step)):scene==='patch'?shared:values.drum;
    if(scene==='synth')trace.note(performance.now(),values.synth,force,false);
    auditionShared=scene==='patch';strike(force,scene==='synth'?135:ms,(step-.5)/16);
    if(sounding&&scene!=='link'){if(scene==='synth')sound.note(values.synth,force,false);else sound.hit(ms,force);}
  }
  function clock(now){
    const tick=Math.floor((now-anchor)/125),diff=tick-lastTick;if(diff<=0)return;
    const offset=step-1+diff, bars=Math.floor(offset/16);lastTick=tick;step=1+offset%16;bar+=bars;values.stage=step;
    if(bars){if(queued!==null)commit(queued);if(values.link===2){values.link=3;if(scene==='link')ui.message.textContent='Both units entered together on bar '+bar+'.';}}
    if(scene==='stage'||scene==='link')readouts();beat();
  }
  function stopEcho(){
    if(stroke&&!recording&&held)release();
    echoArmed=false;recording=false;stroke=null;ui.echo.textContent='Loop gesture';ui.echo.setAttribute('aria-pressed','false');
  }
  function capturePoint(){
    if(!recording)return;
    const time=performance.now()-stroke.start;
    if(time>=1980)return;
    const point={time,value:values[scene],velocity,focus};
    const pts=stroke.points;
    if(pts.length>1&&time-pts.at(-1).time<22)pts[pts.length-1]=point;
    else pts.push(point);
  }
  function endStroke(){
    if(!recording)return;
    stroke.length=clamp(performance.now()-stroke.start,45,1990);recording=false;
    replayStart=performance.now()+Math.max(30,2000-stroke.length);cycle=-1;cursor=0;
    ui.echo.textContent='Stop gesture';ui.message.textContent='Repeating your gesture every bar. Play another to replace it.';wake();
  }
  function replay(now){
    const elapsed=now-replayStart;if(elapsed<0)return;
    const nextCycle=Math.floor(elapsed/2000),local=elapsed%2000;
    if(nextCycle!==cycle){
      cycle=nextCycle;cursor=0;extraCursor=0;release();
      const first=stroke.points[0];velocity=first.velocity;focus=first.focus;setParameter(first.value);press();
    }
    while(cursor<stroke.points.length&&stroke.points[cursor].time<=local){
      const p=stroke.points[cursor++];velocity=p.velocity;focus=p.focus;setParameter(p.value);
      if(scene==='drum'&&cursor>1)cue(velocity/100,values.drum);
    }
    while(extraCursor<stroke.taps.length&&stroke.taps[extraCursor].time<=local){
      const tap=stroke.taps[extraCursor++];
      playSnare(tap.force,tap.ms,tap.x);
    }
    if(held&&local>=stroke.length)release();
  }
  function playLoop(){
    endDemo();
    if(inspectMs!==null)leaveInspection();
    if(!running&&echoArmed){stopEcho();ui.message.textContent='';}
    if(!running){running=true;step=1;values.stage=1;anchor=performance.now();lastTick=0;beat();}
    else{running=false;if(queued!==null){queued=null;ui.message.textContent='Playback stopped. The local patch is ready to publish.';}}
    ui.loop.textContent=running?'Stop loop':'Start loop';ui.loop.setAttribute('aria-pressed',String(running));readouts();wake();
  }
  function readouts(){
    const t=tasks[scene],v=values[scene],reading=scene==='link'&&v===2?'Join at bar '+(bar+1):valueLabel(scene,v);
    ui.amount.min=t.min;ui.amount.max=t.max;ui.amount.value=v;ui.amount.setAttribute('aria-label',t.control);ui.amount.setAttribute('aria-valuetext',reading);
    ui.parameter.textContent=t.control;ui.reading.value=reading;ui.velocity.value=velocity;ui['velocity-out'].value=velocity+'%';
    ui.trigger.textContent=scene==='link'?['Pair units','Transfer project',running?'Await downbeat':'Cue downbeat','Pair again'][v]:triggerNames[scene];
    ui.commit.textContent=running?'Queue next bar':'Publish patch';
    ui['edit-step'].textContent=(beats[step-1]?'Remove':'Add')+' hit · '+String(step).padStart(2,'0');
    ui.pad.setAttribute('aria-label',styles[theme].name+' · '+ui.trigger.textContent+' · '+t.control+' '+reading);
    if(second)ui.pad2.setAttribute('aria-label',styles[second].name+' · '+ui.trigger.textContent+' · '+reading);
  }
  function configure(){
    const [bg,ink,primary,hot,,line,panel]=styles[theme].colors;
    for(const [key,value] of Object.entries({bg,ink,primary,hot,line,panel}))root.style.setProperty('--'+key,value);
    ui.style.value=theme;ui.name.textContent=styles[theme].name;ui.caption.textContent=styles[theme].name+' / '+tasks[scene].title;
    ui['strike-tools'].hidden=scene!=='drum';ui['edit-step'].hidden=scene!=='stage';ui.pair.hidden=!second;if(second)ui.caption2.textContent=styles[second].name+' / '+tasks[scene].title;
    ui['visual-settings'].hidden=!hasVisualField();ui['visual-motion'].value=visualMode;ui['visual-variation'].value=variation;
    ui['bass-tools'].hidden=scene!=='synth';ui['bass-version'].value=previousBass?'previous':'history';
    ui.gesture.textContent=scene==='synth'&&previousBass?'Earlier study. Hold the note and sweep brightness to compare its response.':gestureNote(theme,scene);ui.hint.textContent=hints[scene];ui['patch-tools'].hidden=scene!=='patch';ui.echo.hidden=scene!=='drum'&&scene!=='synth';
    root.querySelectorAll('[data-scene]').forEach(b=>b.setAttribute('aria-pressed',String(b.dataset.scene===scene)));
    readouts();lastDraw=-Infinity;refreshPages();wake();
  }
  function setParameter(n){
    const t=tasks[scene];values[scene]=clamp(Math.round(n),t.min,t.max);
    if(scene==='stage'){step=values.stage;}
    if(held&&scene==='synth'){
      trace.bend(performance.now(),values.synth,velocity/100);
      if(sounding)sound.bend(values.synth,velocity/100);
    }
    if(scene==='patch')auditionShared=false;
    readouts();wake();
  }
  function press(reference=false,targetStep=null){
    if(inspectMs!==null)leaveInspection();
    const force=velocity/100;auditionShared=reference;
    if(scene==='link'){
      if(values.link===2&&running){ui.message.textContent='Guest queued for bar '+(bar+1)+'.';}
      else{values.link=(values.link+1)%4;if(values.link===3){bar++;step=1;values.stage=1;}ui.message.textContent=['Ready to pair.','Peers paired.','Project ready.','Both players in time.'][values.link];}
      cue(force,270);
    }else if(scene==='stage'){
      if(targetStep===null&&step===16){bar++;if(queued!==null)commit(queued);if(values.link===2)values.link=3;}
      step=targetStep??(step%16+1);values.stage=step;strike(force,160,(step-.5)/16);if(sounding)sound.hit(values.drum,force);
    }else if(scene==='synth'){
      trace.note(performance.now(),values.synth,force,true);held=true;cue(force,120);if(sounding)sound.note(values.synth,force,true);
    }else{
      if(scene==='motion'){step=9;values.stage=9;}
      const decay=reference?shared:values[scene];strike(force,decay);if(sounding)sound.hit(decay,force);
    }
    readouts();
  }
  function release(){
    if(held){
      trace.release(performance.now());held=false;cue(velocity/100,120,true);sound.release();
      if(motion.matches){clearTimeout(settleTimer);settleTimer=setTimeout(wake,230);}
    }
    input=null;
  }
  function bindPad(button,drag){
    const start=(id,x,y,reference=false,targetStep=null)=>{
      if(input)return false;
      endDemo();
      if(echoArmed){release();stroke={start:performance.now(),points:[],taps:[],length:0};recording=true;capturePoint();ui.echo.textContent='Recording…';}
      press(reference,targetStep);input={id,button,x,y,reference,start:values[scene],force:velocity};return true;
    };
    button.addEventListener('pointerdown',e=>{
      if(e.button!==0)return;
      if(input){
        if(!drag||scene!=='drum'||e.pointerType!=='touch'||input.id===e.pointerId)return;
        e.preventDefault();
        const r=button.getBoundingClientRect(),x=clamp((e.clientX-r.left)/r.width,0,1),force=velocity/100;
        playSnare(force,values.drum,x);
        if(recording){
          const time=performance.now()-stroke.start;
          if(time<1980)stroke.taps.push({time,x,force,ms:values.drum});
        }
        return;
      }
      e.preventDefault();button.focus({preventScroll:true});
      let reference=false,targetStep=null;
      if(drag){
        const r=button.getBoundingClientRect();focus=clamp((e.clientX-r.left)/r.width,0,1);
        reference=scene==='patch'&&focus<.5;
        if(scene==='stage'&&(e.clientY-r.top)/r.height>=199/240)targetStep=clamp(Math.floor((focus*240-8)/14)+1,1,16);
      }
      if(start(e.pointerId,e.clientX,e.clientY,reference,targetStep))button.setPointerCapture(e.pointerId);
    });
    button.addEventListener('pointermove',e=>{
      if(!drag||input?.button!==button||input.id!==e.pointerId||input.reference)return;
      const r=button.getBoundingClientRect(),t=tasks[scene];focus=clamp((e.clientX-r.left)/r.width,0,1);
      if(scene!=='motion')velocity=clamp(Math.round(input.force+100*(input.y-e.clientY)/r.height),1,100);
      const delta=scene==='motion'?(input.y-e.clientY)/r.height:(e.clientX-input.x)/r.width;
      setParameter(input.start+(t.max-t.min)*delta);
      capturePoint();
      if(scene!=='synth')cue(velocity/100,scene==='drum'||scene==='patch'||scene==='motion'?values[scene]:165);
    });
    for(const event of ['pointerup','pointercancel','lostpointercapture'])button.addEventListener(event,e=>{if(input?.button===button&&input.id===e.pointerId){endStroke();release();}});
    button.addEventListener('keydown',e=>{if(e.key===' '||e.key==='Enter'){e.preventDefault();if(!e.repeat)start('key',0,0);}});
    button.addEventListener('keyup',e=>{if((e.key===' '||e.key==='Enter')&&input?.id==='key'){e.preventDefault();endStroke();release();}});
    button.addEventListener('blur',()=>{if(input?.button===button&&input.id==='key'){endStroke();release();}});
    button.addEventListener('click',e=>{if(e.detail===0&&!input){start('click',0,0);endStroke();release();}});
    button.addEventListener('contextmenu',e=>e.preventDefault());
  }
  function endDemo(){
    if(!demo)return;
    const previous=demo.previous;demo=null;release();values.synth=previous;
    ui['bass-sweep'].textContent='Play a sweep';readouts();wake();
  }
  function advanceDemo(now){
    const age=now-demo.start;
    if(age>=sweepEnd){endDemo();return;}
    const v=Math.round(sweepTone(96,age));
    if(v!==values.synth)setParameter(v);
  }
  ui['bass-sweep'].onclick=()=>{
    if(demo){endDemo();return;}
    if(running)playLoop();if(echoArmed)stopEcho();release();
    demo={start:performance.now(),previous:values.synth};trace.reset();setParameter(sweepTone(96,0));press();
    ui['bass-sweep'].textContent='Stop sweep';wake();
  };
  ui['visual-motion'].onchange=()=>{
    advanceField(performance.now());visualMode=ui['visual-motion'].value;chosenMotion=true;
    fieldStamp=null;lastDraw=-Infinity;refreshPages();wake();
  };
  ui['visual-variation'].onchange=()=>{
    variation=Number(ui['visual-variation'].value);fieldTime=0;fieldStamp=null;lastDraw=-Infinity;refreshPages();wake();
  };
  ui['bass-version'].onchange=()=>{previousBass=ui['bass-version'].value==='previous';configure();};
  mountRatings(root);
  ui.style.onchange=()=>{theme=ui.style.value;configure();};
  ui.comparison.onchange=()=>{second=ui.comparison.value;configure();};
  root.querySelectorAll('[data-scene]').forEach(button=>button.onclick=()=>{endDemo();clearTimeout(doubleTimer);leaveInspection();stopEcho();release();clearTimeout(settleTimer);scene=button.dataset.scene;trace.reset();strikes.length=0;onset=-Infinity;ui.message.textContent='';configure();});
  ui.amount.oninput=()=>{const v=Number(ui.amount.value);endDemo();if(scene==='synth'&&!held&&!running)trace.reset();setParameter(v);capturePoint();if(!held)cue(velocity/250,scene==='drum'?values.drum:140);};
  ui.velocity.oninput=()=>{velocity=Number(ui.velocity.value);capturePoint();if(held){trace.bend(performance.now(),values.synth,velocity/100);if(sounding)sound.bend(values.synth,velocity/100);wake();}else cue(velocity/100,155);readouts();};
  ui.echo.onclick=()=>{
    endDemo();
    if(echoArmed){stopEcho();ui.message.textContent='';}
    else {if(running)playLoop();echoArmed=true;ui.echo.setAttribute('aria-pressed','true');ui.echo.textContent='Cancel recording';ui.message.textContent='Play a gesture on the screen. Lift to repeat it every bar.';ui.pad.focus({preventScroll:true});ui.pad.scrollIntoView({block:'nearest'});}
  };
  ui['edit-step'].onclick=()=>{beats[step-1]=1-beats[step-1];readouts();refreshPages();wake();};
  ui.double.onclick=()=>{
    clearTimeout(doubleTimer);leaveInspection();
    const decay=values.drum,force=velocity/100;
    const play=event=>playSnare(force*event.gain,decay,event.x);
    const [first,second]=exampleHits;play(first);doubleTimer=setTimeout(()=>play(second),second.ms);
  };
  ui['strike-scrub'].oninput=()=>{
    clearTimeout(doubleTimer);if(running)playLoop();if(echoArmed)stopEcho();
    inspectMs=Number(ui['strike-scrub'].value);const label=inspectMs+' ms';
    ui['strike-time'].value=label;ui['strike-scrub'].setAttribute('aria-valuetext',label);lastDraw=-Infinity;wake();
  };
  ui.loop.onclick=playLoop;ui.reference.onclick=()=>press(true);
  ui.commit.onclick=()=>{if(running){queued=values.patch;ui.message.textContent='Queued '+queued+' ms for bar '+(bar+1)+'.';}else commit(values.patch);wake();};
  ui.sound.onclick=async()=>{
    ui.sound.disabled=true;
    try{if(sounding){sounding=false;await sound.disable();}else{await sound.enable();sounding=true;}}
    catch{ui.message.textContent='Audio is unavailable in this browser.';sounding=false;}
    finally{ui.sound.disabled=false;ui.sound.textContent=sounding?'Sound on':'Sound off';ui.sound.setAttribute('aria-pressed',String(sounding));}
  };
  function quiet(){
    endDemo();clearTimeout(idleTimer);idleTimer=0;fieldStamp=null;clearTimeout(doubleTimer);
    if(frame)cancelAnimationFrame(frame);frame=0;stopEcho();release();if(running)playLoop();strikes.length=0;trace.reset();onset=-Infinity;clearTimeout(settleTimer);
    if(sounding){sounding=false;sound.disable().catch(()=>{});ui.sound.textContent='Sound off';ui.sound.setAttribute('aria-pressed','false');}
    if(frame)cancelAnimationFrame(frame);frame=0;
  }
  document.addEventListener('visibilitychange',()=>{if(document.hidden)quiet();else wake();});
  window.addEventListener('pagehide',quiet);window.addEventListener('blur',()=>{if(input){endStroke();release();}});
  motion.addEventListener('change',()=>{
    advanceField(performance.now());
    if(!chosenMotion)visualMode=motion.matches?'still':'drift';
    fieldStamp=null;ui['visual-motion'].value=visualMode;lastDraw=-Infinity;wake();
  });
  const visibility=new IntersectionObserver(([entry])=>{
    advanceField(performance.now());panelVisible=entry.isIntersecting;fieldStamp=null;
    clearTimeout(idleTimer);idleTimer=0;
    if(panelVisible)wake();
  });
  visibility.observe(root.querySelector('.panels'));
  const refreshPages=pageOverview(root,
    ()=>({theme,values,live:response(performance.now())}),
    task=>{root.querySelector('[data-scene="'+task+'"]').click();ui.pad.focus({preventScroll:true});ui.pad.scrollIntoView({block:'nearest'});},browse);
  bindPad(ui.pad,true);bindPad(ui.pad2,true);bindPad(ui.trigger,false);configure();
}
