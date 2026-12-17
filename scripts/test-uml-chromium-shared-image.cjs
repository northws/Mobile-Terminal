// Synthetic protocol metadata only. No browser or device is used here.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const SharedImageReport = require('./benchmark-uml-chromium.cjs');
const {checkViewport, checkSampleViewport, benchmarkEnv, videoPage} = SharedImageReport;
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
async function checkVideoPage() {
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
    } finally {
        server?.close();
        await fs.rm(directory, {recursive:true});
    }
}
checkVideoPage().then(() => console.log('Chromium viewport, video fixture and UMV1 mode 6 counters passed'), error => {
    console.error(error);
    process.exitCode = 1;
});
