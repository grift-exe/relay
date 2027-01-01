// Local checks for PS5 recomp recipes. Hashes identify a dump only.
const fs=require('node:fs'),path=require('node:path'),crypto=require('node:crypto')
const {recipes}=require('./recomps.json')
const recipe=recipes[0]
const byId=id=>recipes.find(entry=>entry.titleId===id)
function normalizedRom(input){
 const info=Buffer.isBuffer(input)?null:fs.statSync(input)
 if(info&&(!info.isFile()||info.size>64*1024*1024))throw Error('Choose an uncompressed N64 ROM file')
 const bytes=Buffer.isBuffer(input)?Buffer.from(input):fs.readFileSync(input)
 if(bytes.length<4||bytes.length%4||bytes.length>64*1024*1024)throw Error('Invalid N64 ROM size')
 const magic=bytes.subarray(0,4).toString('hex')
 if(magic==='80371240')return bytes
 if(magic==='37804012'){const out=Buffer.alloc(bytes.length);for(let i=0;i<bytes.length;i+=2){out[i]=bytes[i+1];out[i+1]=bytes[i]}return out}
 if(magic==='40123780'){const out=Buffer.alloc(bytes.length);for(let i=0;i<bytes.length;i+=4){out[i]=bytes[i+3];out[i+1]=bytes[i+2];out[i+2]=bytes[i+1];out[i+3]=bytes[i]}return out}
 throw Error('Unrecognized N64 byte order')
}
function identifyRom(input,recipe=recipes[0]){
 const rom=normalizedRom(input),sha1=crypto.createHash('sha1').update(rom).digest('hex')
 if(sha1!==recipe.input.sha1BigEndian)throw Error('Choose the '+recipe.input.revision+' ROM for '+recipe.name)
 return {sha1,bytes:rom}
}
function inspectTitle(root){
 const manifest=path.join(root,'sce_sys','param.json'),eboot=path.join(root,'eboot.bin')
 if(!fs.existsSync(eboot)||!fs.statSync(eboot).isFile())throw Error('The port archive is missing eboot.bin')
 let data
 try{data=JSON.parse(fs.readFileSync(manifest,'utf8'))}catch{throw Error('The port archive is missing a readable sce_sys/param.json')}
 if(data.titleId!==recipe.titleId&&data.title_id!==recipe.titleId&&data.titleid!==recipe.titleId)throw Error('The archive title ID does not match Wave Race 64')
 return {titleId:recipe.titleId,bytes:fs.statSync(eboot).size}
}
function stageTitle(root,romFile,destination){
 const port=inspectTitle(root),matched=identifyRom(romFile)
 if(fs.existsSync(path.join(root,'input.z64')))throw Error('The port folder already contains input.z64')
 fs.writeFileSync(path.join(root,'input.z64'),matched.bytes,{flag:'wx'})
 return { ...port,sha1:matched.sha1,destination }
}
module.exports={recipe,recipes,byId,normalizedRom,identifyRom,inspectTitle,stageTitle}
