// Relay owns only the process it starts. An existing PS5Upload engine is never stopped.
const {spawn}=require('node:child_process')
const fs=require('node:fs'),path=require('node:path'),net=require('node:net')

function binaryPath({packaged,resources,root=path.join(__dirname,'..'),platform=process.platform,arch=process.arch}){
 const name=platform==='win32'?'ps5upload-engine.exe':'ps5upload-engine'
 return packaged?path.join(resources,'relay-engine',name):path.join(root,'engine-bin',platform+'-'+arch,name)
}
function apiUrl(port,route){
 if(typeof route!=='string'||!route||route.startsWith('/')||route.includes('..')||route.includes('://'))throw Error('Invalid engine route')
 return 'http://127.0.0.1:'+port+'/api/'+route
}
function enginePort(value){
 const port=value==null||value===''?19114:Number(value)
 if(!Number.isInteger(port)||port<1024||port>65535||port===19113)throw Error('Choose a valid Relay port other than 19113')
 return port
}
function availablePort(port=19114){
 return new Promise((resolve,reject)=>{
 const server=net.createServer()
 server.once('error',reject)
 server.listen({port,host:'0.0.0.0',exclusive:true},()=>server.close(err=>err?reject(err):resolve(port)))
 })
}
function childEnv(parent,port,dataDir){
 // Do not inherit upstream debug, network exposure or alternate listener settings.
 const env=Object.fromEntries(Object.entries(parent).filter(([k])=>!k.toUpperCase().startsWith('PS5UPLOAD_')&&k.toUpperCase()!=='PS5_ADDR'))
 // TorBox recommends at most four connections per link. Upstream starts
 // at eight and ramps to 32. Pin four workers and reuse their connections.
 return {...env,PS5UPLOAD_ENGINE_PORT:String(port),PS5UPLOAD_DATA_DIR:dataDir,PS5UPLOAD_PARENT_WATCH:'1',
  PS5UPLOAD_URL_THREADS:'4',PS5UPLOAD_URL_WINDOW_MB:'16',PS5UPLOAD_URL_CHUNK_MB:'4',
  // Two console readers can each hold a current window and six ahead.
  // Leave two spare windows to avoid evicting data during handoff.
  PS5UPLOAD_URL_READAHEAD:'6',PS5UPLOAD_URL_CACHE_WINDOWS:'16',PS5UPLOAD_URL_ROTATE_DISPARITY:'0'}
}
function createBridge({binary,dataDir,fetchVersion,spawnProcess=spawn,choosePort=availablePort}){
 let child=null,port=19113,mode='external',state='external',generation=0,problem=''
 const status=()=>({mode,state,...(problem?{problem}:{})})
 const url=route=>{
 if(mode==='managed'&&['failed','stopped'].includes(state))throw Error('Relay engine is offline')
 return apiUrl(port,route)
 }
 async function start(){
 if(!binary||!fs.existsSync(binary))return status()
 if(child)return status()
 mode='managed';state='starting';problem=''
 const gen=++generation
 try{
 fs.mkdirSync(dataDir,{recursive:true,mode:0o700})
 port=enginePort(process.env.RELAY_ENGINE_PORT)
 const selected=await choosePort(port)
 if(gen!==generation)return status()
 port=selected
 const proc=spawnProcess(binary,[],{env:childEnv(process.env,port,dataDir),stdio:['pipe','ignore','ignore'],windowsHide:true})
 child=proc
 const ended=()=>{if(child===proc){child=null;state='failed'}}
 proc.once('error',ended)
 proc.once('exit',ended)
 // Keep stdin open for the upstream parent watcher.
 proc.stdin.on('error',()=>{})
 const deadline=Date.now()+20000
 while(child===proc&&gen===generation&&Date.now()<deadline){
 try{const version=await fetchVersion(url('version'));if(version&&typeof version.version==='string'&&child===proc&&gen===generation){state='ready';return status()}}catch{}
 await new Promise(r=>setTimeout(r,250))
 }
 if(child===proc){child=null;proc.stdin.end();proc.kill()}
 state='failed'
 }catch(e){state='failed';problem=e.code==='EADDRINUSE'?'Relay streaming port is already in use. Close the conflicting app or set RELAY_ENGINE_PORT.':String(e.message||'Engine could not start')}
 return status()
 }
 function stop(){
 ++generation
 const proc=child;child=null
 if(proc){
 proc.stdin.end()
 const timer=setTimeout(()=>{if(proc.exitCode===null)proc.kill()},12000)
 timer.unref()
 proc.once('exit',()=>clearTimeout(timer))
 }
 if(mode==='managed')state='stopped'
 }
 return {start,stop,status,url}
}
module.exports={binaryPath,apiUrl,enginePort,availablePort,childEnv,createBridge}
