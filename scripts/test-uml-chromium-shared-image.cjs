// Synthetic protocol metadata only. No browser or device is used here.
'use strict';
const assert = require('node:assert/strict');
const SharedImageReport = require('./benchmark-uml-chromium.cjs');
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
console.log('Chromium UMV1 mode 6 counters and fallback checks passed');
