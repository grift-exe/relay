const {test}=require('node:test'),assert=require('node:assert/strict')
const {streamLink,checkRanges,prepareStream,samePackage}=require('../desktop/stream-check')
const total=8*1024*1024*1024+15
const pkg={content_id:'test',title_id:'PPSA00001',total_size:total,fingerprint:'a'}
const url='https://cdn.example.org/file?token=private'
const sleep=async()=>{}
function range(options,{size=total,delta=0,header='\x7fFIH'}={}){
 const [,start,end]=options.headers.Range.match(/^bytes=(\d+)-(\d+)$/).map(Number)
 const data=Buffer.alloc(end-start+1+delta)
 if(!start)data.write(header)
 return new Response(data,{status:206,headers:{'content-range':'bytes '+start+'-'+end+'/'+size}})
}

test('package checks read bounded bodies at start, middle and end even without metadata',async()=>{
 const seen=[]
 const fetcher=async(_,options)=>{
  assert.equal(options.cache,'no-store')
  assert.equal(options.credentials,'omit')
  seen.push(options.headers.Range)
  return range(options)
 }
 assert.deepEqual(await checkRanges(fetcher,url),{ok:true,size:total,packageHeader:true})
 const mid=Math.floor(total/2)
 assert.deepEqual(seen,['bytes=0-65535','bytes='+mid+'-'+(mid+65535),'bytes='+(total-65536)+'-'+(total-1)])
})

test('reject unserved, truncated, overlong, reset or inconsistent ranges without reading a whole package',async()=>{
 let cancelled=0
 const ignored=async()=>({status:200,headers:new Headers(),body:{cancel:async()=>{cancelled++}}})
 assert.equal((await checkRanges(ignored,url,total)).reason,'http_200')
 assert.equal(cancelled,1)
 for(const [fetcher,reason] of [
  [async()=>{throw Error('reset')},'connection'],
  [async()=>new Response(null,{status:404}),'http_404'],
  [async(_,o)=>range(o,{delta:-1}),'incomplete'],
  [async(_,o)=>range(o,{delta:1}),'invalid_range'],
  [async(_,o)=>range(o,{size:total+1}),'invalid_range'],
  [async(_,o)=>range(o,{size:'*'}),'invalid_range'],
  [async(_,o)=>range(o,{size:o.headers.Range.startsWith('bytes=0-')?total:total-1}),'invalid_range'],
  [async()=>new Response(null,{status:206,headers:{'content-range':'bytes 0-65535/'+total}}),'incomplete'],
  [async()=>new Response(new ReadableStream({start(c){c.error(Error('reset'))}}),
    {status:206,headers:{'content-range':'bytes 0-65535/'+total}}),'connection']
 ])assert.equal((await checkRanges(fetcher,url,total)).reason,reason)
})

test('link variants keep the selected file and accept only a matching batch result',async()=>{
 const cloud={id:'42',file:'7'}
 const tor=async(route,options)=>{
  assert.equal(options.cache,'no-store')
  const [endpoint,query]=route.split('?')
  const params=new URLSearchParams(query)
  assert.equal(params.get('token'),'demo')
  assert.equal(params.get('web_id'),'42')
  if(endpoint==='requestdl/batch'){
   assert.equal(params.get('file_ids'),'7')
   return [{file_id:7,url,success:true}]
  }
  assert.equal(params.get('file_id'),'7')
  return params.has('append_name')?url+'&filename=file.pkg':url
 }
 assert.equal(await streamLink(tor,'demo',cloud,'single'),url)
 assert.equal(await streamLink(tor,'demo',cloud,'named'),url+'&filename=file.pkg')
 assert.equal(await streamLink(tor,'demo',cloud,'batch'),url)
 for(const wrong of [[],[{success:true,file_id:8,url}],[{success:false,file_id:7,url}],
  [{success:true,file_id:7,url:'file:///bad'}],[{success:true,file_id:7,url},{success:true,file_id:8,url}]]){
  await assert.rejects(streamLink(async()=>wrong,'demo',cloud,'batch'),/Invalid TorBox link/)
 }
})

test('a stalled CDN is skipped when a fresh TorBox link is available elsewhere',async()=>{
 const forms=[],hosts=['nexus-old.example.org','nexus-new.example.org','nexus-third.example.org']
 const result=await prepareStream({
  link:async form=>{forms.push(form);return 'https://'+hosts.shift()+'/package'},
  probe:async()=>Response.json(pkg),fetcher:async(_,o)=>range(o),sleep,
  avoidHosts:['NEXUS-OLD.EXAMPLE.ORG']
 })
 assert.equal(new URL(result.url).hostname,'nexus-new.example.org')
 assert.deepEqual(forms,['single','named'])
 const unavailable=await prepareStream({
  link:async()=>url,probe:async()=>Response.json(pkg),fetcher:async(_,o)=>range(o),sleep,
  avoidHosts:['cdn.example.org']
 })
 assert.match(unavailable.problem,/only returned a checked link on the CDN host that stalled previously/)
 assert.equal(unavailable.url,undefined)
})

test('reset, ambiguous engine header failure, then valid package get separate link forms',async()=>{
 const forms=[],waits=[]
 const link=async form=>{forms.push(form);return url+'&form='+form}
 const probe=async u=>u.endsWith('batch')?Response.json(pkg):Response.json({error:
  u.endsWith('named')?'no readable PKG header':'could not reach the package URL: Connection reset by peer'},{status:502})
 const result=await prepareStream({link,probe,fetcher:async(_,o)=>range(o),sleep:async ms=>waits.push(ms)})
 assert.deepEqual(forms,['single','named','batch'])
 assert.deepEqual(waits,[1000,3000])
 assert.equal(result.url,url+'&form=batch')
 assert.deepEqual(result.info,pkg)
})

test('invalid packages are terminal, including a readable non-package behind an ambiguous 502',async()=>{
 for(const body of [{reason:'not_a_package'},{error:'not a package at '+url},{error:'no readable PKG header'}]){
  let attempts=0
  await assert.rejects(prepareStream({link:async()=>url,sleep,
   probe:async()=>{attempts++;return Response.json(body,{status:502})},
   fetcher:async(_,o)=>range(o,{header:'html'})}),e=>/Download it to this PC/.test(e.message)&&!e.message.includes('private'))
  assert.equal(attempts,1)
 }
})

test('direct fallback never returns a broken or non-package link, even after a successful first range',async()=>{
 const link=async()=>url
 const result=await prepareStream({link,sleep,fetcher:async(_,o)=>o.headers.Range.startsWith('bytes=0-')?range(o):new Response(null,{status:404})})
 assert.match(result.problem,/package server returned HTTP 404.*same server/)
 assert.doesNotMatch(JSON.stringify(result),/private|example/)
 assert.equal(result.url,undefined)
 await assert.rejects(prepareStream({link,sleep,fetcher:async(_,o)=>range(o,{header:'html'})}),/Download it to this PC/)
})

test('a valid probe cannot authorize a changed file or a 404 on a later range',async()=>{
 const result=await prepareStream({
  link:async form=>url+'&form='+form,probe:async()=>Response.json(pkg),sleep,
  fetcher:async(u,o)=>{
   if(u.endsWith('single'))return range(o,{header:'html'})
   if(u.endsWith('named')&&!o.headers.Range.startsWith('bytes=0-'))return new Response(null,{status:404})
   return range(o)
  }
 })
 assert.equal(result.url,url+'&form=batch')
})

test('differentiate CDN, TorBox API and local engine failures without leaking signed URLs',async()=>{
 const link=async()=>url,fetcher=async(_,o)=>range(o)
 for(const [options,pattern] of [
  [{link:async()=>{throw Object.assign(Error(url),{status:404})}},/TorBox.*HTTP 404/],
  [{probe:async()=>Response.json({error:'the server answered 404 '+url},{status:502})},/package server returned HTTP 404/],
  [{probe:async()=>{throw Error(url)}},/PS5Upload could not be reached/]
 ]){
  const result=await prepareStream({link,fetcher,sleep,...options})
  assert.match(result.problem,pattern)
  assert.doesNotMatch(JSON.stringify(result),/private|example/)
 }
 await assert.rejects(prepareStream({link,fetcher,sleep,probe:async()=>new Response(null,{status:404})}),/PS5Upload.*HTTP 404/)
})

test('stale confirmations cannot authorize a replacement package',()=>{
 assert(samePackage(pkg,{...pkg}))
 for(const field of ['fingerprint','title_id','content_id','total_size','app_ver','category']){
  assert(!samePackage(pkg,{...pkg,[field]:'changed'}))
 }
 assert(!samePackage(pkg,{...pkg,fingerprint:''}))
})
