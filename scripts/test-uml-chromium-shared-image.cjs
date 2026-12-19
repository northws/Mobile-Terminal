// Synthetic protocol metadata only. No browser or device is used here.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const SharedImageReport = require('./benchmark-uml-chromium.cjs');
const {checkViewport, checkSampleViewport, benchmarkEnv, videoPage, browserAffinity} = SharedImageReport;
const {latencyDistribution, withAffinityLoad} = SharedImageReport;
assert.deepEqual(latencyDistribution([2, 1, 3, -0.1]), {p50:1, p95:3, p99:3, max:3});
for (const invalid of [[], [NaN], [-1]]) assert.throws(() => latencyDistribution(invalid), /Invalid browser clock/);
for (const override of ['0', '1']) {
    const env = Object.freeze({UML_MEDIACODEC_AHB:override, PATH:'test'});
    assert.deepEqual(benchmarkEnv('uml-default-video', env), {PATH:'test', UML_MEDIACODEC_STATS:'1'});
    assert.equal(benchmarkEnv('uml-video', env).UML_MEDIACODEC_AHB, '0');
    assert.equal(benchmarkEnv('uml-ahb-video', env).UML_MEDIACODEC_AHB, '1');
    assert.equal(benchmarkEnv('uml-maxprobe', env), env);
}
const sample = {minViewportHeight:695, viewportResized:false, pageHidden:false};
assert.doesNotThrow(() => checkSampleViewport(sample, 680, 'scrolling'));
assert.throws(() => checkSampleViewport({...sample, viewportResized:true}, 680, 'scrolling'), /Viewport changed/);
assert.throws(() => checkSampleViewport({...sample, pageHidden:true}, 680, 'playback'), /hidden/);
assert.throws(() => checkSampleViewport({...sample, minViewportHeight:404}, 680, 'scrolling'), /viewport height/);
assert.doesNotThrow(() => checkViewport({height:695}, 680));
assert.throws(() => checkViewport({height:321}, 680), /viewport height/);
assert.throws(() => checkViewport({}, 680), /viewport height/);
assert.throws(() => checkViewport({height:695}, NaN), /viewport height/);
const profile = '/tmp/uml-browser.test';
const chromiumArgs = ['--user-data-dir=/home/desktop/chromium', '--ozone-platform=wayland',
    '--remote-debugging-pipe', '--user-data-dir=' + profile];
const browser = {type:'browser', id:107};
const renderer = {type:'renderer', id:205};
const proc = {readFileSync:(file, encoding) => {
    assert.equal(file, '/proc/107/status');
    assert.equal(encoding, 'utf8');
    return 'Tgid:\t107\nPid:\t107\nCpus_allowed_list:\t1-3\n';
}};
assert.equal(browserAffinity([renderer, browser], chromiumArgs, profile, proc), '1-3');
assert.throws(() => browserAffinity([renderer], chromiumArgs, profile, proc), /one Chromium browser/);
assert.throws(() => browserAffinity([browser, {...browser, id:108}], chromiumArgs, profile, proc), /one Chromium browser/);
assert.throws(() => browserAffinity([{...browser, id:'107/..'}], chromiumArgs, profile, proc), /one Chromium browser/);
assert.throws(() => browserAffinity([browser], [...chromiumArgs, '--user-data-dir=/tmp/other'], profile, proc), /private Wayland/);
assert.throws(() => browserAffinity([browser], chromiumArgs.filter(arg => arg !== '--ozone-platform=wayland'), profile, proc), /private Wayland/);
assert.throws(() => browserAffinity([browser], chromiumArgs, profile, {
    readFileSync:() => 'Tgid:\t106\nPid:\t107\nCpus_allowed_list:\t0-5\n',
}), /DevTools browser affinity/);
const complete = 'UML-MediaCodec mode=6 frames=96 shared=96 pixel_bytes=0';
const run = new SharedImageReport();
run.add('unrelated output');
assert(!run.covers(1));
run.add(complete);
assert(run.covers(92));
assert(!run.covers(97));
assert(!run.covers(0));
run.add('UML-MediaCodec mode=6 frames=2 shared=2 pixel_bytes=0');
assert.equal(run.sharedFrames, 98);
// Previous streams (including preroll during a seek) cannot cover playback.
assert(!run.covers(92));
assert(run.covers(2));
run.add(complete);
assert(run.covers(92));
for (const line of [
    'UML-MediaCodec AHB unavailable',
    'UML-MediaCodec AHB import failed',
    'UML-MediaCodec mode=4 frames=96 shared=0 pixel_bytes=132710400',
    'UML-MediaCodec mode=6 frames=96 shared=95 pixel_bytes=0',
    'UML-MediaCodec mode=6 frames=96 shared=96 pixel_bytes=4',
    'UML-MediaCodec mode=6 frames=96',
]) {
    const report = new SharedImageReport();
    report.add(complete);
    report.add(line);
    report.add(complete);
    assert(!report.covers(92), line);
}
// Exercise the same fragment splitter and rolling queue as the device page.
// A small fake quota rejects attempts to append a whole 20-second clip twice.
async function checkFragments() {
    const html = await fs.readFile(path.join(__dirname, '../graphics/video-queue.html'), 'utf8');
    const script = html.split('<script>')[1].split('</script>')[0];
    const box = type => Buffer.concat([Buffer.from([0,0,0,8]), Buffer.from(type)]);
    const bytes = Buffer.concat([box('ftyp'), box('moov'),
        ...Array.from({length:10}, () => [box('moof'), box('mdat')]).flat(), box('mfra')]);
    const data = Uint8Array.from(bytes).buffer;
    const video = {currentTime:0};
    const offsets = [];
    let opened, end = 0, first = 0, appends = 0, finished = false;
    const buffer = {
        get buffered() { return {length:1, end:() => end}; },
        set timestampOffset(t) { offsets.push(t); },
        appendBuffer(chunk) {
            const type = Buffer.from(chunk).toString('ascii', 4, 8);
            assert.equal(chunk.byteLength, 16);
            assert.equal(type, appends++ ? 'moof' : 'ftyp');
            if (type === 'moof') end += 2;
            assert(end - first <= 16, 'unbounded SourceBuffer');
            queueMicrotask(this.onupdateend);
        },
        remove(zero, until) {
            assert.equal(zero, 0);
            assert(until > first && until <= video.currentTime - 2);
            first = until;
            queueMicrotask(this.onupdateend);
        }
    };
    class MediaSource {
        readyState = 'open';
        set onsourceopen(callback) { opened = callback; }
        addSourceBuffer() { return buffer; }
        endOfStream() { this.readyState = 'ended'; finished = true; }
    }
    const context = {MediaSource, URLSearchParams, location:{search:'?mse'},
        URL:{createObjectURL() { queueMicrotask(opened); return 'blob:test'; }},
        fetch:async () => ({ok:true, arrayBuffer:async () => data}),
        document:{hidden:false, querySelector:() => video}, console:{log() {}}};
    const api = require('node:vm').runInNewContext(script.slice(0, script.indexOf('run().catch(')) +
        '({attachFragments, splitFragment})', context);
    assert.throws(() => api.splitFragment(new ArrayBuffer(8)), /invalid MP4/);
    assert.throws(() => api.splitFragment(data.slice(0, 16)), /missing media/);
    await api.attachFragments();
    assert.equal(end, 8);
    for (video.currentTime = 1; video.currentTime <= 60; ++video.currentTime) {
        await Promise.all([video.ontimeupdate(), video.ontimeupdate()]);
    }
    assert.deepEqual(offsets, [0, 20, 40]);
    assert.equal(appends, 31);
    assert.equal(end, 60);
    assert(finished);
}
async function checkVideoPage() {
    await assert.rejects(withAffinityLoad(9, () => ({})), /integer from 0 to 8/);
    const idle = await withAffinityLoad(0, () => ({inputs:120}));
    assert.equal(idle.inputs, 120);
    assert.equal(idle.background.iterationsPerSecond, 0);
    await checkFragments();
    const directory = await fs.mkdtemp(path.join(os.tmpdir(), 'uml-video-test-'));
    let server;
    try {
        const file = path.join(directory, 'sample.mp4');
        await fs.writeFile(file, '01234567');
        server = await videoPage(file);
        assert.equal(server.address().address, '127.0.0.1');
        const origin = `http://127.0.0.1:${server.address().port}`;
        assert.match(await (await fetch(origin)).text(), /<video .*src="\/sample.mp4"/);
        const partial = await fetch(`${origin}/sample.mp4`, {headers:{Range:'bytes=2-5'}});
        assert.equal(partial.status, 206);
        assert.equal(partial.headers.get('content-range'), 'bytes 2-5/8');
        assert.equal(await partial.text(), '2345');
        const invalid = await fetch(`${origin}/sample.mp4`, {headers:{Range:'bytes=8-'}});
        assert.equal(invalid.status, 416);
        const head = await fetch(`${origin}/sample.mp4`, {method:'HEAD'});
        assert.equal(head.headers.get('content-length'), '8');
        server.close();
        server = await videoPage(file, true);
        const fixture = await (await fetch(`http://127.0.0.1:${server.address().port}/`)).text();
        assert.ok(fixture.includes('<title>Chromium input timing</title>'));
        assert.ok(fixture.includes('<button>Chromium input timing</button>'));
        assert.ok(fixture.includes('<video muted playsinline preload="auto" src="/sample.mp4"'));
    } finally {
        server?.close();
        await fs.rm(directory, {recursive:true});
    }
}
checkVideoPage().then(() => console.log('Chromium viewport, video fixture and UMV1 mode 6 counters passed'), error => {
    console.error(error);
    process.exitCode = 1;
});
