const {test}=require('node:test'),assert=require('node:assert/strict')
const {address,normalize,createProspero}=require('../desktop/prospero-bridge')
const fixture=()=>({version:'2.2.7',build:123,firmware:'14.42',uptime:50,downloads:[{id:1,name:'Example.pkg',state:'running',size:100,done:30,speed:5,eta:14}],stream:null,pkg_active:false})
test('only explicit IPv4 console addresses are accepted',()=>{
 assert.equal(address('192.168.1.20'),'http://192.168.1.20:8135')
 for(const host of ['example.com','http://192.168.1.20','192.168.1.20/path','127.1','::1','192.168.1.20:80','',null])assert.throws(()=>address(host))
})
test('state normalization excludes credentials, links and raw errors',()=>{
 const raw=fixture();raw.settings={key:'secret'};raw.auth={token:'secret'}
 raw.downloads[0].url='https://cdn.test/?token=secret';raw.downloads[0].error='secret'
 raw.stream={id:2,name:'https://cdn.test/?token=secret',state:'streaming',size:100,net_bytes:90,sent_bytes:70,inst_bytes:40,speed:10,eta:6}
 const state=normalize(raw)
 assert.equal(state.stream.bytes,40)
 assert.equal(state.downloads[0].bytes,30)
 assert.equal(JSON.stringify(state).includes('secret'),false)
 raw.stream.state='future-state';raw.stream.inst_bytes=-1
 assert.equal(normalize(raw).stream.state,'unknown')
 assert.equal(normalize(raw).stream.bytes,null)
 assert.equal(normalize(raw).stream.speed,null)
})
test('malformed state is unavailable, never an empty successful queue',()=>{
 for(const raw of [{},null,{...fixture(),stream:undefined},{...fixture(),downloads:{}},{...fixture(),build:'123'},{...fixture(),uptime:-1},{...fixture(),downloads:[null]}])assert.throws(()=>normalize(raw))
})
test('probe verifies identity before bounded state read and uses no credentials or redirects',async()=>{
 const calls=[]
 const bridge=createProspero({fetch:async(url,opts)=>{
  calls.push(url);assert.equal(opts.method,'GET');assert.equal(opts.credentials,'omit');assert.equal(opts.redirect,'error')
  return url.endsWith('/ping')?new Response('relayps5-ok'):Response.json(fixture())
 }})
 const state=await bridge.status('192.168.1.20')
 assert.equal(state.host,'192.168.1.20');assert.equal(state.mode,'monitor')
 assert.equal(calls.length,2)
 let count=0
 await assert.rejects(createProspero({fetch:async()=>{count++;return new Response('other')}}).status('192.168.1.20'),/not a supported Relay PS5/)
 assert.equal(count,1)
})
test('oversized, invalid and network responses cannot leak raw errors',async()=>{
 for(const [response,expected] of [[()=>new Response('x'.repeat(65)),/too large/],[()=>new Response('no',{status:503}),/HTTP 503/],[()=>{throw Error('https://cdn/?secret')},/Could not reach/]]){
  await assert.rejects(createProspero({fetch:async()=>response()}).status('192.168.1.20'),expected)
 }
 await assert.rejects(createProspero({fetch:async url=>url.endsWith('/ping')?new Response('relayps5-ok'):new Response('{bad')}).status('192.168.1.20'),/Invalid Relay PS5/)
 await assert.rejects(createProspero({fetch:async url=>url.endsWith('/ping')?new Response('relayps5-ok'):new Response('x'.repeat(1024*1024+1))}).status('192.168.1.20'),/too large/)
})
test('timeout covers the full response body',async()=>{
 const bridge=createProspero({timeout:15,fetch:async(url,{signal})=>new Response(new ReadableStream({start(controller){signal.addEventListener('abort',()=>controller.error(Error('aborted')),{once:true})}}))})
 // Keep the event loop alive while AbortSignal's unref timer runs.
 const keep=setTimeout(()=>{},1000)
 try{await assert.rejects(bridge.status('192.168.1.20'),/did not respond in time/)}finally{clearTimeout(keep)}
})
test('Relay PS5 route submits only checked HTTPS PKGs and reconciles the accepted stream',async()=>{
 const calls=[]
 const fetch=async(url,opts={})=>{
  calls.push({url,method:opts.method||'GET',body:opts.body})
  if(url.endsWith('/ping'))return new Response('relayps5-ok')
  if(url.endsWith('/api/stream')&&opts.method==='POST')return Response.json({ok:true})
  const submitted=calls.some(c=>c.url.endsWith('/api/stream'))
  return Response.json({...fixture(),stream:submitted?{id:9,name:'Sample.pkg',state:'probing',size:100,inst_bytes:0}:null})
 }
 const bridge=createProspero({fetch})
 const started=await bridge.startStream('192.168.1.20',{url:'https://cdn.example/Sample.pkg?sig=secret',name:'Sample.pkg'})
 assert.equal(started.id,9)
 assert.equal(calls.filter(c=>c.url.endsWith('/api/stream')).length,1)
 const body=JSON.parse(calls.find(c=>c.url.endsWith('/api/stream')).body)
 assert.equal(body.name,'Sample.pkg');assert.equal(body.dir,'/data/homebrew')
 for(const url of ['http://cdn.example/Sample.pkg','https://user:pass@cdn.example/Sample.pkg','https://cdn.example/Sample.zip'])await assert.rejects(bridge.startStream('192.168.1.20',{url,name:'Sample.pkg'}))
})
test('a TorBox handoff accepts file 0 and sends the unsigned request link',async()=>{
 let sent
 const bridge=createProspero({fetch:async(url,opts={})=>{
  if(url.endsWith('/ping'))return new Response('relayps5-ok')
  if(url.endsWith('/api/stream')&&opts.method==='POST'){sent=JSON.parse(opts.body);return Response.json({ok:true})}
  return Response.json({...fixture(),stream:sent?{id:1,name:'Sample.pkg',state:'probing',size:100,inst_bytes:0}:null})
 }})
 await bridge.startStream('192.168.1.20',{url:'https://cdn.example/x.pkg?sig=secret',name:'Sample.pkg',webId:42,fileId:0})
 assert.equal(sent.url,'https://api.torbox.app/v1/api/webdl/requestdl?web_id=42&file_id=0')
 for(const [webId,fileId] of [[0,0],[42,-1],[42,'1x'],[42,null],['',1]]){
  sent=undefined
  await assert.rejects(bridge.startStream('192.168.1.20',{name:'Sample.pkg',webId,fileId}),/identity is invalid/)
 }
})
