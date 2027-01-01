// Starting with the PS5: the user's own startup list always survives.
const {test}=require('node:test'),assert=require('node:assert/strict'),fs=require('node:fs'),os=require('node:os'),path=require('node:path'),zlib=require('node:zlib')
const {create,NAME,SLOT}=require('../desktop/autostart')
const file=path.join(fs.mkdtempSync(path.join(os.tmpdir(),'relay-autostart-')),NAME);fs.writeFileSync(file,'new payload')
const crc=s=>zlib.crc32(Buffer.from(s)),mine=['repo/kstuff@1','local/shadow','!5000']
function console_({list=mine,enabled=true,stored=null,present=true,other=false,error=null,keeps=true}={}){
 const c={list:[...list],enabled,stored,calls:[]}
 c.api=create({file:()=>file,
  read:async()=>present?{present,payloads_error:null,autoload_error:error,autoload:{enabled:c.enabled,delay_s:5,list:[...c.list]},
   payloads:[{filename:'kstuff.elf',slot:'repo/kstuff@1',folder:'repo/kstuff@1',path:'/x/kstuff.elf'},...(other?[{filename:'other.elf',slot:SLOT,folder:SLOT,path:'/x/other.elf'}]:[]),...(c.stored?[{filename:NAME,slot:SLOT,folder:SLOT,path:'/x/'+NAME}]:[])]}:{ok:true,present},
  post:async(route,body)=>{
   c.calls.push(route.split('/').pop())
   if(body.host&&body.addr)throw Error('duplicate field')  // the engine reads them as one
   if(route.endsWith('hash'))return {crc32:crc(c.stored)}
   if(route.endsWith('store')){if(c.stored&&!body.confirmed)return {ok:false,needs_confirm:true};c.stored='new payload';c.onStore?.();return {ok:true}}
   if(keeps){c.list=body.list;c.enabled=body.enabled}
   return {ok:true,autoload:{enabled:c.enabled,list:c.list}}
  }})
 return c
}
const never=()=>assert.fail('should not ask')
test('adds itself last and keeps the rest',async()=>{
 const c=console_();assert.deepEqual(await c.api.status('h'),{manager:true,on:false,current:null})
 assert.equal(await c.api.on('h',never),true);assert.deepEqual(c.list,[...mine,SLOT]);assert.deepEqual(await c.api.status('h'),{manager:true,on:true,current:true})
 c.calls.length=0;await c.api.on('h',never);assert.deepEqual(c.calls,['hash'],'a second press changes nothing')
})
test('a list changed while storing is kept as changed',async()=>{
 const c=console_();c.onStore=()=>c.list=['local/shadow'];await c.api.on('h',never);assert.deepEqual(c.list,['local/shadow',SLOT])
})
test('an old copy is replaced where it stands',async()=>{
 const list=[SLOT,'local/shadow'],c=console_({list,stored:'old'});assert.equal((await c.api.status('h')).current,false)
 await c.api.on('h',never);assert.equal(c.stored,'new payload');assert.deepEqual(c.list,list)
})
test('turning startup loading on asks about the others first',async()=>{
 const c=console_({enabled:false});let asked
 assert.equal(await c.api.on('h',x=>{asked=x;return false}),false);assert.deepEqual(asked,mine.slice(0,2));assert.deepEqual([c.calls,c.enabled,c.list],[[],false,mine])
 assert.equal(await c.api.on('h',()=>true),true);assert.equal(c.enabled,true)
})
test('turning it off removes one entry',async()=>{
 const c=console_({list:['a',SLOT,'b'],stored:'new payload'});await c.api.off('h');assert.deepEqual([c.list,c.enabled],[['a','b'],true])
})
test('nothing is written when something is unclear',async()=>{
 let c=console_({error:'unreadable'});await assert.rejects(c.api.on('h',never),/nothing was changed/);assert.deepEqual(c.calls,[])
 c=console_({other:true});await assert.rejects(c.api.on('h',never),/something else/);assert.deepEqual(c.calls,[])
 c=console_({present:false});assert.equal((await c.api.status('h')).manager,false);await assert.rejects(c.api.on('h',never),/not running/)
 c=console_({keeps:false});await assert.rejects(c.api.on('h',never),/did not keep/)
})
