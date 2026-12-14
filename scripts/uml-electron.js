const { app, BrowserWindow } = require('electron')
app.whenReady().then(() => {
  const window = new BrowserWindow({ width: 760, height: 520, webPreferences: { sandbox: true } })
  const page = `<meta charset="utf-8"><style>body{font:24px sans-serif;background:#182330;color:#def;padding:2em}input{font:inherit}</style>
    <h2>Mobile Terminal · UML Debian</h2><p>Electron ${process.versions.electron} · ${process.arch}</p>
    <label>输入测试 <input autofocus></label>`
  window.loadURL('data:text/html;charset=utf-8,' + encodeURIComponent(page))
})
app.on('window-all-closed', () => app.quit())
