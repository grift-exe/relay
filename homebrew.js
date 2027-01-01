// Hand-picked: a plain GitHub search for PS5 homebrew also returns fake and copied projects.
const picks={
 'Essentials':{
 'drakmor/ShadowMountPlus':['ShadowMount+','Finds game folders and images on your drives and adds them to the home screen.'],
 'phantomptr/ps5upload':['PS5Upload','Sends games and files to the console and manages it from your computer.'],
 'itsPLK/ps5-payload-manager':['Payload Manager','A web dashboard to store payloads and load them automatically.'],
 'itsPLK/ps5-webkit-autoloader':['WebKit Autoloader','Runs your payloads automatically after the browser exploit.'],
 'ItsJokerZz/nexHEN':['nexHEN','A homebrew enabler for PS4 and PS5.'],
 'quer3q/kraken-mount':['Kraken Mount','A small game mounter and library manager.'],
 'ps5-payload-dev/elfldr':['ELF Loader','Accepts payloads over the network on port 9021.'],
 'ps5-payload-dev/ftpsrv':['FTP Server','Browse the console’s files with any FTP app.'],
 'ps5-payload-dev/websrv':['Web Server','A homebrew launcher in your browser, with ready-made ports.'],
 'ps5-payload-dev/offact':['OffAct','Activates user accounts offline.']},
 'Recomps':{
 'Marice/wave-race-64-ps5':['Wave Race 64: Recompiled','Native PS5 recompilation. Requires Wave Race 64 USA Rev A (v1.1).']},
 'Stores':{
 'D3ATHLY/blackbox':['BlackBox','Installs homebrew games and app packages.'],
 'darkxex/ProsperoStore':['ProsperoStore','A native store for the ProsperoStore homebrew catalog.'],
 'elripalda/RecompStore':['RecompStore','Installs and updates recompiled game ports and emulators.'],
 'JVK3R/JobeesLair':['Jobee’s Lair','A homebrew indexer and media app.']},
 'Emulators':{
 'premohq/PlayTendoh':['PlayTendoh','Wii U, 3DS, DS, Switch, GameCube and Wii in one app.'],
 'mihawk-99/PS5_RetroArch':['RetroArch','35 cores covering 44 classic systems.'],
 'BrinooTk/PS5X360':['PS5X360','An experimental Xbox 360 emulator based on Xenia.'],
 'elripalda/Porpoise':['Porpoise','GameCube and Wii, powered by Dolphin.'],
 'niakw/ProsperoEden-Encore':['ProsperoEden Encore','An experimental Switch and Switch 2 emulator.'],
 'kamb205/KB-RPCS3':['KB-RPCS3','An early RPCS3 port for PS3 games.'],
 'bornaradusin/PC5':['PC5','Launches PC games through Wine and DXVK.'],
 'mihawk-99/PS5_MihawkOS':['MihawkOS','A Windows-style desktop that runs PC games.'],
 'mateo-cogeanu/ProsperoCraft':['ProsperoCraft','Minecraft Java Edition.']},
 'Game tools':{
 'HSgod/ViceTuner':['ViceTuner','Frame rate, frame generation and tuning for GTA VI.'],
 'Lilpez/LPZ-Framegen':['LPZ Framegen','Frame generation for GTA VI, 30 to 60 FPS.'],
 'X1NONs/PrefBar':['PrefBar','An on-screen performance overlay.'],
 'knutwurst/ps5-patchdl':['PatchDL','Finds official updates for your games.'],
 'juma-sayeh/PS5-Game-Compressor':['Game Compressor','Shrinks games mounted by ShadowMount+ on the console.'],
 'quer3q/ps5-dump-forge':['Dump Forge','Converts and checks game dumps on PC or PS5.'],
 'quer3q/ampr-emu-ng':['AMPR Emu NG','Lets compressed and folder games load on more firmware.'],
 'heni0xyz/PS5Save':['PS5Save','Backs up saves to USB.']},
 'Media & apps':{
 'cobanov/PS5LM':['PS5LM','Runs local AI models on the console.'],
 'RafaelNGP/psbox-cloud-gaming':['PSBox','Xbox Cloud Gaming on PS5.'],
 'sainsaji/EVO-PLAYER-PS5':['EVO Player','A 4K HDR and Dolby Vision media player.'],
 'theghostonline1/Nuvio-PS5':['Nuvio PS5','A Nuvio TV client with native video playback on PS5.'],
 'Sp9nky/unofficial-stremio-ps5-port':['Stremio PS5','An unofficial Stremio client built for jailbroken PS5 consoles.'],
 'theghostonline1/Ghost-Play':['Ghost Play','A PS5 media player for local files, network shares, media servers and IPTV.'],
 'KINGDKAK/ProsperoPlayer':['ProsperoPlayer','A PS5 media player for USB video, music, images and subtitles.'],
 'ThatGuyKalvin/ProsperoTV':['ProsperoTV','An IPTV client with a program guide.'],
 'abhi245y/dcord':['Dcord','An unofficial Discord client.'],
 's0liton/RommPS':['RommPS','Connects to your own RomM server and syncs saves.'],
 'kvaps/ProsperoWeb':['ProsperoWeb','A WebKit web browser.']},
 'System':{
 'ps5-linux/ps5-linux-loader':['Linux Loader','Boots Linux on supported firmware.'],
 'mr-Native/PSWloader':['PSWloader','Boots Windows 11 on the console.'],
 'X-F1REBALL-X/HearBridge-PS5':['HearBridge','Game audio on any Bluetooth headphones.'],
 'jpemendonca/OmniPad-CE':['OmniPad CE','Use Xbox, 8BitDo and Switch Pro controllers.'],
 'Dang3rZone/Haul':['Haul','See and move games between drives.'],
 'xXBneutzerNameXx/PS5-Cleanup':['PS5 Cleanup','Clears leftovers from a jailbroken console.'],
 'MiladRTX/Breeze':['Breeze','Custom fan curves with live temperatures.'],
 'elripalda/psgfx':['PSGFX','Custom icons and backgrounds for games.'],
 'Los-Santos-Online/PS5-USB-C-to-DP':['USB-C to DisplayPort','Video out through the front USB-C port.'],
 'holdmysocks/ps5-tailscale':['Tailscale','Reach the console over your own tailnet.'],
 'SvenGDK/PS-Multi-Tools':['PS Multi Tools','A desktop toolbox for every PlayStation.']}
}
const list=Object.entries(picks).flatMap(([group,repos])=>Object.entries(repos).map(([repo,[title,about]])=>({repo,title,about,group})))
const listed=repo=>list.some(p=>p.repo===repo)
const statsUrl='https://api.github.com/search/repositories?per_page=100&q='+list.map(p=>'repo:'+p.repo).join('+')+'+fork:true'
function merge(items=[]){
 const live=new Map(items.map(r=>[r.full_name.toLowerCase(),r]))
 return list.map(p=>{
 const r=live.get(p.repo.toLowerCase())
 return {...p,stars:r?.stargazers_count??null,updated:r?.pushed_at||null,archived:!!r?.archived,art:r?.owner?.avatar_url||null}
 }).sort((a,b)=>(b.stars??-1)-(a.stars??-1))
}
const side=/(\.sig|\.sha\d+|\.sha256sum|\.asc|\.json|\.txt|\.conf|\.md|\.blockmap|\.yml)$|^(sha\d+sums?|licen[cs]e)/i
const desktop=/\.(exe|msi|dmg|appimage|deb|rpm|apk|ipa|py|sh|bat)$|windows|macos|osx|linux-(x64|x86|arm)|android/i
const extra=/sourc|\.tar\.|\bsrc\b|validation|sdk/i
function assets(release){
 const rank=a=>a.kind==='PS5'?0:1
 return (release.assets||[]).filter(a=>!side.test(a.name)&&!desktop.test(a.name)&&/^https:\/\/github\.com\//.test(a.browser_download_url||''))
 .map(a=>({name:a.name,size:a.size,downloads:a.download_count,url:a.browser_download_url,kind:extra.test(a.name)?'Other':desktop.test(a.name)?'Computer':'PS5'}))
 .sort((a,b)=>rank(a)-rank(b)||b.downloads-a.downloads).slice(0,14)
}
module.exports={list,listed,statsUrl,merge,assets}

// Deck is a smaller, offline selection from the same hand-picked project list.
const deckPicks=[
 ['itsPLK/ps5-payload-manager','Dashboards','Payloads',8084],
 ['HSgod/ViceTuner','Dashboards','Tools',6160],
 ['ps5-payload-dev/websrv','Dashboards','Web',8080],
 ['heni0xyz/PS5Save','Utilities','Save Manager'],
 ['Dang3rZone/Haul','Utilities','Storage'],
 ['X1NONs/PrefBar','Utilities','Monitor'],
 ['elripalda/psgfx','Utilities','Photos'],
 ['X-F1REBALL-X/HearBridge-PS5','Accessories','Music'],
 ['jpemendonca/OmniPad-CE','Accessories','Arcade'],
 ['RafaelNGP/psbox-cloud-gaming','Media','Cloud'],
 ['sainsaji/EVO-PLAYER-PS5','Media','Movies'],
 ['s0liton/RommPS','Media','Game Library'],
 ['ps5-payload-dev/elfldr','Utilities','Payloads'],
 ['ps5-payload-dev/ftpsrv','Utilities','Network'],
 ['drakmor/ShadowMountPlus','Utilities','Storage'],
 ['ps5-payload-dev/offact','System','Accounts'],
 ['xXBneutzerNameXx/PS5-Cleanup','System','Maintenance'],
 ['MiladRTX/Breeze','Utilities','Cooling']
]
module.exports.deckTools=deckPicks.map(([repo,category,icon,port])=>({...list.find(p=>p.repo===repo),category,icon,port}))
