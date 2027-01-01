const {test}=require('node:test'),assert=require('node:assert/strict')
const fs=require('node:fs'),os=require('node:os'),path=require('node:path')
const {EventEmitter}=require('node:events'),{PassThrough}=require('node:stream')
const {binaryPath,apiUrl,childEnv,createBridge}=require('../desktop/engine-bridge')

test('engine paths and routes stay on loopback',()=>{
 assert.equal(binaryPath({packaged:true,resources:'/app',platform:'win32'}),path.join('/app','relay-engine','ps5upload-engine.exe'))
 assert.equal(apiUrl(19113,'queue'),'http://127.0.0.1:19113/api/queue')
 for(const route of ['','/other','../other','https://example.org'])assert.throws(()=>apiUrl(19113,route))
})
test('managed engine does not inherit upstream network or debug overrides',()=>{
 const env=childEnv({PATH:'/bin',PS5UPLOAD_ALLOW_IP:'0.0.0.0/0',PS5UPLOAD_ENGINE_DEBUG:'1',PS5_ADDR:'test'},12345,'/data')
 assert.equal(env.PATH,'/bin')
 assert.equal(env.PS5UPLOAD_ALLOW_IP,undefined)
 assert.equal(env.PS5UPLOAD_ENGINE_DEBUG,undefined)
 assert.equal(env.PS5_ADDR,undefined)
 assert.equal(env.PS5UPLOAD_ENGINE_PORT,'12345')
 assert.equal(env.PS5UPLOAD_PARENT_WATCH,'1')
})
test('no bundled binary keeps the external engine untouched',async()=>{
 const bridge=createBridge({binary:null,spawnProcess:()=>{throw Error('unexpected spawn')}})
 assert.deepEqual(await bridge.start(),{mode:'external',state:'external'})
 assert.equal(bridge.url('queue'),'http://127.0.0.1:19113/api/queue')
 bridge.stop()
})
test('managed package reads stay bounded even with inherited upstream settings',()=>{
 const env=childEnv({PS5UPLOAD_URL_THREADS:'32',PS5UPLOAD_URL_READAHEAD:'8'},19114,'/data')
 assert.equal(env.PS5UPLOAD_URL_THREADS,'4')
 assert.equal(env.PS5UPLOAD_URL_CHUNK_MB,'4')
 assert.equal(env.PS5UPLOAD_URL_WINDOW_MB,'16')
 assert.equal(env.PS5UPLOAD_URL_READAHEAD,'6')
 assert.equal(env.PS5UPLOAD_URL_ROTATE_DISPARITY,'0')
})
test('managed engine starts on its own port and closes its parent pipe on stop',async()=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'relay-bridge-test-'))
 const binary=path.join(dir,'engine');fs.writeFileSync(binary,'')
 const proc=new EventEmitter();proc.stdin=new PassThrough();proc.exitCode=null
 let killed=false,options
 proc.kill=()=>{killed=true}
 const bridge=createBridge({binary,dataDir:dir,choosePort:async()=>12345,
  spawnProcess:(_bin,_args,opts)=>{options=opts;return proc},
  fetchVersion:async url=>{assert.equal(url,'http://127.0.0.1:12345/api/version');return {version:'test'}}})
 try{
 assert.deepEqual(await bridge.start(),{mode:'managed',state:'ready'})
 assert.equal(options.env.PS5UPLOAD_ENGINE_PORT,'12345')
 bridge.stop()
 assert.equal(proc.stdin.writableEnded,true)
 assert.equal(killed,false)
 proc.exitCode=0;proc.emit('exit',0)
 assert.equal(bridge.status().state,'stopped')
 }finally{fs.rmSync(dir,{recursive:true,force:true})}
})
test('a failed managed process never falls back to an unrelated external engine',async()=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'relay-bridge-test-'))
 const binary=path.join(dir,'engine');fs.writeFileSync(binary,'')
 const proc=new EventEmitter();proc.stdin=new PassThrough();proc.kill=()=>{}
 const bridge=createBridge({binary,dataDir:dir,choosePort:async()=>12345,
 spawnProcess:()=>{queueMicrotask(()=>proc.emit('exit',1));return proc},fetchVersion:async()=>null})
 try{
 assert.deepEqual(await bridge.start(),{mode:'managed',state:'failed'})
 assert.throws(()=>bridge.url('queue'),/offline/)
 }finally{bridge.stop();fs.rmSync(dir,{recursive:true,force:true})}
})
test('managed port is stable, configurable and cannot overlap the external engine',()=>{
 const {enginePort}=require('../desktop/engine-bridge')
 assert.equal(enginePort(),19114)
 assert.equal(enginePort('22000'),22000)
 for(const port of ['19113','0','65536','abc','3.5'])assert.throws(()=>enginePort(port))
})
test('port conflicts are reported without choosing a random port',async()=>{
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'relay-port-test-'))
 const binary=path.join(dir,'engine');fs.writeFileSync(binary,'')
 const bridge=createBridge({binary,dataDir:dir,choosePort:async port=>{
 assert.equal(port,19114);throw Object.assign(Error('busy'),{code:'EADDRINUSE'})
 },spawnProcess:()=>{throw Error('must not spawn')}})
 try{
 const status=await bridge.start()
 assert.equal(status.state,'failed')
 assert.match(status.problem,/already in use/)
 }finally{bridge.stop();fs.rmSync(dir,{recursive:true,force:true})}
})
