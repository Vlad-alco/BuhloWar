'use strict';
// Independent, fictional UI snapshots. No process logic, commands, timers, APIs or equipment.
const BW_DEMO = (() => {
 const stages = {
  idle:{name:'Ожидание (IDLE)',mode:'',stage:'ОЖИДАНИЕ',time:'00:00',counter:'00:00',t:[23.12,23.41,24.05,21.80],heat:false,water:false},
  rectHeat:{name:'RECT · Разгон',mode:'RECT',stage:'РАЗГОН',code:'RAZGON',time:'00:17:42',counter:'17:42',t:[27.30,45.10,63.90,22.30],heat:true,water:true},
  rectWait:{name:'RECT · Ожидание',mode:'RECT',stage:'ОЖИДАНИЕ',code:'WAITING',time:'00:36:20',counter:'02:10',t:[29.36,77.82,84.36,26.35],heat:true,water:true},
  rectStab:{name:'RECT · На себя',mode:'RECT',stage:'НА СЕБЯ',code:'NASEBYA',time:'00:54:08',counter:'11:15',t:[30.52,78.05,84.80,27.12],heat:true,water:true,ref:'78.00',method:'Стандарт'},
  rectHeads:{name:'RECT · Головы',mode:'RECT',stage:'ГОЛОВЫ',code:'GOLOVY',time:'01:43:18',counter:'26:10',t:[31.28,78.02,85.19,27.90],heat:true,water:true,ref:'78.00',method:'Стандарт',head:['240','500','150','146','01:46','Стандарт','Отбор','240','500']},
  rectBody:{name:'RECT · Тело',mode:'RECT',stage:'ТЕЛО',code:'TELO',time:'03:12:46',counter:'52:19',t:[31.81,78.04,89.32,28.19],heat:true,water:true,ref:'78.00',method:'Стандарт',head:['500','500','--','--','00:00','Стандарт','Завершён','500','500'],body:['1570','3750','1500','1480','01:28','Стандарт','1/3']},
  rectRestab:{name:'RECT · Повторная стабилизация',mode:'RECT',stage:'НА СЕБЯ',code:'NASEBYA',time:'03:18:22',counter:'05:36',t:[32.12,78.28,90.01,28.38],heat:true,water:true,ref:'78.00',method:'Стандарт',head:['500','500','--','--','00:00','Стандарт','Завершён','500','500'],body:['1570','3750','1500','0','--:--','Стандарт','2/3']},
  rectFinish:{name:'RECT · Завершение',mode:'RECT',stage:'ФИНИШ',code:'FINISHING',time:'04:38:10',counter:'02:20',t:[32.60,77.70,96.20,27.90],heat:false,water:true,ref:'78.00',head:['500','500','--','--','00:00','--','--','500','500'],body:['3480','3750','--','--','--:--','--','--']},
  rectEnded:{name:'RECT · Завершён',mode:'',diagram:'RECT',stage:'ЗАВЕРШЕНО',code:'ENDED',time:'00:00',counter:'00:00',t:[26.9,39.1,70.15,21.8],heat:false,water:false,head:['500','500','--','--','00:00','--','--','500','500'],body:['3480','3750','--','--','--:--','--','--']},
  distHeat:{name:'DIST · Разгон',mode:'DIST',stage:'РАЗГОН',code:'RAZGON',time:'00:13:52',counter:'13:52',t:[28.18,49.12,66.38,22.46],heat:true,water:true},
  distTake:{name:'DIST · Отбор',mode:'DIST',stage:'ОТБОР',code:'OTBOR',time:'01:32:19',counter:'36:28',t:[30.12,81.44,91.87,26.19],heat:true,water:true},
  distReplace:{name:'DIST · Смена тары',mode:'DIST',stage:'СМЕНА ТАРЫ',code:'REPLACEMENT',time:'01:58:36',counter:'01:12',t:[31.42,83.37,93.18,27.02],heat:true,water:true},
  distStop:{name:'DIST · Бакстоп',mode:'DIST',stage:'БАКСТОП',code:'BAKSTOP',time:'02:47:12',counter:'00:03',t:[32.18,89.37,97.32,27.34],heat:false,water:true},
  distFinish:{name:'DIST · Завершение',mode:'DIST',stage:'ФИНИШ',code:'FINISHING',time:'02:49:45',counter:'02:33',t:[31.29,81.42,95.02,26.46],heat:false,water:true},
  distEnded:{name:'DIST · Завершён',mode:'',diagram:'DIST',stage:'ЗАВЕРШЕНО',code:'ENDED',time:'00:00',counter:'00:00',t:[25.12,38.52,67.17,21.76],heat:false,water:false}
 };
 const sequence={RECT:[['RAZGON','РАЗГОН'],['WAITING','ОЖИДАНИЕ'],['NASEBYA','НА СЕБЯ'],['GOLOVY','ГОЛОВЫ'],['TELO','ТЕЛО'],['FINISHING','ФИНИШ']],DIST:[['RAZGON','РАЗГОН'],['OTBOR','ОТБОР'],['REPLACEMENT','СМЕНА'],['BAKSTOP','БАКСТОП'],['FINISHING','ФИНИШ']]};
 const headIds=['mon-head-done','mon-head-total','mon-head-speed-calc','mon-head-speed-real','mon-head-remain','mon-head-method','mon-head-substage','mon-head-vol','mon-head-vol-target'];
 const bodyIds=['mon-body-done','mon-body-total','mon-body-speed-calc','mon-body-speed-real','mon-body-remain','mon-body-method','mon-body-cycle'];
 function get(key){return stages[key]||stages.idle;}
 function apply(doc,key,page) {
  const d=get(key),by=id=>doc.getElementById(id);
  const set=(id,v)=>{const el=by(id);if(!el)return; // keep unit spans, status counters and original child markup intact
   const first=[...el.childNodes].find(n=>n.nodeType===3);
   if(first)first.nodeValue=String(v);else el.insertBefore(doc.createTextNode(String(v)),el.firstChild);
  };
  const display=(id,on)=>{let el=by(id);if(el)el.style.display=on?'':'none';};
  const all=(sel,fn)=>doc.querySelectorAll(sel).forEach(fn);
  const nums=d.t.map(v=>v.toFixed(2)),[tsa,tsar,tank,aqua]=nums;
  set('center-time-val',d.time);set('mon-stage',d.stage);set('mon-counter',d.counter);
  set('mon-proc-badge',d.mode|| (d.code==='ENDED'?'ЗАВЕРШЕНО':'ОЖИДАНИЕ'));set('mon-method',d.method||'');
  const pb=by('mon-proc-badge');if(pb&&page==='landscape'){pb.classList.remove('idle','dist','rect');pb.classList.add(d.mode?d.mode.toLowerCase():'idle');}
  const meth=by('mon-method');if(meth){meth.classList.toggle('hidden',!d.method);meth.style.display=d.method?'':'none';}
  set('mon-sys-status','НОРМА');set('wdt-state','WDT 30 с');
  ['tsa','tsar','tank','aqua'].forEach((k,i)=>{
   const v=nums[i];
   set('val-'+k+'-m',v);set('val-'+k+'-hud',v);
   set('dist-'+k,v+'°');set('rect-'+k,v+'°');set('sensor-'+k+'-temp',v+'°C');set('sensor-'+k+'-status','OK');
   set('svg-rect-'+k,v+'°');set('svg-dist-'+k,v+'°');
  });
  set('press-val-hud','758');set('pressure-value','758');set('press-val-m','758');set('press-corr-hud','+0.02°');set('press-corr-m','+0.02°');
  set('power-display',d.heat?'3000':'0');set('power-val-hud',d.heat?'3000W':'0W');set('box-temp-hud','36');set('box-temp-value','36');set('box-temp-max','60');set('desc-tsa-m','ТСА/Лимит 45°');set('desc-tank-m','БАК/Стоп 98°');set('tsa-limit-val','45');set('bak-stop-val','98');set('humidity-hud','52%');set('humidity-value','52%');
  set('water-state-hud',d.water?'ОТКРЫТ':'ЗАКРЫТ');set('water-toggle-btn',d.water?'ЗАКРЫТЬ':'ОТКРЫТЬ');
  set('tsar-bar-cur',tsar);set('mon-ref-tsar',d.ref||'--');set('mon-ref-press',d.ref?'758':'--');const pct=page==='portrait'?'':'%';set('mon-abv-tank',(d.mode?'24':'--')+pct);set('mon-abv-out',(d.code==='TELO'?'94':d.code==='OTBOR'?'56':'--')+pct);
  set('dist-stage',d.mode==='DIST'||d.diagram==='DIST'?d.stage:'--');set('rect-stage',d.mode==='RECT'||d.diagram==='RECT'?d.stage:'--');set('rect-substage',d.head?.[6]||'--');
  set('body-method',d.method||'--');set('body-speed',d.body?.[3]||'--');set('body-cycle',d.body?.[6]||'--');
  headIds.forEach((id,i)=>set(id,d.head?.[i]??(i===4?'--:--':'--')));bodyIds.forEach((id,i)=>set(id,d.body?.[i]??(i===4?'--:--':'--')));
  for(const id of ['main-action-btn','main-process-btn-rect','main-process-btn-dist']){
   let el=by(id);if(!el)continue;const on=!!d.mode&&(id==='main-action-btn'||id.endsWith(d.mode.toLowerCase()));set(id,on?'СТОП':'СТАРТ');
   if(page==='landscape'){el.classList.toggle('stop',on);el.classList.toggle('start',!on);}
   else{el.classList.toggle('bg-red-600',on);el.classList.toggle('bg-green-600',!on);}
  }
  for(const [id,on] of [['ind-heater',d.heat],['ind-water',d.water],['ind-mixer',false]]){const el=by(id);if(el){el.classList.toggle('active',on);el.classList.toggle('on',on);const dot=el.querySelector('.ind-dot');if(dot){dot.style.background=on?'#7ff0cf':'#495260';dot.style.boxShadow=on?'0 0 6px #7ff0cf':'none';}}}
  for(const [id,on] of [['icon-heater-hdr',d.heat],['icon-water-hdr',d.water],['icon-mixer-hdr',false]]){const el=by(id);if(el)el.style.color=on?'#7ff0cf':'#84919f';}
  all('.heat-on',el=>el.style.display=d.heat?'':'none');all('.heat-off',el=>el.style.display=d.heat?'none':'');all('.vapor-layer',el=>el.style.opacity=d.heat?'1':'.25');all('.pipe-vapor-layer',el=>el.style.opacity=d.heat?'1':'.2');all('.coilflow',el=>{el.style.animationPlayState=d.water?'running':'paused';el.style.opacity=d.water?'1':'.25';});
  all('.baro-mercury',el=>el.style.height='54%');
  if(page==='landscape'){
   const diagram=d.diagram||d.mode||'RECT';display('apparatusRect',diagram==='RECT');display('apparatusDist',diagram==='DIST');
   const configs=diagram==='RECT'?{tsa:['L',6],tsar:['L',43],aqua:['R',6],cube:['R',76]}:{tsa:['L',35],tsar:['R',8],aqua:['L',16],cube:['L',71]};
   for(const [k,[side,top]] of Object.entries(configs)){const el=by('badge-'+k),target=by('badgeGutter'+side);if(!el||!target)continue;if(el.parentElement!==target)target.append(el);el.style.top=top+'%';const val=el.querySelector('.vl');if(val)val.textContent=(k==='cube'?tank:k==='tsa'?tsa:k==='tsar'?tsar:aqua)+'°C';const lim=el.querySelector('.lm');if(lim&&(k==='cube'||k==='tsa'))lim.textContent=k==='cube'?'Стоп 98°C':'Лимит 45°C';}
   const cells=by('tl-cells');if(cells){cells.replaceChildren();const seq=sequence[d.mode];const active=seq?.findIndex(x=>x[0]===d.code)??-1;if(!seq||active<0){const el=doc.createElement('span');el.className='tl-idle';el.textContent=d.stage;cells.append(el);}else{seq.forEach(([code,label],i)=>{const el=doc.createElement('div');el.className='tl-cell'+(i<active?' done':i===active?' active':'');const nm=doc.createElement('span');nm.className='tl-nm';nm.textContent=label;const tm=doc.createElement('span');tm.className='tl-tm';tm.textContent=i<active?'✓':i===active?d.counter:'—';el.append(nm,tm);cells.append(el);});}}
   drawTsar(doc,d);
  }
  return d;
 }
 // Static visual example of the thermometer canvas, not an alarm or process calculation.
 function drawTsar(doc,d){
  if(!doc)return;
  let cv=doc.getElementById('tsarBarCanvas');if(!cv||!cv.parentElement)return;
  const w=cv.parentElement.clientWidth,h=cv.parentElement.clientHeight;if(!w||!h)return;
  const NS='http://www.w3.org/2000/svg';
  if(cv.localName!=='svg'){const svg=doc.createElementNS(NS,'svg');svg.id='tsarBarCanvas';svg.setAttribute('role','img');svg.setAttribute('aria-label','Термометр царги (демо)');cv.replaceWith(svg);cv=svg;}
  cv.setAttribute('viewBox','0 0 '+w+' '+h);cv.style.width=w+'px';cv.style.height=h+'px';cv.style.display='block';
  cv.replaceChildren();
  const add=(name,attrs,text)=>{const e=doc.createElementNS(NS,name);for(const [k,v] of Object.entries(attrs))e.setAttribute(k,String(v));if(text)e.textContent=text;cv.append(e);};
  const cx=w*.50,top=18,bottom=h-22,tube=Math.min(28,w*.17),val=d.t[1],low=val-.5,high=val+.5;
  const y=v=>top+(high-v)/(high-low)*(bottom-top);
  const line=(x1,y1,x2,y2,stroke,width=1)=>add('line',{x1,y1,x2,y2,stroke,'stroke-width':width,'stroke-linecap':'round'});
  line(cx,top,cx,bottom,'#425264',tube+4);line(cx,top,cx,bottom,'#101b28',tube);line(cx,y(val),cx,bottom,'#66aace',tube*.67);
  add('circle',{cx,cy:bottom,r:Math.max(8,tube*.68),fill:'#78c9ec',stroke:'#425264','stroke-width':1});
  for(let i=0;i<=10;i++){let ty=top+(bottom-top)*i/10;line(cx+tube*.7,ty,cx+tube*.7+5,ty,'#637385');if(i%2===0)add('text',{x:cx+tube*.7+8,y:ty+3,fill:'#9daab9','font-size':10,'font-family':'system-ui'},(high-i*.1).toFixed(1));}
  const ref=d.ref?Number(d.ref):val;
  for(const [txt,v,color] of [['BASE',ref,'#35e0d0'],['DELTA',ref+.06,'#ffb24d'],['HYST',ref+.24,'#e5484d']]){if(v<low||v>high)continue;const yy=y(v);line(cx-tube/2,yy,cx-tube/2-9,yy,color);add('text',{x:Math.max(1,cx-tube/2-48),y:yy+3,fill:color,'font-size':10,'font-family':'system-ui'},txt);}
 }
 return {stages,get,apply,drawTsar};
})();
