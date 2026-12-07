// SPDX-License-Identifier: GPL-3.0-only
// One mark per sixteenth. Filled marks are hits. The accented mark is the playhead.
export const stagePages={
  orchid(p,s,beats){
    const {line,oval,path,light,hot,grid,panel,muted}=p;
    const at=i=>{const a=i*.78-.8,r=12+3.4*i;return [108+1.22*r*Math.cos(a),63+.83*r*Math.sin(a)];};
    line(Array.from({length:121},(_,i)=>at(i/8)),grid,2);
    const activePods=beats.flatMap((on,i)=>on?[i]:[]);
    activePods.forEach((i,j)=>{if(!j)return;const [x,y]=at(i),[u,v]=at(activePods[j-1]);
      path(`M${u} ${v} Q108 63 ${x} ${y}`,null,i<=s.step-1?light:grid,1.5);
      if(i+1===s.step)path(`M${(u+x)/2} ${(v+y)/2} Q${x} ${v} ${x} ${y}`,null,hot,2);});
    for(let i=0;i<16;i++){const [x,y]=at(i),c=i+1===s.step?hot:beats[i]?light:muted,r=beats[i]?6:4,angle=i*.78;
      oval(x,y,r+3,r*.6,beats[i]?c:panel,c,1,angle);if(i+1===s.step){oval(x,y,r+6+s.energy*3,r+5,null,hot,2);line([[108,63],[x,y]],hot);} }
    path('M7 22 H23 M7 22 V39 M210 109 H194 M210 109 V93',null,grid);
  },
  moth(p,s,beats){
    const {rect,oval,line,text,ink,panel,muted,grid,light,hot}=p;
    for(let i=0;i<16;i++){const x=8+i%4*51,y=3+Math.floor(i/4)*30,active=i+1===s.step;
      rect(x,y,47,26,active?hot:panel);rect(x+1,y+1,45,24,active?p.bg:panel);
      if(beats[i]){
        const ribs=1+beats[(i+15)%16]+beats[(i+1)%16],hatch=active&&s.energy>.08;
        p.path(`M${x+17} ${y+17} q2 -15 20 -11 q2 15 -20 11 Z`,hatch?hot:light,muted);
        for(let j=0;j<ribs+1;j++)line([[x+20+4*j,y+18],[x+23+4*j,y+7]],grid);
        if(hatch){p.path(`M${x+21} ${y+12} l5 -8 l4 7 l6 -6`,null,p.bg,2);line([[x+29,y+11],[x+39,y+6]],ink,2);}
      }
      else line([[x+23,y+16],[x+30,y+10]],grid);
      text(x+3,y+3,String(i+1),9,active?hot:muted);if(active)rect(x+2,y+22,42,2,ink);
    }
  },
  tidal(p,s,beats){
    const {line,path,oval,bg,light,hot,muted,grid,panel}=p;
    // A harbour seen from above. Read the outward channel left to right, then return.
    path('M0 0 H108 Q91 8 68 13 T30 24 L0 21 Z',panel,muted);
    path('M216 122 H66 Q84 111 112 106 T149 86 Q170 76 189 82 L216 71 Z',panel,muted);
    for(let j=0;j<3;j++){
      path(`M0 ${27+j*5} Q23 ${34+j*5} 52 ${21+j*4} T108 ${9+j*4}`,null,grid);
      path(`M${165+j*9} 122 Q157 ${102-j*3} 185 ${95-j*3} T218 ${86-j*3}`,null,grid);
    }
    const points=Array.from({length:16},(_,i)=>{const j=i<8?i:15-i;return [13+j*26.8, i<8?45-j*3.1+3*Math.cos(j*.8):94-j*3.4+3*Math.sin(j)];});
    line(points,grid);
    const channel=points.filter((_,i)=>beats[i]);if(channel.length>1){
      line(channel,light,1.5);for(let i=1;i<channel.length;i++){const [x,y]=channel[i],[u,v]=channel[i-1];
        p.path(`M${u} ${v} Q${(x+u)/2} ${(y+v)/2+7} ${x} ${y}`,null,muted);}}
    points.forEach(([x,y],i)=>{const active=i+1===s.step,c=active?hot:beats[i]?light:muted;
      if(beats[i]||active){path(`M${x} ${y-5} l4 5 l-4 5 l-4 -5 Z`,active?hot:bg,c,1.5);}
      else oval(x,y,1.8,1.8,muted);
      if(active){oval(x,y,8+s.energy*3,8+s.energy*3,null,hot);path(`M${x} ${y-5} v-14 l10 2 l-10 5`,hot,hot);}
    });
  },
  flux(p,s,beats){
    const {line,oval,rect,hot,light,grid,muted,panel}=p;rect(8,9,200,7,panel);rect(8,14,200,2,light);
    let previous=null;
    for(let i=0;i<16;i++){const x=13+i*12.6,active=i+1===s.step,shift=active?8+7*s.energy:0,end=x+shift*(i>8?-1:1),y=beats[i]?85:60;
      line([[x,17],[end,y]],active?hot:muted);oval(end,y+5,beats[i]?6:3,beats[i]?8:4,active?hot:beats[i]?light:panel,active?hot:grid);
      if(beats[i]){
        if(previous!==null){const span=end-previous,load=active?s.energy:0;
          p.path(`M${previous} 86 q${span*.5} ${15+load*10} ${span} 0`,null,active?hot:grid);
          if(active&&load>.16)p.path(`M${previous} 86 l${span*.34} -11 l${span*.24} 15 l${span*.42} -4`,null,light,2);}
        previous=end;
      }
      if(i%4===0)line([[x,109],[x,117]],light);else rect(x,111,1,3,grid);
    }
  },
  midway(p,s,beats){
    const {line,rect,oval,hot,light,muted,grid,panel}=p;
    const track=t=>{
      let lift=0;for(let i=0;i<16;i++)if(beats[i])lift+=27*Math.exp(-((t*15-i)**2)/.72);
      return [6+203*t,83-15*Math.sin(t*7)-lift];
    };
    const rail=Array.from({length:97},(_,i)=>track(i/96));line(rail,light,2);line(rail.map(([x,y])=>[x,y+5]),muted);
    for(let i=0;i<16;i++){const [x,y]=track(i/15);if(i%2===0){line([[x,y+6],[x,114],[x+11,y+20]],grid);}
      if(beats[i])oval(x,y,3,3,light);else rect(x,y,2,2,muted);}
    const [x,y]=track((s.step-1)/15),left=Math.max(0,Math.min(x-8,197));rect(left,y-12-s.energy*3,16,8,hot);oval(left+3,y-3,2,2,panel,hot);oval(left+12,y-3,2,2,panel,hot);
  },
  raster(p,s,beats){
    const {line,text,ink,bg,light,hot,panel,grid,muted}=p;
    for(let i=0;i<16;i++){const c=i%4,r=Math.floor(i/4),x=87+28*c-20*r,y=6+9*c+18*r,active=i+1===s.step,h=active?9+3*s.energy:4;
      line([[x-17,y+14],[x+7,y+22],[x+24,y+10],[x+24,y+10+h],[x+7,y+22+h],[x-17,y+14+h]],grid,1,panel);
      line([[x,y],[x+24,y+8],[x+7,y+20],[x-17,y+12]],active?ink:muted,1,active?hot:beats[i]?light:panel);
      if(beats[i]){
        if(c<3&&beats[i+1])line([[x+8,y+12],[x+31,y+20]],hot,3);
        if(r<3&&beats[i+4])line([[x+5,y+12],[x-11,y+28]],light,2);
        if(active&&s.energy>.1)line([[x-10,y+11],[x+1,y+5],[x+14,y+10],[x+4,y+17]],bg,2);
      }
      if(active||beats[i])text(x+4,y+5,String(i+1),9,bg,'center');
    }
  }
};

// Motion surfaces keep the underlying sweep and the step-nine override independently visible.
// At 120 BPM one sixteenth lasts 125 ms. Show the previous hit's remaining energy
// through the next part of the sweep, including between discrete step markers.
function lockTail(v,stepOffset){return Math.exp(-125*stepOffset/v);}
export const motionPages={
  orchid(p,s,v,sweep){
    const {line,rect,oval,hot,muted,panel,light,grid}=p;
    const y=n=>100-(n-40)*.42;
    for(let i=0;i<16;i++){const x=8+i*13,base=y(sweep(i+1)),last=i?y(sweep(i)):base;
      line([[x-6,last],[x-2,last],[x+2,base],[x+7,base]],light,2);line([[x,base+3],[x,111]],grid);
      oval(x,112,2,2,i+1===s.step?hot:panel,muted);}
    const x=112,yv=y(v);
    for(let j=1;j<8;j++){const h=lockTail(v,j),u=x+j*13;
      if(h>.025)line([[u-13,yv],[u-6,yv],[u,72-24*h],[u,80-24*h]],h>.2?hot:muted,1.5);}
    line([[x,y(sweep(9))],[x-8,y(sweep(9))-8],[x-8,yv],[x,yv]],hot,2);rect(x-4,yv-4,9,9,hot);oval(x,yv,2,2,panel);
    oval(x,yv,8+s.energy*4,8+s.energy*4,null,muted);
  },
  moth(p,s,v,sweep){
    const {line,oval,grid,light,hot,muted,panel}=p;
    for(let j=0;j<9;j++)line([[4,13+12*j],[212,13+12*j]],grid);
    for(let i=0;i<16;i++){const x=10+i*13,base=111-(sweep(i+1)-40)*.43,y=i===8?111-(v-40)*.43:base;
      p.path(`M${x} 4 Q${x-5} 32 ${x} ${y} Q${x+5} 99 ${x} 118`,null,i===8?hot:i+1===s.step?light:muted,i===8?3:1);
      oval(x,y,4,i===8?5+s.energy*2:3,i===8?hot:light);if(i===8)oval(x,base,6,3,panel,light);}
    for(let j=0;j<7;j++){
      const level=lockTail(v,j+.5);if(level<.024)continue;
      const x=114+j*13,y=103-70*level;
      p.path(`M${x-12} ${y+8} q7 -17 13 -4 t14 5`,null,j%2?light:hot,1.5);
      if(level>.20)p.path(`M${x-12} ${y+8} q10 7 15 -2`,null,hot);
    }
  },
  tidal(p,s,v,sweep){
    const {line,oval,rect,hot,light,grid,muted,panel}=p;
    const depth=n=>12+(n-40)*.47;
    const floor=Array.from({length:16},(_,i)=>[9+i*13,depth(sweep(i+1))]);
    line([[3,119],...floor,[211,119]],null,1,panel);line(floor,light,2);
    for(let j=0;j<4;j++)for(let i=0;i<15;i++)rect(7+i*14,22+j*25,2,1,grid);
    const x=113,y=depth(v);line([[x,6],[x,y]],hot,2);line([[x-6,y-4],[x,y+4],[x+6,y-4]],hot,2);oval(x,y,11+s.energy*6,4,null,muted);
    for(let j=1;j<5;j++){
      const strength=lockTail(v,j*.75);if(strength<.045)continue;
      const dx=16*j;p.path(`M${x-dx} ${y+4} Q${x} ${y+10+24*strength} ${x+dx} ${y+4}`,null,strength>.28?light:muted);
    }
    const sx=9+(s.step-1)*13;rect(sx-3,4,7,3,light);
  },
  flux(p,s,v,sweep){
    const {path,line,oval,hot,grid,light,muted,panel}=p,cx=110,cy=103;
    path('M20 96 Q32 -15 110 4 Q190 -8 200 96',null,grid,3);
    const at=(n,r)=>{const a=Math.PI+(n-40)/200*Math.PI;return [cx+r*Math.cos(a),cy+r*Math.sin(a)];};
    for(let i=0;i<=20;i++)line([at(40+i*10,i%5?80:75),at(40+i*10,86)],i%5?muted:light);
    for(let j=1;j<9;j++){
      const remaining=lockTail(v,j*.58);if(remaining<.035)continue;
      const high=at(40+remaining*180,70),low=at(40+remaining*180,53);
      line([low,high],remaining>.24?hot:muted,2);}
    line([[cx,cy],at(sweep(9),79)],light,3);line([[cx,cy],at(v,84)],hot,3);oval(cx,cy,9+s.energy*3,8,panel,hot);oval(cx,cy,3,3,light);
  },
  midway(p,s,v,sweep){
    const {line,oval,hot,light,muted,grid}=p;
    for(let j=0;j<6;j++)for(let i=0;i<12;i++)oval(8+17*i+(j%2)*8,10+j*17,1.8,1.8,grid);
    const pts=Array.from({length:16},(_,i)=>[7+i*13.4,103-(sweep(i+1)-40)*.40+(i%2?7:-7)]);
    line(pts,muted,2);const local=pts.map((xy,i)=>i===8?[xy[0],104-(v-40)*.46]:xy);line(local.slice(7,10),hot,2);
    let prev=local[8];for(let j=1;j<=6;j++){
      const tail=lockTail(v,j);if(tail<.04)break;const node=local[8+j],fork=[node[0],node[1]-tail*45];
      line([prev,fork,node],j%2?hot:light);prev=fork;
    }
    local.forEach(([x,y],i)=>oval(x,y,i===8?6:3,i===8?6:3,i===8?hot:light));const [x,y]=local[s.step-1];oval(x,y,7+s.energy*5,7+s.energy*5,null,hot);
  },
  raster(p,s,v,sweep){
    const {rect,line,hot,light,muted,grid,panel}=p;
    for(let i=0;i<16;i++){const x=6+13*i,base=107-(sweep(i+1)-40)*.45,y=i===8?107-(v-40)*.45:base;
      rect(x,y,11,111-y,i===8?hot:panel);line([[x,y],[x+11,y],[x+14,y-4]],i===8?hot:light,2);
      for(let h=y+6;h<110;h+=7)rect(x+1,h,9,1,i===8?muted:grid);
      if(i>8){const tail=lockTail(v,i-8);if(tail>.035){
        const height=tail*37;line([[x,y],[x,y-height],[x+11,y-height],[x+11,y]],hot,1.4);
        for(let j=5;j<height;j+=6)line([[x,y-j],[x+8,y-j-3]],muted);}}
      if(i===8){
        line([[x-3,base],[x+14,base]],light,2);
        if(s.step===9&&s.energy>.01){const lift=3+9*s.energy;line([[x-2,y-lift],[x+11,y-lift],[x+15,y-lift-3]],hot,2);}
      }
      if(i+1===s.step)rect(x,116,11,2+s.energy*2,hot);
    }
  }
};
