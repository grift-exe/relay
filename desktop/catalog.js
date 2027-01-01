function http(s){
 try {const u=new URL(s);if(['http:','https:'].includes(u.protocol)&&!u.username&&!u.password)return u.href}catch{}
}
// PlayStation's genre codes the way people say them, as in the PS5 app and on the phone page.
const GENRES={ROLE_PLAYING_GAMES:'Role-playing',SIMULATOR:'Simulation',EDUCATIONAL:'Family',CASUAL:'Arcade','MUSIC/RHYTHM':'Music'}
function genres(list){
 if(!Array.isArray(list))return
 return [...new Set(list.filter(g=>typeof g==='string'&&g.trim()).map(g=>GENRES[g.trim()]||(/^[A-Z_/]+$/.test(g.trim())?g.trim()[0]+g.trim().slice(1).toLowerCase().replaceAll('_',' '):g.trim())))].join(' / ')||undefined
}
// Sources publish the archive password in the listing itself.
function passwordsIn(text){
 const plain=String(text||'').replace(/<[^>]*>/g,'\n')
 return [...new Set([...plain.matchAll(/^\s*pass(?:word|code)?\s*[:=]\s*(\S{3,64})\s*$/gim)].map(m=>m[1]).concat([plain.match(/\bpass(?:word|code)\b(?:[^\n:=]{0,60}[:=]\s*"?([^\s"]{3,64})|[^\n:=]{0,30}\sis\s+(?:"([^"\n]{3,64})"|(\S{3,64})\s*(?=$|\n)))/i)].flatMap(m=>m?[m[1]||m[2]||m[3]]:[])))].slice(0,4)
}
function parse(d){
 const rows=Array.isArray(d)?d:d.packages||d.downloads||d.games
 if(!Array.isArray(rows)) throw Error('Expected packages, games or downloads')
 return rows.filter(x=>x?.title).map(x=>{
 const links=x.downloadLinks||x.links||x.uris||[x.url]
 const summary=[x.psn?.description,x.psn?.summary,x.summary,x.synopsis].find(t=>typeof t==='string'&&t.trim())
 return {summary:summary?.trim()||'',bytes:Number(x.sizeBytes)>0?Number(x.sizeBytes):null,format:String(x.description||'').match(/(?:^|[\n>])\s*Format:\s*([^\n<]{1,40})/i)?.[1].trim()||null,passwords:passwordsIn(x.description),release:x.psn?.releaseDate,age:x.psn?.minimumAge,shots:(Array.isArray(x.media?.images)?x.media.images:[]).filter(i=>i?.type==="SCREENSHOT").map(i=>http(i.url)).filter(Boolean).slice(0,10),title:String(x.title),id:x.titleId,date:x.createdAt||x.uploadDate,cover:http(x.posterUrl||x.cover),art:http(x.media?.images?.find?.(i=>i.type==='BACKGROUND_LAYER_ART')?.url||x.originalPosterUrl||x.banner),description:String(x.description||''),rating:x.psn?.rating,genre:genres(x.psn?.genres),links:(Array.isArray(links)?links:[links]).map(l=>({name:l?.name,url:http(l?.url||l)})).filter(l=>l.url)}
 })
}
module.exports={http,parse}

function direct(input){
 const u=new URL(input)
 if(['www.dropbox.com','dropbox.com'].includes(u.hostname)&&/^\/(s|scl\/fi)\//.test(u.pathname)){
 u.searchParams.delete('raw')
 u.searchParams.set('dl','1')
 }
 if(u.hostname==='github.com'&&/^\/[^/]+\/[^/]+\/blob\//.test(u.pathname)){
 u.hostname='raw.githubusercontent.com'
 u.pathname=u.pathname.replace('/blob/','/')
 }
 if(u.hostname==='drive.google.com'){
 const id=u.pathname.match(/^\/file\/d\/([\w-]+)/)?.[1]
 if(id)return 'https://drive.google.com/uc?export=download&id='+id
 }
 return u.href
}
module.exports.direct=direct
