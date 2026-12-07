// SPDX-License-Identifier: GPL-3.0-only
// LCD drawing primitives. Coordinates are native pixels unless a page sets a local transform.
export function lcdPen(ctx, colors){
  const [bg,ink,light,hot,muted,grid,panel,glint]=colors;
  function path(d,fill,stroke,width=1){
    const p=new Path2D(d);
    if(fill){ctx.fillStyle=fill;ctx.fill(p);}
    if(stroke){ctx.strokeStyle=stroke;ctx.lineWidth=width;ctx.lineCap='round';ctx.lineJoin='round';ctx.stroke(p);}
  }
  function line(points,color=light,width=1,fill=null){
    ctx.beginPath();for(let i=0;i<points.length;i++){const [x,y]=points[i];if(i)ctx.lineTo(x,y);else ctx.moveTo(x,y);}
    if(fill){ctx.closePath();ctx.fillStyle=fill;ctx.fill();}
    if(color){ctx.strokeStyle=color;ctx.lineWidth=width;ctx.lineCap='round';ctx.lineJoin='round';ctx.stroke();}
  }
  function oval(x,y,rx,ry,fill,stroke=null,width=1,tilt=0){
    ctx.beginPath();ctx.ellipse(x,y,Math.max(.4,rx),Math.max(.4,ry),tilt,0,Math.PI*2);
    if(fill){ctx.fillStyle=fill;ctx.fill();}if(stroke){ctx.lineWidth=width;ctx.strokeStyle=stroke;ctx.stroke();}
  }
  function rect(x,y,w,h,color){ctx.fillStyle=color;ctx.fillRect(x,y,w,h);}
  function text(x,y,label,size=11,color=ink,align='left',font='monospace',weight=600){
    ctx.font=weight+' '+size+'px '+font;ctx.textBaseline='top';ctx.textAlign=align;ctx.fillStyle=color;ctx.fillText(String(label),x,y);ctx.textAlign='left';
  }
  return {ctx,bg,ink,light,hot,muted,grid,panel,glint,path,line,oval,rect,text};
}
