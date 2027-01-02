// Изолированные проверки функций из обеих страниц. Сеть и часы подменены.
'use strict';
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');

function one(text, pattern) {
    const matches = [...text.matchAll(pattern)];
    assert.equal(matches.length, 1, 'Нужен один фрагмент ' + pattern);
    return matches[0][0];
}

// Верхнеуровневые функции страниц идут с отступом в восемь пробелов.
// При изменении разметки или переносе функций пересмотреть извлечение.
function source(html, name) {
    const re = new RegExp('^ {8}(?:async )?function ' + name +
        '\\([^\\n]*?\\)\\s*\\{(?:[^\\n]*\\}[ \\t]*$|[\\s\\S]*?^ {8}\\}[ \\t]*$)', 'gm');
    return one(html, re);
}

async function probe(file, landscape) {
    const html = fs.readFileSync(file, 'utf8').replace(/\r\n/g, '\n');
    // Синтаксис проверяем для целых встроенных скриптов, затем исполняем выбранные функции.
    for (const script of html.matchAll(/<script[^>]*>([\s\S]*?)<\/script>/gi)) new vm.Script(script[1]);
    const functions = ['runDiagnostics83','cloudAnswer82','readCloud82','sendCloud82','cloudLog79','openLog79','sharedStart79','updateSensorSearch','startSensorCalib','sensorPanel','acceptFrame','checkReceipts','commandNotice','syncData', 'sendCommand', 'applySafety', 'checkSafetyAlarm', 'formatTime'];
    if (landscape) functions.push('rectOutlets','drawRectOutlets');
    const monitor = source(html, landscape ? 'updateMonitoringHUD' : 'updateMonitoringPage');
    const controls = landscape
        ? one(monitor, /const stage=currentData\.stage[^\n]*\n[^\n]*const cfg=[^\n]*\n[^\n]*const tsaLimit=[^\n]*\n[^\n]*const boxMax=[^\n]*/g)
          + '\n' + one(monitor, /let statusText=[\s\S]*?getElementById\('mon-counter'\).*?formatTime\(mainTime\);/g)
        : one(monitor, /const statusEl = document\.getElementById\('mon-sys-status'\)[\s\S]*?counterEl\.textContent = [^\n]*formatTime\(counterVal\);/g);
    const nodes = {'mon-cause': {}, 'mon-sys-status': {firstChild: {}}, 'mon-counter': {}, 'tl-cells': {querySelector:()=>null}};
    const timeline = landscape
        ? one(html, /const TL_SEQ = \{[\s\S]*?let tlPrevStage=null,tlStageStart=0,tlElapsed=\{\};/g)
          + '\n' + source(html, 'updateStageTimeline')
        : '';
    const timelineCall = landscape ? one(monitor, /updateStageTimeline\(stage,counterVal\);/g) : '';
    let now = 10000, frame, renders = 0, calls = 0;
    const posts = [];
    const noop = () => {};
    const ctx = vm.createContext({
        cloudMode: false, cloudApiUrl: 'https://test.invalid/api.php', cloudApiKey:'test-only', currentData: {}, syncInProgress: false,
        lastCommandTime: 0, prevSafetyCode: 0, prevTsaAlarmState: false,
        pendingCfg: null, savingCfg: {}, preservedHeadsVolDone: 0, preservedBodyVolDone: 0,
        preservedHeadsTotalTarget: 0, preservedAsVolume: 0,
        API_COMMAND: 'cmd', API_STATUS: 'status', getCloudStatusUrl: () => 'remote',
        getCloudCommandUrl: () => 'send/', Date: {now: () => now}, AbortController,
        crypto: require('node:crypto').webcrypto, document: {querySelectorAll:()=>[],getElementById: id => nodes[id]}, console: {log: noop, error: noop},
        setTimeout: noop, clearTimeout: noop, updateLogConsole: noop, trackEvents: noop,
        checkModals: noop, updateValveButtons: noop,
        updateValveTypeLabel: noop, updateValveCalibrationStatus: noop,
        triggerAlarm: () => { ++calls; }, rendered: () => { ++renders; },
        fetch: async (url, opts = {}) => {
            if (opts.method === 'POST') {
                posts.push(opts.body ? JSON.parse(opts.body).cmd : url.split('/')[1].split('&')[0]);
            }
            if(opts.method==='POST') return {ok:true,json:async()=>({id:JSON.parse(opts.body).id,state:'pending'})};
            return {ok: true, json: async () => url.startsWith('remote') ?
                {connected:true,age:0,ticket:'b'.repeat(24),data:{cloudSession:'2'.repeat(16),stageVisit:1,...frame}} : frame};
        }
    });
    vm.runInContext(timeline + '\n' + functions.map(n => source(html, n)).join('\n') +
        '\nfunction updateUI(){checkSafetyAlarm();\n' + controls + timelineCall + '\nrendered();}', ctx);

    async function read(cloud, code, tsa, box, left, overrides = {}) {
        ctx.cloudMode = cloud;
        frame = {stage: 'RAZGON', process: 2, tsa, tsar: 77, box_temp: box,
                 bmeWorking: true, alarmTimerSec: left, stageTimeSec: 417,
                 cfg: {tsaLimit: 92, boxMaxTemp: 60},
                 ...(cloud ? {safety: [0, 2, 1, 3][code]} : {safety_code: code,
                    safety_text: ['НОРМА', 'ВНИМАНИЕ: Перегрев', 'АВАРИЯ: TSA', 'АВАРИЯ: VREAC'][code]})};
        Object.assign(frame, overrides);
        const before = renders;
        calls = 0;
        await ctx.syncData();
        assert.equal(renders, before + 1, 'syncData не дошла до индикатора');
        const tag = nodes['mon-sys-status'];
        const label = landscape ? tag.firstChild.nodeValue : tag.textContent;
        return [label, nodes['mon-counter'].textContent, calls].join('/');
    }

    if(process.argv[2]==='diag83') {
        ctx.console.warn=noop;
        const box=nodes['run-diagnostics']={};
        let expire,delay;
        ctx.setTimeout=(fn,ms)=>{if(ms<=4001){expire=fn;delay=ms;}};
        const d={uptimeSec:90061,maxLoopMs:12.345,heapKiB:123,snapshotAgeMs:1};
        ctx.runDiagnostics83(d,2);
        assert.equal(delay,2000);
        assert.match(box.textContent,/25:01:01.*\n.*12,345 мс\n.*123 КиБ/);
        expire();assert.match(box.textContent,/устарели/);
        ctx.runDiagnostics83({...d,snapshotStale:true});assert.match(box.textContent,/устарели/);
        ctx.runDiagnostics83(d,4);assert.match(box.textContent,/устарели/);
        ctx.runDiagnostics83({...d,heapKiB:null});assert.match(box.textContent,/нет данных/);
        await read(false,0,20,20,0,{...d,snapshot:1,bootId:'boot1'});
        assert.match(box.textContent,/12,345 мс/);
        await read(false,0,20,20,0,{...d,snapshot:2,bootId:'boot1',process:0});
        assert.match(box.textContent,/25:01:01/);
        await read(true,0,20,20,0,{...d,snapshot:1,bootId:'boot2',uptimeSec:0,maxLoopMs:0});
        assert.match(box.textContent,/0:00:00.*\n.*0,000 мс/);
        const before=expire;
        await ctx.syncData();assert.equal(before,expire);
        ctx.fetch=async()=>{throw new Error('offline');};
        await ctx.syncData();assert.match(box.textContent,/устарели/);
        return 'ok';
    }
    if(process.argv[2]==='flow82'){
        // Временный PHP читает тело из stdin. Сети, ключей хостинга и платы здесь нет.
        const [dir,php,exe]=process.argv.slice(3);
        const run=require('node:child_process').execFileSync;
        const s=(landscape?'4':'3').repeat(16), boot='0123456789abcdef';
        const call=(query,body)=>run(php,['-n','request.php',query,body?'POST':'GET'],
            {cwd:dir,input:body||'',encoding:'utf8'}).trim();
        const api=ctx.cloudApiUrl;
        ctx.getCloudStatusUrl=()=>api+'?status=1';
        ctx.cloudMode=true;
        const frame82={bootId:boot,runId:'',stageVisit:1,snapshot:1,process:0,stage:'IDLE',cfg:{},safety:0};
        call('telemetry=1&protocol=82&session='+s,JSON.stringify(frame82));
        let sent;
        ctx.fetch=async (url,opt)=>{
            assert.equal(opt.headers.Authorization,'Bearer test-only');
            const result=JSON.parse(call(url.split('?')[1],opt.body));
            if(opt.body) sent=JSON.parse(opt.body);
            return {ok:true,json:async()=>result};
        };
        await ctx.syncData();
        assert(ctx.currentData.cloudView.ticket);
        await ctx.sendCommand('START_DIST');
        assert.equal(sent.cmd,'START_DIST');
        assert.equal(sent.boot,boot);
        const first=call('poll82='+s);
        const retry=call('poll82='+s);
        assert.equal(first.split('|')[1],sent.id);
        const code=run(exe,['wire82','host'],{cwd:dir,encoding:'utf8',input:first+'\n'+retry+'\n'}).trim();
        assert.equal(code,'5');
        const ack='poll82='+s+'&ack='+sent.id+':'+code;
        assert.equal(call(ack),s+'|-');
        assert.equal(call(ack),s+'|-');
        await ctx.syncData();
        assert(!ctx.currentData.cloudWaiting[sent.id]);
        assert.equal(ctx.currentData.sharedStart.id,sent.id);
        const firstId=sent.id;
        await ctx.sendCommand('STOP');
        assert.equal(sent.startId,firstId);
        assert.equal(call('poll82='+s).split('|')[6],firstId);
        call('poll82='+s+'&ack='+sent.id+':10');
        // Наступило следующее ожидание после завершения прогона.
        call('telemetry=1&protocol=82&session='+s,JSON.stringify({...frame82,runId:boot+'-1',snapshot:2,stageVisit:4}));
        await ctx.syncData();
        assert(!ctx.currentData.sharedStart);
        now+=2000;
        await ctx.sendCommand('START_RECT');
        const launch=sent.id;
        await ctx.sendCommand('STOP');
        assert.equal(sent.startId,launch);
        assert.equal(call('poll82='+s),s+'|-');
        await ctx.syncData();
        assert.equal(Object.keys(ctx.currentData.cloudWaiting).length,0);
        return 'ok';
    }
    if (process.argv[2] === 'settings33') {
        // А33.1. Кнопка воды, прямой вызов и доступ к мастеру в обоих режимах.
        const water=nodes['water-state-hud']={style:{}}, button=nodes['water-toggle-btn']={style:{}};
        vm.runInContext(['manualWaterToggle','updateWaterControl','valveWizardAllowed'].map(n=>source(html,n)).join('\n'),ctx);
        for(const open of [false,true]){
            ctx.cloudMode=true;
            ctx.currentData={process:0,waterValveOpen:open};
            ctx.updateWaterControl();
            assert(button.disabled && button.textContent==='Только локально');
            assert.equal(water.textContent,open?'ОТКРЫТ':'ЗАКРЫТ');
            ctx.manualWaterToggle();
            for(const cmd of ['WATER_OPEN','WATER_CLOSE','CALIB_START_DRY','FINISH_CALIBRATION','UP','DOWN','SENSOR_CONTINUE:bad:1'])
                await ctx.sendCommand(cmd);
            assert.equal(posts.length,0);
            ctx.currentData={process:2,stage:'VALVE_CAL'};
            assert(!ctx.valveWizardAllowed());
            ctx.cloudMode=false;
            assert(ctx.valveWizardAllowed());
            ctx.updateWaterControl();assert(button.disabled && button.textContent==='АВТО');
            ctx.currentData={process:0,waterValveOpen:open};
            ctx.updateWaterControl();assert(!button.disabled);
            const original=ctx.sendCommand;
            let issued;
            ctx.sendCommand=cmd=>issued=cmd;
            ctx.manualWaterToggle();assert.equal(issued,open?'WATER_CLOSE':'WATER_OPEN');
            ctx.sendCommand=original;
        }
        // С56-76. Номер из последнего принятого снимка передаётся только в облако.
        const token='2222222222222222';
        await read(true,0,20,25,0,{cloudSession:token});
        const capture=ctx.fetch;
        let dest;
        ctx.fetch=async (url,opt)=>{if(opt?.method==='POST')dest=JSON.parse(opt.body);return capture(url,opt);};
        await ctx.sendCommand('STOP');
        assert.equal(dest.session,token);assert.equal(dest.cmd,'STOP');
        assert.deepEqual(posts,['STOP']);
        posts.length=0;
        ctx.fetch=capture;
        await read(false,0,20,25,0);
        assert.equal(ctx.currentData.cloudSession,'');
        // Второй браузер видит номер на прежнем снимке и отменяет только этот пуск.
        const button79={}, alerts79={}, savedQuery=ctx.document.querySelectorAll;
        ctx.document.querySelectorAll=s=>s==='.pending-stop'?[button79]:s==='.command-notice'?[alerts79]:[];
        ctx.cloudApiKey='test-only';ctx.cloudApiUrl='https://test.invalid/api.php';
        ctx.cloudMode=true;ctx.currentData={cloudSession:token,process:0};
        const start79={id:'a'.repeat(24),command:'START_RECT'};
        let req79;
        ctx.fetch=async (url,opt)=>{
            assert.equal(opt.headers.Authorization,'Bearer test-only');
            assert(!url.includes('test-only'));
            if(opt.method==='POST'){
                req79=JSON.parse(opt.body);
                return {ok:true,json:async()=>({...req79,state:'pending'})};
            }
            return {ok:true,json:async()=>({connected:true,data:{...frame,process:0,cloudSession:token},pendingStart79:start79,ticket:'c'.repeat(24)})};
        };
        await ctx.syncData();
        assert.equal(ctx.currentData.sharedStart.id,start79.id);
        assert(!button79.hidden && button79.textContent.includes('RECT'));
        ctx.lastCommandTime=0;
        await ctx.sendCommand('START_DIST');assert(!req79);
        await ctx.sendCommand('STOP');
        assert.equal(req79.startId,start79.id);assert.equal(req79.session,token);
        assert.equal(req79.cmd,'STOP');assert.equal(req79.id.length,24);
        assert.notEqual(alerts79.textContent,'Остановка не подтверждена');
        ctx.cloudAnswer82(req79.id,'unknown');
        assert.equal(alerts79.textContent,'Остановка не подтверждена');
        ctx.readCloud82({answers:{[req79.id]:{state:'done',result:100}}});
        assert.equal(alerts79.textContent,'');
        assert(!ctx.currentData.cloudWaiting[req79.id]);
        ctx.sharedStart79('other',null);assert(!button79.hidden);
        ctx.sharedStart79(token,null);assert(button79.hidden);
        ctx.fetch=async (url,opt)=>{
            assert.equal(url,'https://test.invalid/api.php?logs=1');
            assert.equal(opt.headers.Authorization,'Bearer test-only');
            assert.equal(opt.redirect,'error');
            return {ok:true,text:async()=>'строка'};
        };
        assert.equal(await ctx.cloudLog79(),'строка');
        ctx.cloudApiKey='';await assert.rejects(ctx.cloudLog79());
        ctx.cloudApiKey='test-only';ctx.fetch=async()=>({ok:false,status:401});
        await assert.rejects(ctx.cloudLog79(),/401/);
        ctx.document.querySelectorAll=savedQuery;ctx.fetch=capture;ctx.cloudApiKey='';ctx.cloudApiUrl='mock';
        ctx.cloudMode=false;
        const errorBox={};
        const status={document:{getElementById:()=>errorBox},cloudMode:false,currentData:{cfg:{cloudError:'Проверьте сертификат'}}};
        const show=one(source(html,'updateConfigDisplay'),/const cloudError = [\s\S]*?^            \}/gm);
        vm.runInNewContext(show,status);
        assert(!errorBox.hidden && errorBox.textContent.includes('сертификат'));
        status.cloudMode=true;
        vm.runInNewContext(show,{...status});
        assert(errorBox.hidden && !errorBox.textContent);
        status.cloudMode=false;status.currentData.cfg.cloudError='';
        vm.runInNewContext(show,{...status});
        assert(errorBox.hidden && !errorBox.textContent);
        // Отдельные поля подключения браузера и сброса привязки аппарата.
        const requests=[], notices=[];
        const addr={value:'new',closest:()=>({})},secret={value:''};
        const model={currentData:{cfg:{cloudEnabled:false,cloudUrl:'old',cloudApiKey:'****'}},
            cloudMode:false,cloudApiUrl:'old',cloudApiKey:'previous',pendingCfg:{power:1800},savingCfg:{},
            document:{getElementById:id=>id==='browser-cloudUrl'?addr:secret},
            localStorage:{setItem:noop},console:{log:noop},alert:t=>notices.push(t),confirm:()=>false,
            syncData:noop,updateCloudModeUI:noop,updateConfigDisplay:noop,updateWaterControl:noop,updateValveButtons:noop,fetch:async(url,opt)=>{
                requests.push([url,JSON.parse(opt.body)]);return {ok:true,text:async()=>'Settings Saved'};
            }};
        vm.runInNewContext(['toggleCloudMode','setCloudMode','getEditCfg','editCloudField','resetCloudBinding']
            .map(n=>source(html,n)).join('\n'),model);
        model.toggleCloudMode();
        assert(!model.cloudMode && notices.pop().includes('заново'));
        secret.value='fresh';model.toggleCloudMode();
        assert(model.cloudMode && model.cloudApiKey==='fresh' && model.cloudApiUrl==='new');
        model.confirm=()=>true;await model.resetCloudBinding();
        model.toggleCloudMode();
        model.confirm=()=>false;await model.resetCloudBinding();
        assert.equal(requests.length,0);
        model.confirm=()=>true;await model.resetCloudBinding();
        assert.deepEqual(requests,[['/api/settings',{resetCloudBinding:true}]]);
        assert.equal(model.pendingCfg.power,1800);
        model.editCloudField('cloudApiKey','first');
        model.editCloudField('cloudUrl','other');
        assert.equal(model.pendingCfg.cloudApiKey,undefined);
        model.editCloudField('cloudApiKey','second');
        assert.equal(model.pendingCfg.cloudApiKey,'second');
        await model.resetCloudBinding();assert.equal(requests.length,1);
        const names=['adjCfg','toggleCfg','autoSaveSetting','saveSettings','saveProfile','loadProfile','showLoadProfilePanel','showSaveProfilePanel'];
        if (!landscape) names.push('editCloudField');
        vm.runInContext(names.map(n=>source(html,n)).join('\n'),ctx);
        if (landscape) {
            vm.runInContext(one(html,/    let engConfirmed = false;[\s\S]*?^    function saveEngMenu\(\)\{[\s\S]*?^    \}/gm),ctx);
            names.push('adjEng','saveEngMenu');
        }
        const messages=[],draft={power:2000};
        Object.assign(ctx,{alert:m=>messages.push(m),cloudMode:true,currentData:{cfg:{power:1000}},
            pendingCfg:draft,syncData:noop,showSaveToast:()=>messages.push('toast')});
        for (const name of names) await ctx[name]('power',100);
        assert.equal(messages.length,names.length);
        assert(messages.every(m=>m.includes('локальном подключении')));
        assert.equal(posts.length,0);
        assert.equal(ctx.currentData.cfg.power,1000);
        assert.equal(ctx.pendingCfg.power,2000);
        assert(!html.includes('?settings=1'));
        const render=one(html,/const cfg = !cloudMode && pendingCfg \?[^\n]+;/g);
        assert.equal(vm.runInContext('(()=>{'+render+'return cfg.power})()',ctx),1000);
        ctx.cloudMode=false;
        assert.equal(vm.runInContext('(()=>{'+render+'return cfg.power})()',ctx),2000);
        for (const reply of ['<html>login</html>','Settings Saved']) {
            messages.length=0;
            ctx.fetch=async (url,opt)=>{
                assert.equal(url,'/api/settings');assert.deepEqual(JSON.parse(opt.body),{power:2000});
                return {ok:true,text:async()=>reply};
            };
            ctx.saveSettings();
            await new Promise(resolve=>setImmediate(resolve));
            if (reply.startsWith('<')) {
                assert.equal(ctx.pendingCfg.power,2000);
                assert(messages[0].includes('Нет подтверждения'));
            } else assert.equal(ctx.pendingCfg,null);
        }
        return 'ok';
    }
    if (process.argv[2] === 'archive29') {
        if (!landscape) return 'skip';
        const model={list:['DIST_20261222_1234','RECT_23_N11','DIST_20260101_1200_N9'].map(n=>({n:'report_'+n+'.html'}))};
        vm.runInNewContext(source(html,'prettyReportName')+'\n'+one(source(html,'openReportsView'),/list\.sort\(\(a,b\)=>\{[\s\S]*?\n                \}\);/g),model);
        const names=model.list.map(x=>model.prettyReportName(x.n));
        assert.deepEqual(names,['№11 · Ректификация · дата неизвестна','№9 · Дистилляция · 01.01.2026 12:00','Дистилляция · 22.12.2026 12:34']);
        return 'ok';
    }
    if (process.argv[2] === 'heads25') {
        assert.ok(html.includes('Цель <span id="mon-head-total"') && html.includes('Всего <span id="mon-head-done"'));
        const indicator=nodes['extra-heads']={};
        const extraCases=[
            [true,false,'TELO',50,true],[true,false,'TELO',25,true],[true,false,'TELO',100,true],
            [true,false,'TELO',6,true],[true,false,'TELO',0,false],[true,true,'TELO',50,false],
            [false,false,'TELO',50,false],[true,false,'NASEBYA',50,false],
            [false,false,'GOLOVY_OK',50,false],[false,false,'FINISHING_WORK',0,false]
        ];
        for(const [i,[active,paused,stage,speed,show]] of extraCases.entries()) {
            assert.ok(ctx.acceptFrame({bootId:'extra',runId:'extra-1',snapshot:i+1,stage,process:2,extraHeadsActive:active,
                paused,headsSpeed:speed,headValveOpen:false,headsTotalTarget:100,headsVolDone:160}));
            assert.equal(indicator.hidden,!show);
            assert.equal(indicator.textContent,show?'Идёт доотбор, '+speed+' мл/ч':'');
        }
        const warning=nodes['head-rate-notice']={};
        for(const [i,label] of ['','нижний','верхний','скорость 0','нет производительности',''].entries()){
            assert.ok(ctx.acceptFrame({bootId:'b',runId:'r',snapshot:i+1,stage:'GOLOVY',process:2,headsLimit:i%5}));
            assert.equal(warning.hidden,!label);
            assert.ok(warning.textContent.includes(label));
        }
        const lines=landscape ? [/hs\('mon-head-speed-real',\(currentData.headsSpeed[^\n]+/g,/hs\('mon-head-remain',formatTime[^\n]+/g]
            : [/if \(headSpeedRealEl\) headSpeedRealEl.textContent = \(currentData.headsSpeed[^\n]+/g,/headRemainEl.textContent = formatTime[^\n]+/g];
        const shown={};
        ctx.hs=(id,v)=>{shown[id]=v;};
        ctx.headSpeedRealEl={};ctx.headRemainEl={};
        Object.assign(ctx.currentData,{headsSpeed:25,rectTimeRemaining:7200});
        for (const re of lines) vm.runInContext(one(html,re),ctx);
        assert.equal(landscape?shown['mon-head-speed-real']:ctx.headSpeedRealEl.textContent,'25');
        assert.equal(landscape?shown['mon-head-remain']:ctx.headRemainEl.textContent,'02:00:00');
        return 'ok';
    }
    if (process.argv[2] === 'pulse24') {
        const warning=nodes['body-rate-notice']={};
        for (const [i,label] of ['','Нижний','Верхний','скорость 0','BCAP 0',''].entries()) {
            assert.ok(ctx.acceptFrame({bootId:'b',runId:'r',snapshot:i+1,stage:i===5?'ENDED':'TELO',process:2,bodyLimit:i===5?1:i}));
            assert.equal(warning.hidden,!label);
            assert.ok(warning.textContent.includes(label));
        }
        return 'ok';
    }
    if (process.argv[2] === 'capacities') {
        nodes['btn-bodyValveNC']={};
        ctx.pendingCfg={power:3200,bodyValveNC:false};
        ctx.currentData.cfg={bodyValveNC:true};
        const block=source(html,'updateConfigDisplay').split('const typeLocked')[1].split('const cfg = !cloudMode && pendingCfg')[0];
        vm.runInContext(source(html,'toggleCfg'),ctx);
        for(const process of [1,2,0]) {
            ctx.currentData.process=process;
            vm.runInContext('{const typeLocked'+block+'}',ctx);
            assert.equal(nodes['btn-bodyValveNC'].disabled,!!process);
            if(process) ctx.toggleCfg('bodyValveNC');
            assert.deepEqual(ctx.pendingCfg,{power:3200});
        }
        for (const [i,key] of ['HCAP','BCAP','B0CAP',null].entries()) {
            assert.ok(ctx.acceptFrame({bootId:'b',runId:'r',snapshot:i+1,stage:'SET_PW_AS',process:2,capacityRequired:key,sensorErrorMsg:'отбор запрещён'}));
            assert.equal(ctx.currentData.capacityWarning,key?'отбор запрещён':'');
        }
        if (landscape) {
            for (const label of ['HCAP','BCAP','B0CAP']) assert.ok(html.includes('>'+label+':</span>'));
            for (const key of ['valve_head_capacity','valve_body_capacity','valve0_body_capacity']) {
                const line=html.split('\n').find(row=>row.includes('id="cfg-'+key+'"'));
                assert.ok(line.includes('data-local-capacity') && line.includes('editLocalCapacity('));
            }
            const saved=[];
            Object.assign(ctx,{capacitySaving:false,alert:noop,confirm:()=>true,prompt:()=> '117',showSaveToast:noop,syncData:noop,
                fetch:async(url,opt)=>{assert.equal(url,'/api/settings');saved.push(JSON.parse(opt.body));return {ok:true};}});
            ctx.currentData.cfg={};
            vm.runInContext(source(html,'editLocalCapacity'),ctx);
            for (const v of ['heads','body_nc','body_no']) await ctx.editLocalCapacity(v);
            assert.deepEqual(saved,[{valve_head_capacity:117},{valve_body_capacity:117},{valve0_body_capacity:117}]);
            for(const x of [null,'','1.5','-1','1001','0','1000']) {ctx.prompt=()=>x;await ctx.editLocalCapacity('heads');}
            assert.deepEqual(saved.slice(3),[{valve_head_capacity:0},{valve_head_capacity:1000}]);
            ctx.cloudMode=true;await ctx.editLocalCapacity('heads');
            ctx.cloudMode=false;ctx.currentData.calibWizard={active:true};await ctx.editLocalCapacity('heads');
            assert.equal(saved.length,5);
        } else assert.ok(!html.includes('editLocalCapacity'));
        return 'ok';
    }
    if (process.argv[2] === 'wizardTable') {
        for(const fn of ['closeCalibWizard','renderTable','finishTable','nextValve'])
            vm.runInContext(source(html,fn),ctx);
        for(const id of ['calib-summary','calib-commit','calib-repeat','calib-wizard-panel']) nodes[id]={style:{}};
        ctx.calibWizard={step:1};
        const actions=[];
        ctx._calibSend=(cmd,extra)=>actions.push([cmd,extra?.valve]);
        await ctx.closeCalibWizard();
        assert.equal(actions.length,0);
        const w=ctx.currentData.calibWizard={active:true,step:2,original:[120,350,480],pending:[135,0,475]};
        await ctx.closeCalibWizard();
        assert.equal(actions.pop()[0],'CALIB_CANCEL');
        w.step=5;
        ctx.renderTable(w);
        assert.match(nodes['calib-summary'].textContent,/120 → 135.*\n.*350 → 350.*\n.*480 → 475/);
        Object.assign(w,{capacity:300,averageMlHour:1800,openedMs:6000,measuredMs:60000});
        ctx.renderTable(w);
        assert.match(nodes['calib-summary'].textContent,/300\.0 мл\/мин · 1800\.0 мл\/ч\nОткрыто 6\.000 с из 60\.000 с/);
        ctx.confirm=()=>false;
        await ctx.finishTable(false); await ctx.finishTable(true);
        assert.equal(actions.length,0);
        ctx.confirm=()=>true;
        await ctx.nextValve(2);
        assert.deepEqual(actions.pop(),['CALIB_START_DRY',2]);
        await ctx.finishTable(false); assert.equal(actions.pop()[0],'CALIB_DISCARD');
        await ctx.finishTable(true); assert.equal(actions.pop()[0],'CALIB_COMMIT');
        return 'ok';
    }
    if (process.argv[2] === 'profiles') {
        vm.runInContext(source(html,'saveProfile')+'\n'+source(html,'showLoadProfilePanel'),ctx);
        const make=()=>({children:[],style:{},appendChild(b){this.children.push(b);}});
        ctx.document.createElement=make;
        for(const id of ['profile-list','load-profile-panel','profile-list-empty','profile-name-input']) nodes[id]=make();
        ctx.currentData.profileIdle=true;
        const name='Яблоко 1';
        nodes['profile-name-input'].value=name;
        const calls=[];
        ctx.alert=ctx.closeSaveProfilePanel=ctx.closeLoadProfilePanel=noop;
        ctx.fetch=async (url,opts)=>{
            if(opts) calls.push(JSON.parse(opts.body));
            const page=url.endsWith('=1');
            const profiles=[{name,file:page?'p000051.json':'p000001.json'}];
            return {ok:true,text:async()=>'p000052.json',json:async()=>({profiles,more:!page})};
        };
        await ctx.saveProfile();
        assert.deepEqual(calls,[{name}]);
        await ctx.showLoadProfilePanel();
        const list=nodes['profile-list'];
        assert.equal(list.children[0].textContent,'Далее');
        await list.children[0].onclick();
        const [load,update]=list.children.at(-1).children;
        assert.match(load.textContent,/000051.*Яблоко 1/);
        ctx.loadProfile=file=>assert.equal(file,'p000051.json');
        load.onclick();
        ctx.confirm=()=>false;
        await update.onclick();
        assert.equal(calls.length,1);
        ctx.confirm=()=>true;
        await update.onclick();
        assert.deepEqual(calls[1],{name,file:'p000051.json',replace:true});
        return 'ok';
    }
    if (process.argv[2] === 'initial') {
        vm.runInContext(source(html,'reviewInitialSettings'),ctx);
        const initial={razgonTemp:30,bodyValveNC:false,bakStopTemp:40,valveuse:true};
        const note=nodes['initial-review']={};
        const alerts=[],requests=[];
        ctx.alert=t=>alerts.push(t);
        ctx.confirm=()=>false;
        ctx.fetch=async (url,opts)=>{
            requests.push([url,JSON.parse(opts.body)]);
            return {ok:true,text:async()=>''};
        };
        function refresh(snapshot){
            assert.ok(ctx.acceptFrame({bootId:'board',snapshot,initialReview:initial,process:0}));
            now+=1000;
        }
        refresh(1);
        assert.equal(note.hidden,false);
        await ctx.sendCommand('START_DIST');
        assert.match(alerts.pop(),/BAKSTOP 50–100/);
        initial.bakStopTemp=85;
        refresh(2);
        await ctx.sendCommand('START_RECT');
        ctx.confirm=t=>{assert.match(t,/30.*\n.*НО.*\n.*85.*\n.*вкл/);return true;};
        ctx.cloudMode=true;
        refresh(3);
        await ctx.sendCommand('START_DIST');
        assert.equal(requests.length,0);
        ctx.cloudMode=false;
        refresh(4);
        await ctx.sendCommand('START_RECT');
        assert.deepEqual(requests,[['/api/initial-review',{confirm:true,...initial}]]);
        assert.match(alerts.pop(),/не запущен/);
        assert.ok(ctx.acceptFrame({bootId:'board',snapshot:5,process:0}));
        assert.equal(note.hidden,true);
        return 'ok';
    }
    if (process.argv[2] === 'review') {
        // Исполняем фрагмент обеих страниц с настоящими acceptFrame и syncData.
        const panel = nodes['config-review'] = {};
        const text = nodes['config-review-text'] = {};
        const display = one(source(html, 'updateUI'), /const review = document.getElementById\('config-review'\);[\s\S]*?\n            \}/g);
        const close = one(html, /currentData\.reviewClosed=currentData\.bootId;this\.parentElement\.hidden=true/g);
        vm.runInContext('function notice(){const active=Boolean(currentData.process);\n' + display + '\n}', ctx);
        for (const remote of [false,true]) {
            const bootId = remote ? 'cloud' : 'local';
            const event = {bootId, snapshot:1, process:0, stage:'IDLE', configReview:'9.2 °C <img>'};
            await read(remote,0,20,25,0,event);
            ctx.notice();
            assert.ok(!panel.hidden);
            assert.equal(text.textContent,event.configReview);
            ctx.panel = panel;
            vm.runInContext('(function(){' + close + '}).call({parentElement:panel})',ctx);
            assert.ok(panel.hidden);
            await read(remote,0,20,25,0,{...event,snapshot:2});
            ctx.notice();
            assert.ok(panel.hidden);
            await read(remote,0,20,25,0,{...event,bootId:bootId+'2',process:2});
            ctx.notice();
            assert.ok(panel.hidden);
            await read(remote,0,20,25,0,{...event,bootId:bootId+'2',snapshot:2,configReview:undefined});
            ctx.notice();
            assert.ok(panel.hidden);
        }
        return 'ok';
    }
    if (process.argv[2] === 'bme') {
        vm.runInContext(source(html,'bmeDisplay') + '\n' + source(html,'updateBarometer'), ctx);
        const bar = nodes['baro-mercury'] = {style:{}};
        for (const remote of [false,true]) {
            // Реальный обработчик страницы получает старые числа вместе с признаком потери.
            for (const ok of [true,false,true]) {
                await read(remote,0,20,25,0,{bmeWorking:ok,pressure:750,humidity:0,sensorValid:{box:ok}});
                const view = ctx.bmeDisplay();
                ctx.updateBarometer(ctx.currentData.pressure);
                assert.equal(view.pressure,ok ? 750 : '--');
                assert.equal(view.humidity,ok ? '0' : '--');
                assert.equal(view.correction,ok ? '-0.37' : '--');
                assert.equal(bar.hidden,!ok);
                assert.equal(ctx.currentData.box_temp,ok ? 25 : undefined);
            }
        }
        return 'ok';
    }
    if (process.argv[2] === 'alarms') {
        const samples = JSON.parse(process.argv[3]), result = {};
        const data = ctx.currentData, cause = nodes['mon-cause'];
        for (const [mode,series] of Object.entries(samples)) {
            for (const cloud of [false,true]) {
                for (const [i,sample] of series.entries()) {
                    const line = await read(cloud,0,20,25,0,{...sample,process:mode==='RECT'?2:1});
                    assert.equal(data.safety_code,sample.safety_code);
                    const [label,time,sound] = line.split('/');
                    assert.equal(label,['НОРМА','ВНИМАНИЕ','АВАРИЯ','АВАРИЯ'][sample.safety_code]);
                    assert.equal(sound,i===2||i===7?'1':'0');
                    assert.equal(cause.textContent,['','BOX','TSA','VREAC'][sample.safety_code] +
                        ([3,4,5].includes(i)?' —':''));
                    if (sample.safety_code===2) assert.equal(time,ctx.formatTime(sample.alarmTimerSec));
                    if (!sample.sensorValid.tsa) assert.equal(data.tsa,undefined);
                    if (!sample.sensorValid.box) assert.equal(data.box_temp,undefined);
                }
            }
            result[mode]='ok';
        }
        // Старый формат без safety_code и переход на локальный ответ.
        await read(true,0,25,25,0);
        assert.equal(await read(true,2,-127,70,123),'АВАРИЯ/02:03/1');
        assert.equal(await read(true,1,95,25,0),'ВНИМАНИЕ/06:57/0');
        result.legacy='ok';
        assert.equal(await read(false,2,20,20,100,{safety:2,safety_detail:'Локальный ответ'}),'АВАРИЯ/01:40/1');
        assert.equal(data.safety_detail,'Локальный ответ');
        assert.equal(await read(true,1,99,21,98,{safety_code:2}),'АВАРИЯ/01:38/0');
        assert.equal(data.safety_detail,'');
        assert.equal(cause.textContent,'TSA');
        result.switch='ok';
        for(const raw of [null,9,-1,1.5,'1',false,undefined]){
            const value=await read(false,0,98,90,0,{safety_code:raw,safety_text:'НОРМА',safety_detail:'старые данные'});
            assert.equal(value,'Статус неизвестен/06:57/0');
            assert.equal(data.safety_code,null);
            assert.equal(data.safety_detail,'');
            assert.equal(cause.textContent,'');
        }
        assert.equal(await read(true,0,95,90,2,{safety_code:null,safety:0}),'Статус неизвестен/06:57/0');
        assert.equal(await read(true,0,95,90,2,{safety:17}),'Статус неизвестен/06:57/0');
        result.unknown='ok';
        assert.equal(await read(false,2,95,60,90),'АВАРИЯ/01:30/0');
        assert.equal(await read(false,2,95,60,89),'АВАРИЯ/01:29/0');
        assert.equal(await read(true,2,-127,60,null),'АВАРИЯ/--:--/0');
        assert.equal(await read(false,0,95,70,0),'НОРМА/06:57/0');
        assert.equal(await read(false,2,95,70,88),'АВАРИЯ/01:28/1');
        result.repeat='ok';
        return result;
    }

    if (process.argv[2] === 'bind') {
        const sent = [], buttons = [];
        const ui = {currentData:ctx.currentData, nextConfirmOpen:false, lastStage:'IDLE',
            document:ctx.document, sendCommand:cmd=>sent.push(cmd)};
        for (const id of ['dialog-panel','alert-panel','dialog-buttons','dialog-title','dialog-text'])
            nodes[id] = {style:{}};
        ctx.document.createElement = () => ({});
        nodes['dialog-buttons'].appendChild = b => buttons.push(b);
        vm.runInNewContext(source(html,'checkModals'), ui);
        let seq = 0;
        for (const remote of [false,true]) {
            ui.cloudMode = remote;
            if (remote) {
                // Даже кадр с оставшимся локальным диалогом не открывает запись через облако.
                await read(true,0,20,23,0,{bootId:'boot8',snapshot:++seq,process:0,stage:'IDLE',
                    webSearchId:12,webCalibStatus:2,webCalibSensorName:'TSAR',running:false});
                buttons.length = 0;
                ui.checkModals();
                assert.equal(buttons.length,0);
                assert.equal(nodes['dialog-panel'].style.display,'none');
                const count = posts.length;
                for (const cmd of ['IDENTIFY_TSA','SENSOR_SAVE:boot8:12','SENSOR_CANCEL:boot8:12'])
                    await ctx.sendCommand(cmd);
                assert.equal(posts.length,count);
                continue;
            }
            const show = async (ws, id) => {
                await read(remote,0,20,23,0,{bootId:'boot8',snapshot:++seq,process:0,stage:'IDLE',
                    webSearchId:id,webCalibStatus:ws,webCalibSensorName:'TSAR',running:false});
                buttons.length = 0;
                ui.checkModals();
                assert.match(nodes['dialog-title'].textContent,/TSAR/);
                if (ws !== 4) assert.doesNotMatch(nodes['dialog-text'].textContent,/Адрес сохранён/);
            };
            await show(1,11);
            assert.deepEqual(buttons.map(b=>b.textContent),['Отмена']);
            await show(2,11);
            assert.deepEqual(buttons.map(b=>b.textContent),['Сохранить','Отмена']);
            const prev = buttons[0];
            assert.equal(sent.length,0);
            await show(2,12);
            prev.onclick();
            buttons[1].onclick();
            buttons[0].onclick();
            assert.deepEqual(sent.splice(0),['SENSOR_SAVE:boot8:11','SENSOR_CANCEL:boot8:12','SENSOR_SAVE:boot8:12']);
            await show(7,12);
            assert.equal(buttons.length,0);
            await show(4,12);
            assert.equal(nodes['dialog-text'].textContent,'Адрес сохранён.');
            for (const ws of [3,5,6]) {
                await show(ws,13);
                assert.deepEqual(buttons.map(b=>b.textContent),['ОК']);
            }
        }
        return 'ok';
    }

    if (process.argv[2] === 'search') {
        assert.equal((html.match(/<button disabled data-sensor-search/g)||[]).length, 4);
        const buttons = Array.from({length:4}, () => ({style:{}}));
        ctx.document.querySelectorAll = sel => sel === '[data-sensor-search]' ? buttons : [];
        nodes['sensor-search-note'] = {};
        const sent = [];
        ctx.sendCommand = cmd => sent.push(cmd);
        ctx.startSensorCalib('TSA');
        for (const remote of [false, true]) {
            for (const process of [1,2]) {
                for (const stage of ['WATER_TEST','RAZGON','FINISHING_WORK']) {
                    await read(remote,0,21,24,0,{process,stage,running:true});
                    assert.ok(buttons.every(b => b.disabled));
                    assert.match(nodes['sensor-search-note'].textContent,/Только просмотр/);
                    ctx.startSensorCalib('TANK');
                }
            }
        }
        const idle = {process:0,stage:'IDLE',running:false};
        await read(true,0,21,24,0,idle);
        assert.ok(buttons.every(b=>b.disabled));
        assert.match(nodes['sensor-search-note'].textContent,/Только просмотр/);
        ctx.startSensorCalib('TSA');
        assert.equal(ctx.currentData.tsa,21);
        await read(false,0,21,24,0,{...idle,sensorSearch:true});
        assert.ok(buttons.every(b=>b.disabled));
        ctx.startSensorCalib('AQUA');
        assert.deepEqual(sent,[]);
        for (const stage of ['IDLE','ENDED']) {
            await read(false,0,21,24,0,{...idle,stage});
            assert.ok(buttons.every(b=>!b.disabled));
            ctx.startSensorCalib('TSAR');
            ctx.currentData.startPending = true;
            ctx.startSensorCalib('TSA');
            ctx.currentData.startPending = false;
        }
        assert.deepEqual(sent,['IDENTIFY_TSAR','IDENTIFY_TSAR']);
        return 'ok';
    }

    if (process.argv[2] === 'sensor') {
        // Исполняем настоящий диалог обеих страниц отдельно от имитации сети.
        const ui = {currentData:{stage:'GOLOVY_OK',process:2,headsVolDone:12.7,sensorLoss:{active:4}},
            nextConfirmOpen:false,lastStage:'GOLOVY',document:ctx.document};
        for (const id of ['dialog-panel','alert-panel','dialog-buttons','dialog-title','dialog-text'])
            nodes[id] = {style:{}};
        vm.runInNewContext(source(html,'checkModals') + '\ncheckModals()', ui);
        assert.match(nodes['dialog-text'].textContent, /13 мл.*TSAR/);
        const buttons = () => nodes['dialog-buttons'].innerHTML;
        assert.doesNotMatch(buttons(), /DIALOG_YES/);
        assert.match(buttons(), /Свернуть/);
        assert.match(buttons(), /sendCommand\('STOP'\)/);
        const pending = nodes['heads-pending'] = {hidden:true};
        ui.currentData.runId=51;
        ui.checkModals();
        const fold = () => vm.runInNewContext(buttons().match(/onclick="([^"]+)">Свернуть/)[1],ui);
        fold();ui.checkModals();
        assert.equal(nodes['dialog-panel'].style.display,'none');
        assert.equal(pending.hidden,false);
        const reopen=html.match(/id="heads-pending" hidden type="button" onclick="([^"]+)"/)[1];
        vm.runInNewContext('(function(){'+reopen+'}).call(pending)',{...ui,pending});
        assert.equal(nodes['dialog-panel'].style.display,'flex');
        fold();ui.currentData.runId++;ui.checkModals();
        assert.equal(pending.hidden,true);
        assert.equal(nodes['dialog-panel'].style.display,'flex');
        fold();ui.currentData.stage='TELO';ui.checkModals();
        assert.equal(pending.hidden,true);
        assert.equal(nodes['dialog-panel'].style.display,'none');
        ui.currentData.stage='GOLOVY_OK';
        ui.currentData.sensorLoss.active = 2; // Только AQUA, TSAR уже доступен.
        ui.checkModals();
        assert.match(nodes['dialog-buttons'].innerHTML, /DIALOG_YES/);
        const panel = {open:false, showModal(){this.open=true;}, close(){this.open=false;}};
        nodes['loss-panel'] = panel;
        for (const id of ['alarm','heading','missing','back','aqua','bme','continue','finish','stop','note']) {
            assert.ok(html.includes('id="loss-' + id + '"'));
            nodes['loss-' + id] = {focus:noop};
        }
        assert.match(html, /id="loss-stop"[^>]*sendCommand\('STOP'\)/);
        let expire;
        ctx.setTimeout = (fn,ms) => { if(ms === 8000) expire = fn; };
        let seq = 0;
        for (const remote of [false,true]) {
            const base = {bootId:'0123456789abcdef',runId:'0123456789abcdef-1',running:true};
            const ask = (id,active) => read(remote,2,96,25,130,{...base,snapshot:++seq,sensorLoss:{id,active,pending:31}});
            await ask(5,31);
            assert.ok(panel.open && !nodes['loss-bme'].hidden && !nodes['loss-aqua'].hidden);
            assert.match(nodes['loss-alarm'].textContent,/TSA.*02:10/);
            assert.equal(nodes['loss-missing'].textContent,'Нет показаний: TSA, AQUA, TSAR, TANK, BME280');
            const old = nodes['loss-continue'].onclick;
            await ask(5,0);
            assert.ok(panel.open && nodes['loss-bme'].hidden && nodes['loss-aqua'].hidden);
            assert.match(nodes['loss-back'].textContent,/TSAR/);
            await nodes['loss-continue'].onclick();
            assert.equal(decodeURIComponent(posts.at(-1)), 'SENSOR_CONTINUE:0123456789abcdef:5');
            assert.ok(panel.open);
            await ask(6,1);
            const count = posts.length;
            old();
            expire();
            nodes['loss-finish'].onclick();
            assert.equal(posts.length,count);
            assert.ok(nodes['loss-finish'].disabled && !nodes['loss-stop'].disabled);
            await ask(6,1);
            await nodes['loss-finish'].onclick();
            assert.equal(decodeURIComponent(posts.at(-1)), 'SENSOR_FINISH:0123456789abcdef:6');
            await ctx.sendCommand('STOP');
            assert.equal(posts.at(-1),'STOP');
            const savedFetch = ctx.fetch;
            ctx.fetch = async (url, opts = {}) => opts.method === 'POST'
                ? {ok:false, status:remote ? 401 : 409} : savedFetch(url,opts);
            await nodes['loss-continue'].onclick();
            assert.ok(panel.open);
            assert.match(nodes['loss-note'].textContent,remote ? /отказал в доступе/ : /Вопрос изменился/);
            ctx.fetch = savedFetch;
            await read(remote,0,25,25,0,{...base,snapshot:++seq});
            assert.ok(!panel.open);
        }
        return 'ok';
    }

    if (process.argv[2] === 'stage2') {
        // Исполняем функции обеих страниц, включая защиту от устаревшего окна.
        assert.doesNotMatch(html, /TEST_HEAD|TEST_BODY|STOP_TEST|calcvalve|testAwaitingInput/);
        assert.equal((html.match(/<button disabled data-valve-wizard/g)||[]).length,3);
        // Пустой ввод не отправляется. Старые мл/мин не подставляются в поле мл.
        assert.ok(!/calibWizard\.volume\s*=\s*\(cfg\.valve/.test(html));
        const volumes = [];
        const form = vm.createContext({calibWizard:{volume:0},alert(){},
            _calibSend(cmd, data){volumes.push([cmd, data.volume]);}});
        vm.runInContext(source(html,'submitCalibVolume'),form);
        await form.submitCalibVolume();
        assert.equal(volumes.length,0);
        form.calibWizard.volume=31;
        await form.submitCalibVolume();
        assert.deepEqual(volumes,[['CALIB_SET_VOLUME',31]]);
        const buttons = [{},{},{}], panel = {style:{}};
        let sent = 0;
        const wizardCtx = vm.createContext({cloudMode:false,
            crypto:require('node:crypto').webcrypto,setTimeout:noop,clearTimeout:noop,currentData:{}, calibWizard:{step:0,measurementId:987}, _getValveNum:()=>1,
            document:{querySelectorAll:()=>buttons,getElementById:id=>id==='calib-wizard-panel'?panel:null},
            fetch:async(url,opt)=>{assert.equal(JSON.parse(opt.body).measurementId,987);sent++;return {ok:true};}
        });
        for (const fn of ['valveWizardAllowed','updateValveButtons','_calibSend'])
            vm.runInContext(source(html,fn),wizardCtx);
        for (const [process,stage,allowed] of [[0,'IDLE',false],[1,'VALVE_CAL',false],
            [2,'NASEBYA',false],[2,'VALVE_CAL',true],[2,'FINISHING',false]]) {
            wizardCtx.currentData = {process,stage};
            wizardCtx.updateValveButtons();
            assert.ok(buttons.every(b=>b.disabled===!allowed));
            const before = sent;
            await wizardCtx._calibSend('CALIB_START_DRY');
            assert.equal(sent-before,Number(allowed));
        }
        if (landscape) {
            for (const id of ['headBranch','headSymbol','headMark','headDrops','headLabel',
                              'valveBody','valveMark','bodyDrops','bodyLabel']) {
                assert.ok(html.includes('id="'+id+'"'));
                nodes[id]={style:{},setAttribute(k,v){this[k]=v;}};
            }
            // В паузе оба выхода закрыты. Капли есть только у работающего цикла.
            for (const remote of [false,true]) {
                const f={stage:'GOLOVY',headValveOpen:false,bodyValveOpen:false,
                    headValveCycling:true,bodyValveCycling:false,useHeadValve:true};
                await read(remote,0,80,25,0,f);
                ctx.drawRectOutlets(ctx.currentData.outlets);
                assert.equal(nodes.headBranch.style.display,'');
                assert.equal(nodes.headDrops.style.display,'');
                assert.equal(nodes.bodyDrops.style.display,'none');
                const shared={...f,useHeadValve:false,headValveCycling:false,bodyValveCycling:true};
                for(const [stage,label] of [['GOLOVY','Головы'],['TELO','Тело'],['IDLE','Отбор']]){
                    await read(remote,0,80,25,0,{...shared,stage,bodyValveCycling:stage!=='IDLE'});
                    ctx.drawRectOutlets(ctx.currentData.outlets);
                    assert.equal(nodes.headBranch.style.display,'none');
                    assert.equal(nodes.bodyLabel.textContent,label);
                    assert.equal(nodes.bodyDrops.style.display,stage==='IDLE'?'none':'');
                }
                ctx.drawRectOutlets(ctx.rectOutlets({...f,headValveCycling:false,bodyValveOpen:true}));
                assert.equal(nodes.headDrops.style.display,'none');
                assert.equal(nodes.bodyDrops.style.display,'');
                ctx.drawRectOutlets(null);
                assert.equal(nodes.bodyDrops.style.display,'none');
                assert.ok(nodes.bodyLabel.textContent.endsWith('?'));
            }
        }
        // Проверяем обе подписи охлаждения и приоритет TSA на главном индикаторе.
        for (const stage of ['FINISHING', 'FINISHING_WORK']) {
            for (const remote of [false, true]) {
                const cooling = {stage, stageTimeSec: 60, finishingRemainSec: 240};
                assert.equal((await read(remote, 2, 92, 25, 130, cooling)).split('/')[1], '02:10');
                if (landscape) assert.match(nodes['tl-cells'].innerHTML, /tl-cell active[^<]*<span[^>]*>ФИНИШ<\/span><span[^>]*>04:00</);
                assert.equal((await read(remote, 0, 80, 25, 0, cooling)).split('/')[1], '04:00');
            }
        }
        // После охлаждения ESP32 сохраняет 299 секунд этапа до нового запуска.
        for (const remote of [false, true]) {
            const last = {stage:'FINISHING', stageTimeSec:299, finishingRemainSec:1};
            const ended = {stage:'ENDED', process:0, stageTimeSec:299, finishingRemainSec:0, time:901};
            assert.equal((await read(remote, 0, 80, 25, 0, last)).split('/')[1], '00:01');
            await read(remote, 0, 80, 25, 0, ended);
            if (!landscape) assert.equal(nodes['mon-counter'].textContent, '00:00');
            else assert.match(nodes['tl-cells'].innerHTML, /ЗАВЕРШЕНО/);
            assert.equal(ctx.currentData.time, 901);
            assert.equal((await read(remote, 2, 92, 25, 130, ended)).split('/')[1], '02:10');
            assert.equal((await read(remote, 0, 80, 25, 0, {stage:'RAZGON',stageTimeSec:3})).split('/')[1], '00:03');
        }
        const messages = {textContent:''};
        ctx.document.querySelectorAll = selector => selector === '.command-notice' ? [messages] : [];
        const base = {bootId:'bootA',runId:'bootA-1',snapshot:1,head:0,volumesValid:true,
                      headsVolDone:0,bodyVolDone:300,stage:'TELO',process:2};
        assert.ok(ctx.acceptFrame(base));
        assert.equal(ctx.currentData.finalVolumes.head,0);
        assert.equal(ctx.currentData.finalVolumes.body,300);
        assert.ok(!ctx.acceptFrame({...base,runId:'old',bodyVolDone:666}));
        assert.ok(!ctx.acceptFrame({...base,snapshot:2,snapshotStale:true}));
        assert.ok(ctx.acceptFrame({...base,snapshot:3,stage:'ENDED',process:0}));
        assert.equal(ctx.currentData.finalVolumes.body,300);
        assert.ok(ctx.acceptFrame({bootId:'bootB',runId:'',snapshot:1,volumesValid:false}));
        assert.equal(ctx.currentData.finalVolumes.body,300);
        assert.ok(!ctx.acceptFrame({...base,snapshot:4}));
        assert.ok(ctx.acceptFrame({bootId:'bootB',runId:'bootB-1',snapshot:2,volumesValid:false}));
        assert.equal(ctx.currentData.finalVolumes,null);
        ctx.currentData.waitingCommands = {abc:{label:'СТОП'}};
        ctx.currentData.unknownId = 'abc';
        messages.textContent = 'Остановка не подтверждена';
        ctx.checkReceipts({results:{xyz:5,abc:-1}});
        assert.ok(messages.textContent);
        ctx.checkReceipts({results:{abc:100}});
        assert.equal(messages.textContent,'');
        ctx.currentData.waitingCommands = {def:{label:'СТОП'}};
        ctx.checkReceipts({results:{def:2}});
        assert.match(messages.textContent,/не запущен/);
        ctx.currentData.waitingCommands = {start:{label:'Пуск'}};
        ctx.checkReceipts({results:{start:3},sensorErrorMsg:'TSA NO ADDRESS | TANK NO LINK | TSAR RECOVERING | AQUA STALE'});
        assert.match(messages.textContent,/TSA не определён.*TANK нет связи.*TSAR проверка восстановления.*AQUA измерение устарело/);
        return 'ok';
    }
    const values = {};
    if (process.argv[2] === 'overlap') {
        // Один оператор. Пауза между действиями не связана с длительностью запроса.
        const [before, after] = JSON.parse(process.argv[3]);
        nodes['cfg-razgonTemp'] = {};
        ctx.updateCloudModeUI = noop;
        ctx.updateUI = () => { ctx.updateConfigDisplay(); ++renders; };
        vm.runInContext(['getEditCfg', 'toggleCfg', 'updateConfigDisplay', 'saveSettings']
            .map(n => source(html, n)).join('\n'), ctx);
        const fetchStatus = ctx.fetch;
        let payload;
        ctx.fetch = (url, opts = {}) => {
            if (opts.method !== 'POST') return fetchStatus(url, opts);
            assert.equal(url, '/api/settings');
            payload = opts.body;
            return new Promise(noop); // запрос передаётся обработчику на стенде C++
        };
        for (const draft of [false, true]) {
            ctx.pendingCfg = null; ctx.savingCfg = {};
            payload = null;
            const update = cfg => read(false, 0, 25, 30, 0, {stage:'IDLE', process:0, cfg:{...cfg}});
            await update(before);
            if (draft) ctx.toggleCfg('mixerEnabled');
            await update(after);
            if (!draft) ctx.toggleCfg('mixerEnabled');
            assert.equal(ctx.currentData.cfg.razgonTemp, 79);
            ctx.updateConfigDisplay();
            ctx.saveSettings();
            assert.ok(payload);
            assert.deepEqual(JSON.parse(payload), {mixerEnabled:0});
            values[draft ? 'draft' : 'fresh'] = {payload, shown:nodes['cfg-razgonTemp'].textContent};
        }
        // Чистая форма, отменённая правка и автосохранение при открытом черновике.
        ctx.pendingCfg = null; ctx.savingCfg = {};
        payload = null;
        ctx.saveSettings();
        ctx.toggleCfg('mixerEnabled');
        ctx.toggleCfg('mixerEnabled');
        ctx.saveSettings();
        assert.equal(payload, null);
        const ranges = landscape ? one(html, /^        const cfgRanges = \{[\s\S]*?^        const cfgAutoSave = \[[^\n]*;/gm) : '';
        vm.runInContext([ranges,source(html,'adjCfg'),source(html,'autoSaveSetting')].join('\n'), ctx);
        ctx.toggleCfg('mixerEnabled');
        ctx.currentData.cfg.speedHeadCorr = 100;
        ctx.adjCfg('speedHeadCorr', 1);
        assert.deepEqual(JSON.parse(payload), {speedHeadCorr:101});
        ctx.saveSettings();
        assert.deepEqual(JSON.parse(payload), {mixerEnabled:0});
        if (!landscape) {
            vm.runInContext(source(html,'editCloudField'), ctx);
            ctx.editCloudField('cloudApiKey','***');
            ctx.editCloudField('cloudUrl','https://example.invalid');
            ctx.saveSettings();
            assert.deepEqual(JSON.parse(payload), {mixerEnabled:0, cloudUrl:'https://example.invalid'});
            ctx.editCloudField('cloudApiKey','test-only');
            ctx.saveSettings();
            assert.equal(JSON.parse(payload).cloudApiKey, 'test-only');
        }
        // При явном отказе восстанавливаем поле и показываем причину без сообщения об успехе.
        const refused = [];
        ctx.alert = text => refused.push(text);
        ctx.showSaveToast = () => refused.push('OK');
        ctx.syncData = noop;
        ctx.fetch = async () => ({ok:false,status:409,text:async ()=>'NAGREV blocked'});
        ctx.pendingCfg = {heaterType:1};
        ctx.saveSettings();
        await new Promise(setImmediate);
        assert.deepEqual({...ctx.pendingCfg},{});
        assert.equal(refused.length,1);
        assert.match(refused[0],/NAGREV blocked/);
        ctx.currentData.cfg.speedHeadCorr=101;
        await ctx.autoSaveSetting('speedHeadCorr',101,100);
        assert.equal(ctx.currentData.cfg.speedHeadCorr,100);
        assert.match(refused[1],/NAGREV blocked/);
        ctx.pendingCfg = {mixerEnabled:0};
        // Ошибка сохраняет форму. Запоздалый успех не должен стереть новую температуру.
        let resolve;
        ctx.alert = ctx.showSaveToast = ctx.syncData = noop;
        ctx.fetch = () => new Promise(done => { resolve = done; });
        ctx.saveSettings();
        resolve({ok:false,status:503});
        await new Promise(setImmediate);
        assert.equal(ctx.pendingCfg.mixerEnabled, 0);
        ctx.saveSettings();
        ctx.adjCfg('razgonTemp', 1);
        ctx.toggleCfg('mixerEnabled'); // возврат к исходному значению после отправки
        resolve({ok:true,text:async () => 'Settings Saved'});
        await new Promise(setImmediate);
        assert.deepEqual({...ctx.pendingCfg}, {razgonTemp:80,mixerEnabled:1});
        return values;
    }
    for (const cloud of [false, true]) {
        const mode = cloud ? 'cloud' : 'local';
        await read(cloud, 0, 25, 30, 0);
        const codes = [ctx.currentData.safety_code];
        values[mode + '.box'] = await read(cloud, 1, 25, 70, 0);
        codes.push(ctx.currentData.safety_code);
        values[mode + '.hot'] = await read(cloud, 2, 95, 30, 130);
        codes.push(ctx.currentData.safety_code);
        values[mode + '.lost'] = await read(cloud, 2, -127, 30, 123);
        await read(cloud, 3, -127, 30, 0);
        codes.push(ctx.currentData.safety_code);
        values[mode + '.codes'] = codes.join('/');
        // А09. Проверяем приоритет на обеих страницах при достоверных показаниях.
        // Код канала, потеря TSA и точная граница порога проверяются отдельно в А10.
        await read(cloud, 0, 25, 30, 0);
        const chain = [];
        for (const [code,t,b,left] of [[1,25,70,0], [2,95,70,130], [2,95,30,129],
                                       [2,95,70,128], [1,25,70,0], [0,25,30,0]]) {
            chain.push(await read(cloud, code, t, b, left));
        }
        values[mode + '.priority'] = chain.join('|');
        await read(cloud, 0, 25, 30, 0);
        values[mode + '.limit'] = await read(cloud, 0, 92, 30, 0);
        // Отправляем только в массив posts, без соединения с устройством.
        for (const delta of [100, 1000]) {
            posts.length = 0;
            now += 2000;
            await ctx.sendCommand('START_RECT');
            now += delta;
            await ctx.sendCommand('STOP');
            values[mode + '.stop' + delta] = posts.join('/');
        }
    }
    // Передаём снимки модели в обычный syncData. Берём текст реальной активной ячейки.
    const probes = JSON.parse(process.argv[2] || '{}');
    // А11. Не сбрасываем страницу между кадрами. Проверяем, что старый остаток исчезает.
    if (Object.keys(probes).length) for (const remote of [false, true]) {
        async function checkClock(code, left, frame, stageTime, alarmTime) {
            const line = await read(remote, code, code === 2 ? -127 : 25, 25, left, frame);
            assert.equal(line.split('/')[1], code === 2 ? alarmTime : stageTime);
            if (landscape) {
                const cell = nodes['tl-cells'].innerHTML.match(/tl-cell active.*?tl-tm">([^<]+)/);
                assert.equal(cell[1], stageTime);
            }
        }
        const stable = {stage:'NASEBYA', stabilizationRemainSec:60};
        const cool = {stage:'FINISHING_WORK', finishingRemainSec:299};
        await checkClock(0,0,stable,'01:00');
        await checkClock(2,31,stable,'01:00','00:31');
        await checkClock(2,undefined,cool,'04:59','--:--');
        await checkClock(2,0,cool,'04:59','00:00');
        await checkClock(0,0,{...cool,finishingRemainSec:290},'04:50');
        await checkClock(0,0,{stage:'FINISHING'},'--:--');
        await checkClock(0,0,{stage:'NASEBYA'},'--:--');
        await checkClock(0,0,{...stable,stabilizationRemainSec:0},'00:00');
    }
    for (const [name, sample] of Object.entries(probes)) {
        for (const remote of [false, true]) {
            const key = (remote ? 'cloud.' : 'local.') + name;
            const code = sample.alarmTimerSec > 0 ? 2 : 0;
            nodes['tl-cells'].innerHTML = '';
            const result = await read(remote, code, sample.tsa, 25, sample.alarmTimerSec, sample);
            const [label, time] = result.split('/');
            assert.equal(label, code ? 'АВАРИЯ' : 'НОРМА');
            values[key] = time;
            if (landscape) {
                const cell = nodes['tl-cells'].innerHTML.match(
                    /class="tl-cell active"><span class="tl-nm">([^<]+)<\/span><span class="tl-tm">([^<]+)</);
                assert.ok(cell, 'Не найдена активная ячейка ' + key);
                assert.equal(cell[1], sample.stage === 'NASEBYA' ? 'НА СЕБЯ' : 'ФИНИШ');
                values[key + '.scale'] = cell[2];
            }
        }
    }
    return values;
}

// А15. Контролы настроек и содержимое локального POST без браузера и сети.
function menuProbe(file, samples) {
    const html = fs.readFileSync(file, 'utf8').replace(/\r\n/g, '\n');
    const functions = ['getEditCfg', 'toggleCfg', 'updateConfigDisplay', 'saveSettings'].map(n => source(html,n)).join('\n');
    const result = {};
    for (const [name, cfg] of Object.entries(samples)) {
        const nodes = {};
        for (const id of ['cfg-midterm', 'cfg-midterm_abv', 'btn-fullPwr']) {
            assert.ok(html.includes('id="' + id + '"'), file + ': нет ' + id);
            nodes[id] = {};
        }
        let payload;
        const noop = () => {};
        const ctx = vm.createContext({
            currentData: {cfg}, pendingCfg: null, savingCfg: {}, cloudMode: false,
            updateCloudModeUI: noop, console: {log: noop, error: noop},
            document: {getElementById: id => nodes[id]},
            fetch(url, request) {
                assert.equal(url, '/api/settings');
                assert.equal(request.method, 'POST');
                payload = request.body;
                return new Promise(noop); // только подготовка запроса
            }
        });
        vm.runInContext(functions + "\nupdateConfigDisplay();toggleCfg('mixerEnabled');saveSettings();", ctx, {timeout: 1000});
        assert.ok(payload);
        result[name] = {payload, full: nodes['btn-fullPwr'].textContent,
            pair: nodes['cfg-midterm'].textContent + '/' + nodes['cfg-midterm_abv'].textContent};
    }
    return result;
}

// А17. Используем обработчик кнопки и фактический шаг из разметки.
// Инженерное меню горизонтальной страницы, включая перевод секунд в мс.
function engineeringProbe(html) {
    const script = one(html, /    let engConfirmed = false;[\s\S]*?^    function saveEngMenu\(\)\{[\s\S]*?^    \}/gm);
    const rows = [];
    for (const [field, step, unit, cases] of [
        ['shporaCorr',0.01,1,[-1.05,1.50,-1.13,1.13]],
        ['shporaStabMs',10,1000,[-10,300,-60,60]],
        ['speedGolovyBase',5,1,[-10,200,-50,50]], ['speedTeloBase',25,1,[-100,2000,-500,500]],
        ['distHeadsSpeed',5,1,[-10,200,-50,50]], ['minBodySpeed',50,1,[-100,800,-300,300]],
        ['headsShareStd',1,0.01,[-5, 20, -10, 10]],
        ['headsShareKssSpit',1,0.01,[-1, 10, -2, 2]],
        ['headsShareKssStd',1,0.01,[-1, 10, -3, 3]],
        ['headsShareKssAkatelo',1,0.01,[-5, 30, -15, 15]],
        ['pressureCoeff',0.001,1.0,[-0.02, 0.04, -0.028, 0.028]],
        ['coolingDurationSec',30,1.0,[-60, 600, -300, 300]],
        ['bakstopDelaySec',1,1.0,[0, 30, -5, 5]],
        ['calibDrySec',5,1.0,[-5, 30, -10, 10]],
        ['calibCapacitySec',10,1.0,[-30, 120, -60, 60]],
        ['calibFlushSec',5,1.0,[-5, 60, -15, 15]],
        ['teloRefDelayMin',1,1.0,[0, 60, -5, 5]],
    ]) for (const value of cases) {
        const node = {};
        const ctx = {currentData:{cfg:{eng:{[field]:Math.abs(value)*unit}}},cloudMode:false,
            document:{getElementById(id) { return id === 'eng-'+field ? node :
                ['eng-menu-panel','eng-confirm-msg'].includes(id) ? {style:{}} : null; }},
            fetch(url, req) {
                assert.equal(url, '/api/settings');
                rows.push([field, Number(node.textContent), JSON.parse(req.body)]);
                return new Promise(() => {});
            }};
        const action = "adjEng('" + field + "'," + (value <= 0 ? -step : step) + (unit === 0.01 ? ",-100" : "") + ")";
        assert.equal(html.split('onclick="' + action + '"').length, 2);
        vm.runInNewContext(script + '\nopenEngMenu();' + action + ';saveEngMenu();',ctx,{timeout:1000});
    }
    return rows;
}

function rangeProbe(file) {
    const html = fs.readFileSync(file, 'utf8').replace(/\r\n/g, '\n');
    const functions = ['getEditCfg', 'adjCfg', 'updateConfigDisplay', 'saveSettings'].map(name => source(html, name));
    if (file !== 'index.html') {
        functions.unshift(one(html, /^        const cfgRanges = \{[\s\S]*?^        const cfgAutoSave = \[[^\n]*;/gm));
    }
    const result = {};
    for (const [key, value] of Object.entries({
        mixerOffTime: 300, power: 100, cycleLim: 1, speedBodyCorr: 10, minOpenTime: 1500
    })) {
        const ctx = vm.createContext({
            currentData: {cfg: {[key]: value}}, pendingCfg: null, savingCfg: {}, cloudMode: false,
            updateCloudModeUI() {}, document: {getElementById: () => null},
            console: {log() {}, error() {}},
            fetch(url, request) {
                assert.equal(url, '/api/settings');
                assert.equal(request.method, 'POST');
                result.payload = request.body;
                return new Promise(() => {});
            },
            autoSaveSetting(field, v) { assert.equal(field, key); result[key] = v; }
        });
        const action = key === 'minOpenTime' ? 'updateConfigDisplay()'
            : one(html, new RegExp("adjCfg\\('" + key + "',\\s*-\\d+\\)", 'g'));
        vm.runInContext([...functions, action].join('\n'), ctx, {timeout: 1000});
        if (key === 'mixerOffTime') {
            ctx.saveSettings();
            assert.ok(result.payload);
        }
        result[key] ??= ctx.pendingCfg?.[key] ?? ctx.currentData.cfg[key];
    }
    // Проверяем реальную кнопку и показанное значение вплоть до края диапазона.
    // А17. Проверяем реальную разметку, черновик пары и состав запроса.
    result.thresholds = [];
    const moves = {};
    for (const [letter, key] of [['H','histeresis'], ['D','delta']]) {
        for (const sign of ['+', '-']) {
            const pattern = "adjCfg\\('" + key + "',\\s*" + (sign === '-' ? '-' : '') + "0\\.06\\)";
            moves[letter + sign] = one(html, new RegExp(pattern, 'g'));
        }
    }
    for (const cycleLim of [1,3]) {
        for (const [h,d,actions,eh,ed] of [
            [24,6,'H- D+ D+ D+',18,12], [24,6,'D+ D+ H- H-',24,18],
            [18,12,'H+ D+',24,18], [24,18,'D- H-',18,12],
            [120,6,'H+',126,6], [120,6,'H-',114,6], [498,6,'H+ H+',500,6],
            [18,12,'H- D+',18,12], [24,18,'H- D+',24,18], [19,12,'D+',19,13]
        ]) {
            const nodes = {'cfg-histeresis':{}, 'cfg-delta':{}};
            let body;
            const ctx = vm.createContext({
                currentData:{cfg:{cycleLim,bodyValveNC:true,histeresis:h/100,delta:d/100}},
                pendingCfg:null, savingCfg:{}, cloudMode:false, updateCloudModeUI(){},
                document:{getElementById:id => nodes[id]},
                fetch(url, req) {
                    assert.equal(url,'/api/settings');
                    body = JSON.parse(req.body);
                    return new Promise(() => {});
                }
            });
            vm.runInContext([...functions,...actions.split(' ').map(a=>moves[a]),'saveSettings()'].join('\n'),ctx,{timeout:1000});
            assert.equal(Number(nodes['cfg-histeresis'].textContent),eh/100);
            assert.equal(Number(nodes['cfg-delta'].textContent),ed/100);
            const expected = {};
            if (eh !== h) expected.histeresis = eh/100;
            if (ed !== d) expected.delta = ed/100;
            assert.deepEqual(body, Object.keys(expected).length ? expected : undefined);
            result.thresholds.push([cycleLim,h,d,body || {},eh,ed]);
        }
    }
    // Для штатной опоры проверяем видимость обоих порогов на шкале царги.
    if (file !== 'index.html') {
        const scale = one(html, /const tsar=currentData\.tsar\|\|0;\s*const rtsarM=currentData\.rtsarM\|\|0;[\s\S]*?if\(rangeW<0\.1\)rangeW=0\.1;/g);
        for (const histeresis of [.18,.24,1.2,5]) {
            const ctx = {currentData:{rtsarM:78,tsar:78},cfg:{delta:.12,histeresis},stage:'TELO'};
            assert.ok(vm.runInNewContext(scale+'\nrangeMin < baseVal && deltaVal < hystVal && hystVal < rangeMax && hystVal === 78 + cfg.histeresis',ctx));
        }
    }
    const mixer = [1,5,6,10,299,300];
    const corrections = [-9,-10,10,-100,100,199,200];
    if (file !== 'index.html') result.engineering = engineeringProbe(html);
    // Веб показывает обе скорости платы без пересчёта по фиксированной базе.
    const calc = file === 'index.html'
        ? one(html, /bodySpeedCalcEl\.textContent = Number[^\n]+\s*bodySpeedRealEl\.textContent = Math[^\n]+/g)
        : one(html, /hs\('mon-body-speed-calc',Number[^\n]+\s*hs\('mon-body-speed-real',Math[^\n]+/g);
    assert.match(html,/По настройкам <b [^>]*id="mon-body-speed-calc"/);
    assert.match(html,/Текущая <b [^>]*id="mon-body-speed-real"/);
    function verifyBody(percent) {
        const first = {}, second = {};
        const currentData = {bodySpeedCalc:7*percent,bodySpeed:5.6*percent};
        vm.runInNewContext(calc, {currentData,bodySpeedCalcEl:first,bodySpeedRealEl:second,
            hs(id, value) { (id === 'mon-body-speed-calc' ? first : second).textContent = value; }}, {timeout:1000});
        assert.equal(Number(first.textContent), 7*percent);
        assert.equal(Number(second.textContent), Math.round(5.6*percent));
    }
    verifyBody(100);
    for (const pct of [5,10,12,20]) {
        const node = {};
        const ctx = {currentData:{cfg:{eng:{headsShareStd:pct/100}}},pendingCfg:null,cloudMode:false,
            document:{getElementById:id => id === 'heads-share' ? node : null},updateCloudModeUI(){}};
        vm.runInNewContext(functions.join('\n')+'\nupdateConfigDisplay()',ctx,{timeout:1000});
        assert.equal(Number(node.textContent),pct);
    }
    if (file !== 'index.html') {
        const expr = one(html,/const pressCorr=currentData\.pressureCorrection [^\n]+/g);
        for (const pressureCorrection of [0,.2,.28,.4])
            assert.equal(vm.runInNewContext(expr+'pressCorr',{currentData:{pressureCorrection}}),pressureCorrection);
    }
    for (const [group, key, cases, step] of [
        ['manual','headsManualMl',[0,3000,-321,321],50],
        ['boxLimit','boxMaxTemp',[-50,50,-60,60,70,-71],1],
        ['tsaLimit','tsaLimit',[-40,40,-45,45,55,-56],1],
        ['wifi','chekwifi',[-1,1,-3,3,5,-7],1],
        ['vreac','emergencyTime',[-1,1,-3,3,9,10,-12],1],
        ['naseb','nasebTime',[-1,1,-10,10,29,30,-32],1],
        ['vklap','reklapTime',[-1,1,-10,10,29,30,-32],1],
        ['tempPair','midterm',[-78.5,78.5,97,97.9,98],0.1],
        ['abvPair','midterm_abv',[-28.7,28.7,34.9,94.3,94.4],0.1],
        ['headCorr','speedHeadCorr',corrections,1],
        ['bodyCorr','speedBodyCorr',corrections,1],
        ['cycles','cycleLim',[-1,1,-2,2,3,-5],1],
        ['opening','minOpenTime',[-50,50,-1500,1999,2000],10],
        ['distHeat','razgonTemp',[-30,30,-78,79,80,-99],1],
        ['rectHeat','razgonTemp',[-30,30,-78,79,80,-99],1],
        ['distStop','bakStopTemp',[40,-50,50,-99,99,100],1],
        ['pause','mixerOffTime',mixer,5], ['work','mixerOnTime',mixer,5],
        ['powerButtons','power',[-100,3500,-4200,4200,6900,7000],100],
        ['asVolumeButtons','asVolume',[-1000,-5000,5000,9900,10000],100]
    ]) {
        result[group] = {};
        for (const input of cases) {
            const start = Math.abs(input);
            const node = {};
            const mirror = {};
            const row = result[group][input] = {};
            const ctx = vm.createContext({
                currentData:{cfg:{[key]:start}}, pendingCfg:null, savingCfg:{}, cloudMode:false,
                updateCloudModeUI() {}, document:{getElementById:id => id === 'cfg-' + key ? node :
                    id === 'cfg-razgonTemp_rect' ? mirror : null},
                fetch(url, request) {
                    assert.equal(url, '/api/settings');
                    row.body = JSON.parse(request.body);
                    return new Promise(() => {});
                }
            });
            // Поправки и время открытия передаются сразу на обеих страницах.
            const correction = group === 'headCorr' || group === 'bodyCorr';
            const minutes = ['vreac','naseb','vklap','wifi','boxLimit'].includes(group);
            const auto = group === 'manual' || correction || key === 'minOpenTime' || ((minutes || step === 100) && file !== 'index.html');
            if (auto) vm.runInContext(source(html, 'autoSaveSetting'), ctx, {timeout:1000});
            const sign = (step === 5 ? start < 10 : input <= 0) ? '-' : '';
            // Для общей температуры выбираем строку нужного меню и сверяем оба индикатора.
            const id = 'cfg-' + key + (group === 'rectHeat' ? '_rect' : '');
            const markup = step === 1 && !correction ? html.split('\n').filter(line => line.includes('id="' + id + '"')).join('\n') : html;
            const action = one(markup, new RegExp("adjCfg\\('" + key + "',\\s*" + sign + String(step).replace(".", "\\.") + "\\)", 'g'));
            vm.runInContext(functions.join('\n'), ctx, {timeout:1000});
            // Перед нажатием проверяем открытие формы без подмены времени и отправки.
            if (correction || key === 'minOpenTime') {
                ctx.updateConfigDisplay();
                assert.equal(Number(node.textContent), start);
                if (group === 'bodyCorr') verifyBody(start);
                assert.equal(ctx.currentData.cfg[key], start);
                assert.equal(row.body, undefined);
            }
            vm.runInContext(action, ctx, {timeout:1000});
            if (!auto) ctx.saveSettings();
            row.shown = Number(node.textContent);
            if (group === 'bodyCorr') verifyBody(row.shown);
            if (key === 'razgonTemp') assert.equal(Number(mirror.textContent), row.shown);
            if (!auto && row.shown === start) assert.equal(row.body, undefined);
            else assert.deepEqual(row.body, {[key]:row.shown});
        }
    }
    return result;
}

(async () => {
    const result = {};
    for (const file of ['index.html', 'index_landscape_knob.html']) {
        result[file] = process.argv[2] === 'range' ? rangeProbe(file)
            : process.argv[2] === 'menu'
            ? menuProbe(file, JSON.parse(process.argv[3]))
            : await probe(file, file !== 'index.html');
    }
    console.log(JSON.stringify(result));
})().catch(err => { console.error(err); process.exitCode = 1; });
