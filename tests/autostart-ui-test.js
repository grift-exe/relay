// The setup window: start Relay PS5, and keep it starting with the PS5.
process.env.RELAY_ENGINE_EXTERNAL='1'
const {app,BrowserWindow,net,dialog}=require('electron'),assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path')
const dir=fs.mkdtempSync(path.join(require('node:os').tmpdir(),'relay-autostart-ui-'));app.setPath('userData',dir);app.setPath('downloads',dir)
const host='192.168.1.20',folder='local/relay',zlib=require('node:zlib')
let up=false,manager=true,list=['local/shadow'],stored=null,sent=0,asked=0,answer=1,busy=false
const file=path.join(__dirname,'..','relay-ps5','dist','Relay-PS5.elf'),crc=()=>zlib.crc32(fs.readFileSync(file))
dialog.showMessageBox=async()=>{asked++;return {response:answer}}
net.fetch=async(url,options={})=>{
 const u=new URL(url),body=()=>JSON.parse(options.body)
 if(u.hostname===host){if(!up)throw Error('off');return u.pathname==='/ping'?new Response('relayps5-ok'):Response.json({version:'1.0.0',build:1,firmware:'14.42',uptime:5,downloads:[],stream:busy?{id:1,name:'A.pkg',state:'streaming',size:9}:null})}
 if(u.pathname==='/api/payload/send'){sent++;up=true;return Response.json({ok:true})}
 if(u.pathname==='/api/ps5/pldmgr')return Response.json(manager?{ok:true,present:true,autoload_error:null,payloads_error:null,autoload:{enabled:true,delay_s:5,list},payloads:stored===null?[]:[{filename:'relay-ps5.elf',slot:folder,folder,path:'/data/x.elf'}]}:{ok:true,present:false})
 if(u.pathname==='/api/ps5/pldmgr/store'){assert.equal(body().local_path,file);stored=crc();return Response.json({ok:true})}
 if(u.pathname==='/api/ps5/pldmgr/autoload'){list=body().list;return Response.json({ok:true,autoload:{enabled:body().enabled,list}})}
 if(u.pathname==='/api/ps5/fs/hash')return Response.json({crc32:stored,size:1,err:null})
 if(u.pathname==='/api/consoles')return Response.json({consoles:[]})
 if(u.pathname==='/api/version')return Response.json({version:'fixture'})
 throw Error('offline')
}
require('../desktop/index')
app.whenReady().then(async()=>{try{
 const w=BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,x)=>r(x)))
 await new Promise(r=>w.webContents.once('did-finish-load',r))
 const js=s=>w.webContents.executeJavaScript(s),wait=n=>new Promise(r=>setTimeout(r,n))
 const see=async(id,p)=>{let t;for(let n=0;n<80;n++){t=await js("$('"+id+"').innerText");if(p.test(t))return t;await wait(50)}assert.match(t,p)}
 const press=(id,label)=>js("[...document.querySelectorAll('"+id+" button')].find(b=>!b.hidden&&b.textContent==='"+label+"').click()")
 const shot=async n=>process.env.PICTURES&&fs.writeFileSync(path.join(process.env.PICTURES,n+'.png'),(await w.webContents.capturePage()).toPNG())
 await js("localStorage.relaySetupComplete='1';localStorage.addr='"+host+"'");await wait(1200);await js('modal.open&&modal.close();installProspero()')
 await see('#ps5Now',/Not running[\s\S]*Start on PS5/);await see('#ps5Always',/Turn on/);await wait(400);await shot('setup-off')
 answer=0;await press('#ps5Now','Start on PS5');await see('#ps5Now',/Not running[\s\S]*Start on PS5/);assert.deepEqual([asked,sent],[1,0],'nothing is sent before a yes')
 answer=1;await press('#ps5Now','Start on PS5');await see('#ps5Now',/Running on your PS5/);assert.equal(sent,1)
 busy=true;await press('#ps5Now','Restart');await see('#ps5Now',/busy with a download/);assert.equal(sent,1);busy=false
 await press('#ps5Always','Turn on');await see('#ps5Always',/On\. It starts by itself[\s\S]*Turn off/);assert.deepEqual(list,['local/shadow',folder]);await wait(300);await shot('setup-on')
 stored=1;await js('installProspero()');await see('#ps5Always',/different version[\s\S]*Update[\s\S]*Turn off/);await press('#ps5Always','Update');await see('#ps5Always',/On\. It starts/);assert.equal(stored,crc())
 await press('#ps5Always','Turn off');await see('#ps5Always',/Turn on/);assert.deepEqual(list,['local/shadow'])
 manager=false;await js('installProspero()');await see('#ps5Always',/another autoloader[\s\S]*Save the file/);await shot('setup-other')
 assert(await js("document.documentElement.scrollWidth<=innerWidth&&modal.scrollWidth<=modal.clientWidth"))
 console.log('Relay PS5 setup window passed');app.exit(0)
}catch(e){console.error(e);app.exit(1)}})
