const {app,BrowserWindow,session}=require('electron')
const fs=require('node:fs'),assert=require('node:assert/strict')
// Run with Electron. It opens Relay twice on one profile: the first quits halfway through a download, the second finishes it.
if(!process.env.RELAY_TEST){
 const dir=fs.mkdtempSync(require('node:path').join(require('node:os').tmpdir(),'relay-restart-'))
 for(let n=0;n<2;n++){
 const run=require('node:child_process').spawnSync(process.execPath,process.argv.slice(1),{stdio:'inherit',timeout:25000,env:{...process.env,RELAY_ENGINE_EXTERNAL:'1',RELAY_TEST:dir}})
 if(run.status!==0)process.exit(1)
 }
 process.exit(0)
}
const dir=process.env.RELAY_TEST
app.setPath('userData',dir)
app.setPath('downloads',dir)
require('../desktop/index')
app.whenReady().then(async()=>{
 const w=BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,x)=>r(x)))
 session.defaultSession.webRequest.onBeforeRequest({urls:['https://*/*']},(_,cb)=>cb({cancel:true}))
 await new Promise(r=>w.webContents.once('did-finish-load',r))
 const js=s=>w.webContents.executeJavaScript(s)
 const server=require('http').createServer((req,res)=>{
 const n=Number(req.headers.range?.match(/\d+/)?.[0]||0)
 if(n){assert.equal(n,524288);res.statusCode=206;res.setHeader('Content-Range','bytes '+n+'-1048575/1048576')}
 res.setHeader('Content-Length',1048576-n)
 if(n)res.end(Buffer.alloc(n,2))
 else res.write(Buffer.alloc(524288,1))
 })
 const second=fs.existsSync(dir+'/queue.json')
 server.listen(second?Number(fs.readFileSync(dir+'/port')):0,'127.0.0.1',async()=>{
 try{
 const port=server.address().port
 fs.writeFileSync(dir+'/port',String(port))
 if(second){
 assert.notEqual((await js("api('list')"))[0].status,'Paused','picks up by itself')
 }else await js("api('add','http://127.0.0.1:"+port+"/example.bin')")
 await js("go('Downloads')")
 for(let i=0;i<100;i++){
 await new Promise(r=>setTimeout(r,100))
 const [j]=await js("api('list')")
 if(second?j.status==='Complete':j.bytes===524288){
 if(second)assert.deepEqual(fs.readFileSync(j.file),Buffer.concat([Buffer.alloc(524288,1),Buffer.alloc(524288,2)]))
 console.log(j.status,j.bytes);app.exit(0);return
 }
 }
 throw Error('Timeout')
 }catch(e){console.error(e);app.exit(1)}
 })
})
