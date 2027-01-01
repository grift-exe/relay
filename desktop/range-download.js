const fs=require('node:fs')

const CONNECTIONS=4
const MIN_BYTES=128*1024*1024
const QUIET_MS=45000
const CHECKPOINT_BYTES=64*1024*1024

const progressBytes=job=>Math.min(Number(job.rangeTotal)||0,
 (Array.isArray(job.rangeProgress)?job.rangeProgress.reduce((sum,n)=>sum+(Number(n)||0),0):0))

async function cancel(body){try{await body?.cancel()}catch{}}

async function probe(fetcher,url,signal){
 const response=await fetcher(url,{signal:AbortSignal.any([signal,AbortSignal.timeout(QUIET_MS)]),headers:{'Accept-Encoding':'identity',Range:'bytes=0-0'}})
 if(response.status===416){await cancel(response.body);return 0}
 if(!response.ok){await cancel(response.body);throw Error('HTTP '+response.status)}
 const match=response.status===206&&/^bytes 0-0\/(\d+)$/i.exec(response.headers.get('content-range')||'')
 const total=match?Number(match[1]):0
 await cancel(response.body)
 return Number.isSafeInteger(total)&&total>MIN_BYTES?total:0
}

function unsupported(){return Object.assign(Error('The TorBox server does not support ranged downloads.'),{code:'RANGE_UNSUPPORTED'})}

async function segment({fetcher,url,total,index,job,handle,signal,checkpoint}){
 const start=Math.floor(total*index/CONNECTIONS)
 const end=Math.floor(total*(index+1)/CONNECTIONS)-1
 const length=end-start+1
 let received=Math.max(0,Math.min(length,Number(job.rangeProgress[index])||0))
 job.rangeProgress[index]=received
 while(received<length){
  const offset=start+received
  const quiet=new AbortController()
  let timer
  const reset=()=>{clearTimeout(timer);timer=setTimeout(()=>quiet.abort(Error('The connection went quiet')),QUIET_MS)}
  reset()
  try{
   const response=await fetcher(url,{signal:AbortSignal.any([signal,quiet.signal]),headers:{'Accept-Encoding':'identity',Range:'bytes='+offset+'-'+end}})
   if(response.status===200||response.status===416){await cancel(response.body);throw unsupported()}
   if(!response.ok){await cancel(response.body);throw Error('HTTP '+response.status)}
   const match=/^bytes (\d+)-(\d+)\/(\d+)$/i.exec(response.headers.get('content-range')||'')
   if(response.status!==206||!match||Number(match[1])!==offset||Number(match[2])!==end||Number(match[3])!==total){
    await cancel(response.body);throw unsupported()
   }
   const validator=response.headers.get('etag')||response.headers.get('last-modified')
   if(validator&&job.rangeValidator&&validator!==job.rangeValidator){await cancel(response.body);throw unsupported()}
   if(validator&&!job.rangeValidator)job.rangeValidator=validator
   if(!response.body)throw Error('Incomplete response')
   let position=offset
   // Coalesce small network chunks into one positional write per block.
   const block=Buffer.allocUnsafe(256*1024)
   let used=0
   async function writeBlock(buffer){
    let written=0
    while(written<buffer.length){
     const result=await handle.write(buffer,written,buffer.length-written,position+written)
     if(!result.bytesWritten)throw Error('Could not write download data')
     written+=result.bytesWritten
    }
    position+=buffer.length
    received+=buffer.length
    job.rangeProgress[index]=received
    const saving=checkpoint()
    if(saving)await saving
   }
   for await(const chunk of response.body){
    reset()
    if(position+used+chunk.byteLength>end+1)throw unsupported()
    if(!used&&chunk.byteLength>=block.length){
     await writeBlock(Buffer.from(chunk.buffer,chunk.byteOffset,chunk.byteLength))
     continue
    }
    for(let i=0;i<chunk.byteLength;){
     const count=Math.min(block.length-used,chunk.byteLength-i)
     block.set(chunk.subarray(i,i+count),used)
     used+=count;i+=count
     if(used===block.length){await writeBlock(block);used=0}
    }
   }
   if(used)await writeBlock(block.subarray(0,used))
   if(position!==end+1)throw Error('Incomplete response')
  }finally{clearTimeout(timer)}
 }
}

async function download({fetcher,url,file,job,signal,persist=()=>{}}){
 if(!job.parallel&&Number(job.total)>0&&Number(job.total)<=MIN_BYTES)return false
 const total=await probe(fetcher,url,signal)
 if(!total)return false
 const same=job.parallel&&Number(job.rangeTotal)===total&&Array.isArray(job.rangeProgress)&&fs.existsSync(file)
 if(!same){
  if(fs.existsSync(file))fs.rmSync(file,{force:true})
  job.rangeTotal=total
  job.rangeProgress=Array(CONNECTIONS).fill(0)
  delete job.rangeValidator
 }
 job.parallel=true
 job.total=total
 const done=progressBytes(job)
 const stats=fs.statfsSync(require('node:path').dirname(file))
 const free=stats.bavail*stats.bsize
 if(total-done>free)throw Object.assign(Error('Not enough free disk space for this download'),{code:'ENOSPC'})
 const handle=await fs.promises.open(file,fs.existsSync(file)?'r+':'w+')
 // One checkpoint per file. Other ranges can keep writing during the flush.
 let lastCheckpoint=done,saving=false
 function checkpoint(){
  const current=progressBytes(job)
  if(saving||current-lastCheckpoint<CHECKPOINT_BYTES)return
  saving=true
  return handle.sync().then(()=>{
   persist()
   lastCheckpoint=current
  }).finally(()=>{saving=false})
 }
 let failure=null
 const local=new AbortController()
 const workerSignal=AbortSignal.any([signal,local.signal])
 try{
  await handle.truncate(total)
  const workers=Array.from({length:CONNECTIONS},(_,index)=>segment({fetcher,url,total,index,job,handle,signal:workerSignal,checkpoint}).catch(error=>{
   if(!failure){failure=error;local.abort(error)}
   throw error
  }))
  await Promise.allSettled(workers)
  signal.throwIfAborted()
  if(failure?.code==='RANGE_UNSUPPORTED')return false
  if(failure)throw failure
  if(progressBytes(job)!==total)throw Error('Incomplete response')
  return true
 }finally{
  try{await handle.sync()}finally{await handle.close()}
 }
}

module.exports={download,progressBytes}
