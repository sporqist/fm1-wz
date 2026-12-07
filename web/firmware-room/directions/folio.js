// SPDX-License-Identifier: GPL-3.0-only
import {mountPlayer} from './player.js';
const params=new URLSearchParams(location.search);
const direction=params.get('direction')||location.hash.slice(1);
mountPlayer(document.getElementById('wz-live'),direction,params.get('view')==='pages'||(!direction&&!params.has('page')&&!params.has('view')),params.get('page'),{variation:params.get('variation'),motion:params.get('motion')});
if(params.get('view')==='ratings'){const review=document.getElementById('study-ratings');review.open=true;requestAnimationFrame(()=>review.scrollIntoView());}

function shareDrawing(){
  const url=new URL(location.href),board=document.getElementById('wz-live');
  for(const [key,control] of [['direction','style'],['variation','visual-variation'],['motion','visual-motion']])
    url.searchParams.set(key,board.querySelector('[data-ui="'+control+'"]').value);
  url.searchParams.set('page',board.querySelector('[data-scene][aria-pressed="true"]').dataset.scene);
  url.searchParams.delete('view');url.hash='';history.replaceState(history.state,'',url);
}
for(const name of ['style','visual-variation','visual-motion'])
  document.querySelector('[data-ui="'+name+'"]').addEventListener('change',shareDrawing);
document.querySelectorAll('[data-scene]').forEach(button=>button.addEventListener('click',shareDrawing));

const download=document.getElementById('save-frame');
download.addEventListener('click',()=>{
  const board=document.getElementById('wz-live');
  download.href=board.querySelector('[data-ui="surface"]').toDataURL('image/png');
  download.download=board.querySelector('[data-ui="style"]').value+'-'+board.querySelector('[data-scene][aria-pressed="true"]').dataset.scene+'.png';
});
