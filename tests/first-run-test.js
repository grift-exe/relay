// First-run setup opens once, however it is closed, and stays away after a real quit and reopen.
const {app,BrowserWindow,net}=require('electron'),fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict'),{spawnSync}=require('node:child_process')
const step=process.env.FIRST_RUN_STEP
if(!step){
 const dir=fs.mkdtempSync(path.join(require('node:os').tmpdir(),'relay-first-'))
 for(const s of ['fresh','again','existing']){
  const r=spawnSync(process.execPath,process.argv.slice(1),{env:{...process.env,FIRST_RUN_STEP:s,FIRST_RUN_DIR:dir},encoding:'utf8',timeout:20000})
  if(!r.stdout.includes('step '+s+' ok')){console.log('AssertionError at '+s,r.stdout,r.stderr.slice(-1500));process.exit(1)}
 }
 fs.rmSync(dir,{recursive:true,force:true});console.log('First run passed');process.exit(0)
}
app.setPath('userData',process.env.FIRST_RUN_DIR);app.setPath('downloads',process.env.FIRST_RUN_DIR)
process.env.RELAY_ENGINE_EXTERNAL='1'  // no engine can answer here, and waiting for one takes 20 s
net.fetch=async()=>{throw Error('offline')}
require('../desktop/index')
app.whenReady().then(async()=>{try{
 const w=BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,x)=>r(x)))
 const loaded=()=>new Promise(r=>w.webContents.once('did-finish-load',r))
 await loaded()
 const js=s=>w.webContents.executeJavaScript(s,true),wait=n=>new Promise(r=>setTimeout(r,n)),open=()=>js("modal.open&&!!document.querySelector('#onboard')")
 await wait(1800)
 if(step==='fresh'){assert(await open(),'opens on a first run');await js("modal.querySelector('[data-a=close]').click()");assert.equal(await open(),false)}
 if(step==='again')assert.equal(await open(),false,'closed with the × and does not come back')
 if(step==='existing'){await js("delete localStorage.relaySetupComplete;localStorage.addr='192.0.2.1'");const l=loaded();w.reload();await l;await wait(1800);assert.equal(await open(),false,'already set up');assert.equal(await js('localStorage.relaySetupComplete'),'1')}
 console.log('step '+step+' ok');app.quit()
}catch(e){console.log(e);app.exit(1)}})
