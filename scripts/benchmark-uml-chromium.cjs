// Run via the guest's uml-wayland and bundled Node. Keep the CDP connection
// private to a newly launched browser, and never inspect an existing profile.
'use strict';
const fs = require('node:fs');
const {spawn} = require('node:child_process');
const {setTimeout: sleep} = require('node:timers/promises');
const {once} = require('node:events');
// Use a real <video> document and keep its fixture on the same origin so the
// paused color check can read canvas without bypassing Chromium's file policy.
async function videoPage(file, affinity = false) {
    const size = fs.statSync(file).size;
    const server = require('node:http').createServer((req, res) => {
        if (req.method === 'GET' && req.url === '/') {
            res.writeHead(200, {'Content-Type':'text/html; charset=utf-8'});
            res.end(affinity ? affinityFixture(true) : '<!doctype html><title>UML video test</title><style>' +
                'body{margin:0;background:black;display:grid;place-items:center;height:100dvh}' +
                'video{max-width:100vw;max-height:100dvh}</style>' +
                '<video preload="auto" muted playsinline src="/sample.mp4"></video>');
            return;
        }
        if (req.url !== '/sample.mp4' || !['GET', 'HEAD'].includes(req.method)) {
            res.writeHead(404).end();
            return;
        }
        const headers = {'Content-Type':'video/mp4', 'Accept-Ranges':'bytes', 'Cache-Control':'no-store'};
        let start = 0, end = size - 1, status = 200;
        if (req.method === 'GET' && req.headers.range) {
            const match = /^bytes=(\d+)-(\d*)$/.exec(req.headers.range);
            start = match ? Number(match[1]) : size;
            end = match?.[2] ? Math.min(end, Number(match[2])) : end;
            if (start > end) {
                res.writeHead(416, {'Content-Range':`bytes */${size}`}).end();
                return;
            }
            status = 206;
            headers['Content-Range'] = `bytes ${start}-${end}/${size}`;
        }
        headers['Content-Length'] = end - start + 1;
        res.writeHead(status, headers);
        if (req.method === 'HEAD') res.end();
        else {
            const stream = fs.createReadStream(file, {start, end});
            stream.on('error', error => res.destroy(error));
            res.on('close', () => stream.destroy());
            stream.pipe(res);
        }
    });
    server.listen(0, '127.0.0.1');
    await once(server, 'listening');
    return server;
}
function viewport() {
    return {width:innerWidth, height:innerHeight, dpr:devicePixelRatio, outerWidth, outerHeight};
}
function checkViewport(view, minHeight) {
    if (!Number.isSafeInteger(minHeight) || minHeight < 0 ||
        !Number.isFinite(view?.height) || view.height < minHeight) {
        throw Error('Unexpected viewport height. Check window size and keyboard visibility.');
    }
}
function checkSampleViewport(sample, minHeight, activity) {
    checkViewport({height:sample.minViewportHeight}, minHeight);
    if (sample.viewportResized) throw Error(`Viewport changed during ${activity}`);
    if (sample.pageHidden) throw Error(`Page was hidden during ${activity}`);
}
function benchmarkEnv(mode, env) {
    if (!['uml-default-video', 'uml-ahb-video', 'uml-video'].includes(mode)) return env;
    const childEnv = {...env, UML_MEDIACODEC_STATS:'1'};
    // Let the installed launcher choose from its own capabilities.
    if (mode === 'uml-default-video') delete childEnv.UML_MEDIACODEC_AHB;
    else childEnv.UML_MEDIACODEC_AHB = mode === 'uml-ahb-video' ? '1' : '0';
    return childEnv;
}
function installAffinityProbe() {
    const tile = document.querySelector('button');
    const video = document.querySelector('video');
    let playback;
    const view = {width:innerWidth, height:innerHeight, dpr:devicePixelRatio};
    const frames = [], samples = [];
    let previous, nextFrame, finish, inputCount = 0;
    let minViewportHeight = view.height, viewportResized = false, pageHidden = document.hidden;
    function frame(now) {
        if (previous !== undefined) frames.push(now - previous);
        previous = now;
        minViewportHeight = Math.min(innerHeight, minViewportHeight);
        viewportResized ||= innerWidth !== view.width || innerHeight !== view.height || devicePixelRatio !== view.dpr;
        nextFrame = requestAnimationFrame(frame);
    }
    function visibility() { pageHidden ||= document.hidden; }
    document.addEventListener('visibilitychange', visibility);
    tile.addEventListener('pointerdown', event => {
        if (!event.isTrusted || event.button !== 0) return;
        const received = performance.now();
        const input = inputCount++;
        tile.classList.toggle('alternate');
        requestAnimationFrame(() => requestAnimationFrame(() => {
            samples.push({input, handler:received - event.timeStamp, frame:performance.now() - event.timeStamp});
            finish?.();
        }));
    });
    window.umlAffinity = {
        async start() {
            if (video) {
                const before = video.getVideoPlaybackQuality();
                const start = performance.now();
                playback = new Promise(resolve => {
                    video.onended = () => {
                        const end = video.getVideoPlaybackQuality();
                        resolve({width:video.videoWidth, height:video.videoHeight, duration:video.duration,
                            elapsedMs:Math.round(performance.now() - start),
                            playbackFrames:end.totalVideoFrames - before.totalVideoFrames,
                            playbackDropped:end.droppedVideoFrames - before.droppedVideoFrames});
                    };
                    video.onerror = () => resolve(null);
                });
                try {
                    await video.play();
                } catch (error) {
                    throw Error(video.error?.message || error.message);
                }
            }
            nextFrame = requestAnimationFrame(frame);
            const rect = tile.getBoundingClientRect();
            return {x:rect.x + rect.width / 2, y:rect.y + rect.height / 2};
        },
        async stop(expected) {
            const result = await playback;
            if (video && !result) throw Error('Video playback failed');
            return new Promise((resolve, reject) => {
                const timer = setTimeout(() => reject(Error('Input did not reach the renderer')), 5000);
                finish = () => {
                    if (samples.length < expected) return;
                    clearTimeout(timer);
                    cancelAnimationFrame(nextFrame);
                    visibility();
                    document.removeEventListener('visibilitychange', visibility);
                    resolve({view, frames, samples, minViewportHeight, viewportResized, pageHidden, inputCount, video:result});
                };
                finish();
            });
        },
    };
}
function affinityFixture(includeVideo = false) {
    return '<!doctype html><meta charset="utf-8"><title>Chromium input timing</title><style>' +
        'body{margin:0}button{display:block;width:100vw;height:100vh;border:0;color:white;' +
        'font-size:24px;background:repeating-linear-gradient(121deg,#224c71,#25788a 24%,#224c71 48%)}' +
        'button.alternate{background:repeating-linear-gradient(64deg,#3f3979,#7c4760 24%,#3f3979 48%)}</style>' +
        '<button>Chromium input timing</button>' + (includeVideo ?
            '<video muted playsinline preload="auto" src="/sample.mp4" ' +
            'style="position:fixed;inset:10%;width:80%;height:80%;pointer-events:none"></video>' : '');
}
function latencyDistribution(values) {
    if (!values.length || values.some(value => !Number.isFinite(value) || value < -0.5)) {
        throw Error('Invalid browser clock sample');
    }
    const sorted = values.map(value => Math.max(0, value)).sort((first, second) => first - second);
    const rank = fraction => Number(sorted[Math.ceil(sorted.length * fraction) - 1].toFixed(2));
    return {p50:rank(0.5), p95:rank(0.95), p99:rank(0.99), max:rank(1)};
}
function affinityWorker() {
    const {parentPort, workerData:{buffer, slot, steps}} = require('node:worker_threads');
    const data = new Int32Array(buffer);
    let value = slot + 1;
    function block() {
        for (let step = 0; step < steps; step++) {
            value ^= value << 13;
            value ^= value >>> 17;
            value ^= value << 5;
        }
    }
    for (let warmup = 0; warmup < 8; warmup++) block();
    parentPort.postMessage('ready');
    Atomics.wait(data, 0, 0);
    while (Atomics.load(data, 0) === 1) {
        block();
        if (Atomics.load(data, 0) !== 1) break;
        Atomics.store(data, slot + 1, value);
        Atomics.add(data, slot, 1);
    }
}
async function withAffinityLoad(width, measure) {
    if (!Number.isSafeInteger(width) || width < 0 || width > 8) {
        throw Error('UML_BENCH_BACKGROUND_WORKERS must be an integer from 0 to 8');
    }
    const {Worker} = require('node:worker_threads');
    const data = new Int32Array(new SharedArrayBuffer((1 + 2 * width) * Int32Array.BYTES_PER_ELEMENT));
    const workers = [], ready = [];
    const steps = 65536;
    const deadline = AbortSignal.timeout(15000);
    let failure;
    try {
        for (let index = 0; index < width; index++) {
            const worker = new Worker('(' + affinityWorker.toString() + ')()', {eval:true,
                workerData:{buffer:data.buffer, slot:2 * index + 1, steps}});
            workers.push(worker);
            worker.on('error', error => { failure = error; });
            ready.push(once(worker, 'message', {signal:deadline}).catch(error => { failure = error; }));
        }
        await Promise.all(ready);
        if (failure) throw failure;
        const start = performance.now();
        Atomics.store(data, 0, 1);
        Atomics.notify(data, 0);
        const sample = await measure();
        const elapsed = performance.now() - start;
        Atomics.store(data, 0, 2);
        if (failure) throw failure;
        const blocks = Array.from({length:width}, (_, index) => Atomics.load(data, 2 * index + 1));
        const digest = Array.from({length:width}, (_, index) => Atomics.load(data, 2 * index + 2) >>> 0);
        if (blocks.some(value => value <= 0)) throw Error('A background worker completed zero blocks');
        return {...sample, background:{workers:width, blocks, stepsPerBlock:steps, digest,
            elapsedMs:Math.round(elapsed), iterationsPerSecond:width ? Math.round(steps * blocks.reduce((sum, value) => sum + value, 0) * 1000 / elapsed) : 0}};
    } finally {
        Atomics.store(data, 0, 2);
        Atomics.notify(data, 0);
        await Promise.all(workers.map(worker => worker.terminate()));
    }
}
function processAffinity(pid, proc = fs) {
    const status = proc.readFileSync('/proc/' + pid + '/status', 'utf8');
    return /^Cpus_allowed_list:[ \t]*(\S+)/m.exec(status)?.[1];
}
function browserAffinity(processInfo, arguments_, profile, proc = fs) {
    const profiles = arguments_.filter(argument => argument.startsWith('--user-data-dir='));
    if (profiles.at(-1) !== '--user-data-dir=' + profile || !arguments_.includes('--remote-debugging-pipe') ||
        !arguments_.includes('--ozone-platform=wayland')) {
        throw Error('DevTools did not identify the private Wayland Chromium profile');
    }
    const browsers = processInfo.filter(process => process.type === 'browser');
    if (browsers.length !== 1 || !Number.isSafeInteger(browsers[0].id) || browsers[0].id <= 1) {
        throw Error('DevTools did not identify one Chromium browser process');
    }
    const pid = browsers[0].id;
    const status = proc.readFileSync('/proc/' + pid + '/status', 'utf8');
    const leader = /^Tgid:[ \t]*(\d+)$/m.exec(status)?.[1];
    const task = /^Pid:[ \t]*(\d+)$/m.exec(status)?.[1];
    const cpus = /^Cpus_allowed_list:[ \t]*(\S+)/m.exec(status)?.[1];
    if (leader !== String(pid) || task !== leader || !cpus) throw Error('Cannot verify the DevTools browser affinity');
    return cpus;
}
// This script is copied into the guest by itself. Keep the mode 6 report
// reader self-contained and export it for the host-side regression test.
class SharedImageReport {
    sharedFrames = 0;
    lastStream = 0;
    fallback = false;
    add(line) {
        if (!line.startsWith('UML-MediaCodec ')) return;
        const stats = /^UML-MediaCodec mode=6 frames=(\d+) shared=(\d+) pixel_bytes=0$/.exec(line);
        if (!stats || stats[1] !== stats[2] || !Number.isSafeInteger(Number(stats[1]))) {
            this.fallback = true;
            return;
        }
        this.lastStream = Number(stats[1]);
        this.sharedFrames += this.lastStream;
    }
    covers(count) {
        return !this.fallback && Number.isSafeInteger(count) && count > 0 &&
            Number.isSafeInteger(this.sharedFrames) && this.lastStream >= count;
    }
}
if (require.main !== module) {
    module.exports = SharedImageReport;
    module.exports.checkViewport = checkViewport;
    module.exports.checkSampleViewport = checkSampleViewport;
    module.exports.benchmarkEnv = benchmarkEnv;
    module.exports.videoPage = videoPage;
    module.exports.affinityFixture = affinityFixture;
    module.exports.installAffinityProbe = installAffinityProbe;
    module.exports.latencyDistribution = latencyDistribution;
    module.exports.withAffinityLoad = withAffinityLoad;
    module.exports.browserAffinity = browserAffinity;
    return;
}
const mode = process.argv[2] || 'cn';
const affinityMode = mode === 'affinity' || mode === 'uml-affinity';
const commands = new Map([
    ['www', '--chromium'], ['cn', '--chromium'], ['webgpu', '--chromium-webgpu'],
    ['uml-www', '--chromium-uml'], ['uml-cn', '--chromium-uml'],
    ['results', '--chromium'], ['uml-results', '--chromium-uml'],
    ['webgl', '--chromium'], ['uml-webgl', '--chromium-uml'],
    ['uml-ahb-video', '--chromium-uml'], ['uml-maxprobe', '--chromium-uml'],
    ['affinity', '--chromium'], ['uml-affinity', '--chromium-uml'],
    ['uml-default-video', '--chromium-uml'],
    ['uml-webgpu', '--chromium-uml'], ['uml-video', '--chromium-uml'], ['video', '--chromium'],
]);
if (!commands.has(mode)) throw Error(`Expected one of ${[...commands.keys()].join(', ')}`);
let clip;
let fixtureServer;
if (mode.endsWith('video') || (affinityMode && process.argv[3])) {
    const file = process.argv[3];
    if (!file?.startsWith('/') || !fs.statSync(file).isFile()) throw Error('Expected an absolute MP4 file path');
    clip = file;
}
const media = new Map();
const angleVulkan = process.env.UML_ANGLE_VK_WAYLAND === '1' && mode === 'uml-webgl';
const requireAhb = mode === 'uml-ahb-video' || mode === 'uml-default-video';
const playbackProbe = mode === 'uml-default-video' && !!process.env.UML_BENCH_WAYLAND_READY;
const checkPattern = requireAhb || process.env.UML_BENCH_TEST_PATTERN === '1';
const minViewportHeight = Number(process.env.UML_BENCH_MIN_VIEWPORT_HEIGHT || 0);
const report = new SharedImageReport();
const profile = fs.mkdtempSync('/tmp/uml-browser.');
const child = spawn('uml-gpu', [commands.get(mode), `--user-data-dir=${profile}`, '--remote-debugging-pipe',
    ...(affinityMode || playbackProbe ? ['--enable-automation'] : []),
    ...(angleVulkan ? ['--use-angle=vulkan'] : []),
    '--disable-default-apps', '--no-default-browser-check', 'about:blank'],
    {env: benchmarkEnv(mode, process.env),
     stdio:['ignore', 'ignore', (angleVulkan || requireAhb) ? 'pipe' : 'inherit', 'pipe', 'pipe']});
// WebGL readPixels can succeed offscreen even when the native window failed.
if (angleVulkan || requireAhb) {
    const lines = require('node:readline').createInterface({input:child.stderr});
    lines.on('line', line => {
        if (requireAhb) {
            report.add(line);
            if (line.startsWith('UML-MediaCodec ')) console.error(line);
        }
        else console.error(line);
        if (/eglCreateWindowSurface failed|EGL_BAD_SURFACE|Internal Vulkan error/.test(line)) {
            process.exitCode = 1;
        }
    });
}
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
async function scroll(driveScroll = true) {
    const start = performance.now();
    let previous = start;
    let minY = window.scrollY, maxY = minY;
    const size = {width:innerWidth, height:innerHeight, dpr:devicePixelRatio};
    let minViewportHeight = size.height;
    let viewportResized = false, pageHidden = document.hidden;
    const resize = () => {
        minViewportHeight = Math.min(minViewportHeight, innerHeight);
        viewportResized ||= innerWidth !== size.width || innerHeight !== size.height || devicePixelRatio !== size.dpr;
    };
    const visibility = () => { pageHidden ||= document.hidden; };
    addEventListener('resize', resize);
    document.addEventListener('visibilitychange', visibility);
    let firstCallbackMs = null, longestGap = -1, longestGapAt = null;
    const frames = [];
    const tasks = [];
    const observer = PerformanceObserver.supportedEntryTypes.includes('longtask')
        ? new PerformanceObserver(list => tasks.push(...list.getEntries())) : null;
    observer?.observe({type:'longtask'});
    do {
        const now = await new Promise(requestAnimationFrame);
        const elapsed = now - start;
        if (previous !== start) {
            const gap = now - previous;
            frames.push(gap);
            if (gap > longestGap) {
                longestGap = gap;
                longestGapAt = performance.timeOrigin + now;
            }
        } else firstCallbackMs = performance.now() - start;
        previous = now;
        minY = Math.min(minY, window.scrollY);
        maxY = Math.max(maxY, window.scrollY);
        resize();
        if (driveScroll) {
            const radius = Math.min(460, (document.documentElement.scrollHeight - innerHeight) / 2);
            window.scrollTo(0, Math.round((1 - Math.cos(elapsed / 970)) * radius));
        }
    } while (previous - start < 6200);
    visibility();
    removeEventListener('resize', resize);
    document.removeEventListener('visibilitychange', visibility);
    if (observer) {
        tasks.push(...observer.takeRecords());
        observer.disconnect();
    }
    frames.sort((a, b) => a - b);
    const ms = pct => frames.length ? Math.round(frames[Math.floor(frames.length * pct)]) : null;
    return {frames:frames.length, p50:ms(.5), p95:ms(.95), max:ms(.99999),
        firstCallbackMs:Math.round(firstCallbackMs), maxGapEndEpochMs:Math.round(longestGapAt),
        over100:frames.filter(t => t > 100).length, height:document.documentElement.scrollHeight,
        travel:Math.round(maxY - minY), minViewportHeight, viewportResized, pageHidden,
        longTasks:observer ? tasks.length : null,
        longestTask:observer ? Math.round(Math.max(0, ...tasks.map(t => t.duration))) : null};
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
        if (reply.exceptionDetails) {
            const reason = clip ? reply.exceptionDetails.exception?.description?.split('\n', 1)[0] : '';
            throw Error(reason ? `Video test page evaluation failed (${reason})` : 'Page evaluation failed');
        }
        return reply.result.value;
    }
    async function waitForSurface() {
        const ready = process.env.UML_BENCH_WAYLAND_READY;
        if (!ready) return;
        console.log('affinity-waiting-surface');
        const deadline = performance.now() + 30000;
        while (!fs.existsSync(ready)) {
            if (performance.now() >= deadline) throw Error('Android Wayland surface was not ready');
            await sleep(100);
        }
    }
    async function waitForViewport() {
        let view;
        for (let i = 0; i < 16; ++i) {
            view = await evaluate(`(${viewport})()`);
            if (view.height >= minViewportHeight) break;
            await sleep(400);
        }
        console.log('viewport', JSON.stringify(view));
        checkViewport(view, minViewportHeight);
    }
    const gpu = (await rpc('SystemInfo.getInfo')).gpu.featureStatus;
    console.log('compositing', gpu.gpu_compositing, 'raster', gpu.rasterization);
    if (gpu.gpu_compositing !== 'enabled' || !gpu.rasterization.startsWith('enabled')) throw Error('GPU disabled');
    await sleep(1000);
    if (mode.endsWith('webgl')) {
        await rpc('Page.navigate', {url:'file:///usr/local/lib/uml-gpu/webgl.html'}, session);
        for (let i = 0; i < 60; ++i) {
            await sleep(400);
            const result = await evaluate('window.webglResult');
            if (!result) continue;
            console.log('WebGL', JSON.stringify(result));
            for (const api of ['webgl', 'webgl2']) {
                const test = result[api];
                if (!test?.ok || !/adreno/i.test(test.detail) || /swiftshader|llvmpipe|software/i.test(test.detail) ||
                    JSON.stringify(test.pixels) !== '[[0,0,255,255],[0,255,0,255]]') throw Error(`${api} failed`);
                if (angleVulkan && !/vulkan/i.test(test.detail)) {
                    throw Error(`${api} did not use ANGLE Vulkan`);
                }
            }
            await sleep(1200);
            if (!await evaluate(`document.title.startsWith('Mobile Terminal WebGL OK ')`)) throw Error('WebGL context lost');
            return;
        }
        throw Error('WebGL test timed out');
    }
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
    if (clip && !affinityMode) {
        let sample = clip;
        let sha256;
        if (playbackProbe) {
            sample = profile + '/fixture.mp4';
            fs.copyFileSync(clip, sample);
            const hash = require('node:crypto').createHash('sha256');
            for await (const chunk of fs.createReadStream(sample)) hash.update(chunk);
            sha256 = hash.digest('hex');
        }
        fixtureServer = await videoPage(sample);
        await rpc('Media.enable', {}, session);
        await rpc('Page.navigate', {url:`http://127.0.0.1:${fixtureServer.address().port}/`}, session);
        for (let i = 0; i < 50; ++i) {
            await sleep(400);
            if (await evaluate(`document.querySelector('video')?.readyState >= 1`)) break;
        }
        if (playbackProbe) await waitForSurface();
        await waitForViewport();
        const result = await evaluate(`(async () => {
            const video = document.querySelector('video');
            video.muted = true;
            video.pause();
            if (!Number.isFinite(video.duration) || video.duration <= 0) throw Error('Missing duration');
            const seek = t => new Promise((resolve, reject) => {
                video.onseeked = () => resolve(video.currentTime);
                video.onerror = () => reject(Error('Seek failed'));
                video.currentTime = t;
            });
            const middle = await seek(video.duration / 2);
            if (!middle || !video.paused) throw Error('Paused seek failed');
            let coloredPixels = null;
            if (${checkPattern}) {
                // A single diagnostic sample at paused preroll, outside the
                // playback timing. The testsrc2 fixture has multiple colors.
                const canvas = document.createElement('canvas');
                canvas.width = 32;
                canvas.height = 18;
                const ctx = canvas.getContext('2d');
                ctx.drawImage(video, 0, 0, 32, 18);
                const {data} = ctx.getImageData(0, 0, 32, 18);
                let colored = 0;
                for (let i = 0; i < data.length; i += 4) {
                    if (Math.max(data[i], data[i+1], data[i+2]) -
                        Math.min(data[i], data[i+1], data[i+2]) > 32 && data[i+3] === 255) ++colored;
                }
                if (colored < 32) throw Error('No color bars in GPU video frame');
                coloredPixels = colored;
            }
            await seek(0);
            // Seek preroll is included in the cumulative browser counters.
            // Reading all counters from one snapshot avoids a mid-sample frame.
            const readViewport = ${viewport};
            const view = readViewport();
            let minHeight = view.height;
            let viewportResized = false;
            let pageHidden = document.hidden;
            const visibility = () => { pageHidden ||= document.hidden; };
            const resize = () => {
                minHeight = Math.min(minHeight, innerHeight);
                viewportResized ||= innerHeight !== view.height || innerWidth !== view.width ||
                    devicePixelRatio !== view.dpr;
            };
            addEventListener('resize', resize);
            document.addEventListener('visibilitychange', visibility);
            const before = video.getVideoPlaybackQuality();
            const start = performance.now();
            let pendingFrame, callbacks = 0, firstFrame, lastFrame, lastTime, longestGap = 0;
            const presented = (now, frame) => {
                firstFrame ??= frame.presentedFrames;
                lastFrame = frame.presentedFrames;
                if (lastTime !== undefined) longestGap = Math.max(longestGap, now - lastTime);
                lastTime = now;
                ++callbacks;
                pendingFrame = video.requestVideoFrameCallback(presented);
            };
            if (video.requestVideoFrameCallback) pendingFrame = video.requestVideoFrameCallback(presented);
            const done = new Promise((resolve, reject) => {
                video.onended = () => {
                    const end = video.getVideoPlaybackQuality();
                    if (pendingFrame !== undefined) video.cancelVideoFrameCallback(pendingFrame);
                    resize();
                    visibility();
                    removeEventListener('resize', resize);
                    document.removeEventListener('visibilitychange', visibility);
                    resolve({width:video.videoWidth, height:video.videoHeight,
                        middle, playbackMs:Math.round(performance.now()-start), duration:video.duration,
                        playbackFrames:end.totalVideoFrames - before.totalVideoFrames,
                        playbackDropped:end.droppedVideoFrames - before.droppedVideoFrames,
                        frames:end.totalVideoFrames, dropped:end.droppedVideoFrames,
                        coloredPixels, viewport:view, minViewportHeight:minHeight, viewportResized, pageHidden,
                        videoFrameCallbacks:callbacks, videoCompositorFrames:callbacks ? lastFrame - firstFrame + 1 : null,
                        maxVideoCallbackGapMs:callbacks > 1 ? Math.round(longestGap) : null});
                };
                video.onerror = () => reject(Error('Decode failed'));
            });
            await video.play();
            return await done;
        })()`);
        await sleep(800);
        const decoder = media.get('kVideoDecoderName');
        const platform = media.get('kIsPlatformVideoDecoder');
        console.log('video', JSON.stringify(result), 'decoder', decoder, 'platform', platform);
        checkSampleViewport(result, minViewportHeight, 'playback');
        if (!(result.playbackFrames > result.playbackDropped && result.playbackDropped >= 0) ||
            !result.width || !result.height) throw Error('No decoded video during playback');
        if (requireAhb) {
            console.log('UMV1 shared images', report.sharedFrames, 'last stream', report.lastStream, 'fallback', report.fallback);
            if (!report.covers(result.playbackFrames))
                throw Error('UMV1 mode 6 SharedImages not verified');
        }
        if (decoder !== 'MediaCodecVideoDecoder' || String(platform) !== 'true') throw Error('MediaCodec not verified');
        if (playbackProbe) {
            const {processInfo} = await rpc('SystemInfo.getProcessInfo');
            const {arguments:args} = await rpc('Browser.getBrowserCommandLine');
            const {product} = await rpc('Browser.getVersion');
            console.log('affinity', JSON.stringify({mode, product, policy:process.env.UML_CHROMIUM_AFFINITY,
                runnerCpus:processAffinity('self'), browserCpus:browserAffinity(processInfo, args, profile),
                inputs:0, background:{workers:0}, viewport:result.viewport,
                compositing:gpu.gpu_compositing, raster:gpu.rasterization,
                video:{...result, decoder, platform, sha256, sharedImages:report.lastStream}}));
        }
        return;
    }
    if (affinityMode) {
        const policy = process.env.UML_CHROMIUM_AFFINITY || 'auto';
        if (!['auto', 'off'].includes(policy)) throw Error('Use UML_CHROMIUM_AFFINITY=auto or off');
        const initial = processAffinity('self');
        if (!initial) throw Error('Could not read the runner CPU affinity');
        const {processInfo} = await rpc('SystemInfo.getProcessInfo');
        const {product} = await rpc('Browser.getVersion');
        const {arguments:browserArguments} = await rpc('Browser.getBrowserCommandLine');
        const browser = browserAffinity(processInfo, browserArguments, profile);
        if (policy === 'auto' && browser !== '1-3') throw Error('Expected auto browser mask 1-3, got ' + browser);
        if (policy === 'off' && browser !== initial) throw Error('Expected off browser mask ' + initial + ', got ' + browser);
        if (clip) {
            const copy = profile + '/fixture.mp4';
            fs.copyFileSync(clip, copy);
            const hash = require('node:crypto').createHash('sha256');
            for await (const chunk of fs.createReadStream(copy)) hash.update(chunk);
            const digest = hash.digest('hex');
            console.log('fixture', fs.statSync(copy).size, digest);
            media.set('clipHash', digest);
            fixtureServer = await videoPage(copy, true);
            await rpc('Media.enable', {}, session);
        }
        const url = clip ? `http://127.0.0.1:${fixtureServer.address().port}/` :
            'data:text/html,' + encodeURIComponent(affinityFixture());
        await rpc('Page.navigate', {url}, session);
        for (let attempt = 0; attempt < 16 && !await evaluate('!!document.querySelector("button")'); attempt++) await sleep(100);
        await waitForSurface();
        await waitForViewport();
        await evaluate('(' + installAffinityProbe.toString() + ')()');
        const count = 120;
        const width = Number(process.env.UML_BENCH_BACKGROUND_WORKERS ?? 4);
        const report = await withAffinityLoad(width, async () => {
            const position = await evaluate('window.umlAffinity.start()');
            const started = performance.now();
            for (let input = 0; input < count; input++) {
                if (performance.now() - started > 60000) throw Error('Input timing window exceeded one minute');
                await rpc('Input.dispatchMouseEvent', {type:'mousePressed', button:'left', clickCount:1, ...position}, session);
                await rpc('Input.dispatchMouseEvent', {type:'mouseReleased', button:'left', clickCount:1, ...position}, session);
                if (input + 1 < count) await sleep(80);
            }
            return await evaluate('window.umlAffinity.stop(' + count + ')');
        });
        checkSampleViewport(report, minViewportHeight, 'input timing');
        if (report.inputCount !== count || new Set(report.samples.map(sample => sample.input)).size !== count) {
            throw Error('Input event count did not match the sample size');
        }
        if (clip) {
            const video = report.video;
            video.decoder = media.get('kVideoDecoderName');
            video.sha256 = media.get('clipHash');
            video.platform = media.get('kIsPlatformVideoDecoder');
            if (!video.decoder || !video.width || !video.height || !(video.playbackFrames > video.playbackDropped &&
                video.playbackDropped >= 0)) throw Error('Missing decoded video frames or decoder identity');
        }
        console.log('affinity', JSON.stringify({mode, policy, runnerCpus:initial, browserCpus:browser, inputs:count,
            video:report.video,
            product, viewport:report.view, compositing:gpu.gpu_compositing, raster:gpu.rasterization,
            handlerMs:latencyDistribution(report.samples.map(sample => sample.handler)),
            secondRafMs:latencyDistribution(report.samples.map(sample => sample.frame)), frameIntervals:report.frames.length,
            frameIntervalMs:latencyDistribution(report.frames), framesOver33Ms:report.frames.filter(gap => gap > 33.33).length,
            framesOver100Ms:report.frames.filter(gap => gap > 100).length, background:report.background}));
        return;
    }
    if (mode === 'uml-maxprobe') {
        // Local, deterministic scrolling workload to isolate Wayland scanout.
        const html = `<!doctype html><meta charset=utf-8><style>
            body{margin:0}.part{height:72px;background:repeating-linear-gradient(128deg,#4063a4,#129943 10%,#de7e4a 25%)}
            .part:nth-child(odd){background:repeating-linear-gradient(64deg,#f8cf38,#a73ed6 8%,#199af7 25%)}</style>` +
            '<div class=part></div>'.repeat(100);
        await rpc('Page.navigate', {url:'data:text/html,'+encodeURIComponent(html)}, session);
        // Allow time to dismiss an automatically shown Android keyboard.
        console.log('Local test page loaded');
        await sleep(5500);
        await waitForViewport();
        for (const label of ['first', 'steady']) {
            const sample = await evaluate(`(${scroll})()`);
            checkSampleViewport(sample, minViewportHeight, 'scrolling');
            if (!sample.frames || !sample.travel) throw Error('No measurable scroll');
            console.log(label, JSON.stringify(sample));
        }
        return;
    }
    const site = mode.replace(/^uml-/, '');
    const url = site === 'results' ? 'https://cn.bing.com/search?q=Chromium' : `https://${site}.bing.com/`;
    // Keep only renderer timings. Never emit script URLs or document contents.
    await rpc('Performance.enable', {}, session);
    async function durations() {
        const {metrics} = await rpc('Performance.getMetrics', {}, session);
        return Object.fromEntries(metrics.filter(m =>
            ['ScriptDuration', 'TaskDuration', 'LayoutDuration', 'RecalcStyleDuration'].includes(m.name)
        ).map(m => [m.name, m.value]));
    }
    const start = Date.now();
    await rpc('Page.navigate', {url}, session);
    let status;
    for (let i = 0; i < 90; ++i) {
        await sleep(400);
        try {
            status = await evaluate(`({bing: /(^|\\.)bing\\.com$/.test(location.hostname),
                ready:document.readyState === 'complete' && !!document.querySelector('input[type=search],#sb_form_q,textarea[name=q]'),
                width:innerWidth,height:innerHeight,dpr:devicePixelRatio,threads:navigator.hardwareConcurrency,
                ttfb:Math.round(performance.getEntriesByType('navigation')[0]?.responseStart||0)})`);
            if (status.ready) break;
        } catch { /* The old execution context closes on navigation. */ }
    }
    if (!status?.bing || !status.ready) throw Error('Bing search page did not load');
    console.log('load', Date.now() - start, JSON.stringify(status));
    await sleep(site === 'results' ? 6000 : 2200);
    await waitForViewport();
    const useGesture = process.env.UML_BENCH_SCROLL_GESTURE === '1';
    for (let i = 0; i < 3; ++i) {
        const before = await durations();
        let sample;
        if (useGesture) {
            const view = await evaluate(`(${viewport})()`);
            const measure = evaluate(`(${scroll})(false)`);
            const move = distance => rpc('Input.synthesizeScrollGesture', {
                x:Math.floor(view.width * 0.9), y:Math.floor(view.height / 2),
                yDistance:distance, speed:460, gestureSourceType:'mouse', preventFling:true,
            }, session);
            const gestures = (async () => {
                for (const distance of [-920, 920, -920]) await move(distance);
            })();
            [sample] = await Promise.all([measure, gestures]);
        } else sample = await evaluate(`(${scroll})()`);
        const after = await durations();
        for (const [name, value] of Object.entries(after)) {
            if (name in before) sample[name + 'Ms'] = Math.round((value - before[name]) * 1000);
        }
        console.log('scroll', i + 1, JSON.stringify(sample));
        checkSampleViewport(sample, minViewportHeight, 'scrolling');
        if (!sample.travel || !sample.frames) throw Error('No measurable scroll on this Bing page');
        if (useGesture) await evaluate('window.scrollTo({top:0,behavior:"instant"})');
    }
}
run().catch(e => { console.error(e.message); process.exitCode = 1; }).finally(async () => {
    if (child.exitCode === null && !child.signalCode) await rpc('Browser.close').catch(() => {});
    const [code] = await finished;
    fixtureServer?.close();
    if (code !== 0 || report.fallback) process.exitCode = 1;
    fs.rmSync(profile, {recursive:true, force:true, maxRetries:3});
});
