// Run via the guest's uml-wayland and bundled Node. Keep the CDP connection
// private to a newly launched browser, and never inspect an existing profile.
'use strict';
const fs = require('node:fs');
const {spawn} = require('node:child_process');
const {setTimeout: sleep} = require('node:timers/promises');
const {once} = require('node:events');
const mode = process.argv[2] || 'cn';
const commands = new Map([
    ['www', '--chromium'], ['cn', '--chromium'], ['webgpu', '--chromium-webgpu'],
    ['uml-webgpu', '--chromium-uml'], ['uml-video', '--chromium-uml'], ['video', '--chromium'],
]);
if (!commands.has(mode)) throw Error('Expected www, cn, webgpu, uml-webgpu, video or uml-video');
let clip;
if (mode.endsWith('video')) {
    const file = process.argv[3];
    if (!file?.startsWith('/') || !fs.statSync(file).isFile()) throw Error('Expected an absolute MP4 file path');
    clip = require('node:url').pathToFileURL(file).href;
}
const media = new Map();
const profile = fs.mkdtempSync('/tmp/uml-browser.');
const child = spawn('uml-gpu', [commands.get(mode), `--user-data-dir=${profile}`, '--remote-debugging-pipe',
    '--disable-default-apps', '--no-default-browser-check', 'about:blank'],
    {stdio:['ignore', 'ignore', 'inherit', 'pipe', 'pipe']});
const finished = once(child, 'close');
const pending = new Map();
let serial = 0;
let buffer = '';
child.stdio[4].setEncoding('utf8');
child.stdio[4].on('data', data => {
    buffer += data;
    let end;
    while ((end = buffer.indexOf('\0')) >= 0) {
        const msg = JSON.parse(buffer.slice(0, end));
        buffer = buffer.slice(end + 1);
        if (clip && msg.method === 'Media.playerPropertiesChanged') {
            for (const {name, value} of msg.params.properties) {
                if (name === 'kVideoDecoderName' || name === 'kIsPlatformVideoDecoder') media.set(name, value);
            }
        }
        pending.get(msg.id)?.(msg);
    }
});
function disconnect() {
    for (const reply of pending.values()) reply({error:true});
}
child.stdio[3].on('error', disconnect);
child.stdio[4].on('end', disconnect);
function rpc(method, params = {}, sessionId) {
    return new Promise((resolve, reject) => {
        const id = ++serial;
        const timer = setTimeout(() => {
            pending.delete(id);
            reject(Error(`Timeout in ${method}`));
        }, 60000);
        pending.set(id, msg => {
            clearTimeout(timer);
            pending.delete(id);
            if (msg.error) reject(Error(`Failed ${method}`));
            else resolve(msg.result);
        });
        child.stdio[3].write(JSON.stringify({id, method, params, sessionId}) + '\0');
    });
}
async function scroll() {
    const start = performance.now();
    let previous = start;
    const frames = [];
    do {
        const now = await new Promise(requestAnimationFrame);
        const elapsed = now - start;
        if (previous !== start) frames.push(now - previous);
        previous = now;
        const radius = Math.min(460, (document.documentElement.scrollHeight - innerHeight) / 2);
        window.scrollTo(0, Math.round((1 - Math.cos(elapsed / 970)) * radius));
    } while (previous - start < 6200);
    frames.sort((a, b) => a - b);
    const ms = pct => frames.length ? Math.round(frames[Math.floor(frames.length * pct)]) : null;
    return {frames:frames.length, p50:ms(.5), p95:ms(.95), max:ms(.99999),
        over100:frames.filter(t => t > 100).length, height:document.documentElement.scrollHeight};
}
async function run() {
    let page;
    for (let i = 0; i < 50 && !page; ++i) {
        page = (await rpc('Target.getTargets')).targetInfos.find(t => t.type === 'page');
        if (!page) await sleep(400);
    }
    const session = (await rpc('Target.attachToTarget', {targetId:page.targetId, flatten:true})).sessionId;
    async function evaluate(expression) {
        const reply = await rpc('Runtime.evaluate', {expression, returnByValue:true, awaitPromise:true}, session);
        if (reply.exceptionDetails) throw Error('Page evaluation failed');
        return reply.result.value;
    }
    const gpu = (await rpc('SystemInfo.getInfo')).gpu.featureStatus;
    console.log('compositing', gpu.gpu_compositing, 'raster', gpu.rasterization);
    if (gpu.gpu_compositing !== 'enabled' || !gpu.rasterization.startsWith('enabled')) throw Error('GPU disabled');
    await sleep(1000);
    if (mode.endsWith('webgpu')) {
        await rpc('Page.navigate', {url:'file:///usr/local/lib/uml-gpu/webgpu.html'}, session);
        for (let i = 0; i < 60; ++i) {
            await sleep(400);
            const status = await evaluate(`({title:document.title, text:document.querySelector('#o')?.textContent})`);
            if (status.title === 'WebGPU failed') throw Error(status.text);
            if (status.title !== 'WebGPU OK') continue;
            if (!status.text.includes('WebGPU fallback: false') ||
                !status.text.includes('WGSL compute=1024 triangle=3790 pixels verified')) throw Error('Incomplete WebGPU test');
            console.log(status.text);
            return;
        }
        throw Error('WebGPU test timed out');
    }
    if (clip) {
        await rpc('Media.enable', {}, session);
        await rpc('Page.navigate', {url:clip}, session);
        for (let i = 0; i < 50; ++i) {
            await sleep(400);
            if (await evaluate(`document.querySelector('video')?.readyState >= 1`)) break;
        }
        const result = await evaluate(`(async () => {
            const video = document.querySelector('video');
            video.muted = true;
            video.pause();
            video.currentTime = 0;
            const done = new Promise((resolve, reject) => {
                video.onended = () => resolve({width:video.videoWidth, height:video.videoHeight,
                    frames:video.getVideoPlaybackQuality().totalVideoFrames});
                video.onerror = () => reject(Error('Decode failed'));
            });
            await video.play();
            return await done;
        })()`);
        await sleep(800);
        const decoder = media.get('kVideoDecoderName');
        const platform = media.get('kIsPlatformVideoDecoder');
        console.log('video', JSON.stringify(result), 'decoder', decoder, 'platform', platform);
        if (!result.frames || !result.width || !result.height) throw Error('No decoded video');
        if (decoder !== 'MediaCodecVideoDecoder' || String(platform) !== 'true') throw Error('MediaCodec not verified');
        return;
    }
    const start = Date.now();
    await rpc('Page.navigate', {url:`https://${mode}.bing.com/`}, session);
    let status;
    for (let i = 0; i < 90; ++i) {
        await sleep(400);
        try {
            status = await evaluate(`({bing: /(^|\\.)bing\\.com$/.test(location.hostname),
                ready:document.readyState === 'complete' && !!document.querySelector('input[type=search],#sb_form_q,textarea[name=q]'),
                width:innerWidth,height:innerHeight,ttfb:Math.round(performance.getEntriesByType('navigation')[0]?.responseStart||0)})`);
            if (status.ready) break;
        } catch { /* The old execution context closes on navigation. */ }
    }
    if (!status?.bing || !status.ready) throw Error('Bing search page did not load');
    console.log('load', Date.now() - start, JSON.stringify(status));
    await sleep(2200);
    for (let i = 0; i < 3; ++i) {
        const sample = await evaluate(`(${scroll})()`);
        console.log('scroll', i + 1, JSON.stringify(sample));
    }
}
run().catch(e => { console.error(e.message); process.exitCode = 1; }).finally(async () => {
    if (child.exitCode === null && !child.signalCode) await rpc('Browser.close').catch(() => {});
    const [code] = await finished;
    if (code !== 0) process.exitCode = 1;
    fs.rmSync(profile, {recursive:true, force:true, maxRetries:3});
});
