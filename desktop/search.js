// Finds names the way people type them: "hi-fi rush", "spiderman", "gta 6", "hades ii", "ratchet and clank".
const search=(()=>{
 const LETTERS={ß:'ss',æ:'ae',œ:'oe',ø:'o',ð:'d',þ:'th',ł:'l'}
 const NUMBERS={ii:'2',iii:'3',iv:'4',v:'5',vi:'6',vii:'7',viii:'8',ix:'9',x:'10',xi:'11',xii:'12',xiii:'13',xiv:'14',xv:'15',xvi:'16'}
 const known=new Map()
 const plain=text=>String(text||'').replace(/^\[exfat\]\s*/i,'').normalize('NFD').replace(/\p{M}/gu,'').toLowerCase().replace(/[ßæœøðþł]/g,c=>LETTERS[c])
  .replace(/['’™®©]/g,'').replace(/[^\p{L}\p{N}]+/gu,' ').trim()
 // A name twice: as written, and with II as 2 and without "and", since lists disagree on both.
 function forms(text){
  let found=known.get(text)
  if(!found){
   const words=plain(text).split(' '),same=words.filter(w=>w!=='and').map(w=>NUMBERS[w]||w)
   found=[words,...(same.length&&same.join()!==words.join()?[same]:[])].map(list=>({words:list,spaced:' '+list.join(' '),joined:list.join(''),initials:list.map(w=>w[0]).join('')}))
   known.set(text,found)
  }
  return found
 }
 function rank(asked,name){
  if(name.spaced.startsWith(asked.spaced))return 0
  if(asked.words.every(w=>name.spaced.includes(' '+w)))return 1
  if(asked.joined.length<3)return -1   // one or two letters inside words would find everything
  if(name.initials.startsWith(asked.joined))return 1
  if(name.joined.includes(asked.joined))return 2
  return asked.words.every(w=>name.spaced.includes(w))?3:-1
 }
 // For what was typed: a function that says how well a name fits, 0 best and -1 not at all. `more` is anything else
 // worth finding it by, such as a title ID, and comes last.
 return typed=>{
  const query=plain(typed)
  if(!query)return ()=>0
  const asked=forms(query)
  return (name,more)=>{
   const named=forms(String(name||''))
   const ranks=asked.flatMap(a=>named.map(n=>rank(a,n))).filter(r=>r>=0)
   if(ranks.length)return Math.min(...ranks)
   const rest=more?forms(String(more))[0].spaced:''
   return rest&&asked[0].words.every(w=>rest.includes(' '+w)||w.length>3&&rest.includes(w))?4:-1
  }
 }
})()
if(typeof module!=='undefined')module.exports=search
