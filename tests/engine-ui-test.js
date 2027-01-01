// Run with Electron after staging a native engine. No console requests are sent.
delete process.env.RELAY_ENGINE_EXTERNAL
process.env.RELAY_ENGINE_PORT??='19555'
const {app,net}=require('electron'),assert=require('node:assert/strict')
const fs=require('node:fs'),path=require('node:path'),os=require('node:os')
const dir=fs.mkdtempSync(path.join(os.tmpdir(),'relay-engine-ui-'))
app.setPath('userData',dir);app.setPath('downloads',dir)
const original=net.fetch.bind(net)
let confirms=0,cancels=0
net.fetch=async(url,opts={})=>{
 const u=new URL(url)
 if(u.hostname==='127.0.0.1'){
 if(u.pathname.startsWith('/api/ava1/pairing/')){
 const body=JSON.parse(opts.body)
 assert.equal(body.addr,'192.0.2.1')
 if(u.pathname.endsWith('/start'))return Response.json({state:'code',console_name:'Test PS5'})
 if(u.pathname.endsWith('/confirm')){
 confirms++
 return Response.json({state:body.code==='012345'?'accepted':'wrong_code'})
 }
 if(u.pathname.endsWith('/cancel')){cancels++;return Response.json({ok:true})}
 }
 return original(url,opts)
 }
 if(u.hostname==='pegasus-dl.dev')return Response.json({catalogs:[]})
 throw Error('External network disabled in engine UI test')
}
require('../desktop/index')
app.once('browser-window-created',(_,win)=>win.webContents.once('did-finish-load',async()=>{
 const js=code=>win.webContents.executeJavaScript(code)
 const wait=ms=>new Promise(r=>setTimeout(r,ms))
 try{
 await js("localStorage.relaySetupComplete='1'");await wait(1200);await js('modal.open&&modal.close()')
 await js("document.querySelector('#settings').click()")
 for(let n=0;n<80&&!await js("!!document.querySelector('#pairControls:not([hidden])')");n++)await wait(100)
 assert(await js("!!document.querySelector('#pairControls:not([hidden])')"))
 await js("document.querySelector('#addr').value='192.0.2.1';document.querySelector('[data-a=pairConsole]').click()")
 for(let n=0;n<80&&!await js("document.querySelector('#pairPrompt').open");n++)await wait(100)
 assert(await js("document.querySelector('#pairPrompt').open"))
 await js("document.querySelector('#pairPrompt input').value='111111';document.querySelector('#pairPrompt form').requestSubmit()")
 await wait(300)
 assert.match(await js("document.querySelector('#pairError').textContent"),/did not match/)
 await js("document.querySelector('#pairPrompt input').value='012345';document.querySelector('#pairPrompt form').requestSubmit()")
 await wait(300)
 assert.equal(await js("document.querySelector('#pairPrompt').open"),false)
 assert.equal(confirms,2);assert.equal(cancels,0)
 console.log('Managed engine pairing UI passed with simulated console responses')
 app.quit()
 }catch(e){console.error(e);app.exit(1)}
}))
