// SPDX-License-Identifier: GPL-3.0-only
import {partials,harmonicNumbers,inkContours} from './material.js';

// A perceptual selection of twelve harmonic bands, evaluated at the audition's filter cutoff.
const amount=a=>Math.max(0,Math.min(1,(a-.09)/.65));
const cycle=Math.PI*2;
export const bassPages={
  orchid(p,s){
    const bands=partials(s.shape),stops=[0,1,2,4,6,7,9,11];
    for(let i=0;i<8;i++){
      const x=12+19.2*i, k=amount(bands[stops[i]]),top=22+4.4*i,bottom=100;
      p.path(`M${x-6} ${top} v${bottom-top} q6 9 13 0 V${top}`,k>.15?p.panel:p.bg,k>.15?p.light:p.grid,2);
      p.oval(x+.5,top,6.5,2.7,p.bg,k>.15?p.hot:p.grid);
      if(k>0){
        const trace=Array.from({length:42},(_,j)=>{const t=j/41;return [x+4.4*k*Math.sin(t*(i+1)*Math.PI*2+s.energy*Math.sin(s.phase*7)),top+4+t*(bottom-top-6)];});p.line(trace,p.hot,1.5);
        p.path(`M${x} 103 v${5+i%2*4} l-5 5 v6`,null,p.light,2);
        const valveY=top+10;p.path(`M${x-6} ${valveY+3} l${9*k} ${-6*k}`,null,p.hot,2);
      }else p.line([[x-5,top+9],[x+5,top+9]],p.grid,2);
    }
    p.path('M5 122 H155 V113 M6 117 H63',null,p.hot,2);
  },
  moth(p,s){
    const bands=partials(s.shape),cx=80,cy=65;
    p.path('M80 0 Q72 14 80 22 M64 27 Q78 15 96 27',null,p.muted,2);
    p.path('M80 22 L109 44 L103 88 L80 108 L57 88 L51 44 Z',p.panel,p.light,2);
    for(let i=0;i<12;i++){
      const k=amount(bands[i]);if(k<.015)continue;
      const side=i%2?1:-1,row=Math.floor(i/2),y=42+row*8;
      const bend=4*Math.sin(s.phase*5+row*.67)*s.energy;
      const entry=[cx+side*(4+row),cy+row-3],glass=[cx+side*(25-row*.7),y],exit=[cx+side*(32+43*k),y+(row-2.5)*7+bend];
      p.line([[cx,92],entry,glass,exit],row%2?p.hot:p.light,1+k);
      if(s.held||s.energy>.18){p.line([glass,[exit[0],exit[1]+(side*4+row)*k],exit],null,1,row%2?p.grid:p.muted);}
    }
    p.path('M51 44 L80 56 L109 44 M57 88 L80 97 L103 88 M80 22 L80 56 L69 76 L80 97 L80 108',null,p.muted);
    p.path('M80 89 l-5 -9 l5 -16 l6 15 Z',p.hot,p.ink);
  },
  tidal(p,s){
    const bands=partials(s.shape),turns=1.72;
    const at=(t,rim=1)=>{const a=t*cycle*turns+.3,r=(5+65*t)*rim;return [82+Math.cos(a)*r,62+Math.sin(a)*r*.77];};
    const outside=Array.from({length:121},(_,i)=>at(i/120));p.line(outside,p.light,2,p.panel);
    for(let j=0;j<12;j++){
      const k=amount(bands[j]),t=.2+j*.061;
      // A chamber gets additional septa as this part of the spectrum rings.
      const walls=1+Math.floor(k*(2+3*s.shape));
      for(let m=0;m<walls;m++){
        const a=t+.061*m/walls,b=t+.061*(m+1)/walls,inner=v=>at(Math.max(0,v-1/turns));
        const cell=[inner(a),at(a),at((a+b)/2),at(b),inner(b)];
        const flowing=k>.05&&(j+Math.floor(s.phase*5))%3===0&&s.energy>.08;
        p.line(cell,k>.08?p.light:p.grid,1,flowing?p.hot:(j+m)%2&&k>.08?p.grid:p.panel);
      }
    }
    p.line(outside,p.light,2);p.oval(82,62,3,3,p.hot);
  },
  flux(p,s){
    const bands=partials(s.shape),ctx=p.ctx;
    ctx.save();ctx.translate(13,111);ctx.rotate(-.56);
    for(let i=0;i<12;i++){
      const x=6+12.4*i,k=amount(bands[i]);p.oval(x,0,4.5,12,null,k>.1?p.muted:p.grid,1,-.38);
      if(k>.11)p.path(`M${x-3} 12 q7 9 12 0`,null,i%2?p.hot:p.light);
    }
    const upper=[],lower=[],string=[];
    for(let i=0;i<=120;i++){
      const u=i/120,x=151*u,env=Math.sin(u*Math.PI);let mode=0;
      for(let j=0;j<bands.length;j++)mode+=amount(bands[j])*Math.sin(harmonicNumbers[j]*u*Math.PI)*Math.cos(j*.85+s.energy*Math.sin(s.phase*6+j))/(1+j*.18);
      const y=mode*11;upper.push([x,y-2*env]);lower.push([x,-y+2*env]);string.push([x,y]);
    }
    p.line([...upper,...lower.reverse()],null,1,p.panel);p.line(string,p.hot,2);p.line(upper,p.light);p.oval(0,0,3,3,p.ink);p.oval(151,0,3,3,p.ink);ctx.restore();
  },
  midway(p,s){
    const bands=partials(s.shape),cx=82,cy=51;
    p.path('M13 95 L131 88 L150 98 L28 111 Z',p.panel,p.light,2);p.path('M28 111 L150 98 V108 L28 121 Z',p.grid,p.muted);
    p.path('M24 96 V19 Q25 13 30 18 M113 91 Q146 79 143 65 Q138 59 123 72',null,p.hot,3);
    for(let family=0;family<2;family++){
      const points=Array.from({length:220},(_,i)=>{
        const t=i/219*cycle, colorShift=s.energy*Math.sin(s.phase*4)*.43;
        const x=Math.sin(t+family*.29)+.5*amount(bands[4])*Math.sin(3*t+colorShift);
        const y=Math.cos(t)+.62*amount(bands[7])*Math.cos(5*t+family*.5-colorShift)+.33*amount(bands[11])*Math.sin(7*t);
        return [cx+34*x,cy+22*y];});p.line(points,family?p.light:p.hot,family?1:2);
    }
    for(let i=0;i<8;i++)p.rect(42+i*10,99-i*.4,5,3,amount(bands[i])>.15?p.hot:p.grid);
  },
  raster(p,s){
    const {ctx}=p,bands=partials(s.shape);
    p.path('M7 9 L140 5 L153 13 V116 L19 123 L7 115 Z',p.panel,p.muted,2);p.path('M10 12 L138 9 V109 L11 116 Z',p.bg,p.grid);
    p.oval(56,62,44,44,p.panel,p.light,2);ctx.save();ctx.beginPath();ctx.arc(56,62,40,0,cycle);ctx.clip();ctx.translate(16,22);
    const field=(x,y)=>{const u=(x-40)/40,v=(y-40)/40,r=Math.hypot(u,v),a=Math.atan2(v,u);
      return Math.cos(r*Math.PI*2)+1.55*amount(bands[3])*Math.cos(3*a)*Math.sin(Math.PI*r)+1.8*amount(bands[8])*Math.sin(5*a+s.energy*Math.sin(s.phase*6))*Math.sin(r*6.5);};
    inkContours(ctx,80,80,2.5,field,[[-.85,p.grid],[-.25,p.hot],[-.01,p.panel],[.39,p.muted],[.62,p.bg],[1.05,p.light],[1.24,p.panel]]);ctx.restore();
    p.oval(116,34,15,15,p.panel,p.muted);p.oval(116,34,8,8,p.bg,p.hot);
    for(let i=0;i<8;i++)p.rect(104,55+i*5,Math.max(3,22*amount(bands[i+3])),2,i%2?p.hot:p.light);
    for(const [x,y] of [[15,17],[133,15],[16,109],[132,101]])p.oval(x,y,1.3,1.3,p.muted);
  }
};
