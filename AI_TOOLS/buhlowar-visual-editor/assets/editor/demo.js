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
  rectDeltaDemo:{name:'RECT · Тело (пример DELTA)',mode:'RECT',stage:'ТЕЛО',code:'TELO',time:'03:13:46',counter:'53:19',t:[31.81,78.12,89.32,28.19],heat:true,water:true,ref:'78.00',method:'Стандарт',gaugeTone:'amber',head:['500','500','--','--','00:00','Стандарт','Завершён','500','500'],body:['1570','3750','1500','1480','01:28','Стандарт','1/3']},
  rectRestab:{name:'RECT · Повторная стабилизация',mode:'RECT',stage:'НА СЕБЯ',code:'NASEBYA',time:'03:18:22',counter:'05:36',t:[32.12,78.28,90.01,28.38],heat:true,water:true,ref:'78.00',method:'Стандарт',gaugeTone:'red',head:['500','500','--','--','00:00','Стандарт','Завершён','500','500'],body:['1570','3750','1500','0','--:--','Стандарт','2/3']},
  rectFinish:{name:'RECT · Завершение',mode:'RECT',stage:'ФИНИШ',code:'FINISHING',time:'04:38:10',counter:'02:20',t:[32.60,77.70,96.20,27.90],heat:false,water:true,ref:'78.00',head:['500','500','--','--','00:00','--','--','500','500'],body:['3480','3750','--','--','--:--','--','--']},
  rectEnded:{name:'RECT · Завершён',mode:'',diagram:'RECT',stage:'ЗАВЕРШЕНО',code:'ENDED',time:'00:00',counter:'00:00',t:[26.9,39.1,70.15,21.8],heat:false,water:false,head:['500','500','--','--','00:00','--','--','500','500'],body:['3480','3750','--','--','--:--','--','--']},
  distHeat:{name:'DIST · Разгон',mode:'DIST',stage:'РАЗГОН',code:'RAZGON',time:'00:13:52',counter:'13:52',t:[28.18,49.12,66.38,22.46],heat:true,water:true},
  distTake:{name:'DIST · Отбор',mode:'DIST',stage:'ОТБОР',code:'OTBOR',time:'01:32:19',counter:'36:28',t:[30.12,81.44,91.87,26.19],heat:true,water:true},
  distReplace:{name:'DIST · Смена тары',mode:'DIST',stage:'СМЕНА ТАРЫ',code:'REPLACEMENT',time:'01:58:36',counter:'01:12',t:[31.42,83.37,93.18,27.02],heat:true,water:true},
  distStop:{name:'DIST · Бакстоп',mode:'DIST',stage:'БАКСТОП',code:'BAKSTOP',time:'02:47:12',counter:'00:03',t:[32.18,89.37,97.32,27.34],heat:false,water:true},
  distFinish:{name:'DIST · Завершение',mode:'DIST',stage:'ФИНИШ',code:'FINISHING',time:'02:49:45',counter:'02:33',t:[31.29,81.42,95.02,26.46],heat:false,water:true},
  distEnded:{name:'DIST · Завершён',mode:'',diagram:'DIST',stage:'ЗАВЕРШЕНО',code:'ENDED',time:'00:00',counter:'00:00',t:[25.12,38.52,67.17,21.76],heat:false,water:false}
 };
 // A separate fictional no-pressure snapshot, matching the latest UI's empty BME display.
 stages.rectNoAtmos={...stages.rectBody,name:'RECT · Тело (нет данных BME)',bme:false};
 stages.indicatorDemo={...stages.idle,name:'Демо · проверка индикации',heat:true,water:true,mixer:true,systemStatus:'ВНИМАНИЕ',sensorStatus:['OK','НЕТ СВЯЗИ','OK','НЕ ОПРЕДЕЛЁН']};
 // The following fixed examples are independent visual states, not a process
 // simulator or a start/finish prescription. No real timer is calculated.
 stages.distWaterTest={...stages.idle,name:'DIST · Тест воды',mode:'DIST',stage:'ТЕСТ ВОДЫ',code:'WATER_TEST',water:true};
 stages.rectWaterTest={...stages.idle,name:'RECT · Тест воды',mode:'RECT',stage:'ТЕСТ ВОДЫ',code:'WATER_TEST',water:true};
 stages.rectValveCal={...stages.idle,name:'RECT · Калибровка',mode:'RECT',stage:'КАЛИБРОВКА',code:'VALVE_CAL'};
 stages.rectSettings={...stages.idle,name:'RECT · Настройка',mode:'RECT',stage:'НАСТРОЙКА',code:'SET_PW_AS'};
 stages.rectHeadsOk={...stages.rectHeads,name:'RECT · Подтверждение голов',stage:'ГОЛОВЫ ОК',code:'GOLOVY_OK'};
 stages.rectNoStageTime={...stages.rectBody,name:'RECT · Нет времени этапа (демо)',counter:'--:--',timelineElapsed:{}};
 const sequence={RECT:[['RAZGON','РАЗГОН'],['WAITING','ОЖИДАНИЕ'],['NASEBYA','НА СЕБЯ'],['GOLOVY','ГОЛОВЫ'],['TELO','ТЕЛО'],['FINISHING_WORK','ФИНИШ']],DIST:[['RAZGON','РАЗГОН'],['OTBOR','ОТБОР'],['REPLACEMENT','СМЕНА'],['BAKSTOP','БАКСТОП'],['FINISHING_WORK','ФИНИШ']]};
 const timelineAliases={GOLOVY_OK:'GOLOVY',FINISHING:'FINISHING_WORK'};
 const timelineService={IDLE:'ОЖИДАНИЕ',WATER_TEST:'ТЕСТ ВОДЫ',VALVE_CAL:'КАЛИБРОВКА',SET_PW_AS:'НАСТРОЙКА',ENDED:'ЗАВЕРШЕНО'};
 // Fixed, illustrative recorded durations from the approved design board.
 // Real durations are supplied by the existing UI; examples never accrue time.
 const timelineRecorded={RECT:{RAZGON:'17:42',WAITING:'18:38',NASEBYA:'17:48',GOLOVY:'49:10',TELO:'52:19'},DIST:{RAZGON:'13:52',OTBOR:'36:28',REPLACEMENT:'01:12',BAKSTOP:'00:03'}};
 function drawTimeline(doc,d){
  const cells=doc.getElementById('tl-cells'),display=doc.getElementById('stageTimeline');
  if(!cells||!display)return;
  display.dataset.studioTimelineMode=d.mode?'running':'idle';
  const method=doc.getElementById('mon-method');
  if(method)method.style.display=d.mode==='RECT'&&['NASEBYA','GOLOVY','TELO'].includes(d.code)&&d.method?'':'none';
  const seq=sequence[d.mode],code=timelineAliases[d.code]||d.code;
  const active=seq?.findIndex(x=>x[0]===code)??-1;
  cells.replaceChildren();
  if(!seq||active<0){const el=doc.createElement('span');el.className='tl-idle';el.textContent=timelineService[d.code||'IDLE']||d.stage||'ОЖИДАНИЕ';cells.append(el);return;}
  const recorded=d.timelineElapsed??timelineRecorded[d.mode]??{};
  seq.forEach(([stage,label],i)=>{
   const el=doc.createElement('div');el.className='tl-cell'+(i<active?' done':i===active?' active':'');
   if(i===active)el.setAttribute('aria-current','step');
   const nm=doc.createElement('span');nm.className='tl-nm';nm.textContent=label;
   const tm=doc.createElement('span');tm.className='tl-tm';
   tm.textContent=i<active?(recorded[stage]??'✓'):i===active?(d.counter??'--:--'):'—';
   el.append(nm,tm);cells.append(el);
  });
 }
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
  set('mon-sys-status',page==='landscape'?(d.systemStatus||'НОРМА'):'НОРМА');set('wdt-state','WDT 30 с');
  const sys=by('mon-sys-status');if(sys&&page==='landscape'){sys.classList.toggle('normal',!d.systemStatus);sys.classList.toggle('warn',d.systemStatus==='ВНИМАНИЕ');}
  ['tsa','tsar','tank','aqua'].forEach((k,i)=>{
   const v=nums[i];
   set('val-'+k+'-m',v);set('val-'+k+'-hud',v);
   set('dist-'+k,v+'°');set('rect-'+k,v+'°');set('sensor-'+k+'-temp',v+'°C');set('sensor-'+k+'-status',page==='landscape'?(d.sensorStatus?.[i]||'OK'):'OK');
   if(page==='landscape'&&d.sensorStatus?.[i]&&d.sensorStatus[i]!=='OK')set('sensor-'+k+'-temp','--°C');
   set('svg-rect-'+k,v+'°');set('svg-dist-'+k,v+'°');
  });
  const bme=d.bme!==false, press=bme?'758':'--', correction=bme?'+0.02':'--';
  set('press-val-hud',press);set('pressure-value',press);set('press-val-m',press);
  set('press-corr-hud',correction+'°');set('press-corr-m',correction);
  const bmeBadge=by('bme-status-badge');
  if(bmeBadge){set('bme-status-badge',bme?'BME +':'BME --');bmeBadge.classList.toggle('bme-ok',bme);bmeBadge.classList.toggle('bme-err',!bme);}
  set('power-display',d.heat?'3000':'0');set('power-val-hud',d.heat?'3000W':'0W');set('box-temp-hud','36');set('box-temp-value','36');set('box-temp-max','60');set('desc-tsa-m','ТСА/Лимит 45°');set('desc-tank-m','БАК/Стоп 98°');set('tsa-limit-val','45');set('bak-stop-val','98');set('humidity-hud',bme?'52%':'--');set('humidity-value',bme?'52%':'--');
  set('water-state-hud',d.water?'ОТКРЫТ':'ЗАКРЫТ');set('water-toggle-btn',d.water?'ЗАКРЫТЬ':'ОТКРЫТЬ');
  set('tsar-bar-cur',tsar);set('mon-ref-tsar',d.ref||'--');set('mon-ref-press',d.ref?'758':'--');const pct=page==='portrait'?'':'%';set('mon-abv-tank',(d.mode?'24':'--')+pct);set('mon-abv-out',(d.code==='TELO'?'94':d.code==='OTBOR'?'56':'--')+pct);
  set('dist-stage',d.mode==='DIST'||d.diagram==='DIST'?d.stage:'--');set('rect-stage',d.mode==='RECT'||d.diagram==='RECT'?d.stage:'--');set('rect-substage',d.head?.[6]||'--');
  if(page==='landscape'){
   set('dist-str-bak',d.mode==='DIST'?'24':'--');set('dist-str-out',d.code==='OTBOR'?'56':'--');
   display('rect-golovy-info',d.code==='GOLOVY');display('rect-telo-info',d.code==='TELO');
   set('rect-method',d.head?.[5]||'--');set('rect-remain',d.head?.[4]||'--');set('rect-vol',d.head?d.head[0]+'/'+d.head[1]+' мл':'--');
  }
  set('body-method',d.method||'--');set('body-speed',d.body?.[3]||'--');set('body-cycle',d.body?.[6]||'--');
  headIds.forEach((id,i)=>set(id,d.head?.[i]??(i===4?'--:--':'--')));bodyIds.forEach((id,i)=>set(id,d.body?.[i]??(i===4?'--:--':'--')));
  for(const id of ['main-action-btn','main-process-btn-rect','main-process-btn-dist']){
   let el=by(id);if(!el)continue;const on=!!d.mode&&(id==='main-action-btn'||id.endsWith(d.mode.toLowerCase()));set(id,on?'СТОП':'СТАРТ');
   if(page==='landscape'){el.classList.toggle('stop',on);el.classList.toggle('start',!on);}
   else{el.classList.toggle('bg-red-600',on);el.classList.toggle('bg-green-600',!on);}
  }
  for(const [id,on] of [['ind-heater',d.heat],['ind-water',d.water],['ind-mixer',page==='landscape'&&!!d.mixer]]){const el=by(id);if(el){el.classList.toggle('active',on);el.classList.toggle('on',on);const dot=el.querySelector('.ind-dot');if(dot){dot.style.background=on?'#7ff0cf':'#495260';dot.style.boxShadow=on?'0 0 6px #7ff0cf':'none';}}}
  for(const [id,on] of [['icon-heater-hdr',d.heat],['icon-water-hdr',d.water],['icon-mixer-hdr',false]]){const el=by(id);if(el)el.style.color=on?'#7ff0cf':'#84919f';}
  all('.heat-on',el=>el.style.display=d.heat?'':'none');all('.heat-off',el=>el.style.display=d.heat?'none':'');all('.vapor-layer',el=>el.style.opacity=d.heat?'1':'.25');all('.pipe-vapor-layer',el=>el.style.opacity=d.heat?'1':'.2');all('.coilflow',el=>{el.style.animationPlayState=d.water?'running':'paused';el.style.opacity=d.water?'1':'.25';});
  all('.baro-mercury',el=>{el.hidden=!bme;el.style.height=bme?'54%':'0%';});
  if(page==='landscape'){
   const diagram=d.diagram||d.mode||'RECT';display('apparatusRect',diagram==='RECT');display('apparatusDist',diagram==='DIST');
   const configs=diagram==='RECT'?{tsa:['L',6],tsar:['L',43],aqua:['R',6],cube:['R',76]}:{tsa:['L',35],tsar:['R',8],aqua:['L',16],cube:['L',71]};
   for(const [k,[side,top]] of Object.entries(configs)){const el=by('badge-'+k),target=by('badgeGutter'+side);if(!el||!target)continue;if(el.parentElement!==target)target.append(el);el.style.top=top+'%';const val=el.querySelector('.vl');if(val)val.textContent=(k==='cube'?tank:k==='tsa'?tsa:k==='tsar'?tsar:aqua)+'°C';const lim=el.querySelector('.lm');if(lim&&(k==='cube'||k==='tsa'))lim.textContent=k==='cube'?'Стоп 98°C':'Лимит 45°C';}
   drawTimeline(doc,d);
   drawTsar(doc,d);
  }
  return d;
 }
 // Studio-only visual thermometer (selected option A). All values and tones
 // come from independent fictional snapshots, not the controller or an alarm algorithm.
 function drawTsar(doc,d){
  if(!doc)return;
  let cv=doc.getElementById('tsarBarCanvas');if(!cv||!cv.parentElement)return;
  const w=cv.parentElement.clientWidth,h=cv.parentElement.clientHeight;if(!w||!h)return;
  const NS='http://www.w3.org/2000/svg';
  if(cv.localName!=='svg'){
   const svg=doc.createElementNS(NS,'svg');svg.id='tsarBarCanvas';svg.setAttribute('role','img');
   svg.setAttribute('aria-label','Стеклянный термометр царги (демо)');cv.replaceWith(svg);cv=svg;
  }
  // Keep the original root ID and update each named shape in place. Users can
  // select, style and undo changes without losing the element on demo/resizing.
  const vw=Math.max(180,w),vh=Math.max(190,h);
  cv.setAttribute('viewBox','0 0 '+vw+' '+vh);
  cv.style.width=w+'px';cv.style.height=h+'px';cv.style.display='block';
  const node=(parent,tag,id,attrs={},text=null)=>{
   let e=doc.getElementById(id);
   if(!e){e=doc.createElementNS(NS,tag);e.id=id;parent.append(e);}
   for(const [k,v] of Object.entries(attrs))e.setAttribute(k,String(v));
   if(text!==null&&e.textContent!==String(text))e.textContent=String(text);return e;
  };
  const defs=node(cv,'defs','studioTsarDefs');
  const group=(id,label)=>node(cv,'g',id,{'aria-label':label});
  const gradient=(id,type,attrs,stops)=>{
   const g=node(defs,type,id,attrs);
   stops.forEach(([offset,color,opacity=1],i)=>node(g,'stop',id+'Stop'+i,{offset,'stop-color':color,'stop-opacity':opacity}));
  };
  const tone=d.gaugeTone||'blue',active=!!d.ref&&['TELO','NASEBYA'].includes(d.code);
  const palettes={
   blue:[['#31566e','#8bd8fa','#e2f6ff','#90d5fd','#3c7db1','#1b455e'],['#e1f8ff','#9fddfa','#589bc8','#245a81','#152e41']],
   amber:[['#7c3d20','#ffc376','#fff1bb','#ffb860','#c77329','#6c331c'],['#fff2c2','#ffd295','#e89742','#98521e','#49241b']],
   red:[['#712d38','#ff9392','#ffe0d3','#f96e70','#b93e48','#601d32'],['#ffe4d9','#ff9c98','#dd5966','#9f2d45','#501d31']]
  };
  const muted=c=>{if(active)return c;const rgb=[1,3,5].map(i=>parseInt(c.slice(i,i+2),16));const g=rgb[0]*.299+rgb[1]*.587+rgb[2]*.114;return '#'+rgb.map(v=>Math.round(g+(v-g)*.3).toString(16).padStart(2,'0')).join('');};
  const [col,bulb]=palettes[tone]||palettes.blue;
  const gx={x1:'0%',y1:'0%',x2:'100%',y2:'0%'};
  gradient('studioTsarGlassGradient','linearGradient',gx,[
   ['0%','#7596a9',.85],['8%','#b9e8ff',.90],['19%','#325b75',.64],['39%','#102636',.91],['62%','#101e2b',.92],['83%','#406b87',.66],['94%','#a8d1e5',.7],['100%','#27495d']]);
  gradient('studioTsarLiquidGradient','linearGradient',gx,['0%','18%','35%','46%','78%','100%'].map((v,i)=>[v,muted(col[i])]));
  gradient('studioTsarBulbGradient','radialGradient',{cx:'30%',cy:'24%',r:'80%'},['0%','23%','49%','79%','100%'].map((v,i)=>[v,muted(bulb[i])]));
  gradient('studioTsarLensGradient','linearGradient',gx,[['0%','#bfeeff',.30],['18%','#70b1d3',.02],['81%','#84caef',.02],['100%','#a4d5e8',.25]]);
  gradient('studioTsarShadowGradient','radialGradient',{},[['0%','#010508',.75],['100%','#020810',0]]);
  // The range and positions are drawing coordinates only. These nominal
  // illustrative marks deliberately do not model pressure correction or safety.
  const val=d.t[1],ref=d.ref?Number(d.ref):val;
  const base=ref,delta=ref+.06,hyst=ref+.24;
  const low=Math.floor((base-.5)*10+1e-8)/10,high=Math.ceil((hyst+.5)*10-1e-8)/10;
  const cx=vw*.5,tube=Math.max(16,Math.min(32,vw*.125)),br=tube*.82;
  const l=cx-tube/2,r=cx+tube/2,top=12,bot=vh-br-12;
  const join=bot-Math.sqrt(br*br-(tube/2)**2);
  const y=v=>top+(high-v)/(high-low)*(bot-top);
  const curY=Math.max(top,Math.min(bot,y(val)));
  const shape=`M${l} ${join}V${top+tube/2}Q${l} ${top} ${cx} ${top}Q${r} ${top} ${r} ${top+tube/2}V${join}A${br} ${br} 0 1 1 ${l} ${join}Z`;
  const clip=node(defs,'clipPath','studioTsarGlassClip');
  node(clip,'path','studioTsarClipShape',{d:shape});
  const shadow=group('studioTsarShadow','Тень колбы');
  node(shadow,'ellipse','studioTsarShadowEllipse',{cx,cy:bot+br-1,rx:br*1.6,ry:br*.42,fill:'url(#studioTsarShadowGradient)'});
  const glass=group('studioTsarGlass','Стеклянная колба');
  node(glass,'path','studioTsarGlassShell',{d:shape,fill:'url(#studioTsarGlassGradient)',stroke:'#627e90','stroke-width':1.2});
  const liquid=group('studioTsarLiquid','Столбик и резервуар жидкости');
  liquid.setAttribute('clip-path','url(#studioTsarGlassClip)');
  node(liquid,'rect','studioTsarLiquidColumn',{x:cx-tube*.38,y:curY,width:tube*.76,height:bot-curY+br,rx:tube*.23,fill:'url(#studioTsarLiquidGradient)'});
  node(liquid,'circle','studioTsarLiquidBulb',{cx,cy:bot,r:br-2,fill:'url(#studioTsarBulbGradient)'});
  node(liquid,'ellipse','studioTsarMeniscus',{cx,cy:curY+1,rx:tube*.38,ry:1.9,fill:muted(bulb[0]),opacity:.8});
  const shines=group('studioTsarReflections','Отражения стекла');
  shines.setAttribute('clip-path','url(#studioTsarGlassClip)');
  node(shines,'path','studioTsarLeftReflection',{d:`M${l+2.3} ${top+tube*.7}V${join}`,stroke:'#d8f6ff','stroke-width':1.5,opacity:.66,'stroke-linecap':'round',fill:'none'});
  node(shines,'path','studioTsarRightReflection',{d:`M${r-2.4} ${top+tube*.7}V${join}`,stroke:'#a1c9df','stroke-width':1.1,opacity:.48,fill:'none'});
  node(shines,'ellipse','studioTsarBulbHighlight',{cx:cx-br*.36,cy:bot-br*.32,rx:br*.28,ry:br*.17,transform:`rotate(-35 ${cx-br*.36} ${bot-br*.32})`,fill:'#ebfaff',opacity:.64});
  node(shines,'path','studioTsarBulbReflection',{d:`M${cx-br*.76} ${bot+br*.49}Q${cx} ${bot+br*.96} ${cx+br*.65} ${bot+br*.48}`,fill:'none',stroke:'#9ee2ff',opacity:.54,'stroke-width':1.3});
  const lens=group('studioTsarLens','Стеклянная поверхность');
  node(lens,'path','studioTsarLensOutline',{d:shape,fill:'url(#studioTsarLensGradient)',stroke:'#a0c9df','stroke-width':.75,'stroke-opacity':.7});
  const ticks=group('studioTsarScale','Шкала температуры 0,1°C');
  const line=(parent,id,x1,y1,x2,y2,stroke,width=1)=>node(parent,'line',id,{x1,y1,x2,y2,stroke,'stroke-width':width,'stroke-linecap':'round'});
  const write=(parent,id,x,yy,t,color,font,anchor='start',weight=500)=>node(parent,'text',id,{x,y:yy,fill:color,'font-size':font,'font-family':'system-ui','font-weight':weight,'text-anchor':anchor,'dominant-baseline':'middle'},t);
  const tickFont=Math.max(8,Math.min(11,(bot-top)/14*.74,vw*.047));
  for(let i=0;i<15;i++){
   const v=low+i*.1,yy=y(v),visible=v<=high+1e-8;
   line(ticks,'studioTsarTick'+i,r+7,yy,r+13,yy,muted('#7c97a6'),.9).setAttribute('display',visible?'inline':'none');
   write(ticks,'studioTsarTickLabel'+i,r+17,yy,v.toFixed(1),muted('#b3c2ca'),tickFont).setAttribute('display',visible?'inline':'none');
  }
  const limits=group('studioTsarLimits','Пороги B / D / H');
  const font=Math.max(8,Math.min(11,vw*.05));
  // Space overlapping B/D labels apart on small canvases, but keep their colored
  // ticks anchored to the actual numeric mark. A short leader connects the label.
  const marks=[['H',hyst,'#e5484d'],['D',delta,'#ffb24d'],['B',base,'#35e0d0']];
  let previous=-Infinity;
  for(const [name,v,color] of marks){
   const yy=y(v),labelY=Math.max(yy,previous+font+2);previous=labelY;
   const c=muted(color);
   line(limits,'studioTsar'+name+'Tick',l-4,yy,l-12,yy,c,1.8);
   node(limits,'path','studioTsar'+name+'Leader',{d:`M${l-13} ${yy}L${l-17} ${labelY}`,fill:'none',stroke:c,'stroke-width':.8});
   write(limits,'studioTsar'+name+'Label',l-19,labelY,name+' '+v.toFixed(2),c,font,'end',650);
  }
  const arrow=group('studioTsarCurrent','Стрелка текущего значения');
  const ac=muted('#7ff0cf'),ax=Math.min(vw-8,r+Math.max(46,tickFont*4.8));
  node(arrow,'path','studioTsarCurrentLine',{d:`M${l-3} ${curY}H${r+3}`,stroke:ac,'stroke-width':1.4,'stroke-dasharray':'4 3',fill:'none'});
  node(arrow,'path','studioTsarCurrentArrow',{d:`M${ax-7} ${curY}L${ax+4} ${curY-5}V${curY+5}Z`,fill:ac,stroke:'#bafbf0','stroke-width':.4});
  const current=doc.getElementById('tsar-bar-cur');
  if(current){current.textContent=val.toFixed(2)+'°';current.classList.toggle('warn',tone==='amber');current.classList.toggle('danger',tone==='red');}
 }
 // In the safe preview the production drawBadges() is not executed. Restore
 // only its colored visual leaders and original control-point coordinates.
 // No readings, alarms, process-state or apparatus commands are generated here.
 const leadPoints={
  RECT:{tsa:[200,46,'L','#ffb24d'],tsar:[168,310,'L','#35e0d0'],aqua:[300,46,'R','#8fd4ff'],cube:[256,560,'R','#4da3ff']},
  DIST:{tsa:[100,253,'L','#ffb24d'],tsar:[196,62,'R','#35e0d0'],aqua:[25,166,'L','#8fd4ff'],cube:[170,530,'L','#4da3ff']}
 };
 // In both SVG-only and monitoring screens, position the soft horizon relative
 // to the actual geometry and carry the neutral ground shadow with the visible tank.
 function drawSceneBackground(doc){
  const scene=doc?.getElementById('studioSceneBackground'),svg=doc?.getElementById('apparatusSvg');
  if(!scene||!svg||!scene.getBoundingClientRect().width)return;
  const inv=scene.getScreenCTM()?.inverse(),matrix=svg.getScreenCTM();
  if(!inv||!matrix)return;
  const pt=new doc.defaultView.DOMPoint(200,567).matrixTransform(matrix).matrixTransform(inv);
  if(Number.isFinite(pt.y)){
   const yy=Math.max(0,Math.min(720,pt.y));
   doc.getElementById('studioSceneFloor').setAttribute('d',`M0 ${yy}Q200 ${yy-15} 400 ${yy}V720H0Z`);
   doc.getElementById('studioSceneHorizon').setAttribute('y',yy-10);
  }
  const visible=e=>e&&e.getBoundingClientRect().width&&e.getBoundingClientRect().height&&doc.defaultView.getComputedStyle(e).visibility!=='hidden';
  const tank=Array.from(svg.querySelectorAll('.tank-domspirt,.tank-domspirt-3d')).find(visible);
  const shadow=doc.getElementById('studioSceneGroundShadow');
  const tm=tank?.getScreenCTM();
  shadow.style.display=tm?'':'none';
  if(tm){
   const m=inv.multiply(tm);
   const v=[m.a,m.b,m.c,m.d,m.e,m.f];if(v.every(Number.isFinite))shadow.setAttribute('transform','matrix('+v.join(' ')+')');
  }
 }
 function drawBadgeLeads(doc){
  if(!doc)return;
  // This executes before the lead visibility check, so the background also
  // follows the tank in the large SVG views where labels are intentionally hidden.
  drawSceneBackground(doc);
  const svg=doc.getElementById('apparatusSvg'),overlay=doc.getElementById('badgeLeads');
  if(!svg||!overlay)return;
  const visible=e=>{if(!e)return false;const b=e.getBoundingClientRect(),cs=doc.defaultView.getComputedStyle(e);return b.width>0&&b.height>0&&cs.visibility!=='hidden'&&Number(cs.opacity)!==0;};
  if(!visible(svg)||!visible(overlay))return; // e.g. hidden in the isolated SVG screen
  const dist=doc.getElementById('apparatusDist'),rect=doc.getElementById('apparatusRect');
  const mode=visible(dist)?'DIST':visible(rect)?'RECT':null;if(!mode)return;
  const apparatus=mode==='DIST'?dist:rect;
  const w=overlay.clientWidth,h=overlay.clientHeight;if(!w||!h)return;
  overlay.setAttribute('viewBox','0 0 '+w+' '+h);
  const inverse=overlay.getScreenCTM()?.inverse();if(!inverse)return;
  const Point=doc.defaultView.DOMPoint,NS='http://www.w3.org/2000/svg';
  const point=(x,y,matrix)=>new Point(x,y).matrixTransform(matrix);
  const node=(parent,tag,id,attrs)=>{
   let e=doc.getElementById(id);
   if(!e){e=doc.createElementNS(NS,tag);e.id=id;parent.append(e);}
   for(const [k,v] of Object.entries(attrs))e.setAttribute(k,String(v));return e;
  };
  for(const [key,[x,y,side,color]] of Object.entries(leadPoints[mode])){
   const badge=doc.getElementById('badge-'+key);
   const id='studioBadgeLead'+key[0].toUpperCase()+key.slice(1);
   const names={tsa:'TSA',tsar:'ЦАРГА',aqua:'ВОДА',cube:'КУБ'};
   const g=node(overlay,'g',id,{'aria-label':'Выноска '+names[key]});
   g.style.display=visible(badge)?'':'none';if(!visible(badge))continue;
   // For the 3D and original tank, use the same local sensor coordinates.
   // Their actual transformation also includes the user's CSS resizing/position.
   let anchor=apparatus,ax=x,ay=y;
   if(key==='cube'){
    const tank=Array.from(apparatus.querySelectorAll(':scope > .tank-domspirt, :scope > .tank-domspirt-3d')).find(visible);
    if(tank){anchor=tank;const base=mode==='DIST'?[238,400,2]:[200,510,1];ax=(x-base[0])/base[2];ay=(y-base[1])/base[2];}
   }else if(key==='tsar'&&mode==='DIST'){
    const arc=doc.getElementById('pipeDistArc');if(visible(arc))anchor=arc;
   }
   const m=anchor.getScreenCTM();if(!m){g.style.display='none';continue;}
   const b=badge.getBoundingClientRect(),direction=side==='L'?1:-1;
   const startX=side==='L'?b.right+3:b.left-3,startY=b.top+6;
   const a=point(startX,startY,inverse),elbow=point(startX+direction*14,startY,inverse);
   const target=point(ax,ay,m).matrixTransform(inverse);
   if(![a.x,a.y,elbow.x,elbow.y,target.x,target.y].every(Number.isFinite)){g.style.display='none';continue;}
   const f=n=>n.toFixed(1);
   node(g,'polyline',id+'Line',{points:`${f(a.x)},${f(a.y)} ${f(elbow.x)},${f(elbow.y)} ${f(target.x)},${f(target.y)}`,fill:'none',stroke:color,'stroke-width':1.6,'stroke-dasharray':'6 4',opacity:.75});
   node(g,'circle',id+'Ring',{cx:f(a.x),cy:f(a.y),r:4,fill:'none',stroke:color,'stroke-width':1.6,opacity:.8});
   node(g,'circle',id+'Point',{cx:f(target.x),cy:f(target.y),r:3.6,fill:color});
  }
 }
 return {stages,get,apply,drawTsar,drawBadgeLeads};
})();
