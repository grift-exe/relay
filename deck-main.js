const {WebContentsView,session,net}=require('electron')
const {createHash}=require('node:crypto')
const {http}=require('./catalog')
const {isIP}=require('node:net')
// Only read the two dashboard homepages and websrv's advertised directory.
const dashboards=[
 {name:'Payload Manager',port:8084,title:/\b(?:ps5[ -]*)?payload[ -]*manager\b|\bpldmgr\b/i,icon:'Payloads',accent:'Orange'},
 {name:'ViceTuner',port:6160,title:/\bvice[ -]*tuner\b/i,icon:'Tools',accent:'Mint'}
]
async function dashboardTitle(host,{name,port,title,icon,accent}){
 const response=await net.fetch('http://'+host+':'+port+'/',{signal:AbortSignal.timeout(3000),credentials:'omit',redirect:'error',cache:'no-store'})
 const reader=response.body?.getReader()
 if(!reader)return
 try{
 if(!response.ok)return
 const decoder=new TextDecoder()
 let html=''
 while(html.length<32768){
 const {value,done}=await reader.read()
 if(done)break
 html+=decoder.decode(value.subarray(0,32768-html.length),{stream:true})
 const match=html.match(/<title\b[^>]*>([^<]*)<\/title>/i)
 if(match)return title.test(match[1])?{name,port,icon,accent,verified:true}:undefined
 if(/<\/head>/i.test(html))break
 }
 }finally{await reader.cancel().catch(()=>{})}
}
async function advertised(host){
 const r=await net.fetch('http://'+host+':8080/mdns',{signal:AbortSignal.timeout(3000),redirect:'error',credentials:'omit',cache:'no-store'})
 if(!r.ok)return []
 const records=await r.json()
 if(!Array.isArray(records))return []
 return records.filter(s=>s?.address===host&&/^_?https?(?:\.|$)/i.test(s.protocol)&&Number.isInteger(s.port)&&s.port>0&&s.port<=65535).map(s=>({name:String(s.domain||'Web dashboard').split('._')[0].slice(0,80),port:s.port,secure:/https/i.test(s.protocol)}))
}
async function relayPs5(host){
 const r=await net.fetch('http://'+host+':8135/ping',{signal:AbortSignal.timeout(3000),redirect:'error',credentials:'omit',cache:'no-store'})
 if(!r.ok||Number(r.headers.get('content-length'))>64)return
 const reader=r.body?.getReader()
 if(!reader)return
 let body=''
 try{
  const decoder=new TextDecoder()
  for(;;){
   const {value,done}=await reader.read()
   if(done)break
   if(body.length+value.byteLength>64)return
   body+=decoder.decode(value,{stream:true})
  }
  return body.trim()==='relayps5-ok'?{name:'Relay PS5',port:8135,icon:'Console',accent:'Orange',verified:true}:undefined
 }finally{await reader.cancel().catch(()=>{})}
}
async function deckServices(host){
 if(isIP(host)!==4)return []
 const [directory,...known]=await Promise.all([advertised(host).catch(()=>[]),relayPs5(host).catch(()=>null),...dashboards.map(d=>dashboardTitle(host,d).catch(()=>null))])
 return [...known.filter(Boolean),...directory]
}
function setup(win,actions,read){
 let current,dock=0
 const send=(name,data)=>{if(!win.isDestroyed())win.webContents.send('deck',name,data)}
 function layout(){
 if(!current)return
 const [width,height]=win.getContentSize()
 const y=current.bar?54:6
 current.view.setBounds({x:0,y,width,height:Math.max(1,height-y-(win.isFullScreen()?0:dock))})
 }
 function close(){
 if(!current)return
 const {view,wasFull}=current
 current=null
 if(!win.isDestroyed()){
 win.contentView.removeChildView(view)
 if(win.isFullScreen()!==wasFull)win.setFullScreen(wasFull)
 win.webContents.focus()
 }
 if(!view.webContents.isDestroyed())view.webContents.close({waitForBeforeUnload:false})
 send('closed')
 }
 win.on('resize',layout)
 win.on('closed',close)
 for(const event of ['enter-full-screen','leave-full-screen'])win.on(event,layout)
 actions.dock=height=>{dock=Math.max(0,Math.min(200,Number(height)||0));layout()}
 actions.deckProfiles=async()=>{
 const [{consoles},version]=await Promise.all([read('consoles'),read('version')])
 return consoles.filter(c=>isIP(c.host)).map(c=>({name:c.name||c.host,host:c.host,primary:version.default_console===c.host}))
 }
 actions.deckServices=deckServices
 actions.deckCheck=async input=>{
 const url=http(input)
 if(!url)return 'Invalid'
 try{
 const r=await net.fetch(new URL(url).origin+'/',{method:'HEAD',credentials:'omit',redirect:'manual',signal:AbortSignal.timeout(3500)})
 return [401,403].includes(r.status)?'Protected':'Online'
 }catch{return 'Offline'}
 }
 actions.deckOpen=async input=>{
 const url=http(input)
 if(!url||current)throw Error('Invalid dashboard')
 const origin=new URL(url).origin
 const partition='persist:deck-'+createHash('sha256').update(origin).digest('hex')
 const ses=session.fromPartition(partition)
 ses.setPermissionRequestHandler((wc,permission,callback)=>callback(false))
 ses.setPermissionCheckHandler(()=>false)
 const view=new WebContentsView({webPreferences:{session:ses,sandbox:true,contextIsolation:true,nodeIntegration:false,webSecurity:true,webviewTag:false}})
 const wc=view.webContents
 current={view,bar:true,wasFull:win.isFullScreen()}
 const alive=()=>current?.view===view
 const error=message=>{if(alive()){close();send('error',message)}}
 const guard=(e,target)=>{
 if(!http(target)||new URL(target).origin!==origin){
 e.preventDefault();error('This dashboard redirects to another site. Open it in your browser.')
 }
 }
 wc.on('will-navigate',e=>guard(e,e.url))
 wc.on('will-redirect',e=>{if(e.isMainFrame)guard(e,e.url)})
 wc.setWindowOpenHandler(()=>({action:'deny'}))
 wc.on('before-input-event',(e,input)=>{
 if(input.type!=='keyDown'||!alive())return
 if(input.key==='Escape'){e.preventDefault();close()}
 if(input.key==='F11'){e.preventDefault();win.setFullScreen(!win.isFullScreen())}
 })
 wc.on('render-process-gone',()=>error('Dashboard stopped responding.'))
 wc.on('did-fail-load',(_,code,desc,failed,main)=>{if(main&&code!==-3)error('Dashboard unavailable · '+desc)})
 win.contentView.addChildView(view)
 layout();wc.focus()
 wc.loadURL(url).catch(()=>error('Could not open dashboard. Check the service and address.'))
 }
 actions.deckControl=(command,value)=>{
 if(!current)return
 const wc=current.view.webContents
 if(command==='close')close()
 if(command==='reload')wc.reload()
 if(command==='fullscreen')win.setFullScreen(!win.isFullScreen())
 if(command==='bar'){current.bar=!!value;layout();if(!value)wc.focus()}
 }
}
module.exports={setup}
