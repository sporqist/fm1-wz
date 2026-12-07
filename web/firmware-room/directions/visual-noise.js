// SPDX-License-Identifier: GPL-3.0-only
// A repeatable 3-D value field. Neighbouring points and successive time slices
// interpolate the same lattice. Drawing consumes no random state from the instrument.
const noiseTable=new Uint8Array(512);
{
  const values=Array.from({length:256},(_,i)=>i);
  let seed=0x5ca1ab1e;
  for(let i=255;i>0;i--){
    seed=(Math.imul(seed,1664525)+1013904223)>>>0;
    const j=Math.floor(seed/4294967296*(i+1));
    [values[i],values[j]]=[values[j],values[i]];
  }
  noiseTable.set(values);noiseTable.set(values,256);
}
const noiseEase=t=>t*t*(3-2*t);
const noiseMix=(a,b,t)=>a+(b-a)*t;
function volumeNoise(x,y,z){
  const ix=Math.floor(x),iy=Math.floor(y),iz=Math.floor(z);
  const u=noiseEase(x-ix),v=noiseEase(y-iy),w=noiseEase(z-iz);
  const xi=ix&255,yi=iy&255,zi=iz&255;
  const left=noiseTable[xi]+yi,right=noiseTable[xi+1]+yi;
  const a=noiseTable[left]+zi,b=noiseTable[right]+zi,c=noiseTable[left+1]+zi,d=noiseTable[right+1]+zi;
  const low=noiseMix(noiseMix(noiseTable[a],noiseTable[b],u),noiseMix(noiseTable[c],noiseTable[d],u),v);
  const high=noiseMix(noiseMix(noiseTable[a+1],noiseTable[b+1],u),noiseMix(noiseTable[c+1],noiseTable[d+1],u),v);
  return noiseMix(low,high,w)/127.5-1;
}
export function visualField(variation=1,seconds=0){
  const x=variation*13.19+seconds*.071,y=variation*3.71,z=seconds*.29+variation*7.31;
  return (u,v,layer=0)=>volumeNoise(x+u,y+v+layer*11.37,z+layer*2.71);
}
