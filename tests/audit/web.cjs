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
    const functions = ['syncData', 'sendCommand', 'checkSafetyAlarm', 'formatTime'];
    const monitor = source(html, landscape ? 'updateMonitoringHUD' : 'updateMonitoringPage');
    const controls = landscape
        ? one(monitor, /const stage=currentData\.stage[^\n]*\n[^\n]*const cfg=[^\n]*\n[^\n]*const tsaLimit=[^\n]*\n[^\n]*const boxMax=[^\n]*/g)
          + '\n' + one(monitor, /let statusText=[\s\S]*?getElementById\('mon-counter'\).*?formatTime\(counterVal\);/g)
        : one(monitor, /const statusEl = document\.getElementById\('mon-sys-status'\)[\s\S]*?counterEl\.textContent = formatTime\(counterVal\);/g);
    const nodes = {'mon-sys-status': {firstChild: {}}, 'mon-counter': {}};
    let now = 10000, frame, renders = 0, calls = 0;
    const posts = [];
    const noop = () => {};
    const ctx = vm.createContext({
        cloudMode: false, cloudApiUrl: 'mock', currentData: {}, syncInProgress: false,
        lastCommandTime: 0, prevSafetyCode: 0, prevTsaAlarmState: false,
        pendingCfg: null, preservedHeadsVolDone: 0, preservedBodyVolDone: 0,
        preservedHeadsTotalTarget: 0, preservedAsVolume: 0,
        API_COMMAND: 'cmd', API_STATUS: 'status', getCloudStatusUrl: () => 'remote',
        getCloudCommandUrl: () => 'send/', Date: {now: () => now}, AbortController,
        document: {getElementById: id => nodes[id]}, console: {log: noop, error: noop},
        setTimeout: noop, clearTimeout: noop, updateLogConsole: noop, trackEvents: noop,
        checkModals: noop, updateTestUI: noop, updateValveButtons: noop,
        updateValveTypeLabel: noop, updateValveCalibrationStatus: noop,
        triggerAlarm: () => { ++calls; }, rendered: () => { ++renders; },
        fetch: async (url, opts = {}) => {
            if (opts.method === 'POST') {
                posts.push(opts.body ? JSON.parse(opts.body).cmd : url.split('/')[1].split('&')[0]);
            }
            return {ok: true, json: async () => url === 'remote' ? {connected: true, data: frame} : frame};
        }
    });
    vm.runInContext(functions.map(n => source(html, n)).join('\n') +
        '\nfunction updateUI(){checkSafetyAlarm();\n' + controls + '\nrendered();}', ctx);

    async function read(cloud, code, tsa, box, left) {
        ctx.cloudMode = cloud;
        frame = {stage: 'RAZGON', process: 2, tsa, tsar: 77, box_temp: box,
                 bmeWorking: true, alarmTimerSec: left, stageTimeSec: 417,
                 cfg: {tsaLimit: 92, boxMaxTemp: 60},
                 ...(cloud ? {safety: [0, 2, 1, 3][code]} : {safety_code: code,
                    safety_text: ['НОРМА', 'ВНИМАНИЕ: Перегрев', 'АВАРИЯ: TSA', 'АВАРИЯ: VREAC'][code]})};
        const before = renders;
        calls = 0;
        await ctx.syncData();
        assert.equal(renders, before + 1, 'syncData не дошла до индикатора');
        const tag = nodes['mon-sys-status'];
        const label = landscape ? tag.firstChild.nodeValue : tag.textContent;
        return [label, nodes['mon-counter'].textContent, calls].join('/');
    }

    const values = {};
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
    return values;
}

(async () => {
    const result = {};
    for (const file of ['index.html', 'index_landscape_knob.html']) {
        result[file] = await probe(file, file !== 'index.html');
    }
    console.log(JSON.stringify(result));
})().catch(err => { console.error(err); process.exitCode = 1; });
