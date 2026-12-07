// SPDX-License-Identifier: GPL-3.0-only
import {exampleBassTrace,sweepTone,sweepEnd} from './note-trace.js';
import {paint,tasks,pattern} from './screens.js';

// A silent two-second example, isolated from the editable patch and the player's transport.
export function pageOverview(root,readState,openPage,initiallyOpen){
  const details=root.querySelector('[data-ui="page-overview"]');
  const preview=details.querySelector('[data-ui="page-preview"]');
  const cards=[...details.querySelectorAll('[data-page]')];
  const reduce=matchMedia('(prefers-reduced-motion: reduce)');
  const scrub=details.querySelector('[data-ui="bar-scrub"]'),position=details.querySelector('[data-ui="bar-position"]');
  let request=0,start=null,last=-Infinity,pinned=null;
  function render(frameTime=pinned){
    const {theme,values,live}=readState();
    const elapsed=frameTime??0;
    scrub.value=Math.round(elapsed/5)*5;position.value=scrub.value+' ms';scrub.setAttribute('aria-valuetext',position.value);
    const tick=Math.min(15,Math.floor(elapsed/125));
    for(const card of cards){
      const task=card.dataset.page,s={...live};let value=values[task];
      s.driftTime=elapsed/1000*(s.driftSpeed??1);s.noteTrace=null;s.hits=[];s.held=false;s.active=false;s.energy=0;s.phase=0;s.running=false;s.auditionShared=false;
      if(frameTime!==null){
        s.phase=elapsed/1000;s.stepFraction=elapsed/125%1;s.step=tick+1;s.running=true;
        const beats=s.beats||pattern;
        let lastHit=-Infinity;
        for(let i=0;i<=tick;i++)if(beats[i]){
          lastHit=i;const age=(elapsed-i*125)/1000,power=.85*Math.exp(-age/.175);
          if(!reduce.matches&&power>.009)s.hits.push({age,power,x:(i+.5)/16});
        }
        s.energy=reduce.matches?0:.85*Math.exp(-(elapsed-lastHit*125)/175);
        if(task==='drum')value=Math.round(40+200*Math.sin(elapsed*Math.PI/2000));
        if(task==='synth'){value=Math.round(sweepTone(90,elapsed));s.held=elapsed<sweepEnd;s.noteTrace=exampleBassTrace(90,elapsed);}
        if(task==='stage')value=s.step;
        if(task==='motion'||task==='patch')value=Math.round(80+130*Math.sin(elapsed*Math.PI/2000));
        if(task==='link')value=Math.min(3,Math.floor(tick/4));
      }
      s.shape=(value-tasks[task].min)/(tasks[task].max-tasks[task].min);
      paint(card.querySelector('canvas'),theme,task,value,s);
    }
  }
  function stop(){if(request)cancelAnimationFrame(request);request=0;start=null;preview.textContent='Preview one bar';}
  function animate(now){
    if(!details.open||document.hidden||!root.isConnected){stop();return;}
    if(now-last>=(reduce.matches?125:75)||now-start>=2000){render(Math.min(2000,Math.max(0,now-start)));last=now;}
    if(now-start>=2000){stop();render();return;}request=requestAnimationFrame(animate);
  }
  function refresh(){if(details.open){stop();render();}}
  details.addEventListener('toggle',()=>{if(details.open)refresh();else stop();});
  preview.onclick=()=>{if(start!==null){stop();render();return;}pinned=null;start=performance.now();last=-Infinity;preview.textContent='Stop preview';request=requestAnimationFrame(animate);};
  scrub.oninput=()=>{stop();pinned=Number(scrub.value);render();};
  for(const card of cards)card.onclick=()=>{stop();details.open=false;openPage(card.dataset.page);};
  document.addEventListener('visibilitychange',()=>{if(document.hidden)stop();else refresh();});
  details.open=initiallyOpen;
  return refresh;
}
