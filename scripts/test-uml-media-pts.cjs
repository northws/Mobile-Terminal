// Host: node test-uml-media-pts.cjs --generate sample.json (FFmpeg + x264).
// Guest: /usr/local/lib/uml-webgpu/node test-uml-media-pts.cjs sample.json
'use strict';
const assert = require('node:assert/strict');
const crypto = require('node:crypto');
const fs = require('node:fs');
const net = require('node:net');
const {execFileSync} = require('node:child_process');
const w = 352, h = 288, fps = 24, frameSize = w * h * 3 / 2;
const hash = () => crypto.createHash('sha256');
function generate(path) {
    const ffmpeg = (args, input) => execFileSync('ffmpeg', ['-loglevel', 'error', ...args, 'pipe:1'],
        {input, maxBuffer: 8 << 20});
    const mp4 = ffmpeg(['-f', 'lavfi', '-i', `testsrc2=size=${w}x${h}:rate=${fps}`, '-frames:v', `${fps}`,
        '-c:v', 'libx264', '-threads', '1', '-bf', '2', '-x264-params', 'aud=1:b-adapt=0',
        '-movflags', 'frag_keyframe+empty_moov', '-f', 'mp4']);
    const pts = execFileSync('ffprobe', ['-v', 'error', '-select_streams', 'v', '-show_entries',
        'packet=pts_time', '-of', 'csv=p=0', 'pipe:0'], {input:mp4}).toString().trim().split(/\s+/)
        .map(x => Math.round(Number(x) * 1e6));
    const bytes = ffmpeg(['-i', 'pipe:0', '-c:v', 'copy', '-bsf:v', 'h264_mp4toannexb', '-f', 'h264'], mp4);
    const raw = ffmpeg(['-i', 'pipe:0', '-pix_fmt', 'yuv420p', '-f', 'rawvideo'], mp4);
    assert.equal(raw.length, fps * frameSize);
    const markers = [...bytes.toString('latin1').matchAll(/\x00\x00\x00?\x01\x09/g)].map(m => m.index);
    assert.equal(markers.length, fps);
    markers[0] = 0;
    const packets = markers.map((offset, i) => bytes.subarray(offset, markers[i + 1]).toString('base64'));
    const digest = hash().update(raw).digest('hex');
    validate({pts, packets, digest});
    fs.writeFileSync(path, JSON.stringify({pts, packets, digest}), {flag:'wx'});
    console.log('FFmpeg reference', digest);
}
function validate({pts, packets, digest}) {
    assert.match(digest, /^[a-f0-9]{64}$/);
    assert.equal(packets.length, fps);
    assert.equal(pts.length, fps);
    assert(pts.every(Number.isSafeInteger) && pts.some((t, i) => t < pts[i - 1]), 'expected reordered PTS');
}
async function check(path) {
    const data = JSON.parse(fs.readFileSync(path));
    validate(data);
    const {pts, packets, digest} = data;
    const order = [...pts].sort((a, b) => a - b);
    const pixels = hash();
    const socket = net.createConnection(4052, '10.0.2.2');
    socket.setTimeout(15000, () => socket.destroy(Error('MediaCodec timeout')));
    const chunks = socket[Symbol.asyncIterator]();
    let tail = Buffer.alloc(0), frames = 0;
    async function read(n) {
        const result = Buffer.alloc(n);
        for (let offset = 0; offset < n;) {
            if (!tail.length) {
                const {done, value} = await chunks.next();
                assert(!done, 'truncated UMV1 stream');
                tail = value;
            }
            const count = tail.copy(result, offset);
            tail = tail.subarray(count);
            offset += count;
        }
        return result;
    }
    try {
        const header = Buffer.alloc(24);
        [0x554d5631, 4, w, h, fps, 1000000].forEach((v, i) => header.writeUInt32BE(v, i * 4));
        socket.write(header);
        const length = (await read(4)).readUInt32BE();
        assert(length && length <= 256);
        console.log('MediaCodec', (await read(length)).toString('ascii'));
        for (let i = 0; i <= packets.length; i++) {
            if (i === packets.length) socket.write(Buffer.alloc(4)); // EOS drains delayed frames.
            else {
                const packet = Buffer.from(packets[i], 'base64');
                assert(packet.length && packet.length <= 4 * 1024 * 1024);
                const prefix = Buffer.alloc(12);
                prefix.writeUInt32BE(packet.length);
                prefix.writeBigInt64BE(BigInt(pts[i]), 4);
                socket.write(Buffer.concat([prefix, packet]));
            }
            for (;;) {
                const size = (await read(4)).readUInt32BE();
                if (!size) break;
                assert.equal(size, frameSize);
                assert.equal(Number((await read(8)).readBigInt64BE()), order[frames++]);
                pixels.update(await read(size));
            }
        }
        assert.equal(frames, fps);
        assert.equal(pixels.digest('hex'), digest);
        console.log('PTS and I420 verified', frames, digest);
    } finally { socket.destroy(); }
}
if (process.argv[2] === '--generate') generate(process.argv[3]);
else check(process.argv[2]).catch(e => { console.error(e); process.exitCode = 1; });
