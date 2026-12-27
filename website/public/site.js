const $=(selector,node=document)=>node.querySelector(selector);
const all=(selector,node=document)=>Array.from(node.querySelectorAll(selector));
const root=document.documentElement;
const motion=matchMedia('(prefers-reduced-motion: reduce)');
const scheme=matchMedia('(prefers-color-scheme: dark)');
const menu=$('.languages');
const color=$('meta[name="theme-color"]');

function apply(mode) {
  root.dataset.mode=mode;
  color.content=mode==='dark'?'#141922':'#f7f9fc';
}
const defaultTheme=()=>scheme.matches?'dark':'light';
apply(root.dataset.mode||defaultTheme());
scheme.addEventListener('change',()=>{try{if(!localStorage.getItem('zp-mode'))apply(defaultTheme())}catch{}});
$('#theme').onclick=async e=>{
  const mode=root.dataset.mode==='dark'?'light':'dark';
  const {left,top,width,height}=e.currentTarget.getBoundingClientRect();
  const x=left+width/2,y=top+height/2;
  try{localStorage.setItem('zp-mode',mode)}catch{}
  if(!document.startViewTransition||motion.matches){apply(mode);return}
  const radius=Math.hypot(Math.max(x,innerWidth-x),Math.max(y,innerHeight-y));
  root.classList.add('changing');
  const transition=document.startViewTransition(()=>apply(mode));
  try{
    await transition.ready;
    root.animate({clipPath:[0, radius].map(r=>`circle(${r}px at ${x}px ${y}px)`)},
      {duration:520,easing:'cubic-bezier(.22,1,.36,1)',pseudoElement:'::view-transition-new(root)'});
  }catch{}finally{await transition.finished.catch(()=>{});root.classList.remove('changing')}
};
document.addEventListener('click',e=>{if(!menu.contains(e.target))menu.open=false});
document.addEventListener('keydown',e=>{
  if(e.key==='Escape'&&menu.open){menu.open=false;$('summary',menu).focus()}
});
menu.addEventListener('toggle',()=>{
  let hash=location.hash;
  if($('.stage')){
    const nearest=all('main section').reverse().find(el=>el.getBoundingClientRect().top<innerHeight*.48);
    if(nearest)hash=nearest.id==='intro'?'':'#'+nearest.id;
  }
  for(const item of all('a',menu))item.hash=hash;
});
let last=scrollY;
function navigation(){
  const narrow=innerWidth<=700;
  if(narrow||scrollY<80||Math.abs(scrollY-last)>12){
    root.classList.toggle('folded',scrollY>=80&&(narrow||scrollY>last));
    last=scrollY;
  }
}
navigation();
addEventListener('scroll',navigation,{passive:true});
addEventListener('resize',navigation);

// Progressive reveal: never obscure content when scripts, motion or observers are unavailable.
if('IntersectionObserver' in window){
  const observer=new IntersectionObserver(entries=>{
    for(const {isIntersecting,target} of entries)if(isIntersecting){
      target.classList.add('seen');observer.unobserve(target);
    }
  },{rootMargin:'0px 0px -7% 0px'});
  for(const el of all('.reveal')){
    if(el.getBoundingClientRect().top<innerHeight)el.classList.add('seen');
    else observer.observe(el);
  }
  root.classList.add('animate');
}
const pick=(list,i)=>list.forEach((el,key)=>{el.hidden=key!==i});
const pressed=(el,on)=>el.setAttribute('aria-pressed',String(on));
function group(id,callback){
  const buttons=all(`[data-tabs="${id}"] button`);
  const select=(i,manual=false)=>{
    buttons.forEach((b,j)=>pressed(b,i===j));
    callback(i,manual);
  };
  buttons.forEach((button,i)=>button.onclick=()=>select(i,true));
  return select;
}

if($('.stage')){
  async function startLens(){
    if(motion.matches)return;
    motion.removeEventListener('change',startLens);
    try{
      const {mount}=await import('./lens.js');
      await mount($('.stage'));
    }catch(error){
      $('#intro').classList.remove('live');
      console.warn('Using static desktop preview',error);
    }
  }
  if(motion.matches)motion.addEventListener('change',startLens);
  else startLens();
  const pile=$('.pile'), devices=all('.device');
  const rank=b=>+b.style.getPropertyValue('--rank');
  function spread(){
    if(pile.classList.contains('manual'))return;
    const r=pile.getBoundingClientRect();
    const amount=Math.min(1,Math.max(0,(.95-(r.top+r.height/2)/innerHeight)/.45));
    pile.style.setProperty('--spread',motion.matches?1:.15+.85*amount*amount*(3-2*amount));
  }
  addEventListener('scroll',spread,{passive:true});
  addEventListener('resize',spread);motion.addEventListener('change',spread);spread();
  devices.forEach(b=>b.onclick=()=>{
    pile.classList.add('manual');pile.style.setProperty('--spread','1');
    const old=rank(b);
    for(const el of devices){
      const n=rank(el);
      el.style.setProperty('--rank',el===b?0:n<old?n+1:n);
      pressed(el,el===b);
    }
  });
  const desk=$('.desk'),auto=$('.auto'),dock=all('[data-focus]');
  let cycle=!motion.matches,shown=false,interval;
  function focusApp(key){
    desk.dataset.focused=key;
    dock.forEach(btn=>pressed(btn,btn.dataset.focus===key));
  }
  function timer(){
    clearInterval(interval);
    pressed(auto,cycle);
    if(cycle&&shown&&!document.hidden)interval=setInterval(()=>view(+!desk.classList.contains('fused')),2100);
  }
  function stop(){cycle=false;timer()}
  const view=group('view',(i,manual)=>{
    if(manual)stop();
    desk.classList.toggle('fused',!!i);
    dock.slice(1).forEach(b=>b.inert=!i);
    focusApp('note');
  });
  view(0);
  auto.onclick=()=>{cycle=!cycle;timer()};
  dock.forEach(btn=>btn.onclick=()=>{
    stop();
    if(!desk.classList.contains('fused'))view(1);
    focusApp(btn.dataset.focus);
  });
  if('IntersectionObserver' in window){
    new IntersectionObserver(([event])=>{shown=event.isIntersecting;timer()},{threshold:.45}).observe(desk);
  }else{shown=true;stop()}
  motion.addEventListener('change',()=>{if(motion.matches)stop()});
  document.addEventListener('visibilitychange',timer);

  group('screens',i=>$('.monitors').dataset.screen=i);
  const conflict=$('.check input');
  const doc=group('document',i=>pick(all('.flowing>div'),i===3&&conflict.checked?4:i));
  conflict.onchange=()=>doc(3);

  const [viewing,typing]=all('.switch');
  const pause=$('.permission button');
  let paused=false;
  function authorize(){
    if(!viewing.checked){
      typing.checked=false;
      if(paused)togglePause();
    }
    pause.disabled=!viewing.checked;
    typing.disabled=!viewing.checked||paused;
    pick(all('output span'),paused?3:!viewing.checked?0:typing.checked?2:1);
  }
  function togglePause(){
    paused=!paused;
    [pause.dataset.label,pause.textContent]=[pause.textContent,pause.dataset.label];
  }
  pause.onclick=()=>{togglePause();authorize()};
  viewing.onchange=typing.onchange=authorize;
  authorize();

  const consoleBox=$('.console');
  $('button',consoleBox).onclick=()=>{
    consoleBox.classList.remove('restored');
    void consoleBox.offsetWidth;
    consoleBox.classList.add('restored');
  };
  const transfer=$('.transfer'), payload=$('.payload'), move=$('.move');
  let down=null,dragged=false;
  function send(to){
    transfer.classList.toggle('sent',to);
    pick(all('span',move),Number(to));
    payload.setAttribute('aria-label',move.innerText);
  }
  move.onclick=()=>send(!transfer.classList.contains('sent'));
  payload.onclick=e=>{if(!dragged||!e.detail)move.click()};
  payload.onpointerdown=e=>{
    payload.setPointerCapture(e.pointerId);
    dragged=false;
    down={x:e.clientX,from:transfer.classList.contains('sent')};
  };
  payload.onpointermove=e=>{
    if(!down)return;
    const delta=e.clientX-down.x, space=$('.track').clientWidth-payload.clientWidth;
    if(!dragged&&Math.abs(delta)<6)return;
    dragged=true;
    payload.classList.add('dragging');
    payload.style.setProperty('--dx',Math.min(space,Math.max(0,(down.from?space:0)+delta))+'px');
  };
  payload.onpointerup=payload.onpointercancel=e=>{
    if(!down)return;
    const r=transfer.getBoundingClientRect();
    if(dragged&&e.type==='pointerup')send(e.clientX>r.x+r.width/2);
    payload.classList.remove('dragging');
    payload.style.removeProperty('--dx');
    down=null;
  };
  send(false);
  group('route',i=>{$('.routes').classList.toggle('relay',!!i);pick(all('.routes h3 span'),i)});
  group('settings',i=>pick(all('.detail>div'),i));
}
if($('.matrix')){
  const [from,to]=all('.pickers select');
  function showPair(i,j){
    from.selectedIndex=+i;to.selectedIndex=+j;
    for(const b of all('[data-pair]'))pressed(b,b.dataset.pair===i+''+j);
    $('.pair-detail strong').textContent=from.value+' → '+to.value;
    pick(all('.pair-detail p'),+(i+''+j!=='01'));
  }
  from.onchange=to.onchange=()=>showPair(from.selectedIndex,to.selectedIndex);
  for(const b of all('[data-pair]'))b.onclick=()=>showPair(...b.dataset.pair);
}
if($('.download-page')){
  const os=navigator.userAgentData?.platform||navigator.platform;
  const platform=/Win/.test(os)?'win':/Mac/.test(os)?'mac':/Linux/.test(os)?'linux':'';
  const choices=all('[data-os]');
  function showDialog(){
    for(const dialog of all('dialog')){
      if('#'+dialog.id===location.hash){
        if(!dialog.open)dialog.showModal();
      }else if(dialog.open)dialog.close();
    }
  }
  for(const b of choices){
    const dlg=document.getElementById(b.dataset.os);
    if(platform===dlg.id)b.classList.add('preferred');
    b.onclick=()=>{history.replaceState(null,'','#'+dlg.id);showDialog()};
    dlg.addEventListener('close',()=>{
      if(location.hash==='#'+dlg.id){history.replaceState(null,'',location.pathname);b.focus()}
    });
    dlg.addEventListener('click',e=>{
      const r=dlg.getBoundingClientRect();
      if(e.clientX<r.left||e.clientX>r.right||e.clientY<r.top||e.clientY>r.bottom)dlg.close();
    });
  }
  addEventListener('hashchange',showDialog);showDialog();
  const mark=$('.download-page>img');
  addEventListener('pointermove',e=>{
    if(!motion.matches&&e.pointerType==='mouse'){
      mark.style.setProperty('--rx',(.5-e.clientY/innerHeight)*31+'deg');
      mark.style.setProperty('--ry',(e.clientX/innerWidth-.5)*38+'deg');
    }
  });
}
