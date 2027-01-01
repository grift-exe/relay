process.env.RELAY_ENGINE_EXTERNAL='1'  // no real engine: starting one takes 20 s here
const {app,BrowserWindow,net,dialog}=require('electron')
const fs=require('fs'),assert=require('assert/strict')
app.setPath('userData',fs.mkdtempSync('/tmp/relay-library-'))
const dir=fs.mkdtempSync(app.getPath('userData')+'/Relay-')
const file=dir+'/file-test.pkg'
fs.writeFileSync(file,'demo')
fs.writeFileSync(app.getPath('userData')+'/queue.json',JSON.stringify([{id:'fixture',gameKey:'PPSA12346',name:'test.pkg',file,status:'Complete'}]))
let cancelled=false
dialog.showMessageBox=async()=>{cancelled=true;return {response:0}}
const original=net.fetch.bind(net)
let fake=!process.env.RELAY_READ_LOCAL
net.fetch=async(url,options)=>{
 const u=new URL(url)
 if(u.hostname==='pegasus-dl.dev')return Response.json({catalogs:[]})
 assert.equal(u.hostname,'127.0.0.1')
 assert(!options.method||options.method==='GET')
 if(!fake)return original(url,options)
 const sample={
 consoles:{consoles:[{host:'192.0.2.1'}]},version:{},
 'ps5/apps/installed':{titles:[{title_id:'PPSA12345',title_name:'Sample'}]},
 'ps5/volumes':{volumes:[{writable:true,path:'/data',total_bytes:2048,free_bytes:1024}]},
 'ps5/appinfo':{ok:true,title_id:'PPSA12345',rows:[{key:'CONTENT_VERSION',val:'01.002.000'}]},
 'ps5/power/ddp-status':{system_version:'14420001'}
 }
 return Response.json(sample[u.pathname.slice(5)])
}
require('../desktop/index')
app.whenReady().then(async()=>{
 try{
 const w=BrowserWindow.getAllWindows()[0]||await new Promise(r=>app.once('browser-window-created',(_,x)=>r(x)))
 await new Promise(r=>w.webContents.once('did-finish-load',r))
 const js=s=>w.webContents.executeJavaScript(s)
 if(!fake){
 await js("go('Library');refreshLibrary()")
 console.log(await js('[consoleStatus,consoleTitles.size,drives.length]'))
 fake=true
 }
 await js("sources=[{id:'sample',name:'Test'}]; cache.set('sample',[{title:'Test',id:'PPSA12346',links:[]},{title:'Test',id:'PPSA12345',links:[{name:'USA Update 01.003',url:'https://example.org/file'}]}]);rebuild();go('Library');refreshLibrary()")
 assert.equal(await js("$('.storage progress').value"),1024)
 assert.equal(await js("document.querySelectorAll('.card').length"),2)
 await js("document.querySelector('[data-i=\"Multiple releases\"]').click()")
 assert.match(await js('main.innerText'),/PPSA12346[\s\S]*On PC[\s\S]*PPSA12345[\s\S]*Title detected · Launch unverified/i)
 await js("document.querySelector('[data-i=\"PC storage\"]').click();reviewStorage()")
 assert.equal(await js("$('.diskSize').textContent"),'4 B')
 await js("document.querySelector('.diskFilters [data-i=live]').click()")
 assert.equal(await js("$('.diskSize')"),null,'same name with another ID is excluded')
 await js("consoleTitles.set('PPSA12346',{id:'PPSA12346',cached:true});render()")
 assert.equal(await js("$('.diskSize')"),null,'cached matches are excluded')
 await js("consoleTitles.get('PPSA12346').cached=false;render()")
 assert.match(await js("$('.diskSummary').textContent"),/1 download set · 4 B/)
 await js("pcReview.rows[0].idle=false;render()")
 assert.equal(await js("$('.diskSize')"),null)
 await js("pcReview.rows[0].idle=true;pcReview.rows[0].complete=false;render()")
 assert.equal(await js("$('.diskSize')"),null)
 await js("pcReview.rows[0].complete=true;pcReview.rows[0].extracted=2;pcReview.rows.push({...pcReview.rows[0],id:'second',bytes:6,extracted:0});$('.diskFilters [data-i=multiple]').click()")
 assert.match(await js("$('.diskSummary').textContent"),/2 download sets · 10 B/)
 await js("$('.diskFilters [data-i=extracted]').click()")
 assert.match(await js("$('.diskSummary').textContent"),/1 download set · 4 B/)
 await js("q.value='unmatched';q.oninput()")
 assert.equal(await js("$('.diskSize')"),null)
 await js("q.value='';consoleTitles.delete('PPSA12346');q.oninput();reviewStorage()")
 await js("$('.diskFilters [data-i=all]').click()")
 await js("$('[data-a=erase]').click()")
 for(let i=0;i<30&&!cancelled;i++)await new Promise(r=>setTimeout(r,50))
 assert(cancelled&&fs.existsSync(file))
 await js("document.querySelector('[data-i=PS5]').click();$('.card').click()")
 await new Promise(r=>setTimeout(r,400))
 assert.match(await js("$('#versionNote').textContent"),/Catalog update 01.003/)
 console.log('Library UI passed');app.exit(0)
 }catch(e){console.error(e);app.exit(1)}
})
