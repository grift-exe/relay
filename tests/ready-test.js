// A finished TorBox fetch never opens the install window by itself. It leaves a button to press, on every page.
const {app,BrowserWindow,net}=require('electron'),fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict')
const dir=fs.mkdtempSync(path.join(require('node:os').tmpdir(),'relay-ready-'));app.setPath('userData',dir);app.setPath('downloads',dir)
net.fetch=async()=>{throw Error('offline')}
require('../desktop/index')
app.whenReady().then(async()=>{try{
 const {ipcMain}=require('electron')
 const w=BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,x)=>r(x)))
 await new Promise(r=>w.webContents.once('did-finish-load',r))
 const js=s=>w.webContents.executeJavaScript(s,true),wait=n=>new Promise(r=>setTimeout(r,n)),calls=[]
 let status='fetching',answer
 const grab=()=>({id:'g1',game:{k:'k',title:'Hollow Coast'},ids:['1'],status,progress:.5,count:1,at:0,tried:[],auto:true,started:Date.now()+1e6,...(status==='ready'?{install:{web:'1',file:'0',name:'Hollow.pkg'}}:{})})
 ipcMain.removeHandler('relay');ipcMain.handle('relay',(_,name,...args)=>{calls.push([name,...args]);return name==='grabs'?{grabs:[grab()],dead:[]}:name==='list'?[]:name==='stream'?new Promise(r=>{answer=()=>r(false)}):name==='cloud'?{connected:true,items:[]}:name==='catalogs'?{catalogs:[]}:null})
 await js("localStorage.relaySetupComplete='1'");await wait(1500);await js("modal.open&&modal.close();go('Discover')");await wait(1500)
 assert.equal(await js("document.querySelectorAll('[data-a=grabInstall]').length"),0)
 status='ready';await wait(4000)
 assert.equal(await js("modal.open||promptDialog.open"),false,'no window opens');assert(!calls.some(c=>['stream','grabArchive'].includes(c[0])),'nothing starts')
 assert.equal(await js("$('#dock [data-a=grabInstall]').textContent"),'Install on PS5');assert.equal(await js("getComputedStyle($('#dock [data-a=grabInstall]')).animationName"),'none')
 assert.equal(await js("getComputedStyle($('#dock [data-a=grabInstall]'),'::after').animationName"),'readyLine')
 // The animation runs on, not restarted by each refresh.
 await js("window.mark=$('#dock [data-a=grabInstall]')");await wait(2500);assert(await js("mark.isConnected"))
 if(process.env.PICTURES)fs.writeFileSync(path.join(process.env.PICTURES,'ready-dock.png'),(await w.webContents.capturePage()).toPNG())
 const button="$('#dock [data-a=grabInstall]')"
 if(process.env.PICTURES){const r=await js("(()=>{const r="+button+".getBoundingClientRect();return {x:Math.floor(r.x)-6,y:Math.floor(r.y)-6,width:Math.ceil(r.width)+12,height:Math.ceil(r.height)+12}})()");global.box=r;for(let n=0;n<4;n++){await js("document.getAnimations().forEach(a=>{a.pause();a.currentTime="+(n*220+60)+"})");await wait(60);fs.writeFileSync(path.join(process.env.PICTURES,'run-'+n+'.png'),(await w.webContents.capturePage(r)).toPNG())}await js("document.getAnimations().forEach(a=>a.play())")}
 await js(button+".click()");assert.deepEqual(await js("["+button+".textContent,"+button+".disabled]"),['Checking package',true],'the click answers at once')
 // It keeps saying so through refreshes, and a second click cannot start another check.
 await wait(2500);assert.deepEqual(await js("["+button+".textContent,"+button+".disabled]"),['Checking package',true]);await js(button+".click()")
 if(process.env.PICTURES)fs.writeFileSync(path.join(process.env.PICTURES,'run-4.png'),(await w.webContents.capturePage(global.box)).toPNG())
 answer();await wait(1500);assert.equal(await js(button+".textContent"),'Install on PS5')
 assert.deepEqual(calls.filter(c=>c[0]==='stream').map(c=>c.slice(1,4)),[['1','0','Hollow.pkg']],'one click asks to install')
 assert(await js("!$('#dock [data-a=grabInstall]').disabled"),'can be pressed again after cancelling')
 console.log('Ready button passed');app.exit(0)
}catch(e){console.log(e);app.exit(1)}})
