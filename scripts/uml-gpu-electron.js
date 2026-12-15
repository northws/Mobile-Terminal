const {app, BrowserWindow} = require('electron');
const path = require('node:path');

let win;
app.whenReady().then(async () => {
    win = new BrowserWindow({width: 850, height: 600, webPreferences: {sandbox: true}});
    if (process.env.UML_ANGLE_WAYLAND) {
        // Unmap the demo while Ozone can still dispatch buffer releases.
        win.once('close', event => {
            event.preventDefault();
            win.hide();
            setTimeout(() => { if (!win.isDestroyed()) win.close(); }, 350);
        });
        // Electron 45 can join wayland-fd while it waits for the UI thread
        // after quit. Only this stateless WebGL probe bypasses that final
        // native teardown, after the normal window and app quit events.
        app.once('quit', (_event, code) => {
            if (!code && win.isDestroyed() && typeof process.reallyExit === 'function') {
                process.reallyExit(0);
            }
        });
    }
    await win.loadFile(path.join(__dirname, 'webgl.html'));
    if (win.isDestroyed()) return;
    const status = app.getGPUFeatureStatus();
    const summary = `Electron ${process.versions.electron} · GPU compositing ${status.gpu_compositing}` +
        ` · rasterization ${status.rasterization}`;
    await win.webContents.executeJavaScript(`document.body.append(${JSON.stringify(summary)})`);
});
app.on('window-all-closed', () => {
    if (process.env.UML_ANGLE_WAYLAND) setTimeout(() => app.quit(), 500);
    else app.quit();
});
