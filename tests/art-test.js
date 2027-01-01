const {app,BrowserWindow,net}=require('electron'),fs=require('fs'),assert=require('assert/strict')
const dir=fs.mkdtempSync('/tmp/relay-artwork-')
app.setPath('userData',dir)
net.fetch=async()=>Response.json({catalogs:[],consoles:[]})
require('../desktop/index')
app.whenReady().then(async()=>{
 try{
 const w=BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,x)=>r(x)))
 const js=s=>w.webContents.executeJavaScript(s).catch(e=>{console.error(s);throw e})
 w.webContents.on('console-message',e=>e.level==='error'&&console.error(e.message))
 await new Promise(r=>w.webContents.once('did-finish-load',r))
 await js("localStorage.relaySetupComplete='1'")
 await new Promise(r=>setTimeout(r,1400))
 await js('modal.open&&modal.close()')
 for(const width of [900,1340]){
 w.setSize(width,800)
 for(const tab of ['Library','Ready','Downloads','TorBox']){
 await js("go('"+tab+"')")
 await new Promise(r=>setTimeout(r,300))
 if(tab==='TorBox')await js("torConnected=true;render();cloudState='loaded';drawCloud()")
 const panel=['Library','Ready'].includes(tab)
 const art=await js("getComputedStyle($('"+(panel?'.runnerPanel':'.emptyQueue')+"'),'::after').backgroundImage")
 assert.match(art,/relay-runners-hero/)
 assert(await js('document.documentElement.scrollWidth<=innerWidth'))
 await new Promise(r=>setTimeout(r,120))
 fs.writeFileSync(dir+'/'+tab+width+'.png',(await w.webContents.capturePage()).toPNG())
 }
 }
 console.log('Artwork passed',dir)
 app.exit(0)
 }catch(e){console.error(e);app.exit(1)}
})
