// Electron 45, in-process Viz and native Wayland. Let queued display work
// run before Electron joins wayland-fd. Opt-in because before-quit can fire
// twice. Never force an exit, close a window or bypass a save prompt.
if (process.type === 'browser' && process.env.UML_ANGLE_WAYLAND) {
    // Node preloads run before Electron registers its built-in modules.
    setImmediate(() => {
        const {app, BrowserWindow} = require('electron');
        let pending = false;
        const drain = event => {
            if (BrowserWindow.getAllWindows().length || event.defaultPrevented) return;
            event.preventDefault();
            if (pending) return;
            pending = true;
            setTimeout(() => {
                app.removeListener('before-quit', drain);
                if (!BrowserWindow.getAllWindows().length) app.quit();
            }, 700);
        };
        app.on('before-quit', drain);
    });
}
