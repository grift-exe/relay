process.env.RELAY_ENGINE_EXTERNAL='1'
// Run with Electron. Real clocks and polling, isolated user data, no console or TorBox access.
const {app,net}=require('electron')
const fs=require('node:fs'),assert=require('node:assert/strict'),{setTimeout:wait}=require('node:timers/promises')
const dir=fs.mkdtempSync(require('node:path').join(require('node:os').tmpdir(),'relay-stream-'))
app.setPath('userData',dir)
app.setPath('downloads',dir)
const total=2e9
let bytes=1.02e9,status='running',started,posts=0
const job={id:'sample',cloud:{id:'demo',file:'1'},file:'',name:'Test package.pkg',status:'Complete',transfer:'queue-1',total,
 ps:{name:'Test package',kind:'install',direct:false,console:'192.0.2.1',status:'running',bytes,total}}
fs.writeFileSync(dir+'/queue.json',JSON.stringify([job]))
net.fetch=async(url,options={})=>{
 const u=new URL(url)
 if(options.method==='POST'){posts++;throw Error('Unexpected submission')}
 if(u.hostname==='pegasus-dl.dev')return Response.json({catalogs:[]})
 if(u.pathname==='/api/consoles')return Response.json({consoles:[]})
 if(u.hostname!=='127.0.0.1')throw Error('External network disabled')
 if(u.pathname==='/api/queue')return Response.json({items:[{id:job.transfer,kind:'install',job_id:'job-1',console:job.ps.console,status}]})
 if(u.pathname==='/api/pkg/install/status'){
 started??=Date.now()
 return Response.json({phase:status==='done'?'done':'install',verdict:status==='done'?'installed':null,metrics:{served_bytes:bytes,total_bytes:total}})
 }
 return Response.json({})
}
app.once('browser-window-created',(_,win)=>win.webContents.once('did-finish-load',async()=>{
 const js=code=>win.webContents.executeJavaScript(code)
 const read=()=>js("jobs().then(()=>document.querySelector('#jobs').innerText)")
 try{
 await js("localStorage.relaySetupComplete='1';go('Downloads')")
 while(!started)await wait(250)
 await wait(18000)
 const waiting=await read()
 assert.match(waiting,/Waiting for data/)
 assert.doesNotMatch(waiting,/Switch to direct|COMPLETED|No pending downloads| left/)
 console.log('18s · no premature stall or ETA')
 while(Date.now()-started<88000)await wait(500)
 assert.doesNotMatch(await read(),/Switch to direct/)
 await wait(6000)
 assert.match(await read(),/Stream stalled[\s\S]*51%[\s\S]*Switch to direct/i)
 fs.writeFileSync('/tmp/relay-stall-test.png',(await win.webContents.capturePage()).toPNG())
 console.log('94s · stall detected at 51%')
 await js("document.querySelector('[data-a=switchDirect]').click()")
 await wait(500)
 assert(await js("document.querySelector('#installPrompt').open"))
 bytes=1.2e9
 await wait(3000)
 await js("document.querySelector('#installPrompt [data-choice=\"1\"]').click()")
 await wait(1000)
 assert.equal(posts,0)
 assert.match(await js("document.querySelector('output').textContent"),/Progress resumed/)
 const recovered=await read()
 assert.match(recovered,/60%/)
 assert.doesNotMatch(recovered,/stalled|Switch to direct/)
 bytes=total;status='done'
 await wait(3000)
 assert.match(await read(),/INSTALL REPORTED COMPLETE/i)
 assert.equal(posts,0)
 console.log('Recovery while confirmation open · no destructive request, progress resumed and completed')
 app.exit(0)
 }catch(e){console.error(e);app.exit(1)}
}))
require('../desktop/index')
