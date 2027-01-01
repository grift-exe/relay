const fs=require('node:fs'),path=require('node:path')
const {http}=require('./catalog')
const {spawn}=require('node:child_process')
const {randomUUID}=require('node:crypto')

function batch(input,root){
 const urls=[...new Set(input.split(/\r?\n/).map(s=>s.trim()).filter(Boolean))]
 if(!urls.length||urls.some(s=>!http(s)))throw Error('Enter one HTTP or HTTPS URL per line')
 const used=new Set()
 const rows=urls.map(url=>{
 let name=new URL(url).pathname.split('/').pop()
 try{name=decodeURIComponent(name)}catch{}
 name=name.replace(/[^a-zA-Z0-9._-]/g,'_').replace(/\.+$/,'').slice(-140)||'download'
 let base=name,n=1
 while(used.has(name.toLowerCase())||used.has(name.toLowerCase()+'.part'))name=(++n)+'-'+base
 used.add(name.toLowerCase())
 used.add(name.toLowerCase()+'.part')
 return {id:randomUUID(),name,url,status:'Waiting'}
 })
 fs.mkdirSync(root,{recursive:true})
 const dir=fs.mkdtempSync(path.join(root,'Relay-'))
 return rows.map(j=>({...j,file:path.join(dir,'file-'+j.name)}))
}
const store=require('./store')
const save=store.write
function restore(file){
 return store.read(file,[],Array.isArray).filter(j=>j&&(typeof j.file==='string'||j.cloud&&typeof j.name==='string')).map(j=>{
 j.resumeUnpack=!!j.unpacking&&!j.folder
 delete j.unpacking;delete j.unpack;delete j.handing
 if(j.cloud?.browser)delete j.browserDownloading
 j.id||=randomUUID()
 if(j.cloud||j.cleaned)return j
 if(j.browserDownloading){
 delete j.browserDownloading
 try{fs.rmSync(j.file+'.browser-part',{force:true})}catch{}
 j.status='Failed'
 j.error=fs.existsSync(j.file)?'':'Browser download interrupted. Open the mirror to try again.'
 }
 if(fs.existsSync(j.file))j.status='Complete'
 else if(j.status==='Complete'){j.status='Failed';j.error='File moved or deleted'}
 else if(j.status!=='Failed'){j.status=j.status==='Paused'?'Paused':'Waiting';j.error=''}
 return j
 })
}
const PASSWORD=/password|encrypted/i
// "(SITE.COM)-Game.rar": sites often use the tag before the name as the password, with its brackets or without.
const tagPasswords=name=>{const m=String(name||'').match(/^(?:\(([^)]{2,200})\)|\[([^\]]{2,200})\])/);return m?[m[0],m[1]||m[2]]:[]}
// The game's ID is another common one, whole or only its digits.
const idPasswords=name=>{const id=String(name||'').toUpperCase().match(/(?:PPSA|CUSA)\d{5}(?!\d)/)?.[0];return id?[id,id.slice(4)]:[]}
function archiver(args,password,{onText,limit}={}){
 const binary=process.platform==='win32'?'7z.exe':'7zz'
 const bundled=path.join(process.resourcesPath||__dirname,'archive',binary)
 const tool=fs.existsSync(bundled)?bundled:path.join(__dirname,'..','vendor',process.platform+'-'+process.arch,binary)
 return new Promise((resolve,reject)=>{
 const child=spawn(tool,args,{windowsHide:true,timeout:limit,stdio:['pipe',onText?'pipe':'ignore','pipe']})
 let error='',refused=false
 child.stdout?.on('data',chunk=>onText(String(chunk)))
 child.stderr.on('data',chunk=>{
 if(error.length<8192)error+=chunk
 // A wrong password never gets better, so stop before it unpacks garbage.
 if(!refused&&PASSWORD.test(error)){refused=true;child.kill()}
 })
 child.stdin.on('error',()=>{})
 child.stdin.end(password+'\n')
 child.on('error',reject)
 child.on('close',code=>{
 if(code===0&&!refused)return resolve()
 reject(refused?Object.assign(Error('Check the archive password.'),{code:'PASSWORD'}):Error('Extraction failed. Check all volumes and available disk space.'))
 })
 })
}
// Unpacked size, or null when the archive doesn't say.
async function measureArchive(file,password){
 let tail=''
 await archiver(['l','-bsp0','--',file],password,{limit:300000,onText:text=>{tail=(tail+text).slice(-4000)}})
 const found=[...tail.matchAll(/(\d+)(?: +\d+)? +\d+ files?(?:, \d+ folders?)?\s*$/gm)].pop()
 return found?Number(found[1]):null
}
// 7-Zip redraws one line with backspaces. The percentage shown while it opens the file isn't progress.
function percentReader(report){
 let rest='',last=-1
 return text=>{
 const pieces=(rest+text).split(/[\b\r\n]+/)
 rest=pieces.pop().slice(-400)
 for(const piece of pieces){
 const match=piece.match(/^\s*(\d{1,3})%(?!.*\bOpen\b)/)
 if(match&&+match[1]<=100&&+match[1]>last)report(last=+match[1])
 }
 }
}
async function extract(job,passwords='',report=()=>{}){
 if(job?.status!=='Complete')throw Error('Download must finish first')
 const tries=[...new Set([passwords].flat())]
 if(tries.some(p=>/[\r\n]/.test(p)))throw Error('Use a single-line password')
 let refusal
 for(const password of tries){
 let dir
 try{
 const total=await measureArchive(job.file,password)
 const disk=fs.statfsSync(path.dirname(job.file)),free=disk.bavail*disk.bsize
 if(total&&total>free)throw Error('Needs '+(total/2**30).toFixed(1)+' GB to extract, but only '+(free/2**30).toFixed(1)+' GB is free.')
 dir=fs.mkdtempSync(path.join(path.dirname(job.file),'Extracted-'))
 report({pct:0,total,dir})
 await archiver(['x','-aos','-bso0','-bsp1','-o'+dir,'--',job.file],password,{limit:6*3600000,onText:percentReader(pct=>report({pct,total}))})
 return dir
 }catch(e){
 if(dir)await fs.promises.rm(dir,{recursive:true,force:true})
 if(e.code!=='PASSWORD')throw e
 refusal=e
 }
 }
 throw refusal
}
module.exports={batch,save,restore,extract,percentReader,tagPasswords,idPasswords}

function archiveStart(name){
 return /\.(zip|rar|7z|001)$/i.test(name)&&! /\.part(?!0*1\.)\d+\.rar$/i.test(name)
}
function tracker(){
 const samples=new WeakMap()
 return function rate(job,bytes,now=Date.now(),active=job.status==='Downloading'){
 if(!active){samples.delete(job);return 0}
 const old=samples.get(job)
 if(!old||bytes<old.bytes||now-old.time>5000){
 samples.set(job,{time:now,bytes,speed:0});return 0
 }
 if(now-old.time<500)return old.speed
 const speed=(bytes-old.bytes)*1000/(now-old.time)
 samples.set(job,{time:now,bytes,speed})
 return speed
 }
}
module.exports.archiveStart=archiveStart
module.exports.tracker=tracker
