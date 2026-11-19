const fs = require('fs');
const vm = require('vm');
const assert = require('assert');
const elements = {};
for (const name of ['status','values','writeStatus','hostAddr','hostBaud','msg'])
  elements[name] = {textContent:'',innerHTML:'',value:''};
const buttons = [{disabled:false},{disabled:false},{disabled:false}];
let request;
const data = {token:'fake-token',address:3,baud:9600,format:'8N1',writes:false,last_error:'ok',
  voltage:220,current:1.25,power:275,reactive:0,pf:1,frequency:50,import:12.5,export:null,session:0};
const context = vm.createContext({
  document: {getElementById:k=>elements[k],querySelectorAll:()=>buttons},
  fetch:async (path,options)=>{request={path,options};return {ok:true,json:async()=>data,text:async()=>'operation result'};},
  setInterval:()=>{},URLSearchParams,confirm:()=>true,prompt:()=>null
});
async function main() {
  vm.runInContext(fs.readFileSync(require('path').join(__dirname, 'page.js'),'utf8'),context);
  await new Promise(resolve=>setImmediate(resolve));
  assert(elements.status.textContent.includes('3 · 9600 bps · 8N1'));
  assert(elements.hostAddr.value === 3);
  assert(elements.values.innerHTML.includes('220.00 V'));
  assert(elements.values.innerHTML.includes('暂无有效数据'));
  assert(buttons.every(b=>b.disabled));
  await vm.runInContext("act('/api/host',{address:3,baud:9600})",context);
  assert(elements.msg.textContent==='operation result');
  // refresh follows act, so verify request protection in a second isolated fetch.
  context.fetch=async(path,options)=>{if(options?.method==='POST')request={path,options};return {ok:true,json:async()=>data,text:async()=>'saved'};};
  await vm.runInContext("act('/api/baseline',{})",context);
  assert(request.options.method==='POST');
  assert(request.options.headers['X-CSRF-Token']==='fake-token');
  context.fetch=async()=>{throw Error('offline');};
  await vm.runInContext('refresh()',context);
  assert(elements.values.textContent==='无法获取当前数据。');
  console.log('Web checks passed: initial address, units, null data, disabled writes, POST token, offline state.');
}
main().catch(e=>{console.error(e);process.exitCode=1;});
