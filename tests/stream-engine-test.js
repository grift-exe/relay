// Optional integration test with the pinned binary. Only loopback, synthetic data
// and /api/pkg/remote/probe. Never load the desktop profile or queue an install.
const assert=require('node:assert/strict')
const {spawn}=require('node:child_process')
const {once}=require('node:events')
const fs=require('node:fs'),http=require('node:http'),path=require('node:path'),os=require('node:os')
const {setTimeout:wait}=require('node:timers/promises')
const {binaryPath,childEnv,apiUrl}=require('../desktop/engine-bridge')
const binary=path.resolve(process.argv[2]||binaryPath({packaged:false}))
const local='127.0.0.1',total=64*1024*1024
const contentId='UP0001-CUSA00001_00-0000000000000000'

async function run(managed){
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'relay-probe-'))
 let active=0,peak=0,requests=0,tripped=false
 // A burst over four concurrent reads triggers a reset on subsequent
 // requests for this link. A sequential 64-byte check can't detect this.
 const origin=http.createServer(async(req,res)=>{
  const match=/^bytes=(\d+)-(\d+)$/.exec(req.headers.range)
  if(!match){res.writeHead(400).end();return}
  requests++
  peak=Math.max(peak,++active)
  res.once('close',()=>active--)
  if(active>4)tripped=true
  await wait(30)
  if(tripped){res.destroy();return}
  const start=Number(match[1]),end=Number(match[2])
  const data=Buffer.alloc(end-start+1)
  if(!start){data.write('\x7fCNT');if(data.length>=100)data.write(contentId,0x40)}
  res.writeHead(206,{'Content-Length':data.length,'Content-Range':'bytes '+start+'-'+end+'/'+total})
  res.end(data)
 })
 let proc
 try{
  await once(origin.listen(0,local),'listening')
  const reserve=http.createServer()
  await once(reserve.listen(0,local),'listening')
  const port=reserve.address().port
  await new Promise(resolve=>reserve.close(resolve))
  const env=childEnv({HOME:dir,USERPROFILE:dir,PATH:process.env.PATH},port,dir)
  if(!managed)for(const key of Object.keys(env))if(key.startsWith('PS5UPLOAD_URL_'))delete env[key]
  env.PS5UPLOAD_BIND_LOOPBACK='1'
  env.PS5_ADDR=local
  proc=spawn(binary,[],{env,cwd:dir,stdio:['pipe','ignore','ignore']})
  await once(proc,'spawn')
  for(let i=0;i<100;i++){
   if((await fetch(apiUrl(port,'version')).catch(()=>null))?.ok)break
   assert(i<99&&proc.exitCode===null,'Engine did not start')
   await wait(100)
  }
  const url='http://'+local+':'+origin.address().port+'/fixture.pkg'
  const r=await fetch(apiUrl(port,'pkg/remote/probe'),{method:'POST',headers:{'content-type':'application/json'},
   body:JSON.stringify({url}),signal:AbortSignal.timeout(20000)})
  const info=await r.json()
  console.log(managed?'Relay':'Upstream',{requests,peak,tripped,status:r.status})
  if(managed){
   assert.equal(tripped,false)
   assert.equal(r.status,200)
   assert.equal(info.content_id,contentId)
   assert.equal(info.total_size,total)
   assert(info.fingerprint)
  }else{
   assert.equal(tripped,true)
   assert.equal(r.status,502)
   assert.match(info.error,/no readable PKG header/i)
  }
 }finally{
  if(proc?.pid&&proc.exitCode===null){
   const exited=once(proc,'exit')
   proc.kill()
   await exited
  }
  origin.close()
  origin.closeAllConnections()
  fs.rmSync(dir,{recursive:true,force:true})
 }
}
run(false).then(()=>run(true)).catch(e=>{console.error(e);process.exitCode=1})
