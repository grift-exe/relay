const {app,BrowserWindow,net}=require('electron'),fs=require('node:fs'),assert=require('node:assert/strict'),path=require('node:path')
process.env.RELAY_QUIET='1500'
const dir=fs.mkdtempSync(path.join(require('node:os').tmpdir(),'relay-resilience-'))
app.setPath('userData',dir);app.setPath('downloads',dir)
const body=require('node:crypto').randomBytes(900000)
let port,links=0,online=true,log=[]
const server=require('node:http').createServer((req,res)=>{
 const from=Number(req.headers.range?.match(/\d+/)?.[0]||0),kind=req.url.split('/')[1],visit=log.filter(l=>l.kind===kind).length
 if(req.headers.range==='bytes=0-0'){res.statusCode=206;res.setHeader('Content-Range','bytes 0-0/'+body.length);res.setHeader('Content-Length',1);return res.end(body.subarray(0,1))}
 log.push({kind,from,url:req.url})
 if(kind==='cdn'&&req.url!=='/cdn/'+links){res.statusCode=403;return res.end()}
 if(from){res.statusCode=206;res.setHeader('Content-Range','bytes '+from+'-'+(body.length-1)+'/'+body.length)}
 res.setHeader('Content-Length',body.length-from);res.setHeader('ETag','"'+(kind==='cdn'?links:1)+'"')
 // Each of the first visits sends a third, then drops or goes silent.
 if(visit<2){res.write(body.subarray(from,from+300000));if(kind!=='silent')setTimeout(()=>res.destroy(),150);if(kind==='cdn')links++;return}
 res.end(body.subarray(from))
})
const original=net.fetch.bind(net);net.isOnline=()=>online
net.fetch=async(url,options)=>{
 const u=new URL(url)
 if(u.hostname==='api.torbox.app')return Response.json({success:true,data:u.pathname.endsWith('requestdl')?'http://127.0.0.1:'+port+'/cdn/'+links:[]})
 if(u.hostname==='127.0.0.1'&&u.port===String(port)){if(!online)throw Error('net::ERR_INTERNET_DISCONNECTED');return original(url,options)}
 throw Error('Unexpected '+u.hostname)
}
require('../desktop/index')
app.whenReady().then(async()=>{
 const w=BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,x)=>r(x)))
 await new Promise(r=>w.webContents.once('did-finish-load',r))
 const js=s=>w.webContents.executeJavaScript(s),rest=n=>new Promise(r=>setTimeout(r,n))
 const job=async name=>(await js("api('list')")).find(j=>j.name===name)
 const finish=async name=>{for(let n=0;n<250;n++){const j=await job(name);if(j?.status==='Complete'||j?.status==='Failed'){assert.equal(j.status,'Complete',j.error);return assert(fs.readFileSync(j.file).equals(body),name+' is intact')}await rest(100)}assert.fail(name+' never finished')}
 server.listen(0,'127.0.0.1',async()=>{
 port=server.address().port
 try{
 await js("api('connect','demo')")
 await js("api('add','http://127.0.0.1:"+port+"/drop/drop.bin')")
 await js("api('add','http://127.0.0.1:"+port+"/silent/silent.bin')")
 await js("Promise.all([api('pull',1,1,'cdn.bin'),api('pull','1','1','cdn.bin')])");await js("api('pull',1,1,'cdn.bin')")
 assert.equal((await js("api('list')")).filter(j=>j.name==='cdn.bin').length,1,'clicking twice starts one download')
 await Promise.all(['drop.bin','silent.bin','cdn.bin'].map(finish))
 for(const kind of ['drop','silent'])assert.deepEqual(log.filter(l=>l.kind===kind).map(l=>l.from),[0,300000,600000],kind+' resumes where it stopped')
 const last=log.filter(l=>l.kind==='cdn').at(-1);assert(last.from>=300000&&last.url!=='/cdn/0','a new link continues the same file')
 online=false
 await js("api('add','http://127.0.0.1:"+port+"/later/later.bin')");await rest(1500)
 assert.match((await job('later.bin')).error,/Waiting for your connection/)
 online=true;await finish('later.bin')
 console.log('Drops, silence, expired links and lost connections passed');app.exit(0)
 }catch(e){console.error(e,log);app.exit(1)}
 })
})
