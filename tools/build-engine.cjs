// Build the pinned upstream source for the current host. Run explicitly before packaging.
const {execFileSync}=require('node:child_process')
const fs=require('node:fs'),path=require('node:path'),os=require('node:os')
const root=path.join(__dirname,'..')
const revision='e546d8d4a7c5c57507aaa03bb5d3b6cda81691fe'
const upstream='https://github.com/phantomptr/ps5upload.git'
const source=path.resolve(process.env.RELAY_ENGINE_SOURCE||path.join(root,'.engine-source'))
const debug=process.argv.includes('--debug')
const run=(cmd,args,cwd,env=process.env)=>execFileSync(cmd,args,{cwd,env,stdio:'inherit'})
const output=(cmd,args,cwd)=>execFileSync(cmd,args,{cwd,encoding:'utf8'}).trim()
if(!fs.existsSync(source)){
 fs.mkdirSync(source,{recursive:true})
 run('git',['init'],source)
 run('git',['remote','add','origin',upstream],source)
 run('git',['fetch','--depth','1','origin',revision],source)
 run('git',['checkout','--detach','FETCH_HEAD'],source)
}
if(output('git',['rev-parse','HEAD'],source)!==revision)throw Error('Engine source must be at '+revision)
if(output('git',['status','--porcelain','--untracked-files=no'],source))throw Error('Engine source has tracked changes')
run('git',['submodule','update','--init','--recursive','--depth','1'],source)
// The compilers write source paths into the engine, and with them the name of whoever built it.
const cargoHome=process.env.CARGO_HOME||path.join(os.homedir(),'.cargo')
const paths=[[os.homedir(),'/home'],[cargoHome,'/cargo'],[source,'/ps5upload']]   // the last that fits counts
const env={...process.env,
 CARGO_ENCODED_RUSTFLAGS:paths.map(([from,to])=>'--remap-path-prefix='+from+'='+to).join('\x1f'),
 ...(process.platform!=='win32'&&!paths.some(([from])=>/\s/.test(from))?{CFLAGS:[process.env.CFLAGS,...paths.map(([from,to])=>'-ffile-prefix-map='+from+'='+to)].filter(Boolean).join(' ')}:{})}
run('cargo',['build','--locked',...(debug?[]:['--release']),'-p','ps5upload-engine','--bin','ps5upload-engine'],path.join(source,'engine'),env)
const name=process.platform==='win32'?'ps5upload-engine.exe':'ps5upload-engine'
const dest=path.join(root,'engine-bin',process.platform+'-'+process.arch)
const built=path.join(source,'engine','target',debug?'debug':'release',name)
// The home folder of a build machine on GitHub names nobody.
if(!debug&&!process.env.CI&&fs.readFileSync(built).includes(os.homedir()))throw Error('The engine still names '+os.homedir())
fs.mkdirSync(dest,{recursive:true})
fs.copyFileSync(built,path.join(dest,name))
if(process.platform!=='win32')fs.chmodSync(path.join(dest,name),0o755)
fs.copyFileSync(path.join(source,'LICENSE'),path.join(dest,'LICENSE'))
fs.cpSync(path.join(source,'LICENSES'),path.join(dest,'LICENSES'),{recursive:true})
fs.writeFileSync(path.join(dest,'source.json'),JSON.stringify({repository:upstream,revision,profile:debug?'debug':'release'},null,2)+'\n')
console.log('Engine staged at '+dest)
