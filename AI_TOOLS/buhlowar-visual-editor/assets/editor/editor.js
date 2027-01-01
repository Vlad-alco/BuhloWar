'use strict';
const $=id=>document.getElementById(id);
const SOURCE='1e3509094931524f7b48f4d2aad63ff022983e60';
const files={landscape:'index_landscape_knob.html',portrait:'index.html'};
const screens={'main':'Главное меню','monitoring':'Мониторинг','svgRect':'Схема SVG — RECT','svgDist':'Схема SVG — DIST','distillation':'Дистилляция','rectification':'Ректификация','sensors':'Датчики','settings':'Настройки'};
const groups={
 layout:[['width','Ширина'],['height','Высота'],['min-width','Мин. ширина'],['max-width','Макс. ширина'],['min-height','Мин. высота'],['max-height','Макс. высота'],['margin','Внеш. отступ'],['padding','Внутр. отступ'],['gap','Промежуток'],['flex-basis','Базовый размер'],['flex-grow','Расширение'],['grid-template-columns','Колонки сетки'],['grid-template-rows','Строки сетки'],['display','Тип блока',['block','inline-block','flex','grid','inline-flex']],['justify-content','По главной оси',['normal','start','center','end','space-between','space-around','space-evenly']],['align-items','По поперечной оси',['normal','stretch','start','center','end']],['border-radius','Скругление'],['translate','Сдвиг X Y'],['align-self','Выравнивание',['auto','stretch','center','start','end']]],
 style:[['font-size','Размер текста'],['font-weight','Жирность'],['line-height','Высота строки'],['letter-spacing','Интервал букв'],['color','Цвет текста'],['background-color','Фон'],['border-color','Цвет рамки'],['border-width','Толщина рамки'],['border-style','Тип рамки',['none','solid','dashed','dotted','double']],['opacity','Прозрачность'],['box-shadow','Тень'],['text-align','Текст',['left','center','right','start','end']]],
 image:[['fill','Заливка SVG'],['stroke','Обводка SVG'],['stroke-width','Толщина линии'],['filter','Фильтр'],['opacity','Прозрачность'],['background-size','Размер фона',['cover','contain','auto','100% 100%']],['background-position','Положение фона'],['background-repeat','Повтор фона',['no-repeat','repeat','repeat-x','repeat-y']],['object-fit','Кадрирование IMG',['contain','cover','fill','none','scale-down']],['object-position','Положение IMG']]
};
const svgLayout=[['scale','Масштаб X Y'],['translate','Сдвиг X Y'],['transform-origin','Точка масштабирования',['center','top left','bottom center']],['transform-box','Область преобразования',['fill-box','view-box','stroke-box']]];
const allowed=new Set(Object.values(groups).flat().map(x=>x[0]).concat(['background-image',...svgLayout.map(x=>x[0])]));
const initial=()=>({landscape:{},portrait:{}});
let demoKey='idle';
let tankVariant='3d',pipeVariant='arc';
// Independent fictional examples from commandNotice() in current main.
const serviceMessages=Object.freeze({
 noReply:'Нет ответа ESP32. Проверьте состояние мастера.',
 stop:'Остановка не подтверждена',
 queue:'СТАРТ — очередь заполнена',
 busy:'СТАРТ — занято',
 local:'Подтвердите настройки в локальном вебе ESP32.',
 denied:'СТОП — сервер отказал в доступе. Команда не принята.',
 none:''
});
const serviceVariants=Object.freeze({vfd:'А · Вакуумный VFD',amber:'Б · Янтарный терминал',lcd:'В · Монохромный LCD'});
let serviceVariant='vfd',serviceMessage='noReply',headerLayout='combined';
try{
 const v=localStorage.getItem('bw-studio-service-variant'),m=localStorage.getItem('bw-studio-service-message');
 if(Object.hasOwn(serviceVariants,v))serviceVariant=v;
 if(Object.hasOwn(serviceMessages,m))serviceMessage=m;
 if(localStorage.getItem('bw-studio-header-layout')==='separate')headerLayout='separate';
}catch{}
let sceneVariant='soft';try{const v=localStorage.getItem('bw-studio-scene-variant');if(v==='soft'||v==='original')sceneVariant=v;}catch{}
try{const p=localStorage.getItem('bw-studio-pipe-variant');if(p==='arc'||p==='original')pipeVariant=p;}catch{}
try{const saved=localStorage.getItem('bw-studio-tank-variant');if(saved==='original'||saved==='3d')tankVariant=saved;}catch{}
let project=initial(),undo=[],redo=[],page='landscape',screen='monitoring',tab='layout',selected=null,doc=null,patchStyle=null,stageStyle=null,scale=1,token=0,allLayers=[],dragState=null,ready=false;
const cache={};
const size={landscape:[1280,720],portrait:[430,900],svg:[520,780]};
const storeKey='bw-studio-1e35090-v1';
const clone=o=>JSON.parse(JSON.stringify(o));
const CSSescape=s=>CSS.escape(s);
function textStatus(t){$('status').textContent=t;}
function safeSelector(s){return typeof s==='string' && s.length<=1200 && !/[{};\n\r]/.test(s);}
function cleanValue(prop,value){
 if(typeof value!=='string')return null;
 value=value.trim();if(!value)return '';
 if(prop==='background-image')return /^url\("data:image\/(?:png|jpeg|webp|gif);base64,[A-Za-z0-9+/=]+"\)$/.test(value)&&value.length<2800000?value:null;
 if(value.length>240 || /[{};\r\n]/.test(value)||/url\s*\(|@import|expression\s*\(/i.test(value))return null;
 // Bare numbers in size fields mean pixels; CSS keywords and percentage remain available.
 if(/^(?:width|height|min-width|min-height|max-width|max-height|margin|padding|gap|border-width|border-radius|font-size|letter-spacing|stroke-width)$/.test(prop)&&/^-?\d+(?:\.\d+)?$/.test(value))value+='px';
 return CSS.supports(prop,value)?value:null;
}
function validated(p){const good=initial();for(const key of Object.keys(good)){for(const [sel,obj] of Object.entries(p?.[key]||{})){if(!safeSelector(sel)||!obj||typeof obj!=='object')continue;const row={};for(const [k,v] of Object.entries(obj)){if(allowed.has(k)){const val=cleanValue(k,v);if(val)row[k]=val;}}if(Object.keys(row).length)good[key][sel]=row;}}return good;}
try{const old=JSON.parse(localStorage.getItem(storeKey)||'null');if(old)project=validated(old);}catch{}
function persist(){try{localStorage.setItem(storeKey,JSON.stringify(project));$('saved').textContent='Сохранено в браузере';}catch{$('saved').textContent='Память заполнена — скачай проект';}updateButtons();}
function snapshot(){undo.push(clone(project));if(undo.length>60)undo.shift();redo=[];}
function updateButtons(){$('undo').disabled=!undo.length;$('redo').disabled=!redo.length;const n=Object.values(project[page]).reduce((a,r)=>a+Object.keys(r).length,0);$('count').textContent=n; if(!n)$('saved').textContent='Нет правок для этой ориентации';}
function history(back){const from=back?undo:redo,to=back?redo:undo;if(!from.length)return;to.push(clone(project));project=from.pop();apply();persist();renderInspector();textStatus(back?'Изменение отменено':'Изменение возвращено');}
$('undo').onclick=()=>history(true);$('redo').onclick=()=>history(false);
document.addEventListener('keydown',e=>{if((e.ctrlKey||e.metaKey)&&e.key.toLowerCase()==='z'&&!['INPUT','TEXTAREA'].includes(e.target.tagName)){e.preventDefault();history(!e.shiftKey);}});
function isTankRoot(el){return !!el?.matches?.('.tank-domspirt,.tank-domspirt-3d');}
function tankGroup(el){return el?.closest?.('.tank-domspirt,.tank-domspirt-3d')||null;}
function isSvgScreen(){return page==='landscape'&&(screen==='svgRect'||screen==='svgDist');}
function activeSize(){return isSvgScreen()?'svg':page;}
function currentDiagram(){return isSvgScreen()?(screen==='svgDist'?'DIST':'RECT'):(BW_DEMO.get(demoKey).diagram||BW_DEMO.get(demoKey).mode||'RECT');}
function pipeGroup(el){return el?.closest?.('#pipeDistArc')||null;}
function currentTank(){return doc?.querySelector('#apparatus'+(currentDiagram()==='DIST'?'Dist':'Rect')+(tankVariant==='3d'?' > .tank-domspirt-3d':' > .tank-domspirt'))||null;}
function isSvgPart(el){return el?.namespaceURI==='http://www.w3.org/2000/svg'&&el.localName!=='svg';}
function tankName(el){if(!el)return '';if(isTankRoot(el))return 'Бак / куб '+(el.closest('#apparatusDist')?'DIST':'RECT')+(el.matches('.tank-domspirt-3d')?' · 3D':'');if(el.dataset?.studioTankPart)return el.dataset.studioTankPart;const f=el.getAttribute('fill');if(f==='url(#tankBody)')return 'Корпус бака';if(f==='url(#tankLid)')return el.localName==='path'?'Крышка бака':'Патрубок бака';if(f==='url(#tankBase)')return 'Основание бака';return '';}
function selectorFor(el){if(!el||el===doc.documentElement)return 'html';let out=[];while(el&&el.nodeType===1){if(el.matches('.tank-domspirt')&&el.closest('#apparatusRect,#apparatusDist')){out.unshift('#'+el.closest('#apparatusRect,#apparatusDist').id+' > .tank-domspirt');break;}if(el.id&&doc.querySelectorAll('#'+CSSescape(el.id)).length===1){out.unshift('#'+CSSescape(el.id));break;}let tag=el.localName;const siblings=el.parentElement?[...el.parentElement.children].filter(x=>x.localName===tag):[el];out.unshift(tag+':nth-of-type('+(siblings.indexOf(el)+1)+')');if(el===doc.body)break;el=el.parentElement;}return out.join(' > ');}
function labelFor(el){if(!el)return '';let label=(tankGroup(el)?tankName(el):'')||el.getAttribute('aria-label')||el.getAttribute('title')||el.id||el.getAttribute('data-lucide')||'';if(!label){const t=[...el.childNodes].filter(n=>n.nodeType===3).map(n=>n.textContent.trim()).join(' ').trim();label=t||[...el.classList].slice(0,2).join(' · ')||el.localName;}return label.slice(0,85);}
function getTarget(sel){try{return doc?.querySelector(sel)||null;}catch{return null;}}
function cssPatch(key){let result='/* BuhloWar • '+files[key]+' • база '+SOURCE+'\n   Только CSS. Новый рисунок 3D, дуга и волны тепла требуют отдельного переноса SVG (ID tankRect3D/tankDist3D/pipeDistArc/heatRectWaves/heatDistWaves). Стеклянный термометр studioTsar* также требует отдельного переноса в рабочий canvas; выноски studioBadgeLead* и перспективный фон studioScene* существуют только в Studio. Мягкие тени заданы в studioDepthStyles обоих снимков; три общих варианта приборных дисплеев шапки, полосы этапов, Данных, DIST/RECT и датчиков — studioServiceStyles в landscape.html, выбранный стиль и демо захватываются в HTML экспорте. Переносить отдельно, не меняя логику. Проверить макет и функциональность перед переносом в основной проект. */\n';for(const [sel,props] of Object.entries(project[key])){
 let output={...props};const m=sel.match(/^#apparatus(Rect|Dist) > \.tank-domspirt$/)||sel.match(/^#tank(Rect|Dist)3D$/);const is3d=/^#tank(Rect|Dist)3D$/.test(sel);
 // Compose the original SVG translate/scale with the editor controls. Individual CSS
 // scale would scale the ORIGINAL translation and detach the tank from its pipe.
 if(m&&(output.scale||output.translate)){const base=m[1]==='Rect'?[200,510,1]:[238,400,2];
 const sc=(output.scale||'1').split(/\s+/).map(v=>parseFloat(v));const tr=(output.translate||'0px 0px').split(/\s+/).map(v=>parseFloat(v)||0);
 const sx=Number.isFinite(sc[0])?sc[0]:1,sy=Number.isFinite(sc[1])?sc[1]:sx;
 output.transform='translate('+base[0]+'px, '+base[1]+'px) translate('+(tr[0]||0)+'px, '+(tr[1]||0)+'px) '+(is3d?'scale('+base[2]+') translate(0px, -12.4px) scale('+sx+', '+sy+') translate(0px, 12.4px)':'scale('+(base[2]*sx)+', '+(base[2]*sy)+')');
 delete output.scale;delete output.translate;output['transform-box']='view-box';output['transform-origin']='0 0';
 }
 result+='\n'+sel+' {\n'+Object.entries(output).map(([k,v])=>'  '+k+': '+v+' !important;').join('\n')+'\n';}return result;}
function apply(){if(!patchStyle)return;patchStyle.textContent=cssPatch(page);requestAnimationFrame(()=>{BW_DEMO.drawBadgeLeads(doc);mark();});renderChanges();}
function mutate(prop,value,record=true){if(!selected)return false;const sel=selectorFor(selected);let val=cleanValue(prop,value);if(isTankRoot(selected)&&prop==='scale'&&val&&!/^\d+(?:\.\d+)?(?:\s+\d+(?:\.\d+)?)?$/.test(val))val=null;if(isTankRoot(selected)&&prop==='translate'&&val&&!/^-?\d+(?:\.\d+)?px(?:\s+-?\d+(?:\.\d+)?px)?$/.test(val))val=null;if(val===null){textStatus('Неверное значение: '+prop);return false;}if((project[page][sel]?.[prop]||'')===val)return true;if(record)snapshot();if(!project[page][sel])project[page][sel]={};if(val)project[page][sel][prop]=val;else delete project[page][sel][prop];if(!Object.keys(project[page][sel]).length)delete project[page][sel];apply();if(record)persist();return true;}
function renderChanges(){const list=$('changeList');list.replaceChildren();for(const [sel,props] of Object.entries(project[page])){const b=document.createElement('button');const el=getTarget(sel);b.textContent=(el?labelFor(el):sel)+' · '+Object.keys(props).length;b.title=sel;b.onclick=()=>{if(el)choose(el,true);else textStatus('Элемент не найден: '+sel);};list.append(b);}updateButtons();}
function metric(){if(!selected)return;$('metrics').textContent='На макете: '+Math.round(selected.getBoundingClientRect().width)+' × '+Math.round(selected.getBoundingClientRect().height)+' px';}
function renderInspector(){if(!selected){$('inspector').hidden=true;$('empty').hidden=false;$('parent').disabled=true;return;}$('inspector').hidden=false;$('empty').hidden=true;$('parent').disabled=selected===doc.body;$('selected').textContent=labelFor(selected);const sel=selectorFor(selected);$('selector').textContent=sel;metric();const fields=$('fields');fields.replaceChildren();let computed=doc.defaultView.getComputedStyle(selected);for(const [prop,label,opts] of (tab==='layout'&&isSvgPart(selected)?(isTankRoot(selected)?svgLayout.slice(0,2):svgLayout):groups[tab])){const wrap=document.createElement('label');wrap.textContent=label;const val=project[page][sel]?.[prop]||'';if(val)wrap.classList.add('modified');let field;if(opts){field=document.createElement('select');const empty=document.createElement('option');empty.value='';empty.textContent='Как было';field.append(empty);for(const x of opts){const o=document.createElement('option');o.value=x;o.textContent=x;field.append(o);}if(val&&!opts.includes(val)){const o=document.createElement('option');o.value=val;o.textContent=val;field.append(o);}field.value=val;}else{field=document.createElement('input');field.type='text';field.value=val;field.placeholder=computed.getPropertyValue(prop)||'по умолчанию';}
 field.dataset.prop=prop;field.addEventListener('change',()=>{let ok;
 if(prop==='scale'&&isSvgPart(selected)&&field.value.trim()){const val=cleanValue(prop,field.value);if(val===null||(isTankRoot(selected)&&!/^\d+(?:\.\d+)?(?:\s+\d+(?:\.\d+)?)?$/.test(val))){textStatus('Неверный масштаб: например, 1.2 или 1.2 0.9');return;}snapshot();if(!isTankRoot(selected)){mutate('transform-box','fill-box',false);mutate('transform-origin','center',false);}ok=mutate(prop,val,false);persist();}else ok=mutate(prop,field.value);
 if(ok){field.value=project[page][sel]?.[prop]||'';wrap.classList.toggle('modified',!!field.value);requestAnimationFrame(metric);}});wrap.append(field);fields.append(wrap);}
 if(tankGroup(selected)){const tank=tankGroup(selected);const tools=document.createElement('div');tools.className='tank-parts';
 for(const [name,target] of [['Весь бак',tank],['Корпус',tank.querySelector('.tank-shell,[fill="url(#tankBody)"]')],['Крышка',tank.querySelector('.tank-cover,path[fill="url(#tankLid)"]')],['Основание',tank.querySelector('.tank-base,[fill="url(#tankBase)"]')],['Волны тепла',tank.querySelector('[data-studio-tank-part="Волны тепла"]')]]){if(!target)continue;const b=document.createElement('button');b.textContent=name;b.onclick=()=>choose(target);tools.append(b);}fields.prepend(tools);const note=document.createElement('p');note.className='tank-note';note.textContent='Бак — отдельный векторный объект. Масштаб 1 = исходный, 1.2 = +20%. Масштабируется относительно исходного места крепления. Для изменения цвета корпуса выбери «Корпус», затем «Графика → Заливка SVG». RECT и DIST, а также исходный и 3D-виды редактируются отдельно.';fields.append(note);}
 if(tab==='image'){const block=document.createElement('div');block.className='full';const b=document.createElement('button');b.textContent='Загрузить изображение как фон';const file=document.createElement('input');file.type='file';file.accept='image/png,image/jpeg,image/webp,image/gif';file.hidden=true;b.onclick=()=>file.click();file.onchange=()=>{const f=file.files[0];if(!f)return;if(f.size>1900000){textStatus('Изображение больше 1,9 МБ. Уменьши его перед загрузкой.');return;}const target=selected;const reader=new FileReader();reader.onload=()=>{if(selected!==target)return;const value='url("'+reader.result+'")';if(cleanValue('background-image',value)===null){textStatus('Формат изображения не поддерживается');return;}snapshot();mutate('background-image',value,false);mutate('background-size','cover',false);mutate('background-repeat','no-repeat',false);persist();renderInspector();textStatus('Изображение добавлено как CSS-фон');};reader.readAsDataURL(f);};const clear=document.createElement('button');clear.textContent='Убрать добавленный фон';clear.onclick=()=>{mutate('background-image','');renderInspector();};block.append(b,file,clear);fields.append(block);const tip=document.createElement('p');tip.className='full tip';tip.textContent='Схема аппарата — SVG: можно менять заливку, обводку и масштаб. PNG/JPEG/WebP/GIF можно загрузить как фон. Для AI-обработки пришли изображение в чат; полученный файл загрузи сюда.';fields.append(tip);}
 const tip=document.createElement('p');tip.className='full tip';if(tab==='layout'){tip.textContent='Целое число означает пиксели. Допустимы %, rem, auto и другие CSS-значения. Пустое поле возвращает исходный стиль.';fields.append(tip);}if(tab==='style'){tip.textContent='Цвет: #35e0d0, rgb(…) или название. Пустое поле — исходное значение.';fields.append(tip);}renderChanges();}
function selectLayer(){for(const b of $('layers').children)b.classList.toggle('active',b.dataset.sel===selectorFor(selected));}
function choose(el,scroll=false){if(!el||!doc.body.contains(el))return;selected=el;if(scroll)el.scrollIntoView({block:'nearest',inline:'nearest'});renderInspector();selectLayer();requestAnimationFrame(mark);textStatus('Выбран: '+labelFor(el));}
function mark(){if(!selected||!doc){$('selection').hidden=true;return;}const r=selected.getBoundingClientRect(),vw=$('preview').clientWidth,vh=$('preview').clientHeight;const box=$('selection');if(r.width<1||r.height<1||r.bottom<0||r.right<0||r.top>vh||r.left>vw){box.hidden=true;return;}box.hidden=false;box.style.left=r.left+'px';box.style.top=r.top+'px';box.style.width=Math.max(2,r.width)+'px';box.style.height=Math.max(2,r.height)+'px';$('selectedLabel').textContent=labelFor(selected);metric();}
function layerList(){if(!doc)return;const visible=el=>{const r=el.getBoundingClientRect();return r.width>0&&r.height>0&&doc.defaultView.getComputedStyle(el).visibility!=='hidden'&&!el.closest('defs');};
 if(isSvgScreen()){const roots=['apparatusSvg','studioSceneBackground'].map(id=>doc.getElementById(id)).filter(Boolean);allLayers=roots.flatMap(svg=>[svg,...svg.querySelectorAll('g,rect,path,ellipse,circle,line,polygon,polyline,text,use,image')]).filter(visible);}
 else allLayers=[...doc.body.querySelectorAll('header,footer,main,section,nav,article,div,button,input,select,label,span,svg,canvas,h1,h2,h3,p,rect,path,g,text,img')].filter(el=>visible(el)&&(!el.closest('svg')||el.tagName.toLowerCase()==='svg'||el.id||tankGroup(el)||pipeGroup(el)));
 drawLayers();}

function drawLayers(){const q=$('filter').value.toLowerCase().trim(),box=$('layers');box.replaceChildren();const arr=allLayers.filter(el=>!q||(labelFor(el)+' '+selectorFor(el)+' '+(el.getAttribute('class')||'')+' '+(el.textContent||'').trim().slice(0,120)).toLowerCase().includes(q)).slice(0,400);for(const el of arr){const b=document.createElement('button');b.className='layer';b.dataset.sel=selectorFor(el);b.textContent=labelFor(el);const sm=document.createElement('small');sm.textContent=el.localName+(el.id?' #'+el.id:'');b.append(sm);b.onclick=()=>choose(el,true);box.append(b);}if(selected)selectLayer();}
$('filter').oninput=drawLayers;
function switchScreen(key){if(!doc)return;const wasSvg=isSvgScreen();screen=key;$('screen').value=key;$('screenTitle').textContent=screens[key];const actual=isSvgScreen()?'monitoring':key;
 const pages=[...doc.querySelectorAll('[id^="page-"]')].filter(e=>Object.keys(screens).includes(e.id.slice(5)));stageStyle.textContent=pages.map(e=>'#'+CSSescape(e.id)+'{display:'+(e.id==='page-'+actual?(page==='landscape'&&actual==='monitoring'?'grid':'block'):'none')+' !important}').join('\n');
 if(isSvgScreen())stageStyle.textContent+=`
 .hud-header,.hud-nav,.logs-overlay,#page-monitoring > :not(.gauge-panel),#stageTimeline,#badgeGutterL,#badgeGutterR,#badgeLeads,.scanline{display:none!important;}
 .hud-container{display:block!important;box-sizing:border-box;width:100%!important;height:100vh!important;padding:8px!important;gap:0!important;}
 #hud-main{height:100%!important;width:100%!important;overflow:hidden!important;}
 #page-monitoring{display:block!important;width:100%!important;height:100%!important;max-height:none!important;min-width:0!important;overflow:hidden!important;}
 #page-monitoring > .gauge-panel{display:flex!important;width:100%!important;height:100%!important;min-width:0!important;padding:8px!important;}
 #gaugeWrapper{width:100%!important;height:100%!important;flex:1 1 100%!important;}
 #badgeScheme{width:100%!important;height:100%!important;flex:1 1 100%!important;}
 #apparatusSvg{max-width:100%;max-height:100%;}
 `;
 selected=null;mark();renderInspector();applyDemo(false);if(wasSvg!==isSvgScreen())setSize(...size[activeSize()]);layerList();textStatus(isSvgScreen()?'Крупный план SVG · '+currentDiagram()+' · те же элементы макета':'Демо: '+BW_DEMO.get(demoKey).name+' · '+screens[key]);}

$('screen').onchange=e=>switchScreen(e.target.value);
function fillDemos(){
 const select=$('demo');for(const mode of ['Ожидание','RECT','DIST']){const group=document.createElement('optgroup');group.label=mode;for(const [k,d] of Object.entries(BW_DEMO.stages)){if((d.mode||d.diagram||'Ожидание')!==mode)continue;const o=document.createElement('option');o.value=k;o.textContent=d.name;group.append(o);}select.append(group);}select.value=demoKey;
}
function applyPipeVariant(){
 if(!doc||page!=='landscape')return;
 for(const el of doc.querySelectorAll('[data-studio-pipe-variant]')){if(el.dataset.studioPipeVariant===pipeVariant)el.style.removeProperty('display');else el.style.setProperty('display','none','important');}
 const arc=doc.getElementById('pipeDistArc');if(arc)arc.setAttribute('clip-path','url(#'+(tankVariant==='3d'?'studioPipeClip3d':'studioPipeClipOriginal')+')');
 const enabled=currentDiagram()==='DIST';$('pipeVariant').disabled=!enabled;$('pickPipe').disabled=!enabled;
}
$('pipeVariant').value=pipeVariant;
$('pipeVariant').onchange=e=>{pipeVariant=e.target.value;try{localStorage.setItem('bw-studio-pipe-variant',pipeVariant);}catch{}if(!doc||page!=='landscape')return;const wasPipe=!!pipeGroup(selected)||selected?.dataset?.studioPipeVariant==='original';applyPipeVariant();apply();BW_DEMO.drawBadgeLeads(doc);layerList();if(wasPipe){const p=pipeVariant==='arc'?doc.getElementById('pipeDistArc'):doc.querySelector('[data-studio-pipe-variant=original]');if(p)choose(p,true);}};
$('pickPipe').onclick=()=>{if(page!=='landscape'||currentDiagram()!=='DIST')return;if(screen!=='monitoring'&&!isSvgScreen())switchScreen('svgDist');const p=pipeVariant==='arc'?doc.getElementById('pipeDistArc'):doc.querySelector('[data-studio-pipe-variant=original]');if(p)choose(p,true);};
function applyTankVariant(){
 if(!doc||page!=='landscape')return;
 const svg=doc.getElementById('apparatusSvg');if(svg)svg.dataset.studioActiveTank=tankVariant;
 doc.querySelectorAll('[data-studio-tank-variant]').forEach(el=>{
  const show=el.dataset.studioTankVariant===tankVariant;
  if(show)el.style.removeProperty('display');else el.style.setProperty('display','none','important');
 });
}
$('tankVariant').value=tankVariant;
$('tankVariant').onchange=e=>{
 tankVariant=e.target.value;try{localStorage.setItem('bw-studio-tank-variant',tankVariant);}catch{}
 if(!doc||page!=='landscape')return;
 const wasTank=!!tankGroup(selected);applyTankVariant();applyPipeVariant();applySceneVariant();apply();BW_DEMO.drawBadgeLeads(doc);layerList();
 if(wasTank){const t=currentTank();if(t)choose(t);}else if(selected&&!selected.getBoundingClientRect().width){selected=null;mark();renderInspector();}
 textStatus(tankVariant==='3d'?'Выбран объёмный бак':'Выбран исходный SVG бака');
};
function applySceneVariant(){
 const enabled=page==='landscape';$('sceneVariant').disabled=!enabled;$('pickScene').disabled=!enabled||sceneVariant==='original';
 const scene=doc?.getElementById('studioSceneBackground'),wrap=doc?.getElementById('gaugeWrapper');
 if(!scene||!wrap)return;wrap.dataset.studioScene=sceneVariant;
 if(sceneVariant==='soft')scene.style.removeProperty('display');else scene.style.setProperty('display','none','important');
}
$('sceneVariant').value=sceneVariant;
$('sceneVariant').onchange=e=>{
 sceneVariant=e.target.value;try{localStorage.setItem('bw-studio-scene-variant',sceneVariant);}catch{}
 if(!doc||page!=='landscape')return;
 applySceneVariant();apply();BW_DEMO.drawBadgeLeads(doc);layerList();
 if(selected&&!selected.getBoundingClientRect().width){selected=null;mark();renderInspector();}
 textStatus(sceneVariant==='soft'?'Выбран мягкий перспективный фон':'Выбран исходный фон');
};
$('pickScene').onclick=()=>{if(page!=='landscape'||sceneVariant==='original')return;if(screen!=='monitoring'&&!isSvgScreen())switchScreen('monitoring');const scene=doc?.getElementById('studioSceneBackground');if(scene)choose(scene,true);};
// Change the visual family of instrument windows in the isolated snapshot.
// The message, data values and original indicators remain independent.
function applyServiceDisplay(){
 const landscape=page==='landscape';
 $('serviceVariant').disabled=!landscape;$('serviceMessage').disabled=!landscape;$('headerLayout').disabled=!landscape;
 const display=doc?.getElementById('studioServiceDisplay');
 if(!landscape||!display)return;
 doc.querySelectorAll('[data-studio-service-display]').forEach(el=>el.dataset.studioServiceDisplay=serviceVariant);
 const header=doc.getElementById('studioHeaderDisplay');
 if(header)header.dataset.studioHeaderLayout=headerLayout;
 display.textContent=serviceMessages[serviceMessage];
}
$('serviceVariant').value=serviceVariant;
$('serviceMessage').value=serviceMessage;
$('headerLayout').value=headerLayout;
for(const id of ['serviceVariant','serviceMessage','headerLayout'])$(id).onchange=e=>{
 if(id==='serviceVariant'&&Object.hasOwn(serviceVariants,e.target.value))serviceVariant=e.target.value;
 if(id==='serviceMessage'&&Object.hasOwn(serviceMessages,e.target.value))serviceMessage=e.target.value;
 if(id==='headerLayout'&&['combined','separate'].includes(e.target.value))headerLayout=e.target.value;
 try{
  localStorage.setItem('bw-studio-service-variant',serviceVariant);
  localStorage.setItem('bw-studio-service-message',serviceMessage);
  localStorage.setItem('bw-studio-header-layout',headerLayout);
 }catch{}
 if(!doc||page!=='landscape')return;
 if(id==='serviceMessage'&&screen!=='monitoring')switchScreen('monitoring');
 else{applyServiceDisplay();layerList();if(selected)renderInspector();mark();}
 textStatus('Дисплей: '+serviceVariants[serviceVariant]+' · условное сообщение');
};
function applyDemo(keep=true){
 if(!doc)return;const wasTank=!!tankGroup(selected);const sel=selected?selectorFor(selected):null;
 BW_DEMO.apply(doc,demoKey,page);
 if(isSvgScreen()){const rect=doc.getElementById('apparatusRect'),dist=doc.getElementById('apparatusDist');if(rect)rect.style.display=currentDiagram()==='RECT'?'':'none';if(dist)dist.style.display=currentDiagram()==='DIST'?'':'none';}
 $('pickTank').disabled=page!=='landscape';$('tankVariant').disabled=page!=='landscape';$('pipeVariant').disabled=page!=='landscape';$('pickPipe').disabled=page!=='landscape';applyTankVariant();applyPipeVariant();applySceneVariant();applyServiceDisplay();apply();BW_DEMO.drawBadgeLeads(doc);layerList();
 if(keep&&wasTank&&page==='landscape'){const tank=currentTank();if(tank)choose(tank);}
 else if(keep&&sel){const target=getTarget(sel);if(target&&target.getBoundingClientRect().width)choose(target);else{selected=null;mark();renderInspector();}}
 textStatus(isSvgScreen()?'Крупный план SVG · '+currentDiagram()+' · правки общие с мониторингом':'Демо: '+BW_DEMO.get(demoKey).name+' — условные показания');
 requestAnimationFrame(()=>{if(doc){BW_DEMO.drawTsar(doc,BW_DEMO.get(demoKey));BW_DEMO.drawBadgeLeads(doc);}});
}
$('demo').onchange=e=>{demoKey=e.target.value;applyDemo();};
$('pickTank').onclick=()=>{if(page!=='landscape')return;if(screen!=='monitoring'&&!isSvgScreen())switchScreen('monitoring');const tank=currentTank();if(tank){tab='layout';document.querySelectorAll('[data-tab]').forEach(x=>x.classList.toggle('active',x.dataset.tab===tab));choose(tank,true);}};
fillDemos();
function fillScreens(){const s=$('screen');s.replaceChildren();for(const [k,n] of Object.entries(screens)){if(k==='main'&&page==='landscape'||k.startsWith('svg')&&page!=='landscape')continue;const o=document.createElement('option');o.value=k;o.textContent=n;s.append(o);}s.value=screen;}
function setSize(w,h){w=Math.max(320,Math.min(1920,Math.round(w)||1280));h=Math.max(400,Math.min(1400,Math.round(h)||720));size[activeSize()]=[w,h];$('vw').value=w;$('vh').value=h;$('canvas').style.width=w+'px';$('canvas').style.height=h+'px';autoFit();requestAnimationFrame(()=>{mark();layerList();if(doc){BW_DEMO.drawTsar(doc,BW_DEMO.get(demoKey));BW_DEMO.drawBadgeLeads(doc);}});}
function zoom(s){scale=Math.max(.2,Math.min(2,s));const [w,h]=size[activeSize()];$('canvas').style.transform='scale('+scale+')';$('sizer').style.width=w*scale+'px';$('sizer').style.height=h*scale+'px';$('zoomLabel').textContent=Math.round(scale*100)+'%';}
function autoFit(){const a=$('stage');const [w,h]=size[activeSize()];zoom(Math.min(1,(a.clientWidth-48)/w,(a.clientHeight-48)/h));}
$('vw').onchange=$('vh').onchange=()=>setSize(+$('vw').value,+$('vh').value);$('fit').onclick=autoFit;$('zoomIn').onclick=()=>zoom(scale+.1);$('zoomOut').onclick=()=>zoom(scale-.1);window.addEventListener('resize',autoFit);
async function load(key){const my=++token;ready=false;$('exportHtml').disabled=true;page=key;screen='monitoring';selected=null;doc=null;patchStyle=null;stageStyle=null;mark();renderInspector();fillScreens();setSize(...size[page]);textStatus('Загрузка '+files[key]+'…');document.querySelectorAll('[data-page]').forEach(x=>x.classList.toggle('active',x.dataset.page===key));try{if(!cache[key]){const resp=await fetch(key+'.html');if(!resp.ok)throw Error('HTTP '+resp.status);cache[key]=await resp.text();}if(my!==token)return;
 const frame=$('preview');frame.onload=()=>{if(my!==token)return;doc=frame.contentDocument;if(!doc?.body)return;ready=true;patchStyle=doc.createElement('style');patchStyle.id='studio-patch';doc.head.append(patchStyle);stageStyle=doc.createElement('style');stageStyle.id='studio-screen';doc.head.append(stageStyle);doc.addEventListener('click',e=>{e.preventDefault();e.stopImmediatePropagation();let el=e.target;if(!isSvgScreen()){if(tankGroup(el))el=tankGroup(el);else if(pipeGroup(el))el=pipeGroup(el);else if(el.closest('svg')&&!el.id)el=el.closest('svg');}choose(el);},true);doc.addEventListener('submit',e=>e.preventDefault(),true);doc.addEventListener('scroll',mark,true);doc.defaultView.addEventListener('resize',()=>{mark();BW_DEMO.drawTsar(doc,BW_DEMO.get(demoKey));BW_DEMO.drawBadgeLeads(doc);});apply();switchScreen(screen);autoFit();$('exportHtml').disabled=false;};frame.srcdoc=cache[key];}catch(e){textStatus('Не удалось открыть макет: '+e.message);}}
document.querySelectorAll('[data-page]').forEach(b=>b.onclick=()=>{if(b.dataset.page!==page||!ready)load(b.dataset.page);});
document.querySelectorAll('[data-tab]').forEach(b=>b.onclick=()=>{tab=b.dataset.tab;document.querySelectorAll('[data-tab]').forEach(x=>x.classList.toggle('active',x===b));renderInspector();});
$('parent').onclick=()=>{if(selected?.parentElement&&selected!==doc.body)choose(selected.parentElement);};
$('resetElement').onclick=()=>{if(!selected)return;const sel=selectorFor(selected);if(!project[page][sel])return;snapshot();delete project[page][sel];apply();persist();renderInspector();textStatus('Исходные свойства восстановлены');};
$('allReset').textContent='Сбросить правки этой ориентации';$('allReset').onclick=()=>{if(!Object.keys(project[page]).length)return;if(!confirm('Сбросить все правки '+files[page]+'? Можно отменить.'))return;snapshot();project[page]={};apply();persist();renderInspector();};
function beginDrag(e,kind){if(!selected||!ready)return;e.preventDefault();const r=selected.getBoundingClientRect();const own=project[page][selectorFor(selected)]||{};const translated=own.translate||doc.defaultView.getComputedStyle(selected).translate;const parts=translated==='none'?[0,0]:translated.split(/\s+/).map(v=>parseFloat(v)||0);const svg=isSvgPart(selected);const cs=doc.defaultView.getComputedStyle(selected);const sc=own.scale||cs.scale;const sp=sc==='none'?[1,1]:sc.split(/\s+/).map(v=>parseFloat(v)||1);const ctm=svg?selected.parentElement?.getScreenCTM?.():null;dragState={kind,x:e.clientX,y:e.clientY,w:r.width,h:r.height,tx:parts[0]||0,ty:parts[1]||0,sx:sp[0]||1,sy:sp[1]||sp[0]||1,svg,ux:ctm?Math.hypot(ctm.a,ctm.b)||1:1,uy:ctm?Math.hypot(ctm.c,ctm.d)||1:1,element:selected,start:clone(project),moved:false};e.currentTarget.setPointerCapture(e.pointerId);}
function moveDrag(e){const d=dragState;if(!d||d.element!==selected)return;const dx=(e.clientX-d.x)/scale,dy=(e.clientY-d.y)/scale;if(!d.moved&&Math.abs(dx)+Math.abs(dy)<2)return;d.moved=true;if(d.kind==='resize'){if(d.svg){if(!isTankRoot(selected)){mutate('transform-box','fill-box',false);mutate('transform-origin','center',false);}mutate('scale',Math.max(.05,d.sx*(d.w+dx)/Math.max(1,d.w)).toFixed(3)+' '+Math.max(.05,d.sy*(d.h+dy)/Math.max(1,d.h)).toFixed(3),false);}else{mutate('width',Math.max(4,Math.round(d.w+dx))+'px',false);mutate('height',Math.max(4,Math.round(d.h+dy))+'px',false);}}else mutate('translate',Math.round(d.tx+dx/d.ux)+'px '+Math.round(d.ty+dy/d.uy)+'px',false);}
function finishDrag(){const d=dragState;if(!d)return;dragState=null;if(d.moved){undo.push(d.start);if(undo.length>60)undo.shift();redo=[];persist();renderInspector();textStatus(d.kind==='resize'?'Размер изменён':'Положение изменено');}}
for(const [id,k] of [['resize','resize'],['drag','move']]){const b=$(id);b.onpointerdown=e=>beginDrag(e,k);b.onpointermove=moveDrag;b.onpointerup=finishDrag;b.onpointercancel=finishDrag;}
function download(name,contents,type){const blob=new Blob([contents],{type});const url=URL.createObjectURL(blob);const a=document.createElement('a');a.href=url;a.download=name;a.click();setTimeout(()=>URL.revokeObjectURL(url),2000);}
// Export a passive snapshot of the live document: its DOM already includes the
// selected screen, fixture, SVG variants, inline readings and the user's CSS.
// A fixed-size sandboxed srcdoc preserves the very viewport in which SVG leads
// and marks were positioned; neither the editor nor controller scripts run.
function exportHtmlSnapshot(){
 if(!ready||!doc?.body)return;
 BW_DEMO.drawTsar(doc,BW_DEMO.get(demoKey));
 BW_DEMO.drawBadgeLeads(doc);
 const root=doc.documentElement.cloneNode(true);
 const liveControls=doc.querySelectorAll('input,textarea,select');
 const copiedControls=root.querySelectorAll('input,textarea,select');
 liveControls.forEach((source,i)=>{
  const el=copiedControls[i];if(!el)return;
  if(source.localName==='textarea')el.textContent=source.value;
  else if(source.localName==='select')Array.from(source.options).forEach((opt,j)=>el.options[j].toggleAttribute('selected',opt.selected));
  else if(source.type!=='file'){el.setAttribute('value',source.value);el.toggleAttribute('checked',source.checked);}
 });
 // The in-editor iframe was already isolated. Keep its CSP and explicitly
 // discard active/external content as a second boundary when saved to disk.
 root.querySelectorAll('script,base,iframe,object,embed,link,meta[http-equiv="refresh" i]').forEach(e=>e.remove());
 root.querySelectorAll('*').forEach(e=>{
  for(const a of Array.from(e.attributes)){
   const n=a.name.toLowerCase(),v=a.value.trim();
   if(n.startsWith('on')||['action','formaction','ping','srcdoc','srcset','contenteditable'].includes(n))e.removeAttribute(a.name);
   else if((n==='href'||n==='xlink:href')&&(!v.startsWith('#')||e.localName==='a'))e.removeAttribute(a.name);
   else if((n==='src'||n==='poster')&&!/^data:image\/(?:png|jpeg|webp|gif);base64,/i.test(v))e.removeAttribute(a.name);
  }
  if(e.matches('button,input,textarea,select,a'))e.setAttribute('inert','');
 });
 const [w,h]=size[activeSize()];
 const label='BuhloWar · '+screens[screen]+' · '+BW_DEMO.get(demoKey).name;
 const out=document.implementation.createHTMLDocument(label);
 const add=(parent,tag,attrs={},value=null)=>{const e=out.createElement(tag);for(const [k,v] of Object.entries(attrs))e.setAttribute(k,String(v));if(value!==null)e.textContent=value;parent.append(e);return e;};
 out.documentElement.lang='ru';
 const charset=out.createElement('meta');charset.setAttribute('charset','UTF-8');out.head.prepend(charset);
 const policy=out.createElement('meta');policy.httpEquiv='Content-Security-Policy';policy.content="default-src 'none'; frame-src 'self' about:; style-src 'unsafe-inline'; img-src data: blob:; connect-src 'none'; form-action 'none'; base-uri 'none'";out.head.insertBefore(policy,charset.nextSibling);
 add(out.head,'meta',{name:'viewport',content:'width=device-width, initial-scale=1'});
 add(out.head,'style',{},'html{color-scheme:dark;background:#0e1219}body{margin:0;color:#a3afbf;font:13px system-ui}main{width:max-content;min-width:100%;padding:10px;box-sizing:border-box}p{margin:0 auto 8px;width:'+w+'px}iframe{display:block;width:'+w+'px;height:'+h+'px;border:0;margin:auto;background:#111820}');
 const main=add(out.body,'main');
 add(main,'p',{},'Демонстрационный макет · '+screens[screen]+' · '+BW_DEMO.get(demoKey).name+' · '+w+' × '+h+' · Команды отключены');
 add(main,'iframe',{title:label,sandbox:'',width:w,height:h,srcdoc:'<!doctype html>\n'+root.outerHTML});
 const variantSuffix=page==='landscape'?'-'+serviceVariant:'';
 download('buhlowar-'+page+'-'+screen+'-'+demoKey+variantSuffix+'.html','<!doctype html>\n'+out.documentElement.outerHTML,'text/html;charset=utf-8');
 textStatus('Автономный HTML подготовлен · '+w+' × '+h+' · без связи с ESP32');
}
$('exportHtml').onclick=exportHtmlSnapshot;
$('export').onclick=()=>{download('buhlowar-'+page+'-1e35090.css',cssPatch(page),'text/css');textStatus('CSS для '+files[page]+' подготовлен к скачиванию');};
$('saveProject').onclick=()=>download('buhlowar-studio-1e35090.json',JSON.stringify({source:SOURCE,patches:project},null,2),'application/json');
$('loadProject').onclick=()=>$('fileProject').click();
$('fileProject').onchange=async e=>{const f=e.target.files[0];if(!f)return;try{const data=JSON.parse(await f.text());if(data.source!==SOURCE)throw Error('Другая исходная версия проекта');const p=validated(data.patches);snapshot();project=p;apply();persist();renderInspector();textStatus('Проект загружен');}catch(err){textStatus('Не удалось открыть проект: '+err.message);}e.target.value='';};
load('landscape');
