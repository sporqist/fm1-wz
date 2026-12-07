// SPDX-License-Identifier: GPL-3.0-only
// Clip a sampled scalar field at several ink levels. Interpolated edges let two islands
// meet, split, or develop a hole without storing a bitmap or retaining frame history.
const tiles=[[],[[0,4,7]],[[4,1,5]],[[0,1,5,7]],[[5,2,6]],[[0,4,7],[5,2,6]],[[4,1,2,6]],[[0,1,2,6,7]],[[7,6,3]],[[0,4,6,3]],[[4,1,5],[7,6,3]],[[0,1,5,6,3]],[[7,5,2,3]],[[0,4,5,2,3]],[[4,1,2,3,7]],[]];
const bridges={5:[[0,4,5,2,6,7]],10:[[4,1,5,6,3,7]]};
export function inkContours(ctx,w,h,cell,field,bands){
  const cols=Math.ceil(w/cell)+1,rows=Math.ceil(h/cell)+1,samples=new Float32Array(cols*rows);
  for(let j=0;j<rows;j++)for(let i=0;i<cols;i++)samples[j*cols+i]=field(i*cell,j*cell);
  const px=new Float64Array(8),py=new Float64Array(8);
  for(const [threshold,color] of bands){
    ctx.beginPath();
    for(let j=0;j<rows-1;j++)for(let i=0;i<cols-1;i++){
      const idx=j*cols+i,a=samples[idx],b=samples[idx+1],c=samples[idx+cols+1],d=samples[idx+cols];
      const mask=(a>=threshold?1:0)|(b>=threshold?2:0)|(c>=threshold?4:0)|(d>=threshold?8:0);
      if(!mask)continue;const x=i*cell,y=j*cell;
      if(mask===15){ctx.rect(x,y,cell,cell);continue;}
      px[0]=px[3]=px[7]=x;px[1]=px[2]=px[5]=x+cell;py[0]=py[1]=py[4]=y;py[2]=py[3]=py[6]=y+cell;
      if((mask&1)!==((mask&2)>>1))px[4]=x+cell*(threshold-a)/(b-a);
      if(((mask>>1)&1)!==((mask>>2)&1))py[5]=y+cell*(threshold-b)/(c-b);
      if(((mask>>2)&1)!==((mask>>3)&1))px[6]=x+cell*(threshold-d)/(c-d);
      if((mask&1)!==((mask>>3)&1))py[7]=y+cell*(threshold-a)/(d-a);
      const polygons=bridges[mask]&&(a+b+c+d)*.25>=threshold?bridges[mask]:tiles[mask];
      for(const polygon of polygons){ctx.moveTo(px[polygon[0]],py[polygon[0]]);for(let n=1;n<polygon.length;n++)ctx.lineTo(px[polygon[n]],py[polygon[n]]);ctx.closePath();}
    }
    ctx.fillStyle=color;ctx.fill();
  }
}

// Both the local sawtooth audition and its drawings use this low-pass cutoff in Hz.
export const bassCutoff = brightness => 180+.48*brightness*brightness;
// Sample more densely near the fundamental. The final band lies just beyond the
// fully open cutoff. Perceptual weighting keeps the high bands legible on a 240px LCD.
export const harmonicNumbers=[1,2,3,4,6,8,11,15,20,27,36,48];
export function partials(shape){
  const cutoff=bassCutoff(shape*100);
  return harmonicNumbers.map(n=>1/(Math.pow(n,.18)*Math.sqrt(1+(110*n/cutoff)**4)));
}
// Finite propagation from a tap. Each strike keeps its own location, strength and decay.
export function waveAt(hits,x,y){
  let sum=0;
  for(const hit of hits){
    const distance=Math.hypot((x-hit.x)*1.8,(y-.52)*.85),travel=hit.age*3.2-distance;
    if(travel>=0)sum+=hit.power*Math.exp(-travel*1.6)*Math.sin(travel*21)/(1+distance*.7);
  }
  return sum;
}
