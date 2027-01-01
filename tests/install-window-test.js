// The install window: three plain choices, the best one already picked, and nothing offered that cannot work.
const {app,BrowserWindow,net,ipcMain}=require('electron'),fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict')
const dir=fs.mkdtempSync(path.join(require('node:os').tmpdir(),'relay-window-'));app.setPath('userData',dir);app.setPath('downloads',dir)
net.fetch=async()=>{throw Error('offline')}
// The real rules decide the picks, so take installDialog from the app itself.
const Module=require('node:module'),src=path.join(__dirname,'..','desktop','index.js'),load=Module.prototype._compile
let free=1065e9
Module.prototype._compile=function(code,file){return load.call(this,file===src?code+'\n;global.ask=installDialog;pcSpace=b=>({low:b>global.free(),free:global.free(),detail:"PC"})':code,file)}
global.free=()=>free
require('../desktop/index')
app.whenReady().then(async()=>{try{
 const w=BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,x)=>r(x)))
 await new Promise(r=>w.webContents.once('did-finish-load',r))
 const js=s=>w.webContents.executeJavaScript(s,true),wait=n=>new Promise(r=>setTimeout(r,n))
 await js("localStorage.relaySetupComplete='1'");await wait(1200);await js("modal.open&&modal.close()")
 const art=process.env.COVER?'data:image/webp;base64,'+fs.readFileSync(process.env.COVER).toString('base64'):''
 await js("games=[{k:'PPSA30451',title:'BeamNG.drive',cover:"+JSON.stringify(art)+"}]")
 const ok={low:false,warn:false,storageKnown:true,detail:'',drives:[{name:'/data',free:288.6e9},{name:'/mnt/ext1',free:336.06e9}]}
 const base={name:'BeamNG.drive',gameKey:'PPSA30451',addr:'192.0.2.1',bytes:17.2e9,check:ok,prosperoReady:true}
 const see=()=>js(`({pick:Number(document.querySelector('[name=way]:checked')?.value||0),ways:[...document.querySelectorAll('.way')].map(x=>x.querySelector('b').textContent+(x.querySelector('input').disabled?' (off)':'')),button:$('#installConfirm').textContent,off:$('#installConfirm').disabled,keep:!$('#keepRow').hidden,notes:[...document.querySelectorAll('.installNote')].map(x=>x.textContent),text:promptDialog.innerText,fits:promptDialog.scrollWidth<=promptDialog.clientWidth&&promptDialog.scrollHeight<=promptDialog.clientHeight+1})`)
 const all=['Straight to PS5','Through this PC','Save to this PC']
 const at=async(name,opts,press)=>{const p=global.ask({...base,...opts});await wait(200);const s=await see()
  if(process.env.PICTURES)fs.writeFileSync(path.join(process.env.PICTURES,'window-'+name+'.png'),(await w.webContents.capturePage()).toPNG())
  assert(s.fits,name+' fits');await js(press||"promptDialog.querySelector('[data-choice=\"0\"]').click()");s.answer=await p;return s}
 let s=await at('ready',{},"$('#installConfirm').click()")
 assert.deepEqual([s.pick,s.ways,s.button,s.keep,s.notes,s.answer.response],[5,all,'Install on PS5',false,[],5])
 assert(!/\/data|\/mnt|192\.0/.test(s.text),'no paths or addresses');assert.match(s.text,/PS5\s+289 GB free/);assert.match(s.text,/Added drive\s+336 GB free/)
 s=await at('no-relay-ps5',{prosperoReady:false});assert.deepEqual([s.pick,s.ways,s.keep,s.answer.response],[4,all,true,0])
 s=await at('direct-without',{prosperoReady:false},"document.querySelector('.way').click();$('#installConfirm').click()");assert.equal(s.answer.response,2)
 s=await at('delete-after',{prosperoReady:false},"$('#keepLocal').click();$('#installConfirm').click()");assert.deepEqual([s.answer.response,s.answer.remove],[4,true])
 s=await at('archive',{archive:true});assert.deepEqual([s.pick,s.ways],[4,all.slice(1)])
 s=await at('ps5-full',{check:{...ok,low:true,warn:true}},"$('#installConfirm').click()");assert.deepEqual([s.pick,s.ways,s.button,s.answer.response],[3,[all[0]+' (off)',all[1]+' (off)',all[2]],'Save to this PC',3])
 s=await at('unknown',{check:{...ok,warn:true,storageKnown:false,drives:[]}});assert.equal(s.pick,5);assert.match(s.notes[0],/could not check/)
 s=await at('no-ps5',{addr:null,localOnly:true,check:{warn:true,low:true}});assert.deepEqual([s.pick,s.ways],[3,[all[1]+' (off)',all[2]]])
 free=5e9;s=await at('pc-full',{prosperoReady:false});assert.deepEqual([s.pick,s.ways],[2,[all[0],all[1]+' (off)',all[2]+' (off)']])
 s=await at('pc-full-straight',{},"$('#installConfirm').click()");assert.deepEqual([s.pick,s.answer.response],[5,5],'a full PC does not stop an install that skips it')
 s=await at('nowhere',{archive:true});assert.deepEqual([s.pick,s.off,s.button],[0,true,'Not enough space'])
 free=1065e9;w.setMinimumSize(300,300);w.setContentSize(560,720);await wait(200);s=await at('narrow',{warning:'You selected PPSA30451, but this package is PPSA00001. Saves and DLC may not carry over.'});assert.equal(s.notes.length,1)
 console.log('Install window passed');app.exit(0)
}catch(e){console.log(e);app.exit(1)}})
