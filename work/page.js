
let token='',busy=false,initialized=false;
const fields=[['voltage','电压','V'],['current','电流','A'],['power','有功功率','W'],['reactive','无功功率','var'],['pf','功率因数',''],['frequency','频率','Hz'],['import','正向电能','kWh'],['export','反向电能','kWh'],['session','本次统计正向电能','kWh']];
async function refresh(){if(busy)return;try{let r=await fetch('/api/data',{cache:'no-store'});if(!r.ok)throw Error(r.status);let d=await r.json();token=d.token;
document.getElementById('status').textContent=`网关地址 ${d.address} · ${d.baud} bps · ${d.format} · ${d.last_error}`;
document.getElementById('values').innerHTML=fields.map(([k,t,u])=>`<tr><td>${t}</td><td>${d[k]===null?'暂无有效数据':Number(d[k]).toFixed(k==='current'?3:2)+' '+u}</td></tr>`).join('');
document.querySelectorAll('.write,#clear').forEach(e=>e.disabled=!d.writes);
document.getElementById('writeStatus').textContent=d.writes?'已启用电表写入；请先核对显示值。':'电表写入关闭：需先核对实物协议，再启用 config.h 中的写入选项。';
if(!initialized){document.getElementById('hostAddr').value=d.address;document.getElementById('hostBaud').value=d.baud;initialized=true;}
}catch(e){document.getElementById('status').textContent='网页连接失败：'+e;document.getElementById('values').textContent='无法获取当前数据。';}}
async function act(path,args){if(busy||!token)return;busy=true;try{let r=await fetch(path,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded','X-CSRF-Token':token},body:new URLSearchParams(args)});document.getElementById('msg').textContent=await r.text();}catch(e){document.getElementById('msg').textContent='请求中断，结果不确定。请查看电表和通信状态，不要立即重复清零。';}finally{busy=false;refresh();}}
function clearMeter(){if(prompt('将删除电表累计电能。输入 CLEAR 确认：')==='CLEAR')act('/api/clear',{confirm:'CLEAR'});}
function changeMeter(kind,value){if(confirm('修改电表'+(kind==='address'?'地址':'波特率')+'为 '+value+'？'))act('/api/meter',{kind,value});}
refresh();setInterval(refresh,2000);
