process.env.RELAY_ENGINE_EXTERNAL='1'
const {app,BrowserWindow,net}=require('electron')
const assert=require('node:assert/strict'),fs=require('node:fs')
const dir=fs.mkdtempSync('/tmp/relay-prospero-ui-')
app.setPath('userData',dir);app.setPath('downloads',dir)
let offline=false,hold,delayNext=false
const calls=[]
net.fetch=async(url,opts={})=>{
 const u=new URL(url)
 if(u.port==='8135'){
  calls.push({url,method:opts.method||'GET'})
  if(offline)throw Error('offline secret')
  if(u.pathname==='/ping')return new Response('relayps5-ok')
  if(u.pathname==='/api/state'){
   if(delayNext){delayNext=false;await new Promise(r=>hold=r)}
   return Response.json({version:'2.2.7',build:123,uptime:100,firmware:'14.42',downloads:[{id:1,name:'Example.pkg',state:'running',size:100,done:30,speed:5,eta:14}],stream:null})
  }
 }
 if(u.hostname==='pegasus-dl.dev')return Response.json({catalogs:[]})
 if(u.hostname==='api.github.com')return Response.json({items:[]})
 if(u.pathname==='/api/version')return Response.json({version:'fixture'})
 if(u.pathname==='/api/queue')return Response.json({items:[]})
 if(u.pathname==='/api/consoles')return Response.json({consoles:[]})
 return Response.json({})
}
require(process.env.RELAY_ARCHIVE||'../desktop/index')
app.whenReady().then(async()=>{
 const deadline=setTimeout(()=>{console.error('UI test timed out');app.exit(1)},20000)
 try{
  const w=BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,w)=>r(w)))
  const js=s=>w.webContents.executeJavaScript(s)
  await new Promise(r=>w.webContents.once('did-finish-load',r))
  const until=async expression=>{for(let n=0;n<100;n++){if(await js(expression))return;await new Promise(r=>setTimeout(r,30))}throw Error('Timed out: '+expression)}
  await js("localStorage.addr='192.168.1.20';$('#settings').click()")
  await until("!!$('#prosperoConnection')")
  await js("document.querySelector('[data-a=prospero]').click()")
  await until("$('#prosperoStatus').textContent.startsWith('Online')")
  assert.match(await js("$('#prosperoJobs').textContent"),/30%/)
  assert.equal(await js("$('#prosperoDashboard').hidden"),false)
  delayNext=true
  await js("$('#prosperoCheck').click()")
  await until("$('#prosperoCheck').disabled")
  while(!hold)await new Promise(r=>setTimeout(r,10))
  await js("$('#prosperoHost').value='192.168.1.21';$('#prosperoHost').dispatchEvent(new Event('input'))")
  hold();await new Promise(r=>setTimeout(r,100))
  assert.equal(await js("$('#prosperoDashboard').hidden"),true)
  assert.equal(await js("$('#prosperoJobs').textContent"),'')
  offline=true
  await js("$('#prosperoCheck').click()")
  await until("$('#prosperoStatus').textContent.includes('unavailable')")
  assert.equal(await js("$('#prosperoStatus').textContent.includes('secret')"),false)
  offline=false
  await js("$('#prosperoCheck').click()")
  await until("$('#prosperoStatus').textContent.includes('Online · 192.168.1.21')")
  assert.doesNotMatch(await js("document.body.innerText"),/Cannot set properties|Cannot read properties/)
  fs.writeFileSync('/tmp/relay-prospero-monitor.png',(await w.webContents.capturePage()).toPNG())
  assert(calls.every(c=>c.method==='GET'))
  await js('modal.close()')
  // A PS5 download shows its game's name and cover, or else its own name without the tags.
  assert.deepEqual(await js("byKey.set('PPSA00001',{k:'PPSA00001',title:'Night Ferry',cover:'https://x.test/a.png'});['[SPSX]-Night_Ferry-PPSA00001-EUR-v01.001-FPKG.pkg','Outer.Lights.v1.2.part1.rar','Tide Player PPSA90002.zip','PS5 package install'].map(name=>prosperoGame({name}).title)"),['Night Ferry','Outer Lights','Tide Player','PS5 package install'])
  assert.match(await js("prosperoCard({id:'prospero-download-1',kind:'download',name:'Night.Ferry.PPSA00001.part2.rar',state:'running',bytes:3,total:10,speed:1,left:7,host:'x'})"),/src="https:\/\/x\.test\/a\.png"[\s\S]*<h3 title="Night\.Ferry\.PPSA00001\.part2\.rar">Night Ferry<\/h3>/)
  console.log('Relay PS5 UI checks passed: connection, progress, stale console response, offline, recovery; GET only')
  clearTimeout(deadline);app.exit(0)
 }catch(e){console.error(e);clearTimeout(deadline);app.exit(1)}
})
