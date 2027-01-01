// Every dropdown opens inside the page at its full size, whatever the screen's scale.
const {app,BrowserWindow,net}=require('electron'),fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict')
app.commandLine.appendSwitch('force-device-scale-factor',process.env.SCALE||'1.6')
const dir=fs.mkdtempSync(path.join(require('node:os').tmpdir(),'relay-select-'));app.setPath('userData',dir);app.setPath('downloads',dir)
net.fetch=async()=>{throw Error('offline')}
require('../desktop/index')
app.whenReady().then(async()=>{try{
 const w=BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,x)=>r(x)))
 await new Promise(r=>w.webContents.once('did-finish-load',r));w.setContentSize(980,680)
 const js=s=>w.webContents.executeJavaScript(s,true),wait=n=>new Promise(r=>setTimeout(r,n))
 await js("localStorage.relaySetupComplete='1'");await wait(1200);await js('modal.open&&modal.close()')
 const click=async p=>{for(const type of ['mouseDown','mouseUp'])w.webContents.sendInputEvent({type,x:Math.round(p.x),y:Math.round(p.y),button:'left',clickCount:1});await wait(350)}
 const mid=q=>js("(()=>{const r=document.querySelector('"+q+"').getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,w:r.width,h:r.height,b:r.bottom,r:r.right}})()")
 await js("go('Discover')");await wait(500)
 await click(await mid('#sortMode'))
 assert(await js("document.querySelector('#sortMode').matches(':open')&&document.documentElement.scrollWidth<=innerWidth"))
 assert.deepEqual(await js("[...document.querySelectorAll('select')].filter(s=>getComputedStyle(s).appearance!=='base-select').map(s=>s.id)"),[],'no system menus on Discover')
 if(process.env.PICTURES)fs.writeFileSync(path.join(process.env.PICTURES,'select-sort.png'),(await w.webContents.capturePage()).toPNG())
 await js("go('Deck')");await wait(400);assert.equal(await js("getComputedStyle($('#deckHost')).appearance"),'base-select')
 console.log('Dropdowns passed');app.exit(0)
}catch(e){console.log(e);app.exit(1)}})
