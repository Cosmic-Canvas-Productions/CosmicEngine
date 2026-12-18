// Check the local evidence gallery in an independent Chrome profile.
// No network connection or debugger port is used.
const {spawn}=require('node:child_process');
const f=require('node:fs');
const path=require('node:path');
const url=require('node:url');
const {once}=require('node:events');
const target=path.resolve(process.argv[2]);
const evidence=path.resolve(process.argv[3]);
const base=path.resolve('out')+path.sep;
if(!target.startsWith(base)||!evidence.startsWith(base)||!f.existsSync(path.join(target,'index.html'))||f.existsSync(evidence))
  throw Error('Use an existing local output gallery and a new test output folder');
f.mkdirSync(evidence);
const binary='C:/Program Files/Google/Chrome/Application/chrome.exe';
const browser=spawn(binary,['--headless=new','--disable-gpu','--disable-extensions','--disable-sync',
 '--disable-default-apps','--no-default-browser-check','--disable-background-networking','--no-first-run',
 '--metrics-recording-only','--user-data-dir='+path.join(evidence,'Profile'),'--remote-debugging-pipe','about:blank'],
 {stdio:['ignore','ignore','pipe','pipe','pipe'],windowsHide:true});
let pending=new Map(),seq=0,unread='',attached,errors=[],messages=[],requests=[];
browser.stderr.on('data',d=>messages.push(d.toString()));
browser.on('exit',code=>{
 for(const item of pending.values())item.reject(Error('Browser closed '+code));
 pending.clear();
});
browser.stdio[4].setEncoding('utf8');
browser.stdio[4].on('data',s=>{
 unread+=s;
 while(unread.includes('\0')){
  const index=unread.indexOf('\0');
  const next=JSON.parse(unread.slice(0,index));
  unread=unread.slice(index+1);
  if(next.method==='Runtime.exceptionThrown') errors.push(next.params.exceptionDetails);
  if(next.method==='Network.requestWillBeSent') requests.push(next.params.request.url);
  if(!next.id)continue;
  const item=pending.get(next.id);
  if(!item)continue;
  pending.delete(next.id);
  if(next.error)item.reject(Error(JSON.stringify(next.error)));
  else item.resolve(next.result);
 }
});
function send(method,params={},sessionId=attached){
 const id=++seq;
 const payload={method,id,params};
 if(sessionId)payload.sessionId=sessionId;
 return new Promise((resolve,reject)=>{
  const timer=setTimeout(()=>{pending.delete(id);reject(Error('Gallery check timeout in '+method))},15000);
  pending.set(id,{resolve:r=>{clearTimeout(timer);resolve(r)},reject:e=>{clearTimeout(timer);reject(e)}});
  browser.stdio[3].write(JSON.stringify(payload)+'\0');
 });
}
async function run(expression){
 const reply=await send('Runtime.evaluate',{expression,returnByValue:true,awaitPromise:true});
 if(reply.exceptionDetails)throw Error(JSON.stringify(reply.exceptionDetails));
 return reply.result.value;
}
async function capture(file){
 const r=await send('Page.captureScreenshot',{format:'png',captureBeyondViewport:true});
 f.writeFileSync(path.join(evidence,file+'.png'),Buffer.from(r.data,'base64'));
}
async function check(){
 const version=(await send('Browser.getVersion')).product;
 const targetId=(await send('Target.createTarget',{url:'about:blank'})).targetId;
 attached=(await send('Target.attachToTarget',{targetId,flatten:true})).sessionId;
 for(const api of ['Runtime','Page','Network'])await send(api+'.enable');
 const output={version,widths:[],requests:0};
 for(const [width,height,theme] of [[1440,920,'dark'],[950,710,'light'],[390,844,'dark'],[320,700,'light']]){
  await send('Emulation.setDeviceMetricsOverride',{width,height,mobile:width<600,deviceScaleFactor:1});
  await send('Emulation.setEmulatedMedia',{features:[{name:'prefers-color-scheme',value:theme}]});
  await send('Page.navigate',{url:url.pathToFileURL(path.join(target,'index.html')).href});
  let ready=false;
  for(let n=0;n<80&&!ready;n++){
   await new Promise(resolve=>setTimeout(resolve,35));
   ready=await run("document.readyState==='complete' && document.getElementById('shot')?.naturalWidth>0");
  }
  if(!ready) throw Error('Gallery did not load '+JSON.stringify(errors.slice(0,2)));
  let report=await run("(async()=>{const el=k=>document.getElementById(k); const img=el('shot');await img.decode(); return {width:innerWidth,scroll:document.documentElement.scrollWidth,title:el('name').textContent,files:el('selector').options.length,caption:el('original').textContent}})()");
  if(report.scroll>width||report.title!=='Bellwater'||report.files!==25)throw Error(JSON.stringify(report));
  if(width===1440||width===390)await capture('Gallery-'+width);
  if(width===1440){
   const names=await run("(async()=>{const el=k=>document.getElementById(k),seen=[];for(let i=0;i<el('selector').options.length;i++){await el('shot').decode();if(!el('original').textContent.startsWith(el('shot').naturalWidth+' × '+el('shot').naturalHeight)||el('original').href!==el('shot').src)throw Error('Dimension or link mismatch');seen.push(el('shot').src);el('next').click()}return new Set(seen).size})()");
   if(names!==report.files) throw Error('Missing capture');
   report.decoded=names;
  }
  let state=await run("(()=>{const el=k=>document.getElementById(k); el('back').click();if(el('selector').value!=='24')throw Error('Previous');document.dispatchEvent(new KeyboardEvent('keydown',{key:'ArrowRight'}));if(el('selector').value!=='0')throw Error('Keyboard');el('selector').value=2;el('selector').dispatchEvent(new Event('change'));return el('name').textContent})()");
  if(!state.includes('150%')) throw Error('Mobile selection');
  const summary=await run("(()=>{const el=k=>document.getElementById(k);el('time-tab').click();const read=()=>el('arrivals').innerText;const med=read();el('stat').value='P99';el('stat').dispatchEvent(new Event('change'));let tail=read();el('stat').value='Max';el('stat').dispatchEvent(new Event('change'));const worst=read();el('stat').value='Median';el('stat').dispatchEvent(new Event('change'));const r=el('cursor');r.value=r.max;r.dispatchEvent(new Event('input'));return {scroll:document.documentElement.scrollWidth,changed:med!==tail&&med!==worst,range:el('selected').innerText,steps:r.max,visible:!el('timing').hidden&&el('screens').hidden,clean:!document.body.innerText.match(/NaN|undefined|Infinity/)}})()");
  if(summary.scroll>width||!summary.visible||!summary.changed||!summary.clean||!summary.range.includes('Minute '+summary.steps+' of'))throw Error(JSON.stringify(summary));
  if(width===1440||width===390)await capture('Timing-'+width);
  if(!await run("document.getElementById('shots-tab').click();document.getElementById('timing').hidden"))throw Error('Return');
  report.stats=summary;
  output.widths.push(report);
 }
 if(errors.length||requests.some(k=>!k.startsWith('file:')&&!k.startsWith('data:')))throw Error(JSON.stringify({errors,requests:requests.filter(k=>!k.startsWith('file:'))}));
 output.requests=requests.length;
 f.writeFileSync(path.join(evidence,'Browser.json'),JSON.stringify(output,null,2));
 console.log(version,output.widths.map(o=>o.width),output.widths[0].decoded,'PNGs decoded. Local resources only.');
}
check().catch(e=>{console.error(e.message.slice(0,1250));process.exitCode=1}).finally(async()=>{
 f.writeFileSync(path.join(evidence,'Chrome.log'),messages.join(''));
 if(browser.exitCode==null){
   const ended=once(browser,'exit');
   await send('Browser.close',{},null).catch(()=>{});
   await ended;
 }
});
