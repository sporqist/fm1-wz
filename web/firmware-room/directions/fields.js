// SPDX-License-Identifier: GPL-3.0-only
import {visualField} from './visual-noise.js';
import {lcdPen} from './ink.js';
import {inkContours,waveAt} from './material.js';

const turn=Math.PI*2;
const limit=x=>Math.max(0,Math.min(1,x));
function orchid(p,s){
  const {path,oval,line,bg,light,grid,hot,muted,panel}=p;
  // Signal reaches a fork before its children. Each arrived fork can wake two more tips.
  const crown=1.8+1.9*s.shape, hits=s.hits||[];
  function shoot(x,y,length,angle,depth,side,id){
    const arrival=hits.reduce((v,h)=>Math.max(v,h.power*Math.exp(-Math.abs(x/216-h.x)*2.1)*limit((h.age-depth*.048)*13)),0);
    const sap=s.grain(id*.32,depth*.62);
    const extent=limit(crown-depth+arrival*2.7+sap*(.20+depth*.21));
    if(extent<=0)return;
    const curl=.23*Math.sin(id*2.3)+.48*arrival*side+sap*.32;
    const endX=x+Math.cos(angle+curl)*length*extent,endY=y+Math.sin(angle+curl)*length*extent;
    const elbowX=x+Math.cos(angle)*length*.72*extent,elbowY=y+Math.sin(angle)*length*.72*extent;
    const color=arrival>.07?hot:depth<2?light:muted;
    path(`M${x} ${y} Q${elbowX} ${elbowY} ${endX} ${endY}`,null,color,Math.max(1,3.8-depth*.65));
    const reach=4+3*s.shape;
    path(`M${endX} ${endY} q${-side*reach} -9 ${side*reach} -7 q2 4 ${-side*reach} 7`,panel,depth%2?muted:light);
    if(extent<1||depth===5){
      if(arrival>.09||s.shape+sap*.56>.64){for(let i=0;i<5;i++){const a=i*turn/5;oval(endX+3*Math.cos(a),endY+3*Math.sin(a),2.8,1.7,i%2?hot:light,null,1,a);}}
      else oval(endX,endY,2.4,2.4,bg,hot);
      return;
    }
    if(arrival>.115&&depth>0&&depth<3){
      const offset=length*.55,tipX=endX-side*offset,tipY=endY+offset*.24;
      path(`M${elbowX} ${elbowY} Q${endX} ${endY+9} ${tipX} ${tipY} q4 -7 8 -6 q-1 6 -8 6`,panel,hot,2);
    }
    shoot(endX,endY,length*.74,angle-.48,depth+1,-1,id*2);
    shoot(endX,endY,length*.72,angle+.53,depth+1,1,id*2+1);
  }
  line([[14,91],[48,91],[57,84],[85,84]],grid,2);
  shoot(19,98,43,-.61,0,1,1);shoot(101,97,42,-.75,0,1,5);
}
function moth(p,s){
  const {ctx,path,oval,light,hot,muted,grid,panel,bg}=p;
  const hits=s.hits||[];
  for(const side of [-1,1]){
    ctx.save();ctx.translate(108,54);ctx.scale(side,1);
    const wing=new Path2D('M2 -1 C20 -30 67 -49 100 -46 Q107 -21 77 7 Q73 38 39 40 Q18 28 2 -1 Z');
    ctx.fillStyle=panel;ctx.fill(wing);ctx.strokeStyle=light;ctx.lineWidth=1.6;ctx.stroke(wing);ctx.save();ctx.clip(wing);
    for(let row=0;row<8;row++){
      const count=3+Math.floor(s.shape*3)+row%2;
      for(let j=0;j<count;j++){
        const x=6+(j+.5*(row%2))*100/count,y=-45+row*12;
        const distanceFromRoot=Math.hypot(x,y)*.0015;
        const ink=hits.reduce((n,h)=>{const distance=Math.abs((108+side*x)/216-h.x),a=h.age-distanceFromRoot-distance*.1;return a<0?n:Math.max(n,h.power*Math.exp(-a*3-distance*.8));},0);
        const pigment=s.grain(x*.037,y*.049,1);
        const split=limit((s.shape+ink*.95+pigment*.62-(.22+.12*((row+j)%4)))*2.5);
        const w=92/count,h=11-3*Math.sin(j+row),edge=ink>.16?hot:side>0?light:muted;
        path(`M${x} ${y} q${w*.65} -6 ${w} -1 q-3 ${h} ${-w*.9} ${h+2} Z`,ink>.24?edge:panel,edge);
        if(ink>.30&&((j+row)%3===1)){
          path(`M${x+2} ${y+2} q${w*.3} -2 ${w*.6} 1 l${-w*.18} 3 l${w*.23} 2 l${-w*.54} 4 Z`,bg,light);
        }
        if(split>0){path(`M${x+2} ${y+h} q${w*.36} ${-h*.82} ${w*.84*split} ${-h*split}`,null,ink>.24?bg:hot,1.7);}
        if(pigment>.05){
          const radius=Math.min(w*.38,1.3+pigment*w*.55);
          oval(x+w*.52,y+h*.54,radius,radius*.7,muted);
          if(radius>4)oval(x+w*.52,y+h*.54,radius*.62,radius*.4,bg);
        }
        if(split>.45)oval(x+w*.58,y+h*.22,3.1*split,1.8,bg,edge);
      }
    }
    ctx.restore();path('M0 -12 Q3 -22 15 -29',null,light);ctx.restore();
  }
  oval(108,54,4.2,19,hot);oval(108,37,4.6,4.6,light);for(let i=0;i<4;i++)p.line([[106,54+i*4],[110,54+i*4]],grid);
}
function tidal(p,s){
  const hits=s.hits||[],shape=s.shape;
  const field=(x,y)=>{
    const u=x/216,v=y/100,blend=shape*shape;
    const curl=s.grain(u*3.3,v*2.4);
    const bend=s.grain(u*4.5+curl*.9,v*1.9,1);
    const tide=Math.cos(v*Math.PI*2.7+.9*Math.sin(u*6)+1.8*curl);
    const standing=Math.cos(u*Math.PI*6)*Math.cos(v*Math.PI*2.2)-Math.cos(v*Math.PI*4)*Math.cos(u*Math.PI*2);
    const rest=.82*tide+blend*standing+.82*bend;
    let displaced=0;
    for(const hit of hits){
      const d=Math.hypot((u-hit.x)*1.5,(v-.52)*.77);
      const front=hit.age*2.7+.05,reach=limit((front-d)*12+.65);
      displaced+=hit.power*reach*Math.exp(-d*.8);
    }
    // A passing wave replaces the stationary pattern locally. Intersecting fronts
    // create temporary cells at their crests and cut holes at their troughs.
    return rest*(1-.88*limit(displaced*2.4))+4.8*waveAt(hits,u,v);
  };
  inkContours(p.ctx,216,100,4,field,[[-1.2,p.panel],[-.65,p.grid],[-.49,p.panel],[-.1,p.light],[.05,p.bg],[.47,p.muted],[.64,p.panel],[1.02,p.hot],[1.15,p.bg]]);
}
function midway(p,s){
  const cx=108,cy=50,r=44,n=19,hits=s.hits||[];
  const stop=i=>{const a=(i%n)*turn/n-Math.PI/2;return [cx+Math.cos(a)*r,cy+Math.sin(a)*r];};
  p.oval(cx,cy,r+2,r+2,null,p.grid);
  const weave=2+s.shape*6;
  for(let i=0;i<n;i++){
    const circ=i/n;
    const kick=hits.reduce((v,h)=>{
      const d=Math.abs(circ-h.x),dist=Math.min(d,1-d),front=h.age*1.7-dist;
      return front<0?v:v+h.power*Math.exp(-front*4)*Math.cos(front*8);
    },0);
    const rewired=Math.max(1.05,Math.min(16,weave+kick*10+3.1*s.grain(Math.cos(circ*turn)*1.6,Math.sin(circ*turn)*1.6)));
    const a=stop(i),skip=Math.floor(rewired),b=stop(i+skip),c=stop(i+skip+1),f=rewired-skip;
    const end=[b[0]+(c[0]-b[0])*f,b[1]+(c[1]-b[1])*f];
    const flashed=hits.some(h=>{const d=Math.abs(circ-h.x);return Math.abs(h.age*1.8-Math.min(d,1-d))<.075&&h.power>.09;});
    p.line([a,end],flashed?p.hot:i%3?p.muted:p.light,flashed?2.5:1);
    if(flashed){p.line([end,stop(i+2*skip),stop(i+2*skip+1)],p.hot,1.6);}
    p.rect(a[0]-2,a[1]-2,4,4,flashed?p.ink:i%3?p.light:p.hot);
  }
  // Side-banks count the crossings in the selected weave.
  for(const side of [-1,1])for(let i=0;i<Math.floor(weave);i++){
    const x=cx+side*(55+i*5),y=27+(i%3)*7;p.path(`M${x} ${y} q${side*9} 14 0 ${100-y*2}`,null,i%2?p.hot:p.grid);}
}
function raster(p,s){
  const hits=s.hits||[],rows=7,cols=14,nodes=[];
  for(let j=0;j<=rows;j++){
    const row=[];for(let i=0;i<=cols;i++){
      const u=i/cols,v=j/rows,wave=waveAt(hits,u,v);
      const grain=s.grain(u*3.7,v*2.1);
      const crease=Math.abs(Math.sin(u*(2.5+5*s.shape)*Math.PI+v*1.7+1.6*grain));
      row.push([6+u*177+v*28,89-v*47-crease*(7+18*s.shape)-wave*24,wave,grain]);
    }nodes.push(row);
  }
  for(let j=rows-1;j>=0;j--)for(let i=0;i<cols;i++){
    const a=nodes[j][i],b=nodes[j][i+1],c=nodes[j+1][i+1],d=nodes[j+1][i];
    const strain=(a[2]+c[2])*.5,turnFold=(Math.floor(s.shape*5+i*.45+j*.28+a[3]*1.7)%2)===0;
    const first=turnFold?[a,b,c]:[a,b,d],second=turnFold?[a,c,d]:[b,c,d];
    p.line(first,p.grid,1,Math.abs(strain)>.13?p.hot:turnFold?p.panel:p.grid);
    // Open seams expose the background, then stitch closed as each impulse decays.
    if(strain<.11)p.line(second,turnFold?p.light:p.muted,1,turnFold?p.bg:p.panel);
    else p.line([d,c],[p.light,p.hot][i%2],2);
  }
}
function flux(p,s){
  const sources=[],hits=s.hits||[],count=3+Math.floor(s.shape*5.99);
  for(let i=0;i<count;i++){
    const u=(i+.5)/count,x=12+192*u;
    const wake=hits.reduce((n,h)=>{
      const d=Math.abs(u-h.x),arrival=h.age*3.4-d;
      if(arrival<0)return n;
      return n+h.power*Math.exp(-d*3)*Math.cos(arrival*7.7);
    },0);
    const magnet=s.grain(u*6,.7);
    const weight=.78+.22*Math.sin(i*3+.4),height=12+weight*(9+14*s.shape)+31*wake+16*magnet;
    const radius=(14-s.shape*5)*Math.max(.5,1-wake*.55);
    sources.push([x,77-height*.48,radius,Math.max(3,height*.64),1]);
    const lift=s.shape*.62+Math.max(0,wake)*1.8+magnet*.72;
    if(lift>.49){
      const split=limit((lift-.49)*2.8);
      sources.push([x+(i%2?1:-1)*12*split,65-height*(.79+.72*split),4+2*split,4+4*split,.90]);}
  }
  for(const h of hits)if(h.power>.048){
    const t=limit(h.age*1.95),arc=Math.sin(t*Math.PI),launch=12+192*h.x;
    for(let i=-1;i<=1;i++){
      const radius=3+(i===0?5:3)*Math.sqrt(h.power);
      sources.push([launch+i*(6+24*arc),73-(i===0?58:40)*arc,radius,radius*(.85+.9*(1-t)),1.18]);
    }
  }
  function field(x,y){
    const pool=1.3*Math.exp(-((y-80)**2)/42-((x-108)**2)/12000);let n=pool;
    for(const [cx,cy,rx,ry,m] of sources){const dx=(x-cx)/rx,dy=(y-cy)/ry;n+=m/(.52+dx*dx+dy*dy);}
    return n;
  }
  inkContours(p.ctx,216,100,3.5,field,[[.83,p.glint],[.91,p.grid],[1.04,p.hot],[1.12,p.panel],[1.44,p.bg],[1.87,p.light],[2.02,p.panel]]);
}
const snares={orchid,moth,tidal,midway,raster,flux};
export function drawSnare(ctx,theme,box,inks,state){
  ctx.save();ctx.translate(box.x,box.y);ctx.scale(box.w/216,box.h/100);
  ctx.beginPath();ctx.rect(0,0,216,100);ctx.clip();snares[theme](lcdPen(ctx,inks),{...state,grain:visualField(state.variation,state.driftTime)});ctx.restore();
}
