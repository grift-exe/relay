// Opens the app that was just packaged for this system and looks whether it works: the window, the engine,
// Relay PS5 and 7-Zip. Nothing here needs a console. Run after npm run dist:engine, as node check-package.cjs
const fs=require('node:fs'),path=require('node:path'),os=require('node:os'),{spawn,execFileSync}=require('node:child_process')
const dist=path.join(__dirname,'..','dist'),first=(names,test)=>names.map(n=>path.join(dist,n)).find(test||fs.existsSync)
const [app,resources]={
 linux:()=>[first(['linux-unpacked/relay-games']),first(['linux-unpacked/resources'])],
 win32:()=>[first(['win-unpacked/Relay.exe']),first(['win-unpacked/resources'])],
 darwin:()=>{const root=first(['mac-arm64/Relay.app','mac/Relay.app']);return [root&&path.join(root,'Contents/MacOS/Relay'),root&&path.join(root,'Contents/Resources')]}
}[process.platform]()
const wait=ms=>new Promise(r=>setTimeout(r,ms)),must=(ok,what)=>{if(!ok)throw Error(what);console.log('ok',what)}
const port=9339,home=fs.mkdtempSync(path.join(os.tmpdir(),'relay-check-'))
let child,said=''
async function page(){
 for(let n=0;n<120;n++){
  if(child.exitCode!==null)throw Error('Relay closed by itself\n'+said.slice(-2000))
  const list=await fetch('http://127.0.0.1:'+port+'/json').then(r=>r.json()).catch(()=>[])
  const found=list.find(t=>t.type==='page'&&/index\.html/.test(t.url));if(found)return found.webSocketDebuggerUrl
  await wait(500)
 }
 throw Error('No window after a minute\n'+said.slice(-2000))
}
async function main(){
 must(app&&fs.existsSync(app),'packaged app')
 for(const file of ['LICENSE.txt','CREDITS.md','relay-ps5/Relay-PS5.elf','relay-ps5/LICENSE.txt','relay-engine/LICENSE','relay-engine/source.json'])must(fs.statSync(path.join(resources,file)).size>0,file)
 must(fs.readFileSync(path.join(resources,'relay-ps5/Relay-PS5.elf')).subarray(0,4).equals(Buffer.from('\x7fELF')),'Relay PS5 is an ELF')
 const zip=path.join(resources,'archive',process.platform==='win32'?'7z.exe':'7zz');must(/7-Zip/.test(execFileSync(zip,['i'],{encoding:'utf8'})),'7-Zip runs')
 if(process.platform==='darwin')must(!execFileSync('codesign',['--verify','--deep','--strict',path.join(resources,'../..')],{encoding:'utf8'}),'signature holds')
 child=spawn(app,['--user-data-dir='+home,'--remote-debugging-port='+port,...(process.platform==='linux'?['--password-store=basic',...(process.env.CI?['--no-sandbox']:[])]:[])],{env:{...process.env,RELAY_ENGINE_PORT:'19139'}})
 for(const out of [child.stdout,child.stderr])out.on('data',d=>said+=d)
 const socket=new WebSocket(await page());await new Promise((ok,no)=>{socket.onopen=ok;socket.onerror=()=>no(Error('No answer from the window'))})
 let id=0;const js=expression=>new Promise((ok,no)=>{const mine=++id,listen=e=>{const m=JSON.parse(e.data);if(m.id!==mine)return;socket.removeEventListener('message',listen);m.result?.exceptionDetails?no(Error(m.result.exceptionDetails.exception?.description||'Script failed')):ok(m.result?.result?.value)};socket.addEventListener('message',listen);socket.send(JSON.stringify({id:mine,method:'Runtime.evaluate',params:{expression,awaitPromise:true,returnByValue:true}}))})
 let words='';for(let n=0;n<40&&!/RELAY/.test(words);n++){await wait(500);words=await js("document.querySelector('header')?.innerText||''")}
 must(/RELAY/.test(words)&&/Library/i.test(words),'window shows Relay')
 let engine='';for(let n=0;n<80&&!engine;n++){engine=await js("api('engine').then(x=>x.version||'',()=>'')");if(!engine)await wait(500)}
 must(engine,'engine answers, version '+engine)
 must((await js("api('desktop').then(x=>x.version)"))===require('../package.json').version,'version '+require('../package.json').version)
}
main().then(()=>0,e=>{console.error('FAILED',e.message);return 1}).then(async code=>{
 // The engine is the app's own child, so the whole family goes.
 if(child&&child.exitCode===null){if(process.platform==='win32')try{execFileSync('taskkill',['/pid',String(child.pid),'/T','/F'])}catch{}else child.kill();await wait(2500)}
 try{fs.rmSync(home,{recursive:true,force:true,maxRetries:5})}catch{}
 process.exit(code)
})
