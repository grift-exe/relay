// Opt-in packaging configuration. Build the native engine on the target OS first.
const path=require('node:path'),fs=require('node:fs')
const config=require('../package.json').build
const engine=path.join(__dirname,'..','engine-bin',process.platform+'-'+process.arch)
if(!fs.existsSync(path.join(engine,'source.json')))throw Error('Run npm run engine:build first')
if(!process.env.CI&&fs.readdirSync(engine).some(name=>/^ps5upload-engine/.test(name)&&fs.readFileSync(path.join(engine,name)).includes(require('node:os').homedir())))throw Error('The engine names your home folder. Run npm run engine:build again')
const manifest=require(path.join(engine,'source.json'))
if(manifest.profile!=='release')throw Error('Build a release engine before packaging')
const key={linux:'linux',win32:'win',darwin:'mac'}[process.platform]
if(!key)throw Error('Unsupported engine platform')
module.exports={...config,[key]:{...config[key],extraResources:[...(config[key].extraResources||[]),{from:engine,to:'relay-engine'},{from:'relay-ps5/dist/Relay-PS5.elf',to:'relay-ps5/Relay-PS5.elf'},
 {from:'relay-ps5/LICENSE',to:'relay-ps5/LICENSE.txt'},{from:'relay-ps5/FORK.md',to:'relay-ps5/FORK.md'},{from:'relay-ps5/docs/THIRD_PARTY.md',to:'relay-ps5/THIRD_PARTY.md'}]}}
