// SPDX-License-Identifier: GPL-3.0-only
// Editorial assessment of the version that preceded the note-history study.
const ratedPages=['Snare','Bass','Play','Lock','Patch','Join'];
const directionsRated=[
  ['Circuit Orchid',[
    [4,'Growth follows the strike up the forks. At long decays the flowers crowd the upper edge.'],
    [2,'The pipes show more harmonics, but thin waves compete with eight heavy pipe outlines. The release leaves little evidence.'],
    [3,'The graft changes when a hit is added. Counting to a particular sixteenth on the spiral takes too long.'],
    [4,'The bypass visibly leaves and rejoins the sweep. Give its re-entry point more space.'],
    [3,'Aligned assay strips make a comparison possible. Their bands still need the millisecond labels to explain the difference.'],
    [2,'Closing the circuit reads well. A cable between jacks suggests the wrong physical action for direct Wi-Fi.']
  ]],
  ['Moth Atlas',[
    [4,'Ink reaches the struck wing first and spreads scale by scale. The smallest eyespots disappear in the phone overview.'],
    [1,'The lantern keeps the same silhouette across the sweep. After release the rays still resemble a sounding note.'],
    [4,'Sixteen drawers give each beat a stable address. The rib changes are hard to see on adjacent hits.'],
    [3,'The ninth thread is easy to pick out. Tracking its tail across the loom takes a second look.'],
    [2,'Facets give each revision a distinct fingerprint. Comparing the magnitude or direction of the edit is guesswork.'],
    [2,'The completed constellation is memorable. The faint early connections make discovery and transfer look too similar.']
  ]],
  ['Tidal Glass',[
    [5,'Two strike positions remain identifiable before their fronts intersect. Both timing and decay are visible in the water.'],
    [2,'The chamber count responds to brightness. The quiet and sounding shell share nearly the same outline.'],
    [3,'Adding a buoy really reroutes the channel. The outward and return legs make step order harder to read.'],
    [3,'The depth line locates the lock. Echo arcs near the bottom can be mistaken for a second parameter.'],
    [4,'Two water levels share a baseline, so even a small local edit is visible. The open vents add audition feedback.'],
    [4,'Cargo changes hands and the ramp drops on entry. Keep the written downbeat because the boat alone cannot convey the bar number.']
  ]],
  ['Flux Well',[
    [4,'A second strike can break a peak into drops. Low-force strikes need a stronger opening silhouette.'],
    [3,'A brighter note adds real bends to the string. The narrow diagonal leaves too few pixels for the release.'],
    [3,'Added weights change their neighbours’ span. Closely spaced pendulums make individual steps hard to target.'],
    [4,'Two needles make the base and override comparable in a glance. The release ticks are much less legible.'],
    [4,'The balance makes the direction of an edit obvious. The exact difference still belongs in the numeric readout.'],
    [3,'The bridge across the poles reads as connection. Partial transfer and waiting for the bar need their labels.']
  ]],
  ['Neon Midway',[
    [3,'A hit rewires the wheel. At long decay the crossing chords crowd together and obscure the strike location.'],
    [2,'Brightness adds lobes, but the theremin body occupies the lower screen and gives no clue when the note ended.'],
    [5,'Removing a hit removes a crest. The car shows both where playback is and what the edit changed.'],
    [4,'The fork makes an override feel like a diversion. Bright return paths can hide the underlying sweep.'],
    [2,'The ticket punches encode the exact value. Reading binary during a patch audition costs too much attention.'],
    [2,'The joined grip is a clear payoff. The airborne baton gives little help distinguishing transfer from waiting.']
  ]],
  ['Raster Fold',[
    [4,'A strike opens seams in a specific part of the mesh. Dense back faces compete with the newest fold.'],
    [3,'The cone develops distinct vibrating regions. The cabinet, spare driver and keyboard leave the useful cone too small.'],
    [4,'Filled pads and shared contacts make the beat pattern readable. Foreshortening costs space on the back row.'],
    [5,'The original step, its override and the tail across later terraces remain visible together.'],
    [5,'Shared cells and hatched differences let you see agreement, direction from the headers, and edit size side by side.'],
    [4,'The two traces visibly coincide on the shared downbeat. The stage text helps musicians read the earlier exchanges.']
  ]]
];
export function mountRatings(root){
  const grid=root.querySelector('[data-ui="rating-matrix"]'),reasons=root.querySelector('[data-ui="rating-reasons"]');
  const table=document.createElement('table'),head=table.createTHead().insertRow();
  table.setAttribute('aria-label','Previous screen studies, scores out of five');
  for(const name of ['Direction',...ratedPages]){
    const cell=document.createElement('th');cell.scope='col';cell.textContent=name;head.append(cell);
  }
  const body=table.createTBody(),selectors=[];
  function show(index){
    const [name,items]=directionsRated[index];
    for(const [i,button] of selectors.entries())button.setAttribute('aria-pressed',String(index===i));
    const title=document.createElement('h3');title.textContent=name;
    const list=document.createElement('dl');
    items.forEach(([score,reason],i)=>{
      const dt=document.createElement('dt'),dd=document.createElement('dd');
      dt.textContent=ratedPages[i]+' · '+score+'/5';dd.textContent=reason;list.append(dt,dd);
    });
    reasons.replaceChildren(title,list);
  }
  directionsRated.forEach(([name,items],i)=>{
    const row=body.insertRow(),label=document.createElement('th');label.scope='row';row.append(label);
    const button=document.createElement('button');button.type='button';button.textContent=name;label.append(button);selectors.push(button);
    button.onclick=()=>show(i);
    for(const [score] of items)row.insertCell().textContent=score;
  });
  grid.append(table);show(2);
}
