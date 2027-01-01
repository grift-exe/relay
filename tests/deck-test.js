process.env.RELAY_ENGINE_EXTERNAL='1'  // no real engine: starting one takes 20 s here
const {app,BrowserWindow,net}=require('electron')
const assert=require('node:assert/strict'),fs=require('node:fs')
app.setPath('userData',fs.mkdtempSync('/tmp/relay-deck-'))
const server=require('node:http').createServer((req,res)=>{
 res.setHeader('Content-Type','text/html')
 res.end('<h1>Test dashboard</h1>')
})
let live=true,advertisements=[]
const original=net.fetch.bind(net)
net.fetch=async (url,opts)=>{
 const u=new URL(url)
 if(u.hostname==='api.github.com'&&u.pathname.endsWith('/releases'))return Response.json([{tag_name:'test',published_at:'2026-01-01',assets:[{name:'test.zip',size:512,browser_download_url:'https://github.com/example/test.zip'}]}])
 if(u.hostname==='pegasus-dl.dev')return Response.json({catalogs:[]})
 if(u.port==='19113'&&u.pathname==='/api/consoles')return Response.json({consoles:[{name:'Living room',host:'127.0.0.1'}]})
 if(u.port==='19113')return Response.json({})
 if(u.port==='8080'){
 if(!advertisements.length)throw Error('Directory unavailable')
 return Response.json(advertisements)
 }
 if(['8084','6160'].includes(u.port)){
 if(opts.credentials!=='omit'||opts.redirect!=='error'||u.pathname!=='/')throw Error('Unsafe check')
 const title=live?(u.port==='6160'?'ViceTuner':'Payload Manager v0.6.6 by PLK'):'Another dashboard'
 return new Response('<html><title>'+title+'</title></html>')
 }
 return original(url,opts)
}
server.listen(0,'127.0.0.1')
require(process.env.RELAY_ARCHIVE||'../desktop/index')
app.whenReady().then(async()=>{
 try{
 const w=(BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,x)=>r(x))))
 const js=s=>w.webContents.executeJavaScript(s)
 const wait=ms=>new Promise(r=>setTimeout(r,ms))
 await new Promise(r=>w.webContents.once('did-finish-load',r))
 // The first-run setup opens by itself 900 ms after loading.
 await wait(1200)
 await js("localStorage.relaySetupComplete='1';modal.close()")
 await js("go('Deck')")
 await wait(300)
 assert.equal(await js('deckHost'),'127.0.0.1')
 const port=server.address().port
 await js("$('.addTile').click()")
 assert.equal(await js("document.querySelectorAll('.glyphs button').length"),39)
 assert(await js("Array.from(document.querySelectorAll('.glyphs path')).every(p=>p.getTotalLength()>0)"))
 await js("$('#tileName').value='Cooling';$('#tileURL').value='"+port+"/app';$('#iconQuery').value='cooling';$('#iconQuery').oninput();$('.glyphs button').click();$('#swatches [data-accent=Mint]').click()")
 assert.equal(await js("$('.previewCard svg').dataset.symbol"),'Fan Control')
 await js("$('#categories button:nth-child(3)').click()")
 assert.equal(await js("document.querySelectorAll('.glyphs button').length"),12)
 for(const width of [900,1340]){
 w.setSize(width,width===900?650:890)
 await wait(450)
 assert.equal(await js("innerWidth"),width)
 assert(await js("modal.scrollHeight<=modal.clientHeight"))
 assert(await js("modal.scrollWidth<=modal.clientWidth"))
 fs.writeFileSync('/tmp/relay-icons-'+width+'.png',(await w.webContents.capturePage()).toPNG())
 }
 await js("$('#tileForm').requestSubmit()")
 assert.equal(await js("JSON.parse(localStorage.deck)['host:127.0.0.1'][2].accent"),'Mint')
 await js("editTile(2)")
 assert.equal(await js("$('.glyphs [aria-pressed=true]').dataset.icon"),'Fan Control')
 await js("modal.close();editTile(0)")
 assert.equal(await js("$('.previewCard').dataset.accent"),'Orange')
 await js("modal.close()")
 await wait(400)
 assert.equal(await js("tiles()[2].url"),'http://127.0.0.1:'+port+'/app')
 assert.equal(await js("document.querySelectorAll('.tile small')[2].textContent"),'Online')
 fs.writeFileSync('/tmp/relay-deck.png',(await w.webContents.capturePage()).toPNG())
 for(let n=0;n<2;n++){
 await js("document.querySelectorAll('.launch')[2].click()")
 await wait(500)
 const child=w.contentView.children[0].webContents
 assert.equal(await child.executeJavaScript('typeof api+typeof require'),'undefinedundefined')
 assert.equal(await child.executeJavaScript('document.title||document.body.innerText'),'Test dashboard')
 if(!n){
 await child.executeJavaScript("localStorage.fixture='ok'")
 await js("api('deckControl','fullscreen')")
 await wait(300)
 assert(w.isFullScreen())
 }else assert.equal(await child.executeJavaScript('localStorage.fixture'),'ok')
 child.sendInputEvent({type:'keyDown',keyCode:'Escape'})
 await wait(450)
 assert.equal(w.contentView.children.length,0)
 assert(!w.isFullScreen())
 }
 await js('discoverDeck()')
 assert.deepEqual(await js("Array.from(document.querySelectorAll('#suggested b'),b=>b.textContent)"),['Payload Manager','ViceTuner'])
 advertisements=[{address:'127.0.0.1',protocol:'_http._tcp',domain:'Duplicate',port:8084},{address:'127.0.0.2',protocol:'_http._tcp',domain:'Wrong console',port:8001},{address:'127.0.0.1',protocol:'_http._tcp',domain:'Extra._http',port:8002}]
 await js('discoverDeck()')
 assert.deepEqual(await js("Array.from(document.querySelectorAll('#suggested b'),b=>b.textContent)"),['Payload Manager','ViceTuner','Extra'])
 await js("$('#suggested [data-deck=pin]').click();discoverDeck()")
 assert.equal(await js("tiles()[3].name"),'Payload Manager')
 assert.equal(await js("document.querySelectorAll('#suggested b').length"),2)
 live=false;advertisements=[]
 await js("discoverDeck()")
 assert.equal(await js("document.querySelectorAll('#suggested b').length"),0)
 assert.equal(await js("tiles()[3].name"),'Payload Manager')
 await js("$('.toolTile').click()")
 assert.equal(await js("document.querySelectorAll('.toolPage .brew').length"),18)
 assert.equal(await js("document.querySelectorAll('[data-deck=addTool][data-id=\"itsPLK/ps5-payload-manager\"]').length"),0)
 for(const width of [900,1340]){
 w.setSize(width,850);await wait(350)
 assert(await js('document.documentElement.scrollWidth<=innerWidth'))
 fs.writeFileSync(app.getPath('userData')+'/tools-'+width+'.png',(await w.webContents.capturePage()).toPNG())
 }
 await js("q.value='vicetuner';q.oninput();$('[data-deck=addTool]').click()")
 assert.equal(await js("tiles().at(-1).name"),'ViceTuner')
 await js("q.value='PS5Save';q.oninput();$('[data-deck=addTool]').click();$('.toolPage [data-a=go]').click()")
 await wait(400)
 assert(await js("pinnedTools().includes('heni0xyz/PS5Save')"))
 await js("$('.tile [data-a=brewGet]').click()")
 await wait(350)
 assert.match(await js("modal.innerText"),/test.zip/)
 await js("modal.close();selectHost('')")
 assert.equal(await js("pinnedTools().length"),0)
 await js("selectHost('127.0.0.1');$('[data-deck=unpinTool]').click()")
 assert.equal(await js("pinnedTools().length"),0)
 console.log(app.getPath('userData'))
 console.log('Deck profile, add, health, isolation, session, fullscreen and Escape passed')
 app.exit(0)
 }catch(e){console.error(e);app.exit(1)}
})
