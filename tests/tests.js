const {test}=require('node:test'),assert=require('node:assert/strict'),{parse,http}=require('../desktop/catalog')
test('Pegasus multipart',()=>assert.equal(parse({packages:[{title:'Example',downloadLinks:[{url:'https://example.org/a'},{url:'https://example.org/b'}]}]})[0].links.length,2))
test('JSON downloads',()=>assert.equal(parse({downloads:[{title:'Demo',uris:['https://example.org/']} ]})[0].links[0].url,'https://example.org/'))
test('ignore executable schemes',()=>assert.equal(http('javascript:alert(1)'),undefined))
test('reject unrelated files',()=>assert.throws(()=>parse({})))
const {batch,save,restore,extract}=require('../desktop/queue')
const fs=require('node:fs'),path=require('node:path')
const root=fs.mkdtempSync(path.join(require('node:os').tmpdir(),'relay-tests-'))
test('batch keeps volumes together without name collisions',()=>{
 const rows=batch('https://a.org/game.001\nhttps://a.org/game.002\nhttps://a.org/game.001\nhttps://a.org/game.001.part',root)
 assert.equal(rows.length,3)
 assert.equal(path.dirname(rows[0].file),path.dirname(rows[1].file))
 assert.notEqual(rows[0].file+'.part',rows[2].file)
})
test('reopening resumes what was interrupted and leaves paused items alone',()=>{
 const dir=folder(),file=path.join(dir,'queue.json'),done=put(path.join(dir,'done'))
 fs.writeFileSync(file,JSON.stringify(['Downloading','Retrying','Waiting','Paused','Failed'].map(status=>({file:path.join(dir,status),status})).concat({file:done,status:'Complete',unpacking:true})))
 const back=restore(file)
 assert.deepEqual(back.map(j=>j.status),['Waiting','Waiting','Waiting','Paused','Failed','Complete'])
 assert.equal(back[5].resumeUnpack,true)
})
const {direct}=require('../desktop/catalog')
test('normalize supported file shares, preserve signed links',()=>{
 assert.equal(direct('https://github.com/org/repo/blob/main/a.bin'),'https://raw.githubusercontent.com/org/repo/main/a.bin')
 assert.equal(direct('https://www.dropbox.com/scl/fi/id/a?rlkey=1&dl=0'),'https://www.dropbox.com/scl/fi/id/a?rlkey=1&dl=1')
 assert.equal(direct('https://drive.google.com/file/d/abc/view'),'https://drive.google.com/uc?export=download&id=abc')
 assert.equal(direct('https://example.org/x?sig=A%2FB'),'https://example.org/x?sig=A%2FB')
})
test('protected multipart 7z rejects incorrect password and restores exact bytes',async()=>{
 const tool=path.join(__dirname,'..','vendor',process.platform+'-'+process.arch,process.platform==='win32'?'7z.exe':'7zz')
 const source=path.join(root,'fixture')
 const file=path.join(root,'protected.7z')
 const data=require('node:crypto').randomBytes(50000)
 fs.writeFileSync(source,data)
 require('node:child_process').execFileSync(tool,['a','-pfixture','-mhe=on','-v16k',file,source])
 const job={file:file+'.001',status:'Complete'}
 await assert.rejects(extract(job,'wrong'),/password/)
 const dir=await extract(job,'fixture')
 assert.deepEqual(fs.readFileSync(path.join(dir,'fixture')),data)
})
const {firmware,recommend,bundles,fitFor}=require('../desktop/recommend')
const profile={fw:'14.42',domains:['example.org']}
const example=(name,i=0)=>({name,url:'https://example.org/'+i})
test('read PS5 software version conservatively',()=>{
 assert.equal(firmware('14420001'),'14.42')
 assert.equal(firmware('09500001'),'9.50')
 assert.equal(firmware('invalid'),null)
})
test('skip uncertain releases and non-base packages',()=>{
 for(const name of ['USA 14.xx Base','USA 15.xx Base','EUR 14.43 Base','USA 5.xx BackPort 4.xx','USA 5.xx Base DLC','USA 5.xx Update','v01.000 Base','USA 4.xx Game (DLC)','USA 4.xx Base part 2']){
 assert.equal(recommend([{links:[example(name)]}],profile),null,name)
 }
})
test('sort volumes and skip gaps or unsupported mirrors',()=>{
 const links=[2,1].map(i=>example('USA 5.xx Base - Test part '+i,i))
 assert.deepEqual(recommend([{links}],profile).items.map(x=>x.num),[1,2])
 assert.equal(recommend([{links}],{...profile,domains:[]}),null)
 assert.equal(recommend([{links}],{...profile,fw:null}),null)
 assert.equal(bundles([...links,example('USA 5.xx Base - Test part 4',4)])[0].valid,false)
})
test('live payload and package title evidence ranks compatible candidates first',()=>{
 const at=(name,id)=>({name,url:'https://c.test/'+id})
 const profile={fw:'14.60',gameId:'PPSA12345',domains:['c.test'],capabilities:{fakePackage:false,compressedGames:true,shadowMount:true},held:[
  {url:'https://c.test/pkg',files:[{name:'PPSA12345.pkg',size:40e9}]},
  {url:'https://c.test/zstd',files:[{name:'PPSA12345.zstd',size:42e9}]}
 ]}
 const choice=recommend([{source:'a',links:[at('FPKG - Game','pkg'),at('zstd - Game','zstd')]}],profile)
 assert.equal(choice.format,'compressed')
 assert.equal(choice.fit.status,'supported')
 assert.deepEqual(fitFor('fpkg',profile,'PPSA12345.pkg'),{status:'blocked',reasons:['kstuff is not active on the PS5']})
 assert.equal(fitFor('fpkg',{...profile,capabilities:{...profile.capabilities,fakePackage:true}},'PPSA54321.pkg').status,'blocked')
 assert.equal(fitFor('fpkg',{...profile,capabilities:{...profile.capabilities,fakePackage:true}},'PPSA12345.pkg').status,'supported')
})
test('speed uses byte deltas and resets on pause',()=>{
 const rate=require('../desktop/queue').tracker(),job={status:'Downloading'}
 assert.equal(rate(job,100,0),0)
 assert.equal(rate(job,1100,1000),1000)
 job.status='Paused';assert.equal(rate(job,1100,2000),0)
 job.status='Downloading';assert.equal(rate(job,1100,3000),0)
})
test('only select direct mirrors with matching file, release and source',()=>{
 const link=(host,region='USA',name='file.zip')=>({name:region+' 5.xx Base - '+host,url:'https://'+host+'.test/'+name})
 const r=recommend([{source:'a',links:[link('one'),link('two'),link('three','EUR'),link('four','USA','other.zip')]},{source:'b',links:[link('five')]}],{fw:'14.42',domains:[]})
 assert.deepEqual(r.mirrors,['https://two.test/file.zip'])
})
const {inventory,newerUpdate}=require('../desktop/library')
test('cached library is scoped to the selected console',async()=>{
 const data=await inventory(async route=>{
 if(route==='games/installed')return [{title_id:'A',hosts:['mine']},{title_id:'B',hosts:['other']}]
 throw Error('offline')
 },'mine')
 assert.deepEqual(data.titles.map(t=>[t.id,t.cached]),[['A',true]])
 assert.equal(data.drives.length,0)
})
test('live inventory excludes system entries and placeholder storage',async()=>{
 const data=await inventory(async route=>route.includes('volumes')?{volumes:[{path:'/data',total_bytes:100,free_bytes:20,writable:true},{is_placeholder:true,writable:true,total_bytes:120}]}:{titles:[{title_id:'A'},{title_id:'B',system:true}]},'mine')
 assert.equal(data.titles.length,1)
 assert.deepEqual(data.drives,[{name:'/data',total:100,free:20}])
})
test('explicit newer catalog patches only',()=>{
 const variants=[{links:['Update 01.010','DLC Update 01.020','Backport Update 02.000','12.xx Base'].map(name=>({name}))}]
 assert.equal(newerUpdate('01.009.000',variants),'01.010')
 assert.equal(newerUpdate('01.010.000',variants),null)
 assert.equal(newerUpdate('',variants),null)
})
const feed=require('../desktop/discovery')
test('daily selection changes, ignores weak signals and groups editions',()=>{
 const now=Date.parse('2026-12-28')
 const game=(title,votes=700,score=4.6,release='2026-12-01')=>({title,art:'a',cover:'b',release,rating:{votes,score}})
 const pool=[game('Demo DLC'),game('Bad',2000,3),game('Tiny',4,5),game('Later',900,5,'2027-02-01'),game('A Deluxe Edition'),...Array.from('ABCDEFGHIJK').map(x=>game(x))]
 const day=t=>feed.build(pool,new Map(),t).picks.map(p=>feed.key(p[0]))
 const fresh=feed.build(pool,new Map(),now).fresh.map(feed.key)
 assert.equal(fresh.length,11)
 assert.equal(fresh.filter(k=>k==='a').length,1)
 assert.deepEqual(day(now),day(now+500))
 assert.notDeepEqual(day(now),day(now+86400000))
 assert.equal(new Set(day(now)).size,5)
})
test('every visible collection has six entries when six catalog matches exist',()=>{
 const find=(list,name)=>list.find(g=>g.title.toLowerCase().includes(name.toLowerCase()))
 const sets=feed.collectionMatches(Array.from({length:8},(_,i)=>({title:'Game '+i})),[['One','','Game 0|Game 1|Game 2|Game 3|Game 4|Game 5|Game 6|Game 7'.split('|')]],find)
 assert.equal(sets[0].count,8)
 assert.equal(sets[0].complete,true)
 const short=feed.collectionMatches([{title:'Game 0'}],[['One','','Game 0|Game 1|Game 2|Game 3|Game 4|Game 5'.split('|')]],find)[0]
 assert.equal(short.items.length,6)
 assert.equal(short.count,1)
 assert.equal(short.complete,false)
})
const igdb=require('../desktop/igdb')
const ps5=[{name:'PlayStation 5'}]
test('IGDB matching prefers the base PlayStation game',()=>{
 const found=[{id:1,name:'Demon\'s Souls',platforms:[{name:'PlayStation 3'}]},{id:2,name:'Demon\'s Souls: Digital Deluxe Edition',platforms:ps5},{id:3,name:'Demon\'s Souls',platforms:ps5}]
 assert.equal(igdb.pick('Demon Souls',found).id,3)
 assert.equal(igdb.pick('Hades 2',[{id:4,name:'Hades',platforms:ps5},{id:5,name:'Hades II',platforms:ps5}]).id,5)
 assert.equal(igdb.pick('Hades',[{id:5,name:'Hades II',platforms:ps5}]),undefined)
 assert.equal(igdb.pick('Starfield',[{id:6,name:'Starfield: Shattered Space',platforms:ps5}]),undefined)
})
test('search finds games however the name is typed, closest first, in all three apps',async()=>{
 const names=['Hi Fi RUSH Deluxe Edition','Marvels Spider-Man 2','Hades 2','Grand Theft Auto VI','Ratchet & Clank: Rift Apart','Pokémon Legends','Demon’s Souls','Final Fantasy VII Rebirth','Astray','Stray','Astro Bot','S.T.A.L.K.E.R. 2']
 const search=require('../desktop/search'),app=await import('../relay-ps5/app/games.js')
 const fitting=Function(require('node:fs').readFileSync(require('node:path').join(__dirname,'../relay-ps5/web/index.html'),'utf8').match(/const NUMBERS = [\s\S]*?(?=\/\* End of names \*\/)/)[0]+';return fitting')()
 const id=n=>n==='Astro Bot'?'PPSA21567':'PPSA00000',made=()=>names.map(name=>({name,votes:0}))
 const ways={
  desktop:typed=>{const fits=search(typed);return names.map(n=>[fits(n,id(n)),n]).filter(([r])=>r>=0).sort((a,b)=>a[0]-b[0]).map(([,n])=>n)},
  ps5:typed=>app.find(made().map(g=>({...g,poster:g.name,rows:[[0,0,id(g.name),'']]})),typed).found.map(g=>g.name),
  phone:typed=>fitting(made().map(g=>({...g,rows:[[0,0,g.name,id(g.name)]]})),typed).map(g=>g.name)}
 for(const [where,find] of Object.entries(ways)){
  for(const [typed,name] of [['hi-fi rush',0],['hifi rush',0],['HI FI',0],['spiderman',1],['spider man 2',1],['hades ii',2],['Hades II',2],['gta',3],['gta 6',3],['gta vi',3],['ratchet and clank',4],['ratchet & clank',4],['pokemon',5],['demons souls',6],["demon's souls",6],['final fantasy 7',7],['ff7',7],['final fantasy v',7],['rift ratchet',4],['ppsa21567',10],['21567',10],['stalker 2',11]])assert.equal(find(typed)[0],names[name],where+': '+typed)
  assert.deepEqual(find('stray'),['Stray','Astray'],where+': a whole word comes before the inside of one')
  assert.deepEqual(find('st'),['Stray'],where+': two letters only start words')
  assert.equal(find('').length,names.length,where);assert.equal(find(' - ').length,names.length,where);assert.deepEqual(find('zelda'),[],where)
 }
 assert.equal(search('media')('ShadowMount','mounts media folders'),4)
})
test('IGDB sends one plain search per title and retries rate limits',async()=>{
 const sent=[]
 const search=igdb.client(async body=>{sent.push(body);return sent.length===1?new Response('',{status:429}):Response.json([{id:7,name:'Stray',platforms:ps5,cover:{url:'//images.igdb.com/igdb/image/upload/t_thumb/a.jpg'}}])},{gap:1,backoff:1})
 const rows=await search(['Stray'])
 assert.equal(sent.length,2)
 assert(!sent[0].includes('query games'))
 assert.equal(rows[0].cover,'https://images.igdb.com/igdb/image/upload/t_cover_big/a.jpg')
 assert.deepEqual(rows[0].aliases,['Stray'])
 await assert.rejects(igdb.client(async()=>new Response('',{status:429}),{gap:1,backoff:1})(['Stray']),/rate limiting/)
})
const files=require('../desktop/files')
const folder=()=>fs.mkdtempSync(path.join(root,'Relay-'))
const put=(file,data='x')=>{fs.mkdirSync(path.dirname(file),{recursive:true});fs.writeFileSync(file,data);return file}
const finished=(dir,name)=>({id:name,name,status:'Complete',file:put(path.join(dir,'file-'+name))})
test('an archive offers Extract, then Send, and never sends the archive',()=>{
 const dir=folder(),job=finished(dir,'game.rar'),jobs=[job]
 assert.equal(files.step(job,jobs),'extract')
 job.unpacking=true;assert.equal(files.step(job,jobs),'extracting');delete job.unpacking
 job.folder=path.join(dir,'Extracted-a')
 put(job.folder+'/[SITE]-PPSA12345/PPSA12345-app0/sce_sys/param.json','{"titleId":"PPSA12345"}')
 put(job.folder+'/[SITE]-PPSA12345/Note.txt')
 assert.equal(files.step(job,jobs),'send')
 const item=files.payload(job,'/data')
 assert.equal(item.kind,'upload_dir')
 assert.deepEqual(item.request,{src_dir:path.join(job.folder,'[SITE]-PPSA12345','PPSA12345-app0'),dest_root:'/data/homebrew/PPSA12345'})
 assert.equal(files.payload(job,'/mnt/ext1/homebrew/').target,'/mnt/ext1/homebrew/PPSA12345')
 job.transfer='q';job.ps={status:'running'};assert.equal(files.step(job,jobs),'sending')
 job.ps.status='failed';assert.equal(files.step(job,jobs),'send')
 job.ps.status='done';job.sent=1;assert.equal(files.step(job,jobs),'sent')
 fs.rmSync(job.folder,{recursive:true});assert.equal(files.step(job,jobs),'extract')
})
test('images, packages and mixed folders get the right destination',()=>{
 const dir=folder(),job=finished(dir,'game.zip');job.folder=path.join(dir,'Extracted-b')
 put(job.folder+'/a/Game.exfat')
 assert.deepEqual(files.payload(job).request,{src:path.join(job.folder,'a','Game.exfat'),dest:'/data/homebrew/Game.exfat'})
 fs.rmSync(job.folder,{recursive:true});put(job.folder+'/one.pkg')
 assert.deepEqual(files.payload(job).request,{source:{host_file:path.join(job.folder,'one.pkg')}})
 put(job.folder+'/two.pkg')
 assert.deepEqual(files.payload(job).request,{src_dir:job.folder,dest_root:'/data/game'})
 const plain=finished(dir,'plain.pkg');assert.equal(files.payload(plain).kind,'install');assert(files.installs(plain))
})
test('volumes act as one archive and wait for each other',()=>{
 const dir=folder(),jobs=['g.part1.rar','g.part2.rar','other.rar','other.r00'].map(n=>finished(dir,n))
 assert.deepEqual(jobs.map(j=>files.step(j,jobs)),['extract','part','extract','part'])
 jobs[1].status='Paused';assert.equal(files.step(jobs[0],jobs),'waiting')
 assert.equal(files.setOf(jobs[0],jobs).length,2)
})
test('delete removes one set and leaves everything else',async()=>{
 const dir=folder(),jobs=['g.part1.rar','g.part2.rar','keep.bin'].map(n=>finished(dir,n))
 jobs[0].folder=path.join(dir,'Extracted-c');put(jobs[0].folder+'/x/y')
 await files.erase(files.setOf(jobs[0],jobs))
 assert.deepEqual(fs.readdirSync(dir),['file-keep.bin'])
 await files.erase([jobs[2]]);assert(!fs.existsSync(dir))
 const stray=finished(fs.mkdtempSync(path.join(root,'mine-')),'a.bin')
 await assert.rejects(files.erase([stray]),/outside/);assert(fs.existsSync(stray.file))
 const job=finished(folder(),'b.zip');job.folder=root
 await assert.rejects(files.erase([job]),/moved/);assert(fs.existsSync(job.file))
})
const {percentReader}=require('../desktop/queue')
test('extraction progress ignores the opening phase and only moves forward',()=>{
 const seen=[],read=percentReader(p=>seen.push(p))
 for(const chunk of ['  0M Scan ./x\b\b\b\b 84% 2','56 Open\b\b\b\b   \b\b  0%\b\b','\b\b 14% 80\b\b\b 2','9% 130 - a/50% off.wav\b\b\b 29%\b\b 100%\b\b'])read(chunk)
 assert.deepEqual(seen,[0,14,29,100])
})
test('known passwords are tried in turn, leftovers are removed, size is reported',async()=>{
 const tool=path.join(__dirname,'..','vendor',process.platform+'-'+process.arch,process.platform==='win32'?'7z.exe':'7zz')
 for(const [name,flags] of [['open.7z',[]],['hidden.7z',['-mhe=on']],['zip.zip',[]]]){
 const dir=folder(),source=put(path.join(dir,'source'),require('node:crypto').randomBytes(300000)),job=finished(dir,name)
 fs.rmSync(job.file)
 require('node:child_process').execFileSync(tool,['a','-pSuperPSX',...flags,job.file,source])
 await assert.rejects(extract(job,['','nope']),{code:'PASSWORD'})
 assert(!fs.readdirSync(dir).some(f=>f.startsWith('Extracted-')),name)
 const reports=[],out=await extract(job,['','DLPSGAME.COM','SuperPSX'],p=>reports.push(p))
 assert.equal(fs.statSync(path.join(out,'source')).size,300000)
 assert.equal(reports[0].total,300000);assert.equal(fs.readdirSync(dir).filter(f=>f.startsWith('Extracted-')).length,1)
 }
})
test('listing passwords are read from text and HTML',()=>{
 const read=description=>parse({packages:[{title:'x',description,downloadLinks:[]}]})[0].passwords
 assert.deepEqual(read('Region: USA\nPassword: DLPSGAME.COM\n\nPassword: DLPSGAME.COM'),['DLPSGAME.COM'])
 assert.deepEqual(read('<p>Password: SuperPSX</p>'),['SuperPSX'])
 assert.deepEqual(read('Solve the password: a puzzle about doors'),[])
})
const homebrew=require('../desktop/homebrew')
const recomp=require('../desktop/recomp')
test('recomp matcher normalizes N64 byte order and refuses other revisions',()=>{
 const rom=Buffer.alloc(0x200000);Buffer.from('80371240','hex').copy(rom)
 const hash=require('node:crypto').createHash('sha1').update(rom).digest('hex'),recipe={...recomp.recipe,input:{...recomp.recipe.input,sha1BigEndian:hash}}
 const original=recomp.recipe.input.sha1BigEndian
 try{
  recomp.recipe.input.sha1BigEndian=hash
  assert.equal(recomp.identifyRom(rom).sha1,hash)
  const half=Buffer.alloc(rom.length);for(let i=0;i<rom.length;i+=2){half[i]=rom[i+1];half[i+1]=rom[i]}
  assert.deepEqual(recomp.normalizedRom(half),rom)
  const word=Buffer.alloc(rom.length);for(let i=0;i<rom.length;i+=4){word[i]=rom[i+3];word[i+1]=rom[i+2];word[i+2]=rom[i+1];word[i+3]=rom[i]}
  assert.deepEqual(recomp.normalizedRom(word),rom)
  assert.throws(()=>recomp.identifyRom(Buffer.alloc(rom.length)))
  assert.throws(()=>recomp.identifyRom(Buffer.alloc(20)))
 }finally{recomp.recipe.input.sha1BigEndian=original}
})
test('homebrew list is unique, sorted by stars and offers only GitHub files',()=>{
 assert.equal(new Set(homebrew.list.map(p=>p.repo.toLowerCase())).size,homebrew.list.length)
 const [first,...rest]=homebrew.merge([{full_name:homebrew.list[5].repo.toUpperCase(),stargazers_count:9,owner:{}}])
 assert.equal(first.repo,homebrew.list[5].repo);assert(rest.every(p=>p.stars===null))
 const file=(name,host='github.com')=>({name,size:1,download_count:1,browser_download_url:'https://'+host+'/a/'+name})
 assert.deepEqual(homebrew.assets({assets:[file('tool.exe'),file('SHA256SUMS'),file('PPSA1.zip.sig'),file('app.elf'),file('bad.elf','evil.test')]}).map(a=>[a.name,a.kind]),[['app.elf','PS5']])
})
test('payloads are run, not extracted or copied',()=>{
 const job=finished(folder(),'app.elf');assert.equal(files.step(job,[job]),'run');job.sent=1;assert.equal(files.step(job,[job]),'ran')
})
test('compact versions come first, with the full-size one kept as a choice',()=>{
 const p={fw:'14.42',domains:['cloud.test']},at=(name,n)=>({name,url:'https://cloud.test/'+n})
 const variants=[{source:'a',links:[at('USA 9.xx Base - Akirabox','base')]},{source:'b',bytes:50e9,format:'zstd',links:[at('zstd · Viki - pt.2','z2'),at('zstd · Viki - pt.1','z1')]},{source:'c',bytes:45e9,format:'FPKG',links:[at('FPKG · Viki','big')]},{source:'d',bytes:40e9,format:'FPKG',links:[at('FPKG · Viki','small'),at('FPKG · Viki - DLC','dlc')]}]
 const best=recommend(variants,p)
 assert.deepEqual([best.format,best.size,best.items[0].url,best.full.items[0].url],['fpkg',40e9,'https://cloud.test/small','https://cloud.test/base'])
 const newer=recommend(variants,{...p,fw:'14.60'})
 assert.equal(newer.format,'compressed');assert.deepEqual(newer.items.map(i=>i.num),[1,2])
 const none=links=>assert.equal(recommend([{source:'a',links}],p),null)
 none([at('Fpkg - 4.xx BackPort',1)]);none([at('Original files FPKG - Viki',1)]);none([at('15.xx Fpkg - Viki',1)]);none([at('Dump - Viki',1)]);none([at('USA 9.xx Base RAR #1 - Viki',1)]);none([at('zstd · Viki - pt.2',1)])
 assert.equal(recommend([{source:'a',bytes:9,links:[at('Fpkg - A',1),at('Dump - A',2)]}],p).size,null)
})
const {grabber}=require('../desktop/grab')
function lab(answers,rowsOf=()=>[]){
 let clock=0,readyWith=null;const sent=[],moved=[]
 const g=grabber({now:()=>clock,submit:async url=>{sent.push(url);const a=answers[url];if(a instanceof Error)throw a;return {webdownload_id:a}},rows:async()=>{const r=rowsOf();if(r instanceof Error)throw r;return r},ready:async x=>{moved.push(x.items.map(i=>i.id));return readyWith}})
 return {g,sent,moved,go:async(ms=5000)=>{clock+=ms;await g.tick()},install:v=>readyWith=v}
}
const oops=(message,status,code='')=>Object.assign(Error(message),status?{status,code}:{})
const okRow=(id,url)=>({id,original_url:url,download_present:true,size:9e8,files:[{id:0,name:'a.rar',size:9e8}]})
const to=(...lists)=>({game:{k:'g',title:'G'},routes:lists.map(urls=>({host:'h',urls}))})
test('a dead, failed, fake or stalled link moves on to the next one',async()=>{
 let rows=[]
 const l=lab({dead:oops('gone',400,'BAD_LINK'),failed:1,page:2,slow:3,good:4},()=>rows)
 l.g.start(to(['dead'],['failed'],['page'],['slow'],['good']))
 await l.go();assert.deepEqual(l.sent,['dead','failed'])
 rows=[{id:1,download_state:'failed (Host)'}];await l.go();assert.equal(l.sent.at(-1),'page')
 rows=[{...okRow(2,'page'),files:[{id:0,name:'index.html',size:900}]}];await l.go();assert.equal(l.sent.at(-1),'slow')
 rows=[{id:3,download_state:'downloading',progress:.2}];await l.go();await l.go(9*60000);assert.equal(l.sent.at(-1),'slow')
 await l.go(2*60000);assert.equal(l.sent.at(-1),'good')
 rows=[okRow(4,'good')];await l.go();assert.deepEqual(l.moved,[['4']]);assert.equal(l.g.grabs.length,0)
 assert(l.g.dead.has('1')&&!l.g.dead.has('4'))
})
test('busy accounts and lost connections wait instead of using up links',async()=>{
 const answers={a:oops('too many',400,'ACTIVE_LIMIT')};let rows=[]
 const l=lab(answers,()=>rows),g=l.g.start(to(['a'],['b']))
 await l.go();assert.equal(g.at,0);await l.go();assert.equal(l.sent.length,1,'waits a minute')
 answers.a=oops('offline');await l.go(61000);await l.go(16000);assert.equal(g.at,0);assert.match(g.error,/No connection/)
 rows=oops('offline');await l.go(16000);assert.equal(g.status,'sending')
 rows=[];answers.a=7;await l.go(16000);rows=[{id:7,download_state:'queued'}];await l.go(3600000);assert.equal(g.at,0,'a queue is not a stall');assert.equal(g.items[0].queued,true)
 const m=lab({a:oops('used up',400,'MONTHLY_LIMIT')}),x=m.g.start(to(['a'],['b']));await m.go();assert.deepEqual([x.status,x.at],['failed',0])
})
test('all parts must arrive, links are reused and nothing starts twice',async()=>{
 let rows=[okRow(9,'p1')]
 const l=lab({p2:10},()=>rows);l.install({web:'9'})
 const g=l.g.start(to(['p1','p2']));assert.equal(l.g.start(to(['zzz'])),g)
 await l.go();assert.deepEqual(l.sent,['p2'],'already on TorBox');assert.equal(l.moved.length,0)
 rows=[okRow(9,'p1'),okRow(10,'p2')]
 const saved=JSON.parse(JSON.stringify(l.g.dump())),k=lab({},()=>rows);k.g.load(saved);await k.go();assert.deepEqual(k.moved,[['9','10']],'survives a restart')
 await l.go();assert.deepEqual([g.status,g.install],['ready',{web:'9'}]);await l.go();assert.equal(l.moved.length,1)
})
test('links TorBox holds win, without swapping in a bigger version',()=>{
 const p={fw:'14.42',domains:['cloud.test'],held:['https://odd.test/z','https://cloud.test/full']},at=(name,url)=>({name,url})
 const best=recommend([{source:'a',links:[at('Fpkg - A','https://cloud.test/f'),at('USA 9.xx Base - A','https://cloud.test/full'),at('zstd - B','https://odd.test/z')]}],p)
 assert.deepEqual([best.items[0].url,best.held],['https://odd.test/z',true])
 assert.deepEqual(best.routes.map(r=>r.format),['compressed','fpkg']);assert.equal(best.full.routes.length,1)
})
test('real file names and sizes beat what the listing says',()=>{
 const G=1e9,file=(url,name,gb)=>({url:'https://c.test/'+url,files:[{name,size:gb*G}]}),at=(name,url)=>({name,url:'https://c.test/'+url})
 const pick=(links,held)=>recommend([{source:'a',links}],{fw:'14.42',domains:['c.test'],held})
 // Astro Bot: 'FFPFSC' was the full dump, and the real one was called a backport.
 let best=pick([at('Folder · Data (FFPFSC)','app'),at('Viki (Backport 4.xx)','ffp'),at('USA 9.xx BackPort 7.xx - A','patch'),at('USA 9.xx Base - A part 1','x1'),at('USA 9.xx Base - A part 2','x2')],
 [file('app','PPSA21564-app.rar',40),file('ffp','AstroBot.ffpfsc',45),file('patch','backport.rar',.03),file('x1','one.rar',40),file('x2','two.rar',40)])
 assert.deepEqual([best.items[0].url,best.format,best.size],['https://c.test/ffp','compressed',45*G]);assert.equal(best.routes.length,1)
 assert.deepEqual([best.full.items.length,best.full.routes.map(r=>r.items[0].url.slice(-2))],[1,['x1','x2']],'separate copies are not joined')
 best=pick([at('Fpkg - A','z'),at('Game FPKG · v1 - B','p'),at('Fpkg - Vault','stub')],[file('z','Game-Compressed.7z',35),file('p','Game.pkg',36),file('stub','Game.pkg',.001)])
 assert.deepEqual(best.routes.map(r=>r.items[0].url.slice(-1)),['p','z'],'plain package first, empty file never')
 assert.equal(pick([at('Folder · Data (FFPFSC)','new')],[]),null,'contradicting labels are not trusted')
 assert.equal(pick([at('zstd - A','v')],[file('v','Game.part2.rar',10)]),null)
 best=pick([at('zstd - A pt.1','v1'),at('zstd - A pt.2','v2')],[file('v1','Game ZSTD.part1.rar',10),file('v2','Game ZSTD.part2.rar',3)]);assert.equal(best.items.length,2)
})
test('a smaller version that turns out full-size is skipped before it downloads',async()=>{
 let rows=[{...okRow(1,'a'),files:[{id:0,name:'PPSA1-app.rar',size:9e8}]}]
 const l=lab({a:1,b:2},()=>rows),g=l.g.start({game:{k:'g',title:'G'},routes:[{host:'h',urls:['a'],format:'compressed'},{host:'h',urls:['b'],format:'fpkg'}]})
 await l.go();assert.equal(g.at,1);assert.match(g.tried[0].reason,/full-size/)
})
const {twins,streaming}=require('../desktop/recommend')
test('another release of the same game is offered only when it streams',()=>{
 const p={fw:'14.42',domains:['c.test'],capabilities:{fakePackage:true},held:[{url:'https://c.test/eur',files:[{name:'PPSA00002-Astro.pkg',size:35e9}]},{url:'https://c.test/zip',files:[{name:'Astro-Compressed.7z',size:30e9}]}]}
 const game=(id,title,url)=>({id,title,variants:[{source:'a',links:[{name:'Fpkg - A',url:'https://c.test/'+url}]}]})
 const usa=game('PPSA00001','ASTRO BOT','usa'),eur=game('PPSA00002','Astro Bot™'.replace('™',''),'eur'),jpn=game('PPSA00003','Astro Bot','zip'),other=game('PPSA00004','Astro Bot Remake','eur'),ps4=game('CUSA00001','Astro Bot','eur')
 const all=[usa,eur,jpn,other,ps4]
 assert.deepEqual(twins(usa,all),[eur,jpn]);assert.equal(streaming(usa,all,p).game,eur)
 assert.equal(streaming(usa,[usa,jpn,other,ps4],p),null);assert.equal(streaming(usa,all,{...p,capabilities:{fakePackage:false}}),null)
})
const {ready,packageLinks}=require('../desktop/recommend')
test('ready games need a real, full-size package that TorBox holds',()=>{
 const link=(name,n)=>({name,url:'https://c.test/'+n}),g=(id,...links)=>({id,title:id,variants:[{links}]})
 const files=new Map([['https://c.test/a',[{name:'PPSA00001-A.pkg',size:9e9}]],['https://c.test/dlc',[{name:'PPSA00002-D.pkg',size:9e9}]],['https://c.test/zip',[{name:'PPSA00003-A.7z',size:9e9}]],['https://c.test/tiny',[{name:'PPSA00004-T.pkg',size:9e6}]]])
 const good=g('PPSA00001',link('Fpkg - A','a'),link('Dump - A','zip'))
 const profile={fw:'14.42',capabilities:{fakePackage:true}}
 assert.deepEqual(packageLinks(good).length,1);assert.equal(ready(good,files,profile).size,9e9)
 for(const bad of [g('PPSA00002',link('Fpkg - DLC','dlc')),g('PPSA00003',link('Fpkg - A','zip')),g('PPSA00004',link('Fpkg - A','tiny')),g('CUSA00001',link('Fpkg - A','a')),g('PPSA00005',link('Fpkg 15.xx+ - A','a'))])assert.equal(ready(bad,files,'14.42'),null,bad.id)
 assert.equal(ready(good,files,{...profile,fw:'14.60'}).size,9e9)
})

const {installCheck}=require('../desktop/library')
test('install checks compare individual drives and exclude placeholders and images',async()=>{
 const drive={writable:true,path:'/data',total_bytes:100,free_bytes:40}
 const volumes=[drive,{...drive,path:'/usb'},{...drive,is_placeholder:true,free_bytes:100},{...drive,source_image:'mounted',free_bytes:100}]
 const read=async route=>route==='ps5/volumes?addr=mine'?{volumes}:null
 const low=await installCheck(read,'mine',60)
 assert.equal(low.warn,true)
 assert.match(low.detail,/No reported drive/)
 volumes[1].free_bytes=60
 assert.equal((await installCheck(read,'mine',60)).warn,false)
})
test('install checks distinguish unknown storage from no console response',async()=>{
 const offline=await installCheck(async()=>{throw Error('offline')},'mine',100)
 assert.equal(offline.warn,true)
 assert.match(offline.detail,/Could not verify/)
 const live=await installCheck(async route=>route.endsWith('?console=mine')?{system_version:'14420001'}:{volumes:[{writable:true,total_bytes:100,free_bytes:null}]},'mine',100)
 assert.equal(live.warn,false)
 assert.match(live.detail,/Free space unavailable/)
})

test('storage review counts volumes and extraction once and protects active sets',async()=>{
 const set=batch('https://example.org/a.part1.rar\nhttps://example.org/a.part2.rar',root)
 for(const j of set)fs.writeFileSync(j.file,'1234')
 const folder=set[0].folder=path.join(path.dirname(set[0].file),'Extracted-demo')
 fs.mkdirSync(folder)
 fs.writeFileSync(path.join(folder,'game'),'12345678')
 const [partial]=batch('https://example.org/demo.bin',root)
 fs.writeFileSync(partial.file+'.part','123')
 const result=await files.storageReview([partial,...set,{cloud:{}}],j=>j===set[1])
 assert.deepEqual(result.rows.map(r=>[r.bytes,r.parts,r.extracted,r.idle]),[[16,2,8,false],[3,1,0,true]])
 assert.equal(result.skipped,0)
})

test('storage review requires every tracked volume on disk for a completed set',async()=>{
 const set=batch('https://example.org/review.part1.rar\nhttps://example.org/review.part2.rar',root)
 for(const j of set)Object.assign(j,{status:'Complete',gameKey:'PPSA12345'})
 const complete=async()=> (await files.storageReview(set,()=>false)).rows[0].complete
 fs.writeFileSync(set[0].file,'first')
 assert.equal(await complete(),false)
 fs.writeFileSync(set[1].file,'second')
 assert.equal(await complete(),true)
 set[1].gameKey='PPSA12346'
 assert.equal(await complete(),false)
})

test('catalog keeps synopsis separate from technical notes',()=>{
 const [g]=parse([{title:'Sample',psn:{description:'Explore an island.'},description:'Format: Archive'}])
 assert.equal(g.summary,'Explore an island.')
 assert.equal(g.description,'Format: Archive')
 assert.equal(parse([{title:'Example',description:'Builds: 1'}])[0].summary,'')
})
test('game summaries reject loose subtitle matches and accept roman numerals',()=>{
 assert.equal(igdb.pick('Space Race',[{name:'Space Race: Other World',platforms:ps5}],true),undefined)
 assert.equal(igdb.pick('Hades 2',[{name:'Hades II',platforms:ps5}],true).name,'Hades II')
})
test('personal picks favor library genres and exclude known editions and patches',()=>{
 const game=(title,genre)=>({title,genre,cover:'cover'})
 const pool=[game('One','RPG'),game('One Deluxe Edition','RPG'),game('Other','RPG'),game('Demo','RPG'),game('Fast','Racing'),game('Three','Puzzle')]
 assert.deepEqual(feed.forYou(pool,[pool[0]],[game('Speed','Racing')]).map(g=>g.title),['Other','Fast'])
 assert.deepEqual(feed.forYou(pool,[],[]),[])
})

test('install progress uses terminal metrics and nested queue metrics',()=>{
 const {uploadProgress}=require('../desktop/files')
 assert.deepEqual(uploadProgress({progress:{metrics:{served_bytes:50959433,total_bytes:4733178953}}},null,{bytes:3,total:7}),{bytes:50959433,total:4733178953})
 assert.deepEqual(uploadProgress({}, {metrics:{served_bytes:7,total_bytes:7}}, {bytes:3,total:7}),{bytes:7,total:7})
 assert.deepEqual(uploadProgress({progress:{bytes_sent:12,total_bytes:10}},null),{bytes:10,total:10})
 assert.deepEqual(uploadProgress({},null,{bytes:3,total:7}),{bytes:3,total:7})
})

test('console tasks match the title and preserve reported progress',()=>{
 const {consoleTask}=require('../desktop/files')
 const job={name:'METALGEAR1AND2.pkg',gameKey:'PPSA14408',ps:{name:'Metal Gear & Metal Gear 2'}}
 const task={kind:'install',title_id:'PPSA14408',state:'running',bytes_done:250,bytes_total:1000}
 assert.deepEqual(consoleTask([task],job),{state:'running',bytes:250,total:1000})
 assert.equal(consoleTask([{...task,title_id:'PPSA00001',name:job.ps.name}],job),null)
 assert.equal(consoleTask([{...task,kind:'copy'}],job),null)
 assert.equal(consoleTask([task,task],job),null)
 assert.deepEqual(consoleTask([{kind:'install',name:job.ps.name,state:'queued'}],job),{state:'queued',bytes:0,total:0})
})

test('console estimates require moving recent byte counters',()=>{
 const {consoleEstimate}=require('../desktop/files')
 const task={state:'running',bytes:100,total:1000}
 const first=consoleEstimate([],task,1000)
 assert.equal(first.left,null)
 const next=consoleEstimate(first.samples,{...task,bytes:250},16000)
 assert.equal(next.speed,10)
 assert.equal(next.left,75)
 const stalled=consoleEstimate(next.samples,{...task,bytes:250},62000)
 assert.equal(stalled.left,null)
 assert.equal(consoleEstimate(next.samples,{...task,state:'paused',bytes:250},31000).samples.length,0)
 assert.equal(consoleEstimate(next.samples,{...task,bytes:50},31000).left,null)
 assert.equal(consoleEstimate(next.samples,{...task,total:2000,bytes:300},31000).left,null)
 assert.equal(consoleEstimate(next.samples,{...task,bytes:1000},31000).left,null)
})

test('PC streams stall after 90 seconds without a new high byte count',()=>{
 const job={cloud:{},transfer:'q1',ps:{kind:'install',direct:false,total:100}}
 const item={job_id:'j1',status:'running'}
 const sample=(prev,at,bytes,phase='install')=>files.streamSample(prev,job,item,{phase,metrics:{served_bytes:bytes}},at)
 let s=sample(null,0,51)
 for(let t=2000;t<90000;t+=2000){
 s=sample(s,t,t%4000?50:51)
 assert.equal(s.stalled,false)
 }
 s=sample(s,90000,51)
 assert.equal(s.stalled,true)
 assert.equal(sample(s,92000,52).stalled,false)
 assert.equal(sample(s,102000,51).stalled,false)
 assert.equal(sample(s,92000,51,'verify'),null)
 assert.equal(sample(s,92000,100),null)
 assert.equal(sample(s,92000,undefined),null)
 item.job_id='j2'
 assert.equal(sample(s,92000,51).stalled,false)
 for(const state of ['queued','paused','done','failed']){
 item.status=state
 assert.equal(sample(s,92000,51),null)
 }
 item.status='running'
 job.ps.direct=true
 assert.equal(sample(s,92000,51),null)
 job.ps.direct=false
 delete job.cloud
 assert.equal(sample(s,92000,51),null)
})

test('direct monitoring follows active large downloads past two hours and stops on final states',()=>{
 const ps={status:'done',kind:'install',direct:true,verdict:'unverified'}
 const job={cloud:{},ps,sent:1000}
 const now=1000+7200000
 assert.equal(files.watchConsole(job,now-1),true)
 assert.equal(files.watchConsole(job,now),false)
 ps.consoleProgress={state:'running',lastActive:now-15000}
 assert.equal(files.watchConsole(job,now),true)
 assert.equal(files.watchConsole(job,now+120000),false)
 for(const state of ['completed','done','failed','cancelled','canceled']){
 ps.consoleProgress.state=state
 assert.equal(files.watchConsole(job,now-1),false)
 }
 delete ps.consoleProgress
 for(const verdict of ['may_not_launch','failed']){
 ps.verdict=verdict
 assert.equal(files.watchConsole(job,now-1),false)
 }
 ps.verdict='installed';assert.equal(files.watchConsole(job,now-1),true)
 ps.verdict='unverified';ps.direct=false
 assert.equal(files.watchConsole(job,now-1),false)
})

test('losing a console task preserves last progress without inventing completion or an ETA',()=>{
 const read=files.consoleReading
 const task={state:'running',bytes:51,total:100}
 const live=read({},task,true,false,{speed:2,left:25},5000)
 assert.equal(live.speed,2)
 const stale=read(live,null,false,false,{},20000)
 assert.equal(stale.stale,true)
 assert.equal(stale.bytes,51)
 assert.equal(stale.left,null)
 const missing=read(stale,null,true,false,{},35000)
 assert.equal(missing.state,'missing')
 assert.equal(missing.bytes,51)
 assert.equal(missing.lastActive,5000)
 assert.equal(missing.speed,null)
 const resumed=read(missing,{...task,bytes:65},true,false,{},50000)
 assert.equal(resumed.bytes,65)
 assert.equal(resumed.stale,false)
 assert.equal(read(resumed,null,true,true,{},65000).state,'running')
 const title=read(resumed,null,true,true,{},85000)
 assert.equal(title.state,'title_seen')
 assert.equal(read({},null,true,false,{},0).state,'waiting')
})

test('partial status messages keep known totals and do not fabricate zero progress',()=>{
 assert.deepEqual(files.uploadProgress({progress:{metrics:{served_bytes:61}}},{metrics:{total_bytes:0}},{bytes:51,total:100}),{bytes:61,total:100})
 const task=files.consoleTask([null,{title_id:'PPSA00001',state:'RUNNING',bytes_total:123}],{gameKey:'PPSA00001'})
 assert.deepEqual(task,{bytes:null,total:123,state:'running'})
 assert.equal(files.consoleEstimate([],task,10).left,null)
 const prior=[{at:0,bytes:1,total:123}]
 assert.equal(files.consoleEstimate(prior,{...task,bytes:51},50000).speed,null)
})

test('an eight-hour direct transfer keeps bounded estimates and survives short task gaps',()=>{
 const ps={kind:'install',status:'done',direct:true,verdict:'unverified'}
 const job={cloud:{},ps,sent:1}
 const total=1920*64*1024**2
 let samples=[]
 for(let tick=1;tick<=1920;tick++){
 const now=1+tick*15000
 assert.equal(files.watchConsole(job,now),true)
 const lost=tick%113===0
 const task=lost?null:{bytes:tick*64*1024**2,total,state:tick===1920?'completed':'downloading'}
 const estimate=files.consoleEstimate(samples,task,now)
 samples=estimate.samples
 assert.ok(samples.length<=9)
 ps.consoleProgress=files.consoleReading(ps.consoleProgress,task,true,false,estimate,now)
 if(lost){
 // One missed reading is within the 30-second grace period.
 assert.equal(ps.consoleProgress.stale,true)
 assert.equal(ps.consoleProgress.left,null)
 }else if(samples.length>1){
 assert.equal(estimate.left,(1920-tick)*15)
 }
 }
 assert.equal(files.watchConsole(job,1+1920*15000),false)
 assert.equal(ps.consoleProgress.state,'completed')
 assert.equal(ps.consoleProgress.bytes,total)
})

test('every app signs up through the same referral link',()=>{
 const fs=require('fs'),url=require('../desktop/project-config.json').torboxReferralUrl
 assert(fs.readFileSync('relay-ps5/web/index.html','utf8').includes('SIGNUP = "'+url+'"'),'the Relay PS5 page')
 assert.equal(fs.readFileSync('relay-ps5/app/assets/signup.txt','utf8'),url,'the PS5 app: run relay-ps5/app-build/build.sh')
})
test("the script on Relay PS5's page can be read",()=>{
 const page=require('fs').readFileSync('relay-ps5/web/index.html','utf8'),scripts=[...page.matchAll(/<script>([\s\S]*?)<\/script>/g)]
 assert(scripts.length)
 for(const [,code] of scripts)new (require('vm').Script)(code)
})
test('every app says the same about copyright and sources',()=>{
 const fs=require('fs'),read=file=>fs.readFileSync(file,'utf8'),plain=text=>text.replace(/\\'/g,"'")
 const long=read('README.md').split('## Copyright and sources\n\n')[1].split('\n')[0]
 assert(long.length>200)
 for(const file of ['desktop/ui.js','relay-ps5/web/index.html','relay-ps5/README.md'])assert(plain(read(file)).includes(long),file)
 const short=read('relay-ps5/app/settings.jsx').match(/const NOTICE = "(.+)";/)[1]
 assert(plain(read('desktop/ui.js')).includes(short),'Sources')
})
test('project referral links accept only HTTPS TorBox addresses',()=>{
 const {referralUrl}=require('../desktop/referral')
 assert.equal(referralUrl('https://torbox.app/subscription?ref=example'),'https://torbox.app/subscription?ref=example')
 for(const value of [null,'','http://torbox.app','https://torbox.app.evil.example','https://user@torbox.app','https://torbox.app:8080','javascript:alert(1)']){
 assert.equal(referralUrl(value),null)
 }
})

test('Transfer Doctor gives safe guidance without exposing raw errors or paths',()=>{
 const {diagnose}=require('../desktop/doctor')
 const report=diagnose({file:'/private/file',error:'HTTP 429 https://example.org/?token=secret',status:'Failed',ps:{status:'failed',error:'timeout'}})
 assert.match(report.checks[0].detail,/PS5 is awake/)
 assert.match(report.checks[1].detail,/limiting/)
 assert.doesNotMatch(JSON.stringify(report),/secret|example.org|private|token/)
 assert.equal(diagnose({ps:{status:'running'}},{stalled:true}).checks[0].title,'Stream stalled')
 assert.equal(diagnose({ps:{status:'running'}},{engineOffline:true}).checks[0].title,'PS5Upload offline')
 assert.match(diagnose({ps:{status:'failed',reason:'stream_unreachable'}}).checks[0].detail,/connect back to this PC/)
 assert.match(diagnose({ps:{status:'failed',reason:'destructive_guard'}}).checks[0].detail,/protected/)
 const stalled=diagnose({ps:{status:'failed',reason:'stalled',stopped:{covered:91,total:100,rereading:false,same_as_before:false}}})
 assert.match(stalled.checks[0].detail,/stopped requesting at 91% for five minutes/)
 assert.match(stalled.checks[0].detail,/Retry PC stream/)
 assert.doesNotMatch(JSON.stringify(stalled),/example\.org|token|private/)
 const repeated=diagnose({ps:{status:'failed',reason:'stalled',stopped:{covered:91,total:100,rereading:true,same_as_before:true}}})
 assert.match(repeated.checks[0].detail,/same package offset/)
 assert.match(diagnose({ps:{status:'done',direct:true,consoleProgress:{state:'failed'}}}).checks[0].title,/task stopped/)
})

test('queue moves only waiting local downloads and preserves active jobs',()=>{
 const {moveWaiting}=require('../desktop/doctor')
 const jobs=[{id:'a',status:'Waiting'},{id:'b',status:'Downloading'},{id:'c',status:'Waiting'},{id:'d',status:'Waiting',cloud:{}}]
 assert.equal(moveWaiting(jobs,'a',-1),false)
 assert.equal(moveWaiting(jobs,'b',1),false)
 assert.equal(moveWaiting(jobs,'d',-1),false)
 assert.equal(moveWaiting(jobs,'c',-1),true)
 assert.deepEqual(jobs.map(j=>j.id),['c','b','a','d'])
 assert.equal(moveWaiting(jobs,'a',-1,j=>j.id==='a'),false)
})

require('./engine-bridge-test')
test('recognition keeps failed installs separate from registered titles',()=>{
 const {recognition,titleLabel}=require('../desktop/library')
 const titles=[{id:'PPSA14408',title:'Metal Gear',cached:false}]
 const failed={gameKey:'PPSA14408',ps:{kind:'install',console:'192.168.1.20',status:'cancelled'}}
 const other={...failed,ps:{...failed.ps,console:'192.168.1.21'}}
 assert.equal(recognition(titles,[failed],'192.168.1.20')[0].recognition,'failed')
 assert.match(titleLabel(recognition(titles,[failed],'192.168.1.20')[0]),/Last install failed/)
 assert.equal(recognition(titles,[other],'192.168.1.20')[0].recognition,'unverified')
 const active={...failed,ps:{...failed.ps,status:'running'}}
 assert.equal(recognition(titles,[failed,active],'192.168.1.20')[0].recognition,'active')
 assert.match(titleLabel({...titles[0],cached:true}),/Cached/)
 assert.match(titleLabel(titles[0]),/Launch unverified/)
})
require('./stream-check-test')
test('engine header-only signal offers recovery without waiting 90 seconds',()=>{
 const job={cloud:{},transfer:'q',ps:{kind:'install',direct:false,total:1000}}
 const s=files.streamSample(null,job,{job_id:'j',status:'running'},{phase:'install',waiting:'header_only',metrics:{served_bytes:22}},100)
 assert.equal(s.headerOnly,true);assert.equal(s.stalled,true)
})
test('the tag before an archive name is tried as its password',()=>{
 const {tagPasswords}=require('../desktop/queue')
 assert.deepEqual(tagPasswords('(SITE.COM)-PPSA00001-app.rar'),['(SITE.COM)','SITE.COM'])
 assert.deepEqual(tagPasswords('[site] Game.7z'),['[site]','site'])
 for(const name of ['Game (USA).rar','()x.rar','(open.rar','',undefined])assert.deepEqual(tagPasswords(name),[])
 const {idPasswords}=require('../desktop/queue')
 assert.deepEqual(idPasswords('ppsa00001-app.rar'),['PPSA00001','00001']);assert.deepEqual(idPasswords('Game.rar'),[])
})
test('passwords written as a sentence are read',()=>{
 const read=description=>require('../desktop/catalog').parse([{title:'G',description,downloadLinks:[{name:'a',url:'https://a.test/g.rar'}]}])[0].passwords
 assert.deepEqual(read('Notes: Password to extract: Abc12'),['Abc12'])
 assert.deepEqual(read('Notes: Password for the rar is "abdo", without them quotes'),['abdo'])
 assert.deepEqual(read('Notes: The password is PPSA00001'),['PPSA00001'])
 assert.deepEqual(read('Password: one'),['one'])
 assert.deepEqual(read('Notes: Password to extract: 00001 Voice: English'),['00001'])
 assert.deepEqual(read('A password is needed to enter the vault'),[])
})
test('the PS5 app draws its address as a QR code',async()=>{
 const {qr,runs}=await import('../relay-ps5/app/qr.js')
 const cells=qr('http://192.168.1.20:8135'),text=cells.map(row=>row.map(dark=>dark?'#':'.').join('')).join('\n')
 // zbarimg read this very drawing back as the address
 assert.equal(require('node:crypto').createHash('sha256').update(text).digest('hex').slice(0,16),'e7014ba285dcd3a4')
 assert.equal(runs(cells).reduce((sum,run)=>sum+run[2],0),text.split('#').length-1)
 assert.equal(qr(''),null);assert.equal(qr('x'.repeat(33)),null)
})
test('the PS5 app says what is newer than an installed game',async()=>{
 const {above,newer,news,offer,summary,tagOf}=await import('../relay-ps5/app/updates.js'),{transfers,controls,shortName}=await import('../relay-ps5/app/downloads.js')
 const size=n=>n/1e9+' GB',now=2e12,game=(title_id,version,kind='store')=>({title_id,version,kind}),row=(id,version)=>[0,1,id,version]
 assert(above('01.000.014','01.000.012')&&above('02.000.000','01.900.000')&&!above('01.000.012','1.000.012')&&!above('01.000.9','01.000.010'))
 const found=(title_id,state,next,more)=>({title_id,state,next,size:3e9,needs:'',...more}),updates={state:'idle',title_id:'',error:'',at:now/1000-600,games:[found('PPSA00001','ready','01.000.004'),found('PPSA00002','firmware','01.100.000',{needs:'14.50'}),found('PPSA00003','listed','01.000.014',{size:0}),found('PPSA00004','base','01.200.000')]}
 const old=game('PPSA00001','01.000.003'),say=(one,listed)=>news(updates,listed,one,now,size)
 assert.equal(tagOf(updates,null,old),'Update');assert.match(say(old),/Version 1\.000\.004 is out, up to 3 GB/)
 assert.equal(offer(updates,game('PPSA00001','01.000.004')),null,'installed since')
 assert.match(say(game('PPSA00002','01.000.000')),/needs system software 14\.50/);assert.match(say(game('PPSA00004','01.000.000')),/another edition/)
 // One that is not from the store: only a listed download helps, and only a version that can be compared counts.
 const own=game('PPSA00003','01.000.012','package')
 assert.match(say(own,null),/only fit games from its store/);assert.equal(newer({rows:[row('PPSA00003','1.06'),row('PPSA00003','v01.000.012'),row('PPSA00009','01.000.014'),row('PPSA00003','')]},own),'')
 const listed={rows:[row('PPSA00003','01.000.013'),row('PPSA00003','v01.000.014')]};assert.equal(newer(listed,own),'1.000.014');assert.equal(tagOf(null,listed,own),'Newer');assert.match(say(own,listed),/1\.000\.014 is listed on its game page/);assert.equal(newer(listed,{...own,kind:'store'}),'')
 assert.match(say(game('PPSA00008','01.000.000')),/Up to date when Relay last checked, 10 min ago/);assert.equal(news(null,null,old,now,size),'')
 assert.equal(summary(null,[],now),null);assert.equal(summary({state:'idle',at:0,error:''},[],now).label,'Check for updates');assert.equal(summary({...updates,state:'checking',done:3,of:12},[],now).part,.25)
 assert.equal(summary(updates,[old,own],now).title,'1 update ready');assert.equal(summary({...updates,error:'No connection'},[],now).text,'No connection')
 const [moving]=transfers({stream:{id:1,name:'Night Ferry [PPSA00001] v01.000.004.pkg',state:'streaming',update:true,size:9,inst_bytes:3}},[],new Map())
 assert.equal(moving.name,'Night Ferry');assert.equal(moving.status,'Updating');assert.equal(controls(moving)[1].label,'Stop update');assert.equal(shortName('Night Ferry (PPSA00001).pkg'),'Night Ferry')
})
test('genres read the way people say them',()=>{
 const genre=genres=>parse([{title:'G',psn:{genres},links:['https://a.test/g']}])[0].genre
 assert.equal(genre(['ACTION','ROLE_PLAYING_GAMES','MUSIC/RHYTHM','UNIQUE']),'Action / Role-playing / Music / Unique');assert.equal(genre(['SIMULATION','SIMULATOR']),'Simulation','two codes for one thing');assert.equal(genre(['Hack and slash']),'Hack and slash')
 assert.equal(genre([]),undefined);assert.equal(genre('ACTION'),undefined);assert.equal(genre([null,' ']),undefined)
})
test('the PS5 app sorts the homebrew catalog and knows what is newer',async()=>{
 const {collect,groups,standing}=await import('../relay-ps5/app/homebrew.js'),{transfers,controls}=await import('../relay-ps5/app/downloads.js'),{find,matcher}=await import('../relay-ps5/app/games.js')
 const app=(id,name,category,more)=>({id,titleid:id.slice(0,9),name,category,status:'available',format:'zip',size:5e6,version:'v2',content_version:'01.000.010',downloads:5,updated:'2026-12-01T10:00:00Z',conflicts_with:[],icon_small:`https://x/${id}-256.png?v=1`,...more})
 const index={apps:[app('PPSA00001','Tide Player','video',{downloads:90}),app('PPSA00002','Lantern 64','emulators',{updated:'2026-12-30T10:00:00Z'}),app('PPSA00003','Pier Store','store',{downloads:900}),app('PPSA00004','Soon','emulators',{status:'coming_soon'}),app('PPSA00005','Image','emulators',{format:'ffpkg'}),app('PPSA00006','Odd','brand-new-kind')],
  shared:[app('PPSA00001','Tide Player','video'),app('PPSA00002-other','Lantern Too','emulators',{conflicts_with:['PPSA00002']}),app('FAKE00001','Fake','tools')]}
 const apps=collect(index),one=name=>apps.find(app=>app.name===name)
 assert.deepEqual(apps.map(app=>app.name),['Tide Player','Lantern 64','Pier Store','Odd','Lantern Too'],'what Relay can install, each once')
 assert.equal(one('Lantern Too').id,'PPSA00002');assert.equal(one('Lantern Too').app,'PPSA00002-other');assert.equal(one('Tide Player').icon,'https://x/PPSA00001.png?v=1')
 const shelves=groups(apps),names=title=>shelves.find(shelf=>shelf.title===title).games.map(app=>app.name)
 assert.equal(names('Most downloaded')[0],'Tide Player');assert(!names('Most downloaded').includes('Pier Store'));assert.equal(names('Just updated')[0],'Lantern 64')
 assert.deepEqual(names('Stores'),['Pier Store']);assert.deepEqual(names('More'),['Odd'],'a category that is new to Relay still shows');assert(!shelves.some(shelf=>shelf.title==='Tools'))
 // The phone page has its own copy of this, and shows the same shelves and states.
 const {above}=await import('../relay-ps5/app/updates.js'),phone=Function('above',require('node:fs').readFileSync('relay-ps5/web/index.html','utf8').match(/const GROUPS = [\s\S]*?(?=\/\* End of homebrew \*\/)/)[0]+';return {collect,groups,stands}')(above)
 const theirs=phone.collect(index),brief=app=>[app.key,app.app,app.id,app.name,app.group,app.author,app.version,app.newest,app.bytes,app.votes,app.updated,app.reach,app.twins]
 assert.deepEqual(theirs.map(brief),apps.map(brief));assert.deepEqual(phone.groups(theirs).map(([title,list])=>[title,list.map(app=>app.key)]),shelves.map(shelf=>[shelf.title,shelf.games.map(app=>app.key)]))
 for(const [n,app] of apps.entries())for(const version of ['01.000.009','01.000.010','1.000.011',''])assert.equal(phone.stands(theirs[n],{version}),standing(app,{version}),app.name+' '+version)
 const have=version=>({title_id:'PPSA00001',version}),tide=one('Tide Player')
 assert.equal(standing(tide,null),'');assert.equal(standing(tide,have('01.000.009')),'Update');assert.equal(standing(tide,have('01.000.010')),'Installed');assert.equal(standing(tide,have('01.000.011')),'Installed');assert.equal(standing(tide,have('')),'Installed')
 assert.equal(standing(one('Lantern Too'),have('01.000.001')),'Installed','nothing says which of the two is here')
 assert.equal(find(apps,'lantern 64').found[0].name,'Lantern 64');assert.equal(matcher(apps)('Tide_ Player PPSA00001.zip','x'),tide)
 const after=more=>transfers({after:{name:'Tide Player PPSA00001.zip',title:'',path:'/data/homebrew/Tide Player PPSA00001.zip',kind:'app',code:'',error:'',...more}},[],new Map(),true)[0]
 assert.equal(after({state:'done'}).name,'Tide Player');assert.match(after({state:'done'}).status,/^Installed/)
 assert.deepEqual(controls(after({state:'failed',code:'sum'})).map(one=>one.label),['Clear'],'a wrong file is gone, so it can not be tried again');assert.deepEqual(controls(after({state:'failed',code:'open'})).map(one=>one.label),['Try again','Clear'])
})
test('the PS5 app knows which game a file is',async()=>{
 const {matcher}=await import('../relay-ps5/app/games.js')
 const game=(key,name,id)=>({key,name,id}),plain=game('starhall','Star Hall','PPSA00001'),deluxe=game('starhalldeluxe','Star Hall Deluxe Edition','PPSA00001'),ferry=game('nightferry','Night Ferry','')
 const match=matcher([deluxe,plain,ferry])
 assert.equal(match('Star.Hall.PS5-PPSA00001-v01.005.pkg','Star Hall PS5'),plain)
 assert.equal(match('[SITE]-Star.Hall.Deluxe.Edition-PPSA00001.rar','Star Hall Deluxe Edition'),deluxe)
 assert.equal(match('(SITE.COM)-ppsa00001-app.rar','x'),plain,'only an ID: the plainest edition')
 assert.equal(match('Night_Ferry.zip','Night Ferry'),ferry)
 assert.equal(match('Else-PPSA00009.pkg','Else'),null)
})
const hasExfat=['mkfs.exfat','fsck.exfat'].every(tool=>!require('node:child_process').spawnSync(tool,['-V']).error)
test('the PS5 app packs into one exFAT image that checks out clean',{skip:!hasExfat&&'needs exfatprogs'},()=>{
 const fs=require('node:fs'),path=require('node:path'),{spawnSync}=require('node:child_process')
 const dir=fs.mkdtempSync(path.join(require('node:os').tmpdir(),'relay-image-')),app=path.join(dir,'PPSA98135'),out=path.join(dir,'Relay.exfat')
 const make=()=>spawnSync('python3',[path.join(__dirname,'../relay-ps5/app-build/make-image.py'),app,out],{encoding:'utf8'})
 try{
  fs.mkdirSync(path.join(app,'sce_sys'),{recursive:true});fs.mkdirSync(path.join(app,'notices/deep'),{recursive:true})
  assert.notEqual(make().status,0,'a folder without the app is refused');assert(!fs.existsSync(out))
  const big=Buffer.alloc(200000,'relay')
  fs.writeFileSync(path.join(app,'eboot.bin'),big);fs.writeFileSync(path.join(app,'sce_sys/param.json'),'{}');fs.writeFileSync(path.join(app,'notices/empty'),'')
  for(let i=0;i<40;i++)fs.writeFileSync(path.join(app,'notices/deep','a-name-longer-than-fifteen-letters-'+i+'.txt'),'file '+i)
  const made=make();assert.equal(made.status,0,made.stderr)
  const check=spawnSync('fsck.exfat',['-n',out],{encoding:'utf8'});assert.equal(check.status,0);assert.match(check.stdout,/clean\. directories 4, files 43/)
  const image=fs.readFileSync(out);assert.equal(image.length%65536,0);assert(image.indexOf(big)%65536===0,'a file starts on a cluster and lies in one piece')
 }finally{fs.rmSync(dir,{recursive:true,force:true})}
})
