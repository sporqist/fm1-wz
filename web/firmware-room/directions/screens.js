// SPDX-License-Identifier: GPL-3.0-only
// Browser design studies. All drawing takes place on a 240px surface and is mapped
// to the direction's 16 RGB565 inks at the end. Nothing here enters the audio ISR.
import { drawSnare } from './fields.js';
import { lcdPen } from './ink.js';
import { exampleBassTrace } from './note-trace.js';
import { drawBassPrint,printNames } from './bass-prints.js';
import { bassPages } from './bass.js';
import { stagePages, motionPages } from './rhythm.js';
import { patchPages, linkPages } from './editions.js';

export const styles = {
  flux: {name:'Flux Well',family:'Magnetic liquid',colors:['#090c13','#edf6ff','#86dcff','#ff67c2','#a0b0ce','#495575','#19233a','#7379df']},
  moth: {name:'Moth Atlas',family:'Naturalist engraving',colors:['#101a16','#dce9b9','#a8ca80','#ecc076','#7a9662','#415747','#243529','#f9e8cb']},
  tidal: {name:'Tidal Glass',family:'Bioluminescence',colors:['#071a2b','#ddf6f1','#6ad9e2','#f8a495','#4d93ae','#345667','#142f45','#b4ccef']},
  midway: {name:'Neon Midway',family:'Night carnival',colors:['#201024','#ffecda','#ffab54','#fa6d9d','#b17690','#69445e','#382339','#fcb1c1']},
  raster: {name:'Raster Fold',family:'Vector arcade',colors:['#121317','#f2f6d8','#c2ee6f','#c7a4ff','#91a187','#535767','#2b2c37','#f4e3a8']},
  orchid: {name:'Circuit Orchid',family:'Cyberbotanical',colors:['#0b2426','#e4f2dc','#93e7b5','#ffbd6f','#75a498','#416c61','#193b3a','#d2d998']},
};
export const tasks = {
  stage:{title:'Play', name:'Night Parade', band:'SPLIT SET', control:'Playhead', min:1,max:16,initial:9,unit:'',hint:'Scrub one bar. The host plays tracks 1–4 and the guest plays 5–8.'},
  drum:{title:'Drum', name:'Wire Snare', band:'PERCUSSION', control:'Wire decay', min:40,max:240,initial:160,unit:' ms',hint:'Lengthen the wire tail while the pitched body and strike stay fixed.'},
  synth:{title:'Synth', name:'Lantern Bass', band:'MELODIC', control:'Brightness', min:0,max:100,initial:64,unit:'%',hint:'Move the timbre of a held note. Its gate and glide are independent.'},
  motion:{title:'Step lock', name:'Wire Decay', band:'PATTERN A', control:'Step 9 lock', min:40,max:240,initial:160,unit:' ms',hint:'Step 9 overrides a recorded sweep. Step 10 returns to its place on the curve.'},
  patch:{title:'Patches', name:'Patch Compare', band:'TRACK 02', control:'Audition wires', min:40,max:240,initial:160,unit:' ms',hint:'Compare a private revision with the shared snare before publishing it on a bar.'},
  link:{title:'Host / Join', name:'Two Players', band:'SESSION', control:'Join stage', min:0,max:3,initial:0,unit:'',hint:'Follow pairing, project transfer, a queued bar entry and finally both players in time.'}
};
const linkStates=['Enter code','Sync project','Join at bar 9','In time'];
export function valueLabel(task,v) {return task==='link'?linkStates[v]:v+tasks[task].unit;}

const to565 = (r,g,b) => [Math.round(Math.round(r*31/255)*255/31),Math.round(Math.round(g*63/255)*255/63),Math.round(Math.round(b*31/255)*255/31)];
function palette(style){
  const base=style.colors.map(x=>[1,3,5].map(i=>parseInt(x.slice(i,i+2),16)));
  return base.concat(base.map((rgb,i)=>rgb.map((v,k)=>(v+base[i===0?1:0][k])/2))).map(rgb=>to565(...rgb));
}
const inkTables=new Map();
function makeInks(style){
  const colors=palette(style), lut=new Uint8Array(32768);
  for(let key=0;key<lut.length;key++){
    const r=(key>>10)*255/31,g=(key>>5&31)*255/31,b=(key&31)*255/31;
    let best=Infinity;
    for(let i=0;i<colors.length;i++){
      const c=colors[i],d=(r-c[0])**2*2+(g-c[1])**2*3+(b-c[2])**2;
      if(d<best){best=d;lut[key]=i;}
    }
  }
  return {colors,lut,css:colors.map(rgb=>'rgb('+rgb.join(',')+')')};
}

export const pattern = [1,0,0,0,1,0,1,0,1,0,0,0,1,0,0,1];
export const sweep = step => Math.round(60+95*(step-1)/15);
// Descriptions follow the page, as do the drawing and its control mapping.
const pageNotes={
  orchid:[
    'Strike a stem to light its forks. Longer wires give the tips time to branch and flower.',
    'Brighten a held note to grow forks along its root. The earlier, darker stem stays in the drawing.',
    'Filled seed pods play. Adding a hit grafts a new branch into the spiral.',
    'Step nine takes the copper bypass. A longer decay reaches more contacts to its right.',
    'Read the two assay strips from left to right. The bands track how long each revision rings.',
    'Follow the traces from the open jacks through transfer. The return circuit closes on the downbeat.'
  ],
  moth:[
    'Strike a wing and watch ink pass from scale to scale. A longer tail exposes veins and eyespots.',
    'A held note lays down a feather from left to right. Brightness opens its barbs and a release thins them to a point.',
    'Watch the selected specimen hatch on a hit. Neighbouring hits change its ribs.',
    'Raise the ninth thread. The lock weaves into the following steps as its tail rings out.',
    'Each revision cuts a different number of facets into its lens. Strike either one to light its cuts in sequence.',
    'Two separate star groups exchange a route. The last stage closes a single constellation.'
  ],
  tidal:[
    'Tap two places. Wavefronts meet, cut channels and leave still pockets. Longer decay lets them overlap.',
    'Hold the water to curl it around your finger. Drag right to open the currents. The coral seam marks where you lifted.',
    'The lit buoys trace the playable channel. Adding a hit puts a new waypoint on the route.',
    'The sounding line sets the lock. A longer tail leaves more echoes below it.',
    'Compare the tanks side by side. Strike a revision to split bubbles above its open vents.',
    'Follow the cargo across the tide. When the guest joins, both pier flags take their shape from the same beat.'
  ],
  flux:[
    'Strike beneath the pool. Liquid pinches into drops and rejoins the surface. Two hits can feed neighbouring peaks.',
    'The note writes clockwise. Higher harmonics reach the outer grooves. The release cuts a seam across the record.',
    'Hit weights share a chain. Adding or removing one changes the span carrying the next impulse.',
    'The fine needle marks the sweep. The heavy needle sets the lock and the inner ticks show its release.',
    'Each pan carries a stack of weights. Change the local decay to restack it and tip the balance.',
    'Separate field lines bridge the poles during transfer. Loops close across the gap once both players share the clock.'
  ],
  midway:[
    'Wire decay rewires the wheel. A strike lights two routes around the rim and crosses into new chords.',
    'A note lights the lower tubes first. Brightening opens upper rows later in the same phrase.',
    'Each hit builds a crest in the track. Remove one and watch the car take the new grade.',
    'Step nine diverts the ball. A longer decay opens more return paths through the pegs.',
    'Each ticket punches its decay into eight pairs of holes. A strike stamps the selected ticket from left to right.',
    'The players pass a baton across the gap. A shared net and a joined grip close on the downbeat.'
  ],
  raster:[
    'Strike the mesh to flip its faces and open seams. Hit a second spot while the first fold is closing.',
    'Time runs along the folds. A brighter note raises the rear ridges. A release lets them fall together.',
    'Fill adjacent pads to join their contacts. The raised pad marks the current step.',
    'The lock lifts the ninth terrace. Its tail hatches the later terraces while the sweep keeps its original height.',
    'Solid cells mark shared decay and hatching marks the difference. A strike scans the selected revision.',
    'Read the two traces across the screen. Discovery bursts become data and replies, a waiting edge, then a common clock.'
  ]
};
const pageOrder=['drum','synth','stage','motion','patch','link'];
export const gestureNote=(theme,task)=>pageNotes[theme][pageOrder.indexOf(task)];

function localDrawing(p,x,y,w,h,nativeW,nativeH,render){
  const ctx=p.ctx;ctx.save();ctx.translate(x,y);ctx.scale(w/nativeW,h/nativeH);
  ctx.beginPath();ctx.rect(0,0,nativeW,nativeH);ctx.clip();render();ctx.restore();
}
function snarePage(p,theme,value,s,colors){
  const {ctx,text,rect,light,ink,muted,grid,panel,hot,bg}=p;
  text(9,8,'PERCUSSION',11,light);text(231,7,'WZ / 120',11,muted,'right');
  text(8,24,'Wire Snare',26,ink,'left','system-ui',750);
  drawSnare(ctx,theme,{x:4,y:57,w:232,h:117},colors,s);
  text(8,178,'WIRE DECAY',11,muted);text(231,171,value+' ms',22,ink,'right');
  const values=[['BODY','186 Hz'],['STRIKE',s.velocity+'%'],['WIRES',value+'ms'],['SPACE','18%']];
  values.forEach(([name,val],i)=>{const x=i*60,c=i===2?bg:ink;rect(x,202,59,38,i===2?hot:panel);text(x+4,205,name,10,i===2?bg:muted);text(x+4,220,val,13,c);});
  rect(8,198,224,1,grid);
}
function previousBassPage(p,theme,value,s){
  const {rect,text,bg,ink,grid,light,muted,panel,hot}=p;
  rect(0,0,32,240,panel);
  for(let i=0;i<14;i++){const y=3+i*16.8;rect(1,y,29,15,i===7?(s.held?hot:light):muted);if(![2,6].includes(i%7))rect(0,y-1,15,8,bg);}
  text(44,8,'LANTERN BASS',13,light);text(43,23,'A2',37,ink,'left','system-ui',650);
  text(231,20,'110 Hz',12,muted,'right');text(231,40,s.held?'GATE OPEN':'GATE FREE',11,s.held?hot:muted,'right');
  localDrawing(p,42,59,189,129,160,130,()=>bassPages[theme](p,s));
  text(43,192,'BRIGHTNESS',11,muted);text(230,185,value+'%',20,ink,'right');
  for(let i=0;i<22;i++){const h=5+i*.62;rect(43+i*8.6,230-h,6,h,i/22<value/100?hot:grid);}
}
let previewBrightness=null,previewNote=null;
function bassPage(p,theme,value,s){
  if(s.previousBass){previousBassPage(p,theme,value,s);return;}
  if(!s.noteTrace&&previewBrightness!==value){previewNote=exampleBassTrace(value);previewBrightness=value;}
  const trace=s.noteTrace||previewNote;
  p.text(9,7,'LANTERN BASS',11,p.light);
  p.text(231,7,'A2 / 110 Hz',11,p.muted,'right');
  p.text(8,23,printNames[theme],24,p.ink,'left','system-ui',700);
  localDrawing(p,5,49,230,144,230,144,()=>drawBassPrint(p,theme,trace,s));
  p.rect(8,197,224,1,p.grid);
  p.text(9,203,trace.gate,11,p.light);
  p.text(231,202,value+'%',16,p.ink,'right');
  p.text(9,221,theme==='flux'?'TIME CLOCKWISE':'TIME  →',11,p.muted);
  p.text(231,222,'BRIGHTNESS',10,p.muted,'right');
}
function performancePage(p,theme,s){
  const beats=s.beats||pattern;
  const {text,rect,ink,hot,light,muted,panel,bg}=p;
  text(8,5,'NIGHT PARADE',11,light);text(7,15,String(s.step).padStart(2,'0'),46,ink,'left','system-ui',800);
  text(72,40,'/ 16',16,muted);text(230,10,'120 BPM',15,ink,'right');text(230,35,'BAR '+String(s.bar).padStart(2,'0'),12,hot,'right');
  localDrawing(p,4,64,232,133,216,122,()=>stagePages[theme](p,s,beats));
  rect(0,199,240,41,panel);
  for(let i=0;i<16;i++){const x=8+i*14;rect(x,207,11,7,i+1===s.step?hot:beats[i]?light:bg);if(i+1===s.step)rect(x,216,11,2,ink);}
  text(8,223,s.running?'RUNNING':'STEP / MANUAL',10,muted);text(231,222,'SPLIT SET',11,light,'right');
}
function lockPage(p,theme,value,s){
  const {rect,text,hot,bg,ink,muted,grid,light}=p;
  rect(0,0,40,240,hot);text(20,7,'09',23,bg,'center','system-ui',800);
  p.ctx.save();p.ctx.translate(9,221);p.ctx.rotate(-Math.PI/2);text(0,0,'STEP LOCK',18,bg,'left','monospace',700);p.ctx.restore();
  text(48,9,'WIRE DECAY',17,ink);text(48,32,'PATTERN A  /  STEP '+String(s.step).padStart(2,'0'),10,muted);
  localDrawing(p,45,54,190,124,216,124,()=>motionPages[theme](p,s,value,sweep));
  rect(48,183,181,1,grid);text(48,191,'SWEEP',10,light);text(48,205,sweep(9)+' ms',15,ink);
  text(229,190,'OVERRIDE',10,hot,'right');text(230,203,value+' ms',21,hot,'right');
}
function revisionPage(p,theme,value,s){
  const {rect,text,hot,bg,ink,muted,light,panel}=p,delta=value-s.shared;
  rect(0,0,117,60,panel);rect(119,0,121,60,light);text(8,6,'SHARED / r'+s.revision,11,light);
  text(128,6,'LOCAL / EDIT',11,bg);text(8,24,s.shared+' ms',19,ink);text(127,23,value+' ms',19,bg);
  localDrawing(p,5,64,230,121,216,112,()=>patchPages[theme](p,s,(s.shared-40)/200,(value-40)/200));
  text(8,190,'WIRE DECAY',10,muted);text(231,186,(delta>0?'+':'')+delta+' ms',17,hot,'right');
  rect(0,212,240,28,panel);text(8,220,s.auditionShared?'AUDITION A':'AUDITION B',10,light);
  text(231,218,s.queued!==null?'QUEUED / '+(s.bar+1):delta===0?'IN SYNC':'PRIVATE EDIT',12,ink,'right');
}
function sessionPage(p,theme,value,s){
  const {rect,text,hot,bg,ink,muted,light,panel,grid}=p;
  rect(0,0,240,45,light);text(8,4,'DIRECT WI-FI',10,bg);text(8,16,['DISCOVER','TRANSFER','NEXT BAR','IN TIME'][value],21,bg,'left','system-ui',750);
  text(232,15,(value+1)+'/4',16,bg,'right');
  text(8,54,'HOST  1–4',12,ink);text(232,54,'JOIN  5–8',12,ink,'right');
  localDrawing(p,6,71,228,108,216,116,()=>linkPages[theme](p,s,value));
  const milestone=['Enter pair code','Sync project','Join at bar '+(s.bar+1),'Shared downbeat'][value];text(120,182,milestone,15,hot,'center');
  for(let i=0;i<4;i++)rect(8+i*56,205,51,3,i<=value?light:grid);
  rect(0,215,240,25,panel);text(8,222,'BT LOCAL',10,muted);text(231,222,'BT LOCAL',10,muted,'right');
}
export function paint(canvas,theme,task,value,live){
  if(!inkTables.has(theme))inkTables.set(theme,makeInks(styles[theme]));
  const inks=inkTables.get(theme),ctx=canvas.getContext('2d',{willReadFrequently:true}),p=lcdPen(ctx,inks.css);
  p.rect(0,0,240,240,p.bg);
  switch(task){
    case 'drum':snarePage(p,theme,value,live,inks.css);break;
    case 'synth':bassPage(p,theme,value,live);break;
    case 'stage':performancePage(p,theme,live);break;
    case 'motion':lockPage(p,theme,value,live);break;
    case 'patch':revisionPage(p,theme,value,live);break;
    case 'link':sessionPage(p,theme,value,live);break;
  }
  const frame=ctx.getImageData(0,0,240,240),data=frame.data;
  for(let i=0;i<data.length;i+=4){const c=inks.colors[inks.lut[(data[i]>>3)<<10|(data[i+1]>>3)<<5|data[i+2]>>3]];data[i]=c[0];data[i+1]=c[1];data[i+2]=c[2];}
  ctx.putImageData(frame,0,0);
}
