const {app, BrowserWindow} = require('electron');
const path = require('node:path');

let win;
app.whenReady().then(async () => {
    win = new BrowserWindow({width: 850, height: 600, webPreferences: {sandbox: true}});
    await win.loadFile(path.join(__dirname, 'webgl.html'));
    if (win.isDestroyed()) return;
    const status = app.getGPUFeatureStatus();
    const summary = `Electron ${process.versions.electron} · GPU compositing ${status.gpu_compositing}` +
        ` · rasterization ${status.rasterization}`;
    await win.webContents.executeJavaScript(`document.body.append(${JSON.stringify(summary)})`);
});
app.on('window-all-closed', () => app.quit());
