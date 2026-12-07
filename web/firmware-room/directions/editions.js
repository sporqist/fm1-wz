// SPDX-License-Identifier: GPL-3.0-only
import {visualField} from './visual-noise.js';

// Shared and local values are expressed on the same 40–240 ms scale.
export const patchPages={
  orchid(p,s,old,edit){
    const {rect,oval,line,hot,light,muted,panel,grid}=p;
    for(const [row,n,color] of [[0,old,light],[1,edit,hot]]){
      const y=18+row*47;rect(4,y,205,32,panel);
      for(let j=0;j<13;j++){
        const x=10+j*15,tail=Math.exp(-j*23/(40+200*n)),selected=(row===0)===s.auditionShared;
        rect(x,y+3,1,25,grid);
        for(let band=0;band<4;band++)if(tail>(band+.5)/5){
          const bright=selected&&s.energy>.02&&Math.abs(j-s.phase*28)<2;
          rect(x+2+(band%2)*2,y+5+band*6,7+tail*3,3,bright?hot:color);}
      }
      const x=11+n*185,target=(row===0)===s.auditionShared;rect(x-2,y+2,5,28,color);oval(x,y+15,6+(target?s.energy*5:0),16,null,color);
    }
    line([[11+old*185,50],[11+edit*185,65]],hot,2);
  },
  moth(p,s,old,edit){
    const {ctx,path,oval,line,hot,light,muted,grid,panel}=p;
    for(const [cx,n,color,active] of [[67,old,light,s.auditionShared],[139,edit,hot,!s.auditionShared]]){
      oval(cx,54,45,43,panel,muted,2);ctx.save();ctx.beginPath();ctx.ellipse(cx,54,41,39,0,0,Math.PI*2);ctx.clip();
      const divisions=3+Math.round(n*9);
      for(let j=0;j<divisions;j++){
        const a=j*2*Math.PI/divisions,b=a+2*Math.PI/divisions,at=(r,t)=>[cx+r*Math.cos(t),54+r*.94*Math.sin(t)];
        const mid=(a+b)/2,depth=9+16*n,etched=[at(5,a),at(depth,mid),at(39,a),at(32,mid),at(39,b),at(depth,mid)];
        const lit=active&&s.energy>.02&&Math.abs(j/divisions-Math.min(.99,s.phase*2.7))<.24;
        line(etched,lit?hot:color,lit?2:1,lit?p.grid:null);
        if(n>.4)line([at(depth,mid),at(28,a),at(30,mid),at(28,b)],muted);
      }
      oval(cx,54,5,5,active?hot:panel,color);ctx.restore();
    }
    line([[161,88],[183,109]],grid,10);line([[163,88],[184,106]],light,2);
  },
  tidal(p,s,old,edit){
    const {path,rect,line,hot,light,grid,panel}=p;
    path('M17 7 V83 Q17 99 32 99 H70 Q85 99 85 84 V8 M128 8 V84 Q128 99 143 99 H183 Q199 99 199 83 V7',null,light,3);
    path('M85 81 H128 M85 89 H128',null,grid,2);
    for(const [x,n,c,active] of [[21,old,light,s.auditionShared],[132,edit,hot,!s.auditionShared]]){
      const y=86-64*n;
      rect(x,y,60,93-y,panel);const wave=Array.from({length:34},(_,i)=>[x+i*1.78,y+Math.sin(i*.27+(active?s.phase*5:0))*(1+(active?s.energy*7:0))]);line(wave,c,2);
      const vents=1+Math.round(n*4);
      for(let i=0;i<vents;i++){
        const vent=x+10+i*10;rect(vent-2,89,5,3,c);
        if(!active||s.energy<.02)continue;
        for(let j=0;j<4;j++){
          const rise=(s.phase*(1.9+i*.12)+j*.25)%1,cy=88-(88-y)*rise,split=rise>.52;
          for(const branch of split?[-1,1]:[0])p.oval(vent+branch*(rise-.52)*10,cy,split?1.6:2.8,split?2:3,null,c);
        }
      }
      for(let i=0;i<5;i++)line([[x+2,20+i*15],[x+8,20+i*15]],grid);
    }
    path('M99 77 L115 92 V77 L99 92 Z',hot);
  },
  flux(p,s,old,edit){
    const {line,oval,path,hot,light,muted,grid,panel}=p;
    const tilt=(edit-old)*21+Math.sin(s.phase*7)*s.energy*4,left=27-tilt,right=27+tilt;
    path('M89 102 L107 44 L125 102 Z',panel,muted,2);line([[26,left],[188,right]],light,4);oval(107,27,6,6,panel,hot);
    for(const [x,y,n,c] of [[31,left,old,light],[183,right,edit,hot]]){
      line([[x,y],[x-24,y+42],[x+24,y+42],[x,y]],muted);path(`M${x-26} ${y+42} Q${x} ${y+65} ${x+26} ${y+42} Z`,panel,c,2);
      const mass=Math.round(n*15);
      for(let level=0;level<4;level++)if(mass&(1<<level)){
        const w=4+level*3,base=y+41-level*5;
        path(`M${x-w} ${base} h${w*2} l-2 -5 h-${w*2-4} Z`,c,grid);
      }
      if(!mass)line([[x-5,y+39],[x+5,y+39]],c);}
    line([[77,105],[140,105]],grid,3);
  },
  midway(p,s,old,edit){
    const {path,oval,line,rect,hot,light,muted,bg,panel}=p;
    for(const [x,y,n,c,active] of [[9,11,old,light,s.auditionShared],[51,51,edit,hot,!s.auditionShared]]){
      path(`M${x} ${y} h144 v14 q-11 5 0 11 v16 h-144 v-15 q10 -6 0 -12 Z`,panel,c,2);
      const code=Math.round(40+200*n);
      for(let i=0;i<8;i++){
        const px=x+13+i*13,one=(code>>(7-i))&1,py=y+(one?12:24);
        oval(px,py,4,4,bg,c);rect(px-2,y+(one?24:12),4,1,muted);
        if(active&&s.energy>.025&&Math.abs(i-s.phase*26)<2.4)
          path(`M${px-5} ${py-6} l5 -3 l5 3 v10 l-5 3 l-5 -3 Z`,null,light,2);
      }
      for(let i=0;i<5;i++)rect(x+121,y+5+i*7,1,3,c);
      if(active)line([[x+9,y+34],[x+14+(n+s.energy*.09)*91,y+34]],c,3);
    }
  },
  raster(p,s,old,edit){
    const {rect,line,light,hot,muted,grid,panel}=p;
    const a=Math.round(old*48),b=Math.round(edit*48);
    for(let i=0;i<48;i++){const x=7+(i%12)*17,y=11+Math.floor(i/12)*21;
      rect(x,y,14,16,i<Math.min(a,b)?light:i<Math.max(a,b)?hot:panel);
      if(i>=Math.min(a,b)&&i<Math.max(a,b))line([[x+2,y+12],[x+11,y+3]],grid,2);
      if(i<(s.auditionShared?a:b)&&s.energy>.03&&Math.abs(i%12-s.phase*35)<3){
        line([[x+2,y+5],[x+6,y+11],[x+12,y+4]],p.bg,2);
      }
    }
    const k=Math.max(0,Math.min(47,(s.auditionShared?a:b)-1)),x=7+(k%12)*17,y=11+Math.floor(k/12)*21;
    line([[x-2,y-2],[x+16,y-2],[x+16,y+18],[x-2,y+18],[x-2,y-2]],p.ink,1+s.energy*2);
    rect(7,103,198,2,grid);rect(7,101,old*198,2,muted);rect(7,106,edit*198,2,hot);
  }
};

// Four stages: discovery, project transfer, queued downbeat, shared clock.
export const linkPages={
  orchid(p,s,stage){
    const {path,rect,oval,light,hot,panel,grid,muted}=p;
    for(const x of [25,186]){rect(x-16,41,32,48,panel);oval(x,65,11,11,p.bg,light,2);oval(x,65,6,6,grid,muted);}
    const end=stage?185:153,lift=stage===3?4*Math.sin(s.phase*6)*s.energy:0;
    const cable=`M25 65 C50 116 93 ${107+lift} 103 55 S141 13 ${end} 65`;
    path(cable,null,grid,8);path(cable,null,stage?hot:muted,3);rect(end-3,60,12,8,stage?light:muted);
    if(stage===0){path('M151 62 l9 -10 m-6 15 l13 -2 m-14 8 l9 8',null,hot,2);return;}
    for(let i=0;i<3;i++){
      const y=15+i*11;
      path(`M25 51 V${y} H${81+i*6} l7 5 H${stage===1?117+i*18:161} `,null,i===1?light:muted,2);
      if(stage===1)rect(111+i*18,y,9,7,hot);
      else path(`M161 ${y+5} H181 V43`,null,light);
    }
    if(stage===2){path('M94 69 H108 l14 -15 M123 69 h12',null,hot,3);oval(122,69,2,2,light);}
    if(stage===3){path('M94 69 H135 M33 81 V102 H181 V81',null,hot,2);for(const x of [25,186])oval(x,65,5,5,light);}
  },
  moth(p,s,stage){
    const {line,oval,hot,light,muted,grid}=p;
    oval(105,56,95,52,p.panel,grid);
    for(let j=0;j<28;j++){const a=j*Math.PI/14;line([[105+93*Math.cos(a),56+50*Math.sin(a)],[105+(j%7?89:83)*Math.cos(a),56+(j%7?48:44)*Math.sin(a)]],j%7?grid:muted);}
    p.path('M16 66 Q97 23 194 51 M34 25 Q116 88 182 83',null,grid);
    for(let i=0;i<23;i++){const a=i*2.39,r=Math.sqrt(i/23);oval(105+88*r*Math.cos(a),57+44*r*Math.sin(a),.8,.8,muted);}
    const stars=[[7,72],[33,27],[56,38],[77,11],[103,22],[119,57],[152,70],[177,45],[204,30],[141,96],[75,89],[22,104]];
    for(let i=0;i<stars.length;i++){const [x,y]=stars[i];oval(x,y,i%3?1.5:2.5,i%3?1.5:2.5,i%3?muted:light);}
    line(stars.slice(0,4),grid);line(stars.slice(6,10),grid);const route=[stars[1],stars[2],stars[4],stars[5],stars[6],stars[7],stars[8]];
    line(route,grid);line(route.slice(0,1+stage*2),hot,2);
    const meshes=[[[1,2,3],[6,7,8]],[[1,2,4],[4,5,6]],[[1,2,4],[4,5,6],[6,7,9]],[[1,2,4],[2,4,10],[4,5,10],[5,6,9],[6,7,9],[6,7,8]]];
    for(const [a,b,c] of meshes[stage])line([stars[a],stars[b],stars[c],stars[a]],stage===3?light:muted,1,stage===3&&a===5?p.grid:null);
    for(const i of [1,8]){const [x,y]=stars[i];line([[x-7,y],[x+7,y]],light);line([[x,y-7],[x,y+7]],light);oval(x,y,10+(i===1||stage===3?s.energy*4:0),10,null,hot);}
  },
  tidal(p,s,stage){
    const {path,line,rect,hot,light,grid,panel,muted}=p;
    const tide=visualField(s.variation,s.driftTime);
    for(let j=0;j<7;j++){
      const row=[];
      for(let i=0;i<43;i++){
        const x=i*5.2,u=x/216,warp=tide(u*3.1,j*.31);
        row.push([x,39+j*11+6*warp+3*Math.sin(u*19+j*.7+warp*3)]);
      }
      line(row,j%3?grid:muted);
      for(let i=3;i<40;i+=5){
        const foam=tide(i*.12,j*.51,2);
        if(foam>.16){
          const [x,y]=row[i],span=5+foam*17;
          path(`M${x} ${y} q${span*.4} ${-foam*11} ${span} -1 q${-span*.4} ${foam*8} ${-span} 1`,null,foam>.58?light:grid);
        }
      }
    }
    // Both flags render from the same musical beat when the guest is in time.
    // The local water may move even when the transport is stopped.
    const beat=(s.bar-1)*4+(s.step-1+(s.stepFraction||0))/4;
    const signal=visualField(s.variation,beat*1.6);
    for(const [pier,connected] of [[15,true],[178,stage===3]]){
      line([[pier,45],[pier,16]],muted,2);
      if(!connected)continue;
      const wind=signal(1.7,.3),fold=signal(3.2,1.1),tipY=20+7*wind;
      line([[pier,16],[pier+7,17-4*fold],[pier+19,tipY],[pier+11,tipY+3],
        [pier+18,tipY+7],[pier+7,25-3*fold],[pier,26]],stage===3?light:muted,1,stage===3?hot:panel);
      line([[pier+3,18],[pier+8,19-3*fold],[pier+12,tipY+1]],stage===3?panel:hot,1.2);
    }
    for(const x of [8,170]){rect(x,49,35,6,muted);rect(x+5,55,3,17,muted);rect(x+27,55,3,17,muted);}
    const x=28+stage*48, y=60+s.energy*Math.sin(s.phase*7)*3;
    for(let i=0;i<5;i++){
      const cx=stage===0?12+i*6:stage===1?x-15+i*6:stage===2&&i>1?x-16+(i-2)*6:174+i*6;
      const cy=stage===1||(stage===2&&i>1)?y-6:42;
      rect(cx,cy,5,5,i%2?hot:light);
    }
    if(stage===2)line([[166,50],[152,33]],hot,3);
    if(stage===3){line([[x-10,y],[169,50],[202,50]],light,3);path('M163 58 Q171 81 186 53',null,hot,2);}
    path(`M${x-17} ${y} l34 -2 l-6 10 h-20 Z`,panel,hot,2);rect(x-8,y-9,15,8,light);line([[x,y-10],[x,y-25],[x+8,y-20],[x,y-17]],hot);
  },
  flux(p,s,stage){
    const {path,rect,hot,light,grid,muted,panel}=p;
    for(let row=0;row<8;row++)for(let col=0;col<13;col++){
      const x=52+9*col,y=18+11*row,angle=(y-58)*Math.cos((x-52)/108*Math.PI)*.029+(3-stage)*.21*Math.sin(col*.8+row);
      const dx=2.8*Math.cos(angle),dy=2.8*Math.sin(angle);p.line([[x-dx,y-dy],[x+dx,y+dy]],grid);
    }
    const gap=29-stage*6;
    for(let i=0;i<9;i++){const offset=(i-4)*9.5;
      if(stage===0){path(`M46 59 q${65-gap} ${offset} 20 ${offset+13}`,null,grid);path(`M169 59 q-${65-gap} ${offset} -20 ${offset+13}`,null,grid);}
      else if(stage===1&&i%2){path(`M44 59 Q76 ${59+offset} 101 ${59+offset*.6} M115 ${59+offset*.6} Q145 ${59+offset} 170 59`,null,muted);}
      else if(stage===2&&i%3===0){path(`M45 59 Q79 ${59+offset*1.6} 105 ${59+offset*.6} Q125 59 105 ${59-offset*.6} Q79 ${59-offset} 45 59`,null,hot);}
      else path(`M45 59 C78 ${59+offset*1.35} 139 ${59+offset*1.35} 170 59`,null,i%3?muted:hot,i%3?1:2);}
    rect(13,40,34,38,panel);rect(169,40,34,38,panel);rect(40,40,7,38,hot);rect(169,40,7,38,light);p.text(24,49,'+',16,light);p.text(180,49,'−',16,hot);
  },
  midway(p,s,stage){
    const {line,oval,hot,light,grid,muted}=p;
    for(let i=0;i<2;i++){const side=i?-1:1,top=i?173:41,angle=.12+stage*.18+s.energy*.06*Math.sin(s.phase*6),x=top+side*64*Math.sin(angle),y=8+64*Math.cos(angle);
      line([[top-8,3],[x-8,y],[x+8,y],[top+8,3]],i?hot:light,2);oval(top,4,3,3,muted);
      oval(x,y+9,4,4,i?hot:light);line([[x,y+14],[x+side*3,y+25],[x-side*4,y+33]],muted,3);
      line([[x,y+16],[x+side*9,y+13],[x+side*(12+stage),y+9]],i?hot:light,2);}
    const netY=t=>91+19*Math.sin(Math.PI*t);
    for(let i=0;i<12;i++){
      const t=i/12,x=14+t*186,y=netY(t);
      if(stage<3&&i>=4+stage&&i<8-stage)continue;
      line([[x,y],[x+8,y-7],[x+16,netY((i+1)/12)]],stage===3?light:muted);
    }
    if(stage===1){for(let i=0;i<3;i++)oval(91+i*12,68-Math.sin(i*Math.PI/2)*10,3,3,hot);}
    if(stage===2)line([[91,77],[103,68],[117,76]],hot,3);
    if(stage===3){line([[88,64],[106,72],[126,64]],light,3);oval(106,72,5,5,hot);}
    line([[12,99],[58,110],[106,113],[162,109],[201,99]],grid,2);
  },
  raster(p,s,stage){
    const {line,rect,hot,light,grid,muted}=p;
    for(let i=0;i<16;i++)rect(5+i*13,8,1,94,grid);
    const masks=[
      [[1,1,0,0,0,0,1,1,0,0,0,0,1,1,0,0],[0,0,0,0,1,0,0,0,0,1,0,0,0,0,0,0]],
      [[1,0,1,1,0,1,0,0,1,1,0,1,0,1,1,0],[0,0,0,1,0,0,0,1,0,0,0,1,0,0,0,1]],
      [[1,0,0,0,1,0,0,0,1,0,0,0,1,0,0,0],[0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,0]]
    ];
    const clock=[1,0,0,0,1,0,0,0,1,0,0,0,1,0,0,0],lanes=stage===3?[clock,clock]:masks[stage];
    for(let row=0;row<2;row++){
      const y=38+row*43,pts=[];
      lanes[row].forEach((on,i)=>{const x=4+i*13,level=y-on*22;pts.push([x,level],[x+13,level]);
        if(stage===3&&row===0&&on)line([[x+1,19],[x+1,78]],muted);});
      line(pts,row?hot:light,2);line([[2,y+5],[211,y+5]],muted);
    }
    if(stage===2)p.path('M161 13 V91 m-4 -9 l4 5 l4 -5',null,hot,2);
    for(let i=0;i<4;i++)rect(5+i*53,100,47,5,i<=stage?hot:grid);
  }
};
