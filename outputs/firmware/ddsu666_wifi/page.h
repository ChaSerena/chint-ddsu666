#pragma once
const char PAGE[] PROGMEM = R"HTML(<!doctype html><html lang="zh-CN"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>DDSU666 网关</title>
<style>body{font:16px system-ui;margin:24px auto;max-width:760px;padding:0 18px;background:#f4f7fa;color:#172536}section{background:white;padding:20px;border-radius:12px;margin:16px 0}table{width:100%;border-collapse:collapse}td{padding:10px;border-bottom:1px solid #eee}input,select,button{font:inherit;padding:8px;margin:5px}button{cursor:pointer}#msg{white-space:pre-wrap;color:#784500}</style>
<h1>DDSU666 Wi-Fi 网关</h1><p id="status">连接中…</p>
<section><table id="values"></table><p>参考寄存器版本：ZTY0.464.1224 / .1413；请与实物核对。过期读数不显示为实时数据。</p></section>
<section><h2>统计与电表清零</h2><button onclick="act('/api/baseline',{})">从现在重新统计正向电能</button><p>统计清零仅保存起始读数。电表实际清零会删除原有累计电能。</p>
<button id="clear" onclick="clearMeter()">电表实际清零</button></section>
<section><h2>ESP32 通信设置</h2><p>只修改网关，用于首次连接和通信恢复。</p>
<label>地址<input id="hostAddr" type="number" min="1" max="247" value="1"></label>
<label>波特率<select id="hostBaud"><option>1200</option><option>2400</option><option>4800</option><option selected>9600</option></select></label>
<button onclick="act('/api/host',{address:document.getElementById('hostAddr').value,baud:document.getElementById('hostBaud').value})">保存网关设置</button></section>
<section><h2>电表参数设置</h2><p>每次只改一个参数。新参数读取核验通过后，网关才保存设置。</p>
<label>新地址<input id="meterAddr" type="number" min="1" max="247" value="2"></label>
<button class="write" onclick="changeMeter('address',document.getElementById('meterAddr').value)">修改电表地址</button><br>
<label>新波特率<select id="meterBaud"><option>2400</option><option>4800</option><option selected>9600</option></select></label>
<button class="write" onclick="changeMeter('baud',document.getElementById('meterBaud').value)">修改电表波特率</button><p id="writeStatus"></p></section>
<section id="msg" role="status">等待操作。</section>
<script>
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
</script></html>)HTML";
