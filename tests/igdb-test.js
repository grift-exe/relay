const {app,BrowserWindow,net}=require('electron'),assert=require('node:assert/strict'),fs=require('node:fs')
app.setPath('userData',fs.mkdtempSync(require('node:path').join(require('node:os').tmpdir(),'relay-igdb-')))
let calls=0,limited=true
net.fetch=async(url,options)=>{
 const u=new URL(url)
 if(u.hostname==='id.twitch.tv')return Response.json({access_token:'demo',expires_in:3600})
 if(u.hostname==='api.igdb.com'){
  calls++
  assert.equal(u.pathname,'/v4/games')
  const name=options.body.match(/search "(.*?)"/)[1]
  if(calls===12&&limited)return new Response('',{status:500})
  return Response.json(name==='Stray'?[]:[{id:calls,name,summary:"A story about <flight> & discovery.",platforms:[{name:'PlayStation 5'}],cover:{url:'//images.igdb.com/igdb/image/upload/t_thumb/a.jpg'}}])
 }
 if(u.hostname==='pegasus-dl.dev')return Response.json({catalogs:[]})
 throw Error('offline')
}
require('../desktop/index')
app.whenReady().then(async()=>{
 const win=await new Promise(r=>app.once('browser-window-created',(_,w)=>r(w)))
 await new Promise(r=>win.webContents.once('did-finish-load',r))
 const js=code=>win.webContents.executeJavaScript(code)
 const idle=async()=>{for(let i=0;i<450&&await js('!!igdbProgress');i++)await new Promise(r=>setTimeout(r,100));assert.equal(await js('igdbProgress'),'')}
 try{
  await js("api('igdbConnect','demo','demo').then(()=>{igdbConnected=true;go('Sources')})")
  const click="$('[data-a=igdbSync]').click()"
  await js(click)
  await new Promise(r=>setTimeout(r,800))
  assert.match(await js("$('[data-a=igdbSync]').textContent"),/Syncing \d+ \/ \d+/)
  await js("go('Discover');go('Sources')")
  assert(await js("$('[data-a=igdbSync]').disabled"))
  await idle()
  const partial=await js('igdbRows.length'),message=await js("$('output').textContent")
  console.log(message);assert.equal(partial,10);assert.match(message,/^IGDB search failed · HTTP 500 · 10 titles saved/)
  limited=false;const before=calls
  await js(click);await idle()
  console.log(await js("$('output').textContent"),'·',calls-before,'requests')
  assert.match(await js("$('output').textContent"),/1 not found/)
  assert.equal(await js("JSON.parse(localStorage.igdbRows).length"),await js('igdbRows.length'))
  assert(await js("sources=[{id:'sample',name:'Sample'}];cache.set('sample',[{title:'Sample',id:'PPSA98765',description:'Builds: 7',links:[]}]);rebuild();go('Discover');!!$('.collections button img')"))
  const prior=calls
  await js("detail(games[0])")
  for(let i=0;i<60&&!await js("$('#gameAbout').textContent.includes('discovery')");i++)await new Promise(r=>setTimeout(r,100))
  assert.match(await js("$('#gameAbout').textContent"),/A story about <flight> & discovery/)
  assert.equal(await js("$('.dump p').textContent"),'Builds: 7')
  assert(await js("!!$('#gameAbout + .dump')&&!$('#gameAbout flight')"))
  await js("gamePage();back()")
  assert.equal(calls,prior+1)
  assert(await js("!!$('.recentShelf')"))
  await js("$('[data-a=clearViewed]').click()")
  assert(await js("!$('.recentShelf')&&!localStorage.relayViewed"))
  console.log('IGDB sync, resume and collection artwork passed');app.exit(0)
 }catch(e){console.error(e);app.exit(1)}
})
