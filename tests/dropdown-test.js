const {app,BrowserWindow,net}=require('electron')
const fs=require('fs'),assert=require('assert/strict')
app.setPath('userData',fs.mkdtempSync('/tmp/relay-spacing-'))
net.fetch=async url=>Response.json(url.endsWith('/mdns')?[]:url.endsWith('/consoles')?{consoles:[{name:'Living room',host:'192.0.2.100'}]}:{catalogs:[]})
require('../desktop/index')
app.whenReady().then(async()=>{
 try{
 const w=(BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,x)=>r(x)))),js=s=>w.webContents.executeJavaScript(s)
 await new Promise(r=>w.webContents.once('did-finish-load',r))
 for(const width of [900,1340]){
 w.setSize(width,720)
 for(const [tab,sel] of [['Discover','#genre'],['Deck','#deckHost']]){
 await js("go('"+tab+"')")
 await new Promise(r=>setTimeout(r,350))
 const rect=await js("(()=>{const el=$('"+sel+"'),r=el.getBoundingClientRect();return [r.x,r.y,r.width,getComputedStyle(el).paddingRight,document.documentElement.scrollWidth<=innerWidth]})()")
 assert.equal(rect[3],'46px');assert(rect[4])
 const image=await w.webContents.capturePage({x:Math.floor(rect[0])-5,y:Math.floor(rect[1])-5,width:tab==='Discover'?320:Math.ceil(rect[2])+10,height:56})
 fs.writeFileSync('/tmp/relay-'+tab+width+'.png',image.toPNG())
 }
 }
 app.exit(0)
 }catch(e){console.error(e);app.exit(1)}
})
