// Zephpane's ribbon, a desktop and two trailing beads share one refractive surface.
// All layout values are CSS pixels. The fragment model uses a downward y axis.
const quad = `#version 300 es
layout(location=0) in vec2 vertex;
void main(){ gl_Position = vec4(vertex, 0., 1.); }`;
const optics = `#version 300 es
precision highp float;
uniform sampler2D paper;
uniform vec2 viewport, center, wobble, windowSize, origin;
uniform vec4 tail;
uniform float zoom, side, open, light, fade;
out vec4 pixel;
float rect(vec2 offset,vec2 extent,float radius){
  vec2 q=abs(offset)-extent+radius;
  return length(max(vec2(0.),q))+min(0.,max(q.x,q.y))-radius;
}
float join(float a,float b,float width){
  float k=max(width-abs(a-b),0.);
  return min(a,b)-k*k/(4.*width);
}
float band(vec2 p){
  p.y+=.286;
  p.x+=.26*p.y+.014;
  return rect(p,vec2(.475,.126),.099);
}
float ribbon(vec2 uv){
  // Use both distances through the whole morph, including outside the letter.
  float cap=join(band(uv),band(-uv),.14+open*.69);
  vec2 slash=mat2(.816,.578,-.578,.816)*uv;
  float bridge=rect(slash,vec2(.484,.105),.084);
  float mark=join(cap,bridge,.091+.18*open);
  float envelope=rect(uv,vec2(.49,.414),.295);
  return mix(mark,envelope,smoothstep(.06,.60,open));
}
float field(vec2 p){
  vec2 halfWin=windowSize*.5;
  float rounding=mix(min(halfWin.y*.72,200.),p.y<origin.y+halfWin.y?1.:13.,smoothstep(.18,1.,open));
  float pane=rect(p-origin-halfWin,halfWin,rounding);
  if(open>.9999)return pane;
  vec2 r=(p-center)/side;
  float speed=length(wobble);
  vec2 axis=wobble/(speed+.00001);
  r+=speed*(r*.44-axis*dot(axis,r)*1.26);
  float shape=ribbon(r)*side;
  float remnant=max(.02,(1.-open)*side);
  shape=join(shape,length(p-tail.xy)-remnant*.084,remnant*.155);
  shape=join(shape,length(p-tail.zw)-remnant*.056,remnant*.125);
  return mix(shape,pane,open);
}
void main(){
  vec2 p=vec2(gl_FragCoord.x/zoom,viewport.y-gl_FragCoord.y/zoom);
  float d=field(p);
  float feather=mix(min(side*.138,49.),52.,open);
  float shade=(1.-smoothstep(-12.,feather,field(p-vec2(0.,mix(min(side*.056,16.),16.,open)))))*.165;
  vec4 result=vec4(.018,.05,.11,1.)*shade;
  if(d<1.5){
    float e=1./zoom;
    vec2 n=normalize(vec2(field(p+vec2(e,0.))-field(p-vec2(e,0.)),
                          field(p+vec2(0.,e))-field(p-vec2(0.,e)))+vec2(.00001));
    float depth=max(0.,-d);
    float bevel=mix(side*.113,2.4,open);
    float lens=pow(1.-min(depth/bevel,1.),2.35);
    vec2 full=max(viewport.x/16.,viewport.y/9.)*vec2(16.,9.);
    vec2 focus=.5+(p-viewport*.5)/full;
    focus=mix(focus,vec2(.52,.51)+(p-center)/vec2(.94*side,.90*side),.70);
    vec2 uv=mix(focus,(p-origin)/windowSize,open);
    vec2 ray=n*bevel*lens*1.68*mix(1./vec2(side*1.33,side),1./windowSize,open);
    // Keep the focal plane continuous at the medial axis of each thin stroke.
    float level=max(0.,log2(1560./(zoom*mix(side,windowSize.x*.65,open))));
    vec3 rgb=vec3(textureLod(paper,uv-ray*.93,level).r,
                  textureLod(paper,uv-ray,level).g,
                  textureLod(paper,uv-ray*1.07,level).b);
    // The tint fades with the refraction as the desktop comes into focus.
    vec3 cobalt=pow(rgb,vec3(1.9,1.8,1.6))*vec3(.92,.96,1.03);
    rgb=mix(cobalt,rgb,open);
    float sun=dot(n,normalize(vec2(-.64+light,-.82)));
    float edge=exp(-depth/(1.35+bevel*.13));
    float gloss=pow(max(0.,sun),1.65)*.91+pow(max(0.,-sun),2.3)*.47;
    rgb*=1.-.215*lens*(1.-sun);
    rgb+=vec3(.36,.69,1.)*exp(-pow(abs(depth/bevel-.22)*7.,2.))*.22*(1.-open);
    rgb+=vec3(.85,.96,1.)*pow(max(sun,0.),4.)*lens*.21;
    rgb+=vec3(.32,.76,1.)*.22*smoothstep(.55,.95,-sun)*lens;
    rgb+=vec3(.84,.96,1.)*(edge*(.17+gloss)+.13*exp(-depth/1.4));
    result=mix(result,vec4(rgb,1.),1.-smoothstep(-e,e,d));
  }
  pixel=result*fade;
}`;

function program(gl) {
  const handle = gl.createProgram();
  for (const [kind, source] of [[gl.VERTEX_SHADER,quad],[gl.FRAGMENT_SHADER,optics]]) {
    const shader = gl.createShader(kind);
    gl.shaderSource(shader, source);
    gl.compileShader(shader);
    if (!gl.getShaderParameter(shader,gl.COMPILE_STATUS)) throw Error(gl.getShaderInfoLog(shader));
    gl.attachShader(handle,shader);
    gl.deleteShader(shader);
  }
  gl.linkProgram(handle);
  if (!gl.getProgramParameter(handle,gl.LINK_STATUS)) throw Error(gl.getProgramInfoLog(handle));
  gl.useProgram(handle);
  const uniforms = {};
  for (let i=0; i<gl.getProgramParameter(handle,gl.ACTIVE_UNIFORMS); i++) {
    const name=gl.getActiveUniform(handle,i).name;
    uniforms[name]=gl.getUniformLocation(handle,name);
  }
  return uniforms;
}

const limit = (n,lo=0,hi=1) => Math.min(hi,Math.max(n,lo));
const ease = (x,start,end) => {
  const u=limit((x-start)/(end-start));
  return u*u*(3-2*u);
};
const between=(a,b,t)=>a+t*(b-a);
function spring(start) {
  let value=start, speed=0;
  return {
    get v(){return speed},
    impulse(s){speed+=s},
    advance(to,dt,k,damping){
      speed+=dt*((to-value)*k-speed*damping);
      value+=speed*dt;
      return value;
    }
  };
}

export async function mount(stage) {
  const wrap=stage.parentElement;
  const canvas=stage.querySelector('canvas');
  const gl=canvas.getContext('webgl2',{alpha:true,antialias:false,depth:false});
  if (!gl){wrap.classList.remove('live');return}
  const u=program(gl);
  gl.bindBuffer(gl.ARRAY_BUFFER,gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER,new Float32Array([-1,-1,3,-1,-1,3]),gl.STATIC_DRAW);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0,2,gl.FLOAT,false,0,0);
  const image=new Image();
  image.src='/media/folds.svg';
  await image.decode();
  const tex=gl.createTexture();
  gl.bindTexture(gl.TEXTURE_2D,tex);
  // Rasterize the vector wallpaper once. WebKit can otherwise use the SVG's intrinsic CSS size.
  const buffer=document.createElement('canvas');
  buffer.width=2560; buffer.height=1440;
  buffer.getContext('2d').drawImage(image,0,0,2560,1440);
  gl.texImage2D(gl.TEXTURE_2D,0,gl.RGBA,gl.RGBA,gl.UNSIGNED_BYTE,buffer);
  gl.generateMipmap(gl.TEXTURE_2D);
  for(const axis of [gl.TEXTURE_WRAP_S,gl.TEXTURE_WRAP_T])
    gl.texParameteri(gl.TEXTURE_2D,axis,gl.MIRRORED_REPEAT);
  gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_MIN_FILTER,gl.LINEAR_MIPMAP_LINEAR);
  buffer.width=0;

  const motion=matchMedia('(prefers-reduced-motion: reduce)');
  let w,h,dpr,base,restX,restY,box,stacked,progress=0;
  let visible=true, raf=0, previous=0, clock=0, lastTouch=-Infinity, pressed=false;
  let lost=false;
  function layout(){
    wrap.classList.toggle('live', !lost && !motion.matches && !gl.isContextLost());
    w=stage.clientWidth; h=stage.clientHeight;
    if(!wrap.classList.contains('live'))return;
    dpr=Math.min(devicePixelRatio,2,Math.sqrt(3500000/(w*h)));
    canvas.width=Math.round(w*dpr);canvas.height=Math.round(h*dpr);
    gl.viewport(0,0,canvas.width,canvas.height);
    const bar=h<=540?82:116;
    const room=Math.min(h,innerHeight)-bar-(h<=540?66:w<700?190:160);
    const width=Math.min(1180,w-32,Math.max(135,room)*16/9);
    const height=width*9/16;
    box={width,height,left:(w-width)/2,top:bar+Math.max(0,room-height)*.5};
    stacked=w<800&&h>540;
    base=stacked?Math.min(w*.49,h*.31):limit(Math.min(h*.41,w*.268),110,427);
    const text=stage.querySelector('.pitch').getBoundingClientRect();
    restX=stacked?w*.64:Math.min(w-base*.61,w*.5+Math.min(w*.266,430));
    restY=stacked?Math.min(h-base*.56,text.bottom-stage.getBoundingClientRect().top+base*.75):h*.495;
    for(const [key,val] of Object.entries(box)) stage.style.setProperty('--'+key,val+'px');
    lastTouch=-Infinity;
  }
  layout();
  if(!box)return;
  document.fonts.ready.then(()=>{layout();request()});
  const x=spring(restX),y=spring(restY),pulse=spring(1),bendX=spring(0),bendY=spring(0);
  const beads=[0,1].map(()=>[spring(restX),spring(restY)]);
  let mx=restX,my=restY;
  function tick(time){
    raf=0;
    if(!visible||document.hidden||!wrap.classList.contains('live'))return;
    const dt=limit((time-previous)/1000,.001,.033);
    clock+=dt; previous=time;
    const idle=time-lastTouch>3200 && !pressed;
    if(idle){
      mx=restX+Math.sin(clock*.49)*base*(stacked ? .126 : .107);
      my=restY+Math.sin(clock*.54+.34)*Math.min(base*.25,h*(stacked ? .045 : .114));
    }
    const raw=wrap.getBoundingClientRect();
    progress=limit(-raw.top/Math.max(1,raw.height-h));
    const t=ease(progress,.1,.58);
    const px=x.advance(mx,dt,75,13.5), py=y.advance(my,dt,75,13.5);
    const sx=bendX.advance(limit(x.v/6100,-.28,.28),dt,192,12);
    const sy=bendY.advance(limit(y.v/6100,-.28,.28),dt,192,12);
    const radius=base*pulse.advance(1,dt,166,10);
    const trail=beads.flatMap(([a,b],i)=>[a.advance(px,dt,i?15:27,i?6:8),b.advance(py,dt,i?15:27,i?6:8)]);
    gl.uniform2f(u.viewport,w,h);
    gl.uniform1f(u.zoom,dpr);
    gl.uniform1f(u.open,t);
    gl.uniform1f(u.light,limit((px-restX)/w,-.38,.38));
    gl.uniform2f(u.wobble,sx*(1-t),sy*(1-t));
    gl.uniform4fv(u.tail,trail);
    gl.uniform2f(u.origin,box.left,box.top);
    gl.uniform2f(u.windowSize,box.width,box.height);
    gl.uniform2f(u.center,between(px,w/2,t),between(py,box.top+box.height/2,t));
    gl.uniform1f(u.side,between(radius,box.width*.87,t));
    gl.uniform1f(u.fade,ease(clock,0,.61));
    // Bound the expensive shader to the moving glass while it is a letter.
    if(t===0){
      const pad=radius*.88+58;
      const left=Math.min(px,trail[0],trail[2])-pad;
      const right=Math.max(px,trail[0],trail[2])+pad;
      const top=Math.min(py,trail[1],trail[3])-pad;
      const bottom=Math.max(py,trail[1],trail[3])+pad;
      gl.clear(gl.COLOR_BUFFER_BIT);
      gl.enable(gl.SCISSOR_TEST);
      gl.scissor(left*dpr,(h-bottom)*dpr,(right-left)*dpr,(bottom-top)*dpr);
    }
    gl.drawArrays(gl.TRIANGLES,0,3);
    if(t===0)gl.disable(gl.SCISSOR_TEST);
    const label=ease(progress,.58,.74);
    stage.style.setProperty('--intro',1-ease(progress,.03,.30));
    stage.style.setProperty('--chrome',ease(progress,.5,.64));
    stage.style.setProperty('--label',label);
    if(clock<.64||t<1 && (idle||Math.abs(x.v)+Math.abs(y.v)+Math.abs(pulse.v)*90+Math.abs(beads[1][0].v)+Math.abs(beads[1][1].v)>.12))request();
  }
  function request(){if(!raf)raf=requestAnimationFrame(tick)}
  function pointer(e){
    if (progress>.58||!visible)return;
    mx=e.clientX; my=e.clientY-stage.getBoundingClientRect().top;
    lastTouch=performance.now();request();
  }
  // Restart idle drift even if the spring settled before the inactivity threshold.
  let resume;
  function wakeLater(){
    clearTimeout(resume);
    resume=setTimeout(request,3250);
  }
  stage.addEventListener('pointermove',e=>{pointer(e);wakeLater()});
  stage.addEventListener('pointerdown',e=>{pressed=true;pulse.impulse(-2.6);pointer(e)});
  stage.addEventListener('pointerup',()=>{pressed=false;wakeLater();request()});
  for(const event of ['pointercancel','pointerleave'])
    stage.addEventListener(event,()=>{pressed=false;lastTouch=-Infinity;request()});
  new IntersectionObserver(([entry])=>{visible=entry.isIntersecting;request()}).observe(wrap);
  addEventListener('scroll',request,{passive:true});
  addEventListener('resize',()=>{layout();request()});
  motion.addEventListener('change',()=>{layout();request()});
  document.addEventListener('visibilitychange',request);
  canvas.addEventListener('webglcontextlost',()=>{lost=true;wrap.classList.remove('live')});
  request();
}
