// Run the preload without a GUI. Drive window creation and quit events in
// a deterministic order, including a veto and a window reopened mid-delay.
const assert = require('node:assert/strict');
const {EventEmitter} = require('node:events');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const source = fs.readFileSync(path.join(__dirname, 'uml-electron-drain.cjs'), 'utf8');

function fixture(type = 'browser', wayland = true) {
    const app = new EventEmitter();
    let windows = 0;
    let calls = 0;
    const callbacks = [];
    const BrowserWindow = {getAllWindows: () => Array(windows)};
    app.quit = () => { calls++; };
    vm.runInNewContext(source, {
        process: {type, env: {UML_ANGLE_WAYLAND: wayland ? '1' : undefined}},
        require: name => { assert.equal(name, 'electron'); return {app, BrowserWindow}; },
        setImmediate: fn => fn(),
        setTimeout: (fn, ms) => { assert.equal(ms, 700); callbacks.push(fn); },
    });
    return {
        quit(count, veto = false) {
            windows = count;
            let prevented = false;
            app.emit('before-quit', {defaultPrevented: veto, preventDefault() { prevented = true; }});
            return prevented;
        },
        drain(count) {
            windows = count;
            while (callbacks.length) callbacks.shift()();
            return calls;
        },
    };
}
assert.equal(fixture('renderer').quit(0), false);
assert.equal(fixture('browser', false).quit(0), false);
const normal = fixture();
assert.equal(normal.quit(1), false);
assert.equal(normal.quit(0, true), false);
assert.equal(normal.drain(0), 0);
assert.equal(normal.quit(0), true);
assert.equal(normal.quit(0), true);
assert.equal(normal.drain(0), 1);
assert.equal(normal.quit(0), false);
const reopened = fixture();
assert.equal(reopened.quit(0), true);
assert.equal(reopened.drain(1), 0);
console.log('Electron quit delay, veto, duplicate requests and reopened windows passed');
