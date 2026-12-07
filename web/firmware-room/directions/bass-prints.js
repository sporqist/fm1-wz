// SPDX-License-Identifier: GPL-3.0-only
import {partials,inkContours} from './material.js';
import {visualField} from './visual-noise.js';

// The drawings share time, note envelope and modeled harmonic energy. Each projects
// those quantities into a different space. The labels stay outside the illustration.
const voices=[0,2,4,6,8,9,10,11],columns=76;
const bandCache=new Map();
function bandLevels(tone){
  const key=Math.round(tone);
  if(!bandCache.has(key)){
    const all=partials(key/100);
    bandCache.set(key,voices.map((n,i)=>Math.min(1,all[n]*(1+i*.12))));
  }
  return bandCache.get(key);
}
function stamps(trace){
  return trace.points.map((sample,i)=>{
    const u=i/(columns-1),bands=bandLevels(sample.tone);
    return {...sample,u,x:5+u*216,bands,edge:Math.min(1,sample.amp*(.23+sample.tone*.0105))};
  });
}
function ribbon(p,top,bottom,fill,edge){
  if(top.length<2)return;
  p.line([...top,...bottom.slice().reverse()],null,1,fill);
  if(edge)p.line(top,edge,1.4);
}
function undertow(p,marks,grain,s){
  // The caustics belong to the water. A held key curls the medium around the
  // finger while the note's chronological geometry stays registered to the x axis.
  const focus=s.focus??.5,drive=s.energy||0,detail=2.5+2*(s.shape??.6);
  const caustic=(x,y)=>{
    const u=x/230,v=y/144,dx=u-focus,dy=v-.48;
    const spin=drive*2.7*Math.exp(-10*(dx*dx+dy*dy));
    const a=detail*(u-dy*spin),b=detail*.74*(v+dx*spin);
    const bend=grain(a*.72,b*.72,1);
    return grain(a+1.4*bend,b+grain(a*.55,b*.63,2),3)+.19*grain(a*2.1,b*2.1,4);
  };
  inkContours(p.ctx,230,144,5,caustic,[[-.55,p.panel],[-.42,p.bg],[-.08,p.panel],[.02,p.grid],[.075,p.panel],[.32,p.bg],[.56,p.grid],[.61,p.bg]]);

  // The deep current carries the fundamental even when the filter is closed. Opening
  // the filter splits successively higher bands off its upper edge into separate streams.
  const floor=m=>126-4*Math.sin(m.u*8);
  const surface=(m,k)=>{
    const phase=m.u*19+k*.52+grain(m.u*4,k*.24,1)*1.6;
    const spread=(k/7)*(m.tone/100)*74;
    return floor(m)-m.amp*(27+spread+8*Math.sin(phase)+4*Math.sin(phase*1.72));
  };
  const crest=marks.map(m=>[m.x,surface(m,0)-5*m.amp]);
  const bed=marks.map(m=>[m.x,floor(m)+2*m.amp]);
  ribbon(p,crest,bed,p.grid,p.light);
  for(let k=0;k<8;k++){
    const top=[],base=[];
    for(const m of marks){
      const power=m.amp*m.bands[k],edge=surface(m,k),thickness=Math.max(0,power-.055);
      top.push([m.x,edge-thickness*(5+2*Math.sin(m.u*24+k))]);
      base.push([m.x,edge+thickness*2.8]);
    }
    ribbon(p,top,base,[p.glint,p.light,p.muted,p.light,p.glint,p.muted,p.hot,p.hot][k]);
  }
  for(const m of marks.filter((_,i)=>i%5===0)){
    if(m.amp<.12)continue;
    const pocket=grain(m.u*9,.4,4);
    const y=floor(m)-m.amp*(10+5*pocket),r=1.7+2.7*m.bands[3]*m.amp+1.5*pocket;
    p.oval(m.x,y,r*1.35,r*.61,p.bg,p.muted);
    if(m.bands[5]*m.amp>.23){
      const top=surface(m,6);
      p.path(`M${m.x-2} ${top-5} q2 -4 5 -2`,null,p.hot);
    }
  }
  for(const m of marks)if(m.attack){
    p.line([[m.x,128],[m.x,117],[m.x+5,122]],null,1,p.light);
  }
  for(const m of marks)if(m.release){
    p.line([[m.x,Math.max(3,surface(m,7)-8)],[m.x,134]],p.hot,1);
    p.line([[m.x-3,133],[m.x,137],[m.x+3,133]],p.hot);
  }
  const last=marks.at(-1);
  if(last&&last.amp>.12){
    const y=surface(last,7);
    p.oval(last.x,y,2.4,2.4,p.ink);p.line([[last.x,y],[last.x,floor(last)]],p.light,1);
  }
}
function mycelium(p,marks,grain){
  // Side branches grow at their own meristems. Fresh tips explore the empty
  // space above the note, following the same local field as the small roots.
  function tendril(x,y,angle,length,depth,key,feed){
    const sap=grain(key*.7,depth*.64,2),reach=Math.min(1,Math.max(0,feed+.68*sap));
    if(reach<=.025||depth>5)return;
    const bend=angle+.64*grain(key*.38,depth*.49);
    const end=[x+Math.cos(bend)*length*reach,y+Math.sin(bend)*length*reach];
    p.path(`M${x} ${y} Q${x+length*.45*Math.cos(angle)*reach} ${y+length*.45*Math.sin(angle)*reach} ${end[0]} ${end[1]}`,null,depth<2?p.grid:p.muted,depth<2?1.8:1);
    if(reach<.75||depth===5){p.oval(...end,1.3+reach,1.1,p.light);return;}
    tendril(...end,bend-.42,length*.71,depth+1,key*2+.3,feed-.12);
    tendril(...end,bend+.55,length*.66,depth+1,key*2+1,feed-.20);
  }
  for(const [x,key] of [[15,1],[84,3],[160,7]]){
    const mark=marks[Math.min(marks.length-1,Math.round(x/216*75))];
    tendril(x,125-(mark?.edge||0)*54,-1.23,31,0,key,.75+(mark?.edge||0)*.62);
  }
  // Fanned roots share a trunk. The cutoff controls which forks get fed.
  let previous=null;
  for(let i=0;i<marks.length;i+=2){
    const m=marks[i],y=122-53*m.edge-(Math.sin(m.u*10)*10)*m.amp;
    if(previous)p.line([previous,[m.x,y]],p.light,2.4);
    previous=[m.x,y];if(m.amp<.05)continue;
    for(let k=1;k<7;k++){
      const power=m.amp*m.bands[k];if(power<.13)continue;
      const side=k%2?-1:1,tip=[m.x+7+k*.8,y+side*(k*7+5)*power*(1+.35*grain(m.u*6,k*.5))];
      p.line([[m.x,y],[(m.x+tip[0])/2,y+side*2],tip],k%2?p.hot:p.muted,1.5);
      if(power>.31&&i%4===0){
        p.line([tip,[tip[0]-3,tip[1]+side*4]],p.light);
        p.oval(tip[0]+1,tip[1]+side*2,2.2,1.6,p.hot);
      }
    }
  }
}
function afterimage(p,marks,grain){
  // Ocelli share a softly twisting pigment field. Each eye can acquire or
  // lose an inner ring while the scored feather records the held note.
  for(let row=0;row<5;row++)for(let col=0;col<12;col++){
    const u=col/11,v=row/4,ink=grain(u*3.1,v*2.4,1);
    const x=col*21+(row%2)*9,y=14+row*28+6*grain(u*3,v*2,2);
    const size=2.1+9*Math.max(0,ink+.16);
    p.oval(x,y,size*1.35,size*.67,p.panel,p.grid,1,ink*.8-.35);
    if(size>4)p.oval(x+1.5*ink,y,size*.58,size*.35,p.bg,p.grid,1,ink*.8-.35);
  }
  // A fringe grows on both sides of the dark central shaft. Gaps expose the release.
  for(let i=0;i<marks.length;i+=2){
    const m=marks[i],mid=65+Math.cos(m.u*5)*13;
    if(m.amp<.025)continue;
    for(const side of [-1,1]){
      const pigment=grain(m.u*8,side+2,1);
      const reach=(12+44*m.bands[6])*m.amp*(1+.22*pigment),tip=[m.x+9+7*m.bands[3],mid+side*reach];
      const root=[m.x,mid],knee=[m.x+3,mid+side*reach*.68];
      p.line([root,knee,tip,[m.x+8,mid+side*reach*.35]],side>0?p.muted:p.light,1,side>0?p.panel:p.grid);
      if(pigment>.08&&reach>12)p.oval(tip[0]-3,tip[1]-side*5,2+2*pigment,1.7,p.bg,p.hot);
      if(m.bands[5]*m.amp>.19)p.line([[m.x+5,mid+side*reach*.45],[tip[0]+4,tip[1]-side*5]],p.hot,1.5);
    }
    p.oval(m.x,mid,2,2,p.glint);
  }
}
function recordingDisc(p,marks,grain,s){
  const cx=109,cy=72,excite=s.energy||0;
  // Iron filings line up with two moving poles. Their direction reverses across the saddle.
  const poles=[[-39+18*grain(.1,.4),-12+22*grain(.7,1),1],[42+17*grain(1.7,.1),14+20*grain(.8,2),-1]];
  for(let j=0;j<12;j++)for(let i=0;i<20;i++){
    const x=i*12+(j%2)*5,y=5+j*12;let vx=0,vy=0;
    for(const [px,py,sign] of poles){
      const dx=x-cx-px,dy=y-cy-py,weight=sign/(16+dx*dx+dy*dy);
      vx+=dx*weight;vy+=dy*weight;
    }
    const a=Math.atan2(vy,vx)+.32*grain(i*.42,j*.38,2);
    const length=2+Math.min(3,Math.hypot(vx,vy)*60)+excite;
    const dx=Math.cos(a)*length,dy=Math.sin(a)*length;
    p.line([[x-dx,y-dy],[x+dx,y+dy]],Math.hypot(vx,vy)>.03?p.grid:p.panel,1.2);
  }
  for(let k=0;k<8;k++){
    const top=[],base=[],angle=m=>Math.PI*.73+m.u*Math.PI*1.53;
    for(const m of marks){
      const a=angle(m),r=15+k*6.4+2*grain(m.u*5,k*.54),band=m.amp*m.bands[k],size=Math.max(0,band-.055)*6.5;
      top.push([cx+(r+size)*1.3*Math.cos(a),cy+(r+size)*Math.sin(a)]);
      base.push([cx+r*1.3*Math.cos(a),cy+r*Math.sin(a)]);
    }
    ribbon(p,top,base,k<2?p.light:k<6?p.glint:p.hot);
  }
  for(const m of marks)if(m.attack||m.release){
    const a=Math.PI*.73+m.u*Math.PI*1.53;
    p.line([[cx+16*Math.cos(a),cy+12*Math.sin(a)],[cx+82*Math.cos(a),cy+63*Math.sin(a)]],m.release?p.hot:p.light,1.5);
  }
  p.oval(cx,cy,6,6,p.panel,p.muted);
}
function marquee(p,marks,grain){
  // Routed neon paths open and reconnect as the local voltage crosses a threshold.
  for(let row=0;row<8;row++)for(let col=0;col<17;col++){
    const x=col*14,y=6+row*16,v=grain(col*.31,row*.36,2);
    if(v<-.18)continue;
    const rise=grain(col*.31+.31,row*.36,2)>.12?-6:5;
    p.line([[x,y],[x+6,y],[x+10,y+rise],[x+14,y+rise]],v>.40?p.grid:p.panel,2);
    if(v>.46)p.rect(x+11,y+rise-1,3,3,p.muted);
  }
  for(let k=0;k<8;k++){
    const y=123-k*15;let run=null;
    for(let i=0;i<=marks.length;i++){
      const m=marks[i],strength=m?m.amp*m.bands[k]:0;
      if(strength>.14&&run===null)run=i;
      if((strength<=.14||i===marks.length)&&run!==null){
        const x=marks[run].x,end=marks[i-1].x+2,w=Math.max(2,end-x);
        p.path(`M${x} ${y} l4 -5 h${Math.max(0,w-4)} l-3 8 H${x} Z`,k<3?p.light:k<6?p.hot:p.glint);
        run=null;
      }
    }
    for(let i=0;i<marks.length;i+=4){
      const m=marks[i];if(m.amp*m.bands[k]>.24){
        const discharge=grain(m.u*8,k*.69,3),h=1+3*Math.abs(discharge);
        p.line([[m.x,y-1],[m.x+3,y-h],[m.x+7,y-1+discharge*2]],p.bg);
      }
    }
  }
}
function gatefold(p,marks,grain){
  // Adjacent faces share vertices. As the noise surface folds through a saddle
  // its preferred diagonal flips, changing the tessellation inside the ridges.
  const rows=[];
  for(let j=0;j<7;j++){
    const row=[];for(let i=0;i<14;i++){
      const n=grain(i*.34,j*.40);
      row.push([i*16+j*4-15,44+j*12-23*n,n]);
    }
    rows.push(row);
  }
  for(let j=0;j<6;j++)for(let i=0;i<13;i++){
    const a=rows[j][i],b=rows[j][i+1],c=rows[j+1][i+1],d=rows[j+1][i];
    const folded=a[2]+c[2]>b[2]+d[2];
    p.line(folded?[a,b,c]:[a,b,d],p.panel,1,folded?p.grid:p.panel);
    p.line(folded?[a,c,d]:[b,c,d],p.panel,1,folded?p.bg:p.grid);
  }
  const project=(m,k,h)=>[7+m.u*180+k*4,111-k*9-h];
  for(let k=7;k>=0;k--){
    const top=[],base=[];
    for(const m of marks){
      const h=m.amp*m.bands[k]*(21+4*k);
      top.push(project(m,k,h));base.push(project(m,k,0));
    }
    ribbon(p,top,base,k%2?p.grid:p.panel,k<3?p.light:k<6?p.muted:p.hot);
    for(let i=0;i<marks.length;i+=6)if(marks[i].amp*marks[i].bands[k]>.22)p.line([base[i],top[i]],p.grid);
  }
}
const printDrawings={tidal:undertow,orchid:mycelium,moth:afterimage,flux:recordingDisc,midway:marquee,raster:gatefold};
export const printNames={tidal:'Undertow',orchid:'Root signal',moth:'Afterfeather',flux:'Magnetic record',midway:'Neon score',raster:'Gatefold'};
export function drawBassPrint(p,theme,trace,s={}){
  const marks=stamps(trace);
  const energy=trace.live?(marks.at(-1)?.amp??0):0;
  printDrawings[theme](p,marks,visualField(s.variation,s.driftTime),{...s,energy});
}
