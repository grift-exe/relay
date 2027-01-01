// Nothing in the header overlaps or falls off, at any window width.
const {app,BrowserWindow,net}=require('electron'),fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict')
const dir=fs.mkdtempSync(path.join(require('node:os').tmpdir(),'relay-header-'));app.setPath('userData',dir);app.setPath('downloads',dir)
net.fetch=async()=>{throw Error('offline')}
require('../desktop/index')
app.whenReady().then(async()=>{try{
 const w=BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,x)=>r(x)))
 await new Promise(r=>w.webContents.once('did-finish-load',r))
 const js=s=>w.webContents.executeJavaScript(s,true),wait=n=>new Promise(r=>setTimeout(r,n))
 await js("localStorage.relaySetupComplete='1'");await wait(1200);await js("modal.open&&modal.close();go('TorBox')")
 w.setMinimumSize(300,300);const bad=[]
 for(let width=600;width<=1680;width+=12){
  w.setContentSize(width,700);await wait(30)
  const found=await js(`(()=>{const h=document.querySelector('header'),box=h.getBoundingClientRect(),parts=[...h.querySelectorAll('strong,nav button,#search,#settings')].map(e=>({n:e.id||e.textContent.trim(),r:e.getBoundingClientRect()})),out=[]
   parts.forEach((a,i)=>{const nav=box.height>95;if(a.r.right>box.right+1&&!nav)out.push(a.n+' off the edge');parts.slice(i+1).forEach(b=>{if(a.r.left<b.r.right-1&&b.r.left<a.r.right-1&&a.r.top<b.r.bottom-1&&b.r.top<a.r.bottom-1)out.push(a.n+' over '+b.n)})})
   return {w:innerWidth,rows:box.height>95?2:1,out}})()`)
  if(found.out.length)bad.push(found.w+': '+found.out.join(', '))
  if(process.env.PICTURES&&[1104,1200,1248].includes(width)){await wait(150);fs.writeFileSync(path.join(process.env.PICTURES,'head-'+width+'.png'),(await w.webContents.capturePage({x:0,y:0,width:found.w,height:130})).toPNG())}
 }
 assert.deepEqual(bad,[]);console.log('Header passed');app.exit(0)
}catch(e){console.log(e);app.exit(1)}})
