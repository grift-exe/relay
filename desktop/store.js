// Saved state survives a crash or power cut: flush first, then swap, and keep the previous copy.
const fs=require('node:fs')
function write(file,value){
 const tmp=file+'.tmp',fd=fs.openSync(tmp,'w',0o600)
 try{fs.writeFileSync(fd,JSON.stringify(value));fs.fsyncSync(fd)}finally{fs.closeSync(fd)}
 try{fs.renameSync(file,file+'.bak')}catch(e){if(e.code!=='ENOENT')throw e}
 fs.renameSync(tmp,file)
}
// A damaged file is set aside for inspection and never stops Relay from opening.
function read(file,fallback,valid=()=>true){
 for(const from of [file,file+'.bak']){
  let text
  try{text=fs.readFileSync(from,'utf8')}catch(e){if(e.code==='ENOENT')continue;throw e}
  try{
   const value=JSON.parse(text)
   if(valid(value))return value
  }catch{}
  try{fs.renameSync(from,from+'.damaged-'+Date.now())}catch{}
 }
 return fallback
}
module.exports={write,read}
