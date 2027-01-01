// The home-screen tile's page: opens Relay PS5, or starts it through the payload loader when it is off.
const {app,BrowserWindow,session}=require('electron'),fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict')
app.setPath('userData',fs.mkdtempSync(path.join(require('node:os').tmpdir(),'relay-start-')))
let up=false,slow=false,loader=[],works=true
const gif=require('node:http').createServer((q,r)=>r.writeHead(200,{'content-type':'image/gif'}).end(Buffer.from('R0lGODlhAQABAPAAAP///wAAACwAAAAAAQABAAACAkQBADs=','base64')))
app.whenReady().then(async()=>{try{
 await new Promise(r=>gif.listen(0,'127.0.0.1',r))
 const seen=[],w=new BrowserWindow({width:1920,height:1080}),wait=n=>new Promise(r=>setTimeout(r,n))
 session.defaultSession.webRequest.onBeforeRequest((d,done)=>{
  const u=new URL(d.url);if(!['8135','9021'].includes(u.port))return done({})
  if(u.port==='9021'){loader.push(d.url);if(works)setTimeout(()=>up=true,1500);return done({cancel:true})}
  if(u.pathname==='/'){seen.push('page');return done({redirectURL:'http://127.0.0.1:'+gif.address().port+'/'})}
  if(slow)return setTimeout(()=>done({cancel:true}),5000)
  if(!up)return done({cancel:true})
  done({redirectURL:'http://127.0.0.1:'+gif.address().port+'/'})
 })
 const open=async()=>{seen.length=loader.length=0;await w.loadFile(path.join(__dirname,'../web/start.html')).catch(()=>{})},js=s=>w.webContents.executeJavaScript(s)
 const until=async(f,n,why)=>{for(let i=0;i<n*10;i++){if(await f())return;await wait(100)}assert.fail(why)}
 // Off: it is started once, then opened.
 await open();await until(()=>loader.length,3,'asks the loader');assert.equal(loader[0],'http://127.0.0.1:9021/?pipe=0&uri=file:/data/pldmgr/payloads/local/relay/relay-ps5.elf')
 assert.match(await js('document.body.innerText'),/starting relay ps5/i)
 if(process.env.PICTURES)fs.writeFileSync(path.join(process.env.PICTURES,'tile-starting.png'),(await w.webContents.capturePage()).toPNG())
 await until(()=>seen.length,8,'opens the page');assert.equal(loader.length,1)
 // On: opened, never started again.
 await open();await until(()=>seen.length,4,'opens straight away');assert.equal(loader.length,0)
 // Slow is not off: a busy Relay PS5 may be in the middle of an install.
 slow=true;await open();await wait(8500);assert.equal(loader.length,0);assert(await js("!document.querySelector('#off').hidden"));slow=false
 // No loader: it says what to do after a while, and Try again asks once more.
 up=works=false;await open();await until(()=>js("!document.querySelector('#off').hidden"),26,'explains');assert.equal(loader.length,1)
 await js("document.querySelector('#retry').click()");await until(()=>loader.length===2,4,'tries again')
 console.log('Relay tile page passed');app.exit(0)
}catch(e){console.log(e);app.exit(1)}})
