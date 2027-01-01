const {app,BrowserWindow}=require('electron')
app.setPath('userData',require('fs').mkdtempSync('/tmp/relay-test-'))
app.setPath('downloads',app.getPath('userData'))
require('../desktop/index')
app.whenReady().then(async()=>{
 const w=BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,x)=>r(x)))
 w.webContents.on('console-message',(_,d)=>console.log(d.message?.slice(0,120)))
 await new Promise(r=>w.webContents.once('did-finish-load',r))
 const js=s=>w.webContents.executeJavaScript(s)
 for(let n=0;n<24;n++){
 await new Promise(r=>setTimeout(r,1000))
 if(await js('cache.size+errors.size>=5'))break
 }
 console.log(await js('[games.length,[...errors.values()],document.body.innerText.slice(0,120)]'))
 await new Promise(r=>setTimeout(r,1600))
 require('fs').writeFileSync('/tmp/relay-shot.png',(await w.webContents.capturePage()).toPNG())
 console.log(await js('[...cache].map(([k,v])=>[k,v.length,v.filter(g=>g.links.length).length])'))
 const server=require('http').createServer((req,res)=>{
 const n=Number(req.headers.range?.match(/\d+/)?.[0]||0)
 console.log('range',n)
 if(n){res.statusCode=206;res.setHeader('Content-Range','bytes '+n+'-1048575/1048576')}
 res.setHeader('Content-Length',1048576-n)
 res.write(Buffer.alloc(524288-n));setTimeout(()=>res.end(Buffer.alloc(524288)),900)
 })
 server.listen(0,'127.0.0.1',async()=>{
 await js("api('add','http://127.0.0.1:"+server.address().port+"/test.bin')")
 for(const delay of [400,200,1600]){
 await new Promise(r=>setTimeout(r,delay))
 console.log(await js("api('list')"))
 if(delay!==1600)await js("api('list').then(l=>api('toggle',l[0].id))")
 }
 server.close();app.quit()
 })
})
