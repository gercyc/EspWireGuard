/* ============================================================
 *  web_page.h — pagina unica, self-contained (sem CDN: precisa
 *  funcionar no AP de resgate, sem internet). Fala so com /api/...
 *  Servida de PROGMEM com send_P (nunca copiada para o heap).
 * ============================================================ */
#pragma once
#include <pgmspace.h>

static const char kWebPage[] PROGMEM = R"HTML(<!doctype html>
<html lang="pt-BR">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>EspWireGuard</title>
<style>
:root{--paper:#f3efe6;--card:#fbf9f4;--ink:#1b1a17;--muted:#6f6a5f;--rule:#d9d2c3;
--signal:#2f7d6d;--ok:#2f7d4f;--bad:#b3372b;--warn:#b7791f;
--mono:ui-monospace,"Cascadia Mono","SF Mono",Consolas,monospace;--sans:system-ui,-apple-system,"Segoe UI",Roboto,sans-serif;--r:3px}
@media (prefers-color-scheme:dark){:root{--paper:#141412;--card:#1c1b18;--ink:#ece6d6;--muted:#9a9384;--rule:#34312b;
--signal:#5cc7b0;--ok:#58c287;--bad:#ff6b5b;--warn:#f0b54a}}
*{box-sizing:border-box}
body{margin:0;background:var(--paper);color:var(--ink);font:15px/1.45 var(--sans)}
header{display:flex;flex-wrap:wrap;gap:12px 24px;align-items:flex-end;justify-content:space-between;
padding:24px clamp(16px,4vw,48px) 16px;border-bottom:2px solid var(--ink)}
.brand{font:700 12px/1 var(--mono);letter-spacing:.3em;text-transform:uppercase}
.brand b{display:block;font:800 clamp(28px,5vw,40px)/1 var(--sans);letter-spacing:-.03em;text-transform:none;margin-top:6px}
.brand b span{color:var(--signal)}
.chips{display:flex;flex-wrap:wrap;gap:8px}
.chip{font:12px/1 var(--mono);padding:7px 10px;border:1px solid var(--rule);border-radius:var(--r);background:var(--card);
display:flex;gap:7px;align-items:center;white-space:nowrap}
.dot{width:8px;height:8px;border-radius:50%;background:var(--muted)}
.dot.on{background:var(--ok)}.dot.off{background:var(--bad)}.dot.mid{background:var(--warn)}
main{padding:20px clamp(16px,4vw,48px) 64px;max-width:1100px}
section{background:var(--card);border:1.5px solid var(--ink);border-radius:var(--r);margin-bottom:20px;
box-shadow:6px 6px 0 color-mix(in srgb,var(--ink) 14%,transparent)}
section>h2{margin:0;padding:12px 18px;border-bottom:1px solid var(--rule);font:600 12px/1 var(--mono);
letter-spacing:.22em;text-transform:uppercase;color:var(--muted)}
.body{padding:14px 18px}
.row{display:flex;justify-content:space-between;gap:10px;padding:6px 0;border-bottom:1px dashed var(--rule);font-size:13px}
.row:last-child{border-bottom:0}.row span:first-child{color:var(--muted)}
.v{font:600 13px/1.3 var(--mono);text-align:right;overflow-wrap:anywhere}
.cols{display:grid;grid-template-columns:repeat(auto-fit,minmax(260px,1fr));gap:0 28px}
.key{font:600 13px/1.4 var(--mono);padding:10px;border:1px dashed var(--rule);border-radius:var(--r);
background:var(--paper);overflow-wrap:anywhere}
.banner{margin:0 0 18px;padding:12px 16px;border:1.5px solid var(--warn);border-radius:var(--r);
background:color-mix(in srgb,var(--warn) 12%,transparent);font-size:14px}
fieldset{border:0;padding:0;margin:0 0 6px}
legend{font:700 12px/1 var(--mono);letter-spacing:.18em;text-transform:uppercase;padding:10px 0 4px}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(210px,1fr));gap:12px 16px;margin:8px 0}
label{display:flex;flex-direction:column;gap:5px;font:600 12px/1.2 var(--sans);color:var(--muted)}
label.check{flex-direction:row;align-items:center;gap:8px;color:var(--ink)}
input{font:14px/1.2 var(--mono);padding:8px 10px;border:1.5px solid var(--rule);border-radius:var(--r);
background:var(--paper);color:var(--ink);min-width:0}
input:focus{border-color:var(--ink)}input:disabled{opacity:.55}
.hint{font:400 11px/1.3 var(--sans);color:var(--muted)}
button{font:600 13px/1 var(--sans);padding:10px 14px;border-radius:var(--r);border:1.5px solid var(--ink);
background:var(--card);color:var(--ink);cursor:pointer}
button:hover{box-shadow:3px 3px 0 var(--ink)}
button:focus-visible,input:focus-visible{outline:3px solid var(--signal);outline-offset:2px}
button.primary{background:var(--signal);border-color:var(--signal);color:#fff}
button.danger{color:var(--bad);border-color:var(--bad)}
button:disabled{opacity:.5;cursor:wait}
.actions{display:flex;flex-wrap:wrap;gap:10px;align-items:center;margin-top:10px}
.toast{position:fixed;right:16px;bottom:16px;max-width:calc(100vw - 32px);background:var(--ink);color:var(--paper);
font:13px/1.4 var(--sans);padding:12px 16px;border-radius:var(--r);transform:translateY(160%);transition:transform .25s}
.toast.show{transform:none}
@media (prefers-reduced-motion:reduce){*{transition:none!important}}
</style>
</head>
<body>
<header>
<div class="brand">EspWireGuard<b id="host">esp<span>wg</span></b></div>
<div class="chips" id="chips"></div>
</header>
<main>
<p class="banner" id="tunnelBanner" hidden>Você está acessando <b>pelo túnel</b>. Wi-Fi, WireGuard, DNS e factory reset
estão bloqueados aqui, porque um erro cortaria o acesso remoto. Use a LAN do ESP ou ligue "permitir mudanças de rede pelo túnel".</p>

<section><h2>Status</h2><div class="body cols">
<div id="stWifi"></div><div id="stWg"></div><div id="stSys"></div></div></section>

<section><h2>Identidade WireGuard</h2><div class="body">
<p class="hint">Chave pública deste ESP. A privada nunca sai do aparelho.</p>
<div class="key" id="pub">—</div>
<div class="actions"><button type="button" onclick="copyText('#pub')">Copiar chave</button></div>
<p class="hint" style="margin-top:14px">Cadastro no hub (VPS, em /opt/esp-gateway):</p>
<div class="key" id="cmd">—</div>
<div class="actions"><button type="button" onclick="copyText('#cmd')">Copiar comando</button></div>
</div></section>

<section><h2>Configuração</h2><div class="body">
<form id="cfg" autocomplete="off">
<fieldset class="net"><legend>Wi-Fi</legend><div class="grid">
<label>SSID<input name="wifiSsid" maxlength="32"></label>
<label>Senha<input name="wifiPass" type="password" maxlength="63" placeholder="(mantém a atual)"></label>
<label>Hostname<input name="hostname" maxlength="32" pattern="[a-z0-9-]+"></label>
</div></fieldset>
<fieldset class="net"><legend>WireGuard</legend><div class="grid">
<label class="check"><input type="checkbox" name="wgEnabled"> Túnel habilitado</label>
<label>Endereço no túnel<input name="wgAddress" placeholder="10.99.0.N"></label>
<label>Chave pública do hub<input name="wgPeerPublicKey" maxlength="44"></label>
<label>PSK<input name="wgPresharedKey" type="password" maxlength="44" placeholder="(mantém a atual)"></label>
<label>Endpoint<input name="wgEndpoint" maxlength="64"></label>
<label>Porta<input name="wgPort" type="number" min="1" max="65535"></label>
<label>Keepalive (s)<input name="wgKeepalive" type="number" min="0" max="600"></label>
<label>DNS com o túnel ativo<input name="dnsServer"></label>
</div></fieldset>
<fieldset><legend>MQTT</legend><div class="grid">
<label>Broker<input name="mqttHost" maxlength="64"></label>
<label>Porta<input name="mqttPort" type="number" min="1" max="65535"></label>
<label>Usuário<input name="mqttUser" maxlength="64"></label>
<label>Senha<input name="mqttPass" type="password" maxlength="64" placeholder="(mantém a atual)"></label>
<label>Tópico base<input name="mqttBaseTopic" maxlength="32"></label>
<label>Intervalo (s)<input name="telemetryIntervalS" type="number" min="10" max="3600"></label>
</div></fieldset>
<fieldset><legend>Bridge MQTT (LAN → broker)</legend><div class="grid">
<label class="check"><input type="checkbox" name="bridgeEnabled"> Bridge habilitado</label>
<label>Porta na LAN<input name="bridgePort" type="number" min="1" max="65535"></label>
<label>Origem permitida<input name="bridgeAllowFrom" maxlength="18" placeholder="vazio = subnet do Wi-Fi"></label>
</div><p class="hint">Dispositivos da LAN apontam para o IP do ESP nesta porta, com o usuário e a senha que usariam no broker. O tráfego vai pelo túnel.</p></fieldset>
<fieldset><legend>Sistema</legend><div class="grid">
<label>Servidor NTP<input name="ntpServer" maxlength="64"></label>
<label>Nova senha da página<input name="adminPass" type="password" minlength="8" maxlength="64" placeholder="(mantém a atual)"></label>
<label>Senha do AP de resgate<input id="apPass" readonly></label>
<label class="check net"><input type="checkbox" name="allowRemoteNetChanges"> Permitir mudanças de rede pelo túnel</label>
</div></fieldset>
<p class="hint">Senhas e PSK nunca voltam do ESP: deixe em branco para manter. Salvar reinicia o ESP.</p>
<div class="actions"><button class="primary" type="submit">Salvar e reiniciar</button></div>
</form></div></section>

<section><h2>Firmware</h2><div class="body">
<p class="hint">Envie o <code>.pio/build/d1_mini/firmware.bin</code>. Se o envio falhar no meio, a versão atual continua.</p>
<div class="actions"><input type="file" id="fw" accept=".bin"><button type="button" id="fwBtn" onclick="upload()">Atualizar</button></div>
</div></section>

<section><h2>Sistema</h2><div class="body"><div class="actions">
<button type="button" onclick="act('/api/restart','Reiniciar o ESP?')">Reiniciar</button>
<button type="button" class="net-btn" onclick="showAp()">Mostrar senha do AP</button>
<button type="button" class="net-btn" onclick="armOta()" id="otaBtn">Liberar ArduinoOTA (10 min)</button>
<button type="button" class="danger lock-btn" onclick="act('/api/factory-reset','Apagar configurações E a chave WireGuard? O ESP volta ao 1º boot e precisa ser recadastrado no hub.')">Factory reset</button>
</div></div></section>
</main>
<div class="toast" id="toast"></div>

<script>
const $=s=>document.querySelector(s);
const esc=v=>String(v??'').replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
let viaTunnel=false,settings=null;
function toast(m){const t=$('#toast');t.textContent=m;t.classList.add('show');clearTimeout(t._h);t._h=setTimeout(()=>t.classList.remove('show'),4000)}
async function api(path,opts={}){
  const r=await fetch(path,{headers:{'Content-Type':'application/json','X-Requested-With':'1'},...opts});
  const j=await r.json().catch(()=>({ok:false,error:'resposta inválida ('+r.status+')'}));
  if(!r.ok&&j.ok===undefined)j.ok=false;return j}
const rows=o=>Object.entries(o).map(([k,v])=>`<div class="row"><span>${esc(k)}</span><span class="v">${esc(v)}</span></div>`).join('');
function ago(s){return s==null||s<0?'nunca':s<60?s+'s':s<3600?Math.floor(s/60)+'min':Math.floor(s/3600)+'h'}
function upt(s){const d=Math.floor(s/86400),h=Math.floor(s%86400/3600),m=Math.floor(s%3600/60);return(d?d+'d ':'')+h+'h '+m+'m'}
function render(d){
  const w=d.wifi,g=d.wg,m=d.mqtt,b=d.bridge;viaTunnel=d.clientViaTunnel;
  $('#host').innerHTML=esc(d.hostname).replace(/^espwg/,'esp<span>wg</span>');
  const wgCls=g.state==='TUNNEL_UP'?'on':g.state==='TUNNEL_STALE'||g.state==='DISABLED'?'off':'mid';
  $('#chips').innerHTML=
    `<span class="chip"><i class="dot ${w.connected?'on':'off'}"></i>${w.connected?esc(w.ssid)+' · '+w.rssi+' dBm':'Wi-Fi desconectado'}</span>`+
    (w.apActive?`<span class="chip"><i class="dot mid"></i>AP ${esc(w.apName)}</span>`:'')+
    `<span class="chip"><i class="dot ${wgCls}"></i>${esc(g.state)}</span>`+
    `<span class="chip"><i class="dot ${m.connected?'on':'off'}"></i>MQTT</span>`+
    (b.enabled?`<span class="chip"><i class="dot ${b.active?'on':'mid'}"></i>Bridge ${b.active}/${b.max}</span>`:'')+
    `<span class="chip">v${esc(d.fw)} · ${Math.round(d.heap/1024)} KB</span>`;
  $('#stWifi').innerHTML=rows({'Wi-Fi':w.connected?w.ssid:'—','IP':w.ip||'—','Gateway':w.gateway||'—','RSSI':w.rssi+' dBm','MAC':w.mac,'AP de resgate':w.apActive?w.apName+' ('+w.apIp+')':'desligado'});
  $('#stWg').innerHTML=rows({'Túnel':g.state,'Endereço':g.address||'—','Hub':g.endpoint+':'+g.port,'Último handshake':ago(g.handshakeAgeS),'Reconexões Wi-Fi':g.reconnects,'Tentativas do túnel':g.retries,'Erro':g.lastError||'—'});
  $('#stSys').innerHTML=rows({'MQTT':m.connected?'conectado':'desconectado (state '+m.state+')','Tópico':m.stateTopic,'Publicados':m.published,'Bridge':b.enabled?`porta ${b.port} · ${b.active}/${b.max} (${b.clients.join(', ')||'nenhum'}) · ${b.accepted} aceitas, ${b.rejected} recusadas${b.lastReject?' ('+b.lastReject+')':''}`:'desligado','Relógio':d.clockOk?'ok':'aguardando NTP','Uptime':upt(d.uptimeS),'Heap':d.heap+' B (bloco '+d.maxBlock+')','Acesso':viaTunnel?'pelo túnel':'local'});
  $('#pub').textContent=g.publicKey;
  $('#cmd').textContent=`./add-peer.sh ${d.hostname} ${g.publicKey} <N>`;
  $('#otaBtn').textContent=d.otaArmedS>0?'ArduinoOTA liberado ('+Math.ceil(d.otaArmedS/60)+' min)':'Liberar ArduinoOTA (10 min)';
  const lock=viaTunnel&&!d.allowRemoteNetChanges;
  $('#tunnelBanner').hidden=!lock;
  document.querySelectorAll('fieldset.net input,label.net input').forEach(i=>i.disabled=lock);
  document.querySelectorAll('.net-btn').forEach(b=>b.disabled=viaTunnel);
  document.querySelectorAll('.lock-btn').forEach(b=>b.disabled=lock);
}
async function refresh(){try{render(await api('/api/status'))}catch(e){}}
async function loadSettings(){
  settings=await api('/api/settings');const f=$('#cfg');$('#apPass').value=settings.apPassHint||'';
  for(const el of f.elements){if(!el.name)continue;const v=settings[el.name];
    if(el.type==='checkbox')el.checked=!!v;else if(el.type!=='password')el.value=v??''}
}
$('#cfg').onsubmit=async e=>{
  e.preventDefault();const f=e.target,body={};
  for(const el of f.elements){if(!el.name||el.disabled||el.readOnly)continue;
    if(el.type==='checkbox')body[el.name]=el.checked;
    else if(el.type==='number')body[el.name]=Number(el.value);
    else if(el.type==='password'){if(el.value)body[el.name]=el.value}
    else body[el.name]=el.value.trim()}
  if(!confirm('Salvar e reiniciar o ESP?'))return;
  const r=await api('/api/settings',{method:'POST',body:JSON.stringify(body)});
  toast(r.ok?'Salvo. Reiniciando…':'Erro: '+r.error);
  if(r.ok)setTimeout(()=>location.reload(),9000)};
async function act(path,q){if(!confirm(q))return;const r=await api(path,{method:'POST'});
  toast(r.ok?'Ok. Reiniciando…':'Erro: '+r.error);if(r.ok)setTimeout(()=>location.reload(),9000)}
async function upload(){
  const f=$('#fw').files[0];if(!f){toast('Escolha o firmware.bin');return}
  if(!confirm('Gravar '+f.name+' ('+Math.round(f.size/1024)+' KB)?'))return;
  const b=$('#fwBtn');b.disabled=true;b.textContent='Enviando…';
  const fd=new FormData();fd.append('firmware',f,f.name);
  try{const r=await fetch('/api/firmware',{method:'POST',headers:{'X-Requested-With':'1'},body:fd});
    const j=await r.json().catch(()=>({ok:false,error:'HTTP '+r.status}));
    toast(j.ok?'Firmware gravado. Reiniciando…':'Erro: '+j.error);if(j.ok)setTimeout(()=>location.reload(),15000)}
  catch(e){toast('Falha no envio: '+e)}finally{b.disabled=false;b.textContent='Atualizar'}}
async function showAp(){const r=await api('/api/ap-pass',{method:'POST'});
  if(r.ok)$('#apPass').value=r.apPass;else toast('Erro: '+r.error)}
async function armOta(){if(!confirm('Liberar o ArduinoOTA (porta 8266) por 10 minutos?'))return;
  const r=await api('/api/ota-arm',{method:'POST'});toast(r.ok?'ArduinoOTA liberado por 10 min':'Erro: '+r.error);refresh()}
function copyText(sel){const t=$(sel).textContent;
  (navigator.clipboard?navigator.clipboard.writeText(t):Promise.reject()).then(()=>toast('Copiado'),()=>{
    const r=document.createRange();r.selectNodeContents($(sel));const s=getSelection();s.removeAllRanges();s.addRange(r);toast('Selecionado: Ctrl+C')})}
refresh().then(loadSettings);setInterval(refresh,5000);
</script>
</body>
</html>)HTML";
