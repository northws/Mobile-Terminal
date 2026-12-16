// Standalone viewer for stock Chromium. Only the selected file is opened,
// by the unprivileged launcher. No upload endpoint or filesystem serving.
'use strict';
const {spawn} = require('node:child_process');
const {randomBytes} = require('node:crypto');
const fs = require('node:fs');
const http = require('node:http');
const path = require('node:path');

const direct = process.env.UML_VIDEO_OUTPUT === 'ahb';
const [width, height, fps, file, ...args] = process.argv.slice(2);
if (!file || !args.length || ![width, height, fps].every(x => /^[1-9][0-9]{0,3}$/.test(x)) ||
    width < 64 || width > 1920 || height < 64 || height > 1080 || ((width | height) & 1) || fps > 60) {
    throw Error('Expected WIDTH HEIGHT FPS FILE (even dimensions, progressive Annex B AVC)');
}
if (!fs.statSync(file).isFile()) throw Error('Expected a regular AVC file');
const page = fs.readFileSync(path.join(__dirname, 'video.html'), 'utf8');
const token = '/' + randomBytes(24).toString('hex') + '/';
let browser, decoder, host, started = false;
const server = http.createServer((req, res) => {
    res.setHeader('Cache-Control', 'no-store');
    res.setHeader('Referrer-Policy', 'no-referrer');
    res.setHeader('Cross-Origin-Resource-Policy', 'same-origin');
    res.setHeader('X-Content-Type-Options', 'nosniff');
    res.setHeader('Content-Security-Policy', "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'");
    if (req.method !== 'GET' || req.headers.host !== host ||
        (req.headers.origin && req.headers.origin !== `http://${host}`)) {
        res.writeHead(403).end();
    } else if (req.url === token) {
        res.writeHead(200, {'Content-Type': 'text/html; charset=utf-8'});
        res.end(page.replace('WIDTH, HEIGHT, FPS', [width, height, fps].join(',')).replace('/*AHB*/false', String(direct)));
    } else if (!started && req.url === token + 'frames' && req.headers['sec-fetch-site'] === 'same-origin') {
        started = true;
        const input = fs.openSync(file, 'r');
        try {
            decoder = spawn('/usr/local/bin/uml-media', [direct ? 'play-ahb' : 'decode', width, height, fps],
                {stdio: [input, 'pipe', 'inherit']});
        } finally { fs.closeSync(input); }
        res.writeHead(200, {'Content-Type': 'application/octet-stream'});
        // Do not translate a truncated stream or a codec failure into clean EOF.
        if (direct) {
            // In direct mode only two counters reach Chromium after EOS.
            res.flushHeaders();
        }
        decoder.stdout.pipe(res, {end:false});
        decoder.stdout.once('error', () => res.destroy());
        decoder.once('close', code => code === 0 ? res.end() : res.destroy());
        decoder.once('error', () => res.destroy());
        res.once('close', () => { if (decoder.exitCode === null) decoder.kill(); });
    } else {
        res.writeHead(404).end();
    }
});
server.listen(0, '127.0.0.1', () => {
    host = `127.0.0.1:${server.address().port}`;
    const dir = fs.mkdtempSync('/tmp/uml-video.');
    browser = spawn('chromium', [...args, `--user-data-dir=${dir}`, `--app=http://${host}${token}`], {stdio:'inherit'});
    browser.once('error', () => { process.exitCode = 1; });
    browser.once('close', code => {
        if (decoder?.exitCode === null) decoder.kill();
        server.close();
        server.closeAllConnections();
        fs.rmSync(dir, {recursive:true, force:true, maxRetries:3});
        if (code !== 0 || !started) process.exitCode = 1;
    });
});
