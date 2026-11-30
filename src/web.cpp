#include "web.h"

#include "scanner.h"
#include "storage.h"
#include "ui.h"

#include <WiFi.h>

#include <stdio.h>
#include <string.h>

static const char PAGE[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="en"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<meta name="apple-mobile-web-app-capable" content="yes">
<meta name="theme-color" content="#030806">
<title>META RADAR PRESENCE</title>
<style>
:root{color-scheme:dark}
*{box-sizing:border-box;-webkit-tap-highlight-color:transparent}
body{margin:0 auto;max-width:560px;background:#030806;color:#d8ffe8;
font:15px Consolas,"Courier New",monospace;
padding:calc(14px + env(safe-area-inset-top)) 14px calc(28px + env(safe-area-inset-bottom))}
h1{margin:0;font-size:13px;letter-spacing:.18em;color:#00ff6a}
.top{display:flex;justify-content:space-between;align-items:baseline;gap:8px}
.sub{color:#3d8f62;font-size:12px}
.net{font-size:22px;margin:12px 0 0}
.ssid{color:#3d8f62;font-size:12px;min-height:16px}
.live{margin-top:10px;padding:10px 12px;border:1px solid #145c38;border-radius:10px;font-weight:700}
.live small{display:block;font-weight:400;color:#3d8f62;margin-top:2px}
.tabs{display:flex;gap:6px;margin:14px 0 8px}
button{font:inherit;color:#d8ffe8;background:#07150e;border:1px solid #145c38;border-radius:8px;min-height:42px}
.tabs button{flex:1}
.tabs button.sel{background:#00ff6a;color:#030806;border-color:#00ff6a}
.card{display:flex;gap:10px;align-items:center;background:#07150e;border:1px solid #145c38;
border-radius:10px;padding:10px 12px;margin:8px 0}
.card.new{border-color:#ffab00;background:#1c1400}
.grow{flex:1;min-width:0}
.name{font-size:16px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.meta{color:#3d8f62;font-size:12px;margin-top:3px}
.on{color:#00ff6a}.off{color:#3d8f62}.newc{color:#ffab00}
.card button{min-height:36px;padding:6px 10px;font-size:12px}
.when{width:64px;color:#3d8f62;font-size:12px;flex:none}
.what{width:58px;font-size:12px;font-weight:700;flex:none}
.empty{color:#3d8f62;text-align:center;padding:28px 0}
.note{color:#3d8f62;font-size:12px;text-align:center;margin-top:16px;line-height:1.5}
#bell,#snd{width:100%;margin-top:8px}
#banner{position:fixed;left:10px;right:10px;top:calc(10px + env(safe-area-inset-top));
background:#07150e;border:2px solid #ffab00;border-radius:12px;padding:14px;z-index:5}
#banner b{font-size:18px}
#banner small{display:block;color:#3d8f62;margin-top:4px}
#banner button{width:100%;margin-top:10px}
#info{position:fixed;left:10px;right:10px;top:calc(64px + env(safe-area-inset-top));
background:#07150e;border:2px solid #00ff9c;border-radius:12px;padding:14px;z-index:6}
#info b{font-size:18px}
#info p{margin:6px 0;color:#d8ffe8}
#info .dim{color:#3d8f62;font-size:12px}
#info button{width:100%;margin-top:10px}
</style></head><body>
<div class="top"><h1>META RADAR PRESENCE</h1><div class="sub" id="clock">--:--</div></div>
<div class="net" id="net">Connecting…</div>
<div class="ssid" id="ssid"></div>
<div class="live"><span id="count">0 online</span><small id="hint">Open this page anywhere</small></div>
<button type="button" id="bell">Allow notifications</button>
<button type="button" id="snd">Alert sound on</button>
<div class="tabs">
<button type="button" id="tD" class="sel">Devices</button>
<button type="button" id="tL">Log</button>
</div>
<div id="list"></div>
<p class="note">Keep this page open. It tells you when<br>someone connects or disconnects.</p>
<div id="banner" hidden><b id="bText"></b><small id="bWhen"></small><button type="button" id="bOk">OK</button></div>
<div id="info" hidden><b id="iName"></b><p id="iStat"></p><p id="iIp"></p><p class="dim" id="iMac"></p><p class="dim" id="iGuess"></p><button type="button" id="iClose">Close</button></div>
<script>
const $=(id)=>document.getElementById(id);
let tab="devices",data=null,prev=null,canNote=false,audio=null;
let soundOn=localStorage.getItem("radar-sound")!=="0";
const esc=(s)=>String(s||"").replace(/[&<>"]/g,c=>({"&":"&amp;","<":"&lt;",">":"&gt;","\"":"&quot;"}[c]));
function hm(e){if(!e)return"--:--";const d=new Date(e*1000);return String(d.getHours()).padStart(2,"0")+":"+String(d.getMinutes()).padStart(2,"0")}
function tail(ip){const p=String(ip||"").split(".");return p.length===4?"."+p[3]:""}
function beep(){try{if(!audio)audio=new (window.AudioContext||window.webkitAudioContext)();
for(let i=0;i<3;i++){const o=audio.createOscillator(),g=audio.createGain();o.type="square";o.frequency.value=1760;g.gain.value=.07;
o.connect(g);g.connect(audio.destination);const t=audio.currentTime+i*.28;o.start(t);o.stop(t+.16)}}catch(e){}}
function render(){
  if(!data)return;
  $("net").textContent=data.net||data.ssid||"No Wi-Fi";
  $("ssid").textContent=data.net&&data.net!==data.ssid?data.ssid:"";
  const home=(data.d||[]).filter(x=>x.h).length;
  $("count").textContent=home+(home===1?" device online":" devices online");
  const d=new Date();$("clock").textContent=String(d.getHours()).padStart(2,"0")+":"+String(d.getMinutes()).padStart(2,"0");
  $("tD").classList.toggle("sel",tab==="devices");
  $("tL").classList.toggle("sel",tab==="log");
  const rows=tab==="devices"?devices():log();
  $("list").innerHTML=rows||'<div class="empty">Nothing here yet</div>';
}
function devices(){
  const rank=x=>x.named&&x.h?0:(x.h&&(x.f||x.last)?1:(!x.h&&!x.named?2:(x.named?3:(x.g==="Phone/tablet"||x.g==="Phone/PC"?4:5))));
  const list=(data.d||[]).slice().sort((a,b)=>rank(a)-rank(b)||String(a.n||a.g).localeCompare(String(b.n||b.g)));
  return list.map(x=>{
    const here=!!x.h, tag=x.f?"New":(x.last?"Last":"");
    return `<div class="card${x.f?" new":""}" data-m="${esc(x.m)}" data-n="${esc(x.n||"")}" data-g="${esc(x.g||"")}" data-i="${esc(x.i||"")}" data-h="${x.h?1:0}"><div class="grow"><div class="name">${esc(x.n||x.g||"Unknown")}${tag?` <span class="newc">${tag}</span>`:""}</div>
      <div class="meta"><span class="${here?"on":"off"}">${here?"Online":"Offline"}</span> ${esc(tail(x.i))} · ${esc(x.g||"")}</div></div>
      <button type="button" data-m="${esc(x.m)}" data-n="${esc(x.n||"")}">Name</button></div>`;
  }).join("");
}
function log(){
  return (data.l||[]).map(L=>{
    const what=L.f?["NEW","newc"]:L.k===1?["Came","on"]:["Left","newc"];
    return `<div class="card${L.f?" new":""}"><div class="when">${hm(L.e)}</div><div class="what ${what[1]}">${what[0]}</div>
      <div class="grow"><div class="name">${esc(L.n)}</div></div></div>`;
  }).join("");
}
function who(x){return x.n||x.g||"Device"}
function ping(title, body){
  $("bText").textContent=title;
  $("bWhen").textContent=body||"";
  $("banner").hidden=false;
  document.title=title;
  if(soundOn){
    beep();
    if(navigator.vibrate)navigator.vibrate([200,80,200]);
  }
  if(canNote){ try{ new Notification(title,{body:body||"META RADAR PRESENCE"}); }catch(e){} }
}
function watch(){
  const now={};
  (data.d||[]).forEach(x=>{ if(x.m) now[x.m]=x; });
  if(prev){
    Object.keys(now).forEach(m=>{
      const a=prev[m], b=now[m];
      if(b.h && (!a || !a.h)) ping((b.f?"NEW ":"")+who(b)+" connected", (tail(b.i)||"")+" online");
    });
    Object.keys(prev).forEach(m=>{
      const a=prev[m], b=now[m];
      if(a.h && (!b || !b.h)) ping(who(a)+" disconnected", (tail(a.i)||"")+" offline");
    });
  }
  prev=now;
}
async function pull(){
  try{
    const r=await fetch("/s",{cache:"no-store"});
    data=await r.json();
    watch();
    render();
  }catch(e){
    $("count").textContent="Radar not answering";
  }
}
$("tD").onclick=()=>{tab="devices";render()};
$("tL").onclick=()=>{tab="log";render()};
$("bOk").onclick=()=>{$("banner").hidden=true; document.title="META RADAR PRESENCE";};
function paintSnd(){ $("snd").textContent=soundOn?"Alert sound on":"Alert sound off"; }
paintSnd();
$("snd").onclick=()=>{ soundOn=!soundOn; localStorage.setItem("radar-sound", soundOn?"1":"0"); paintSnd(); if(soundOn) beep(); };
$("bell").onclick=()=>{
  beep();
  if(window.isSecureContext && window.Notification){
    Notification.requestPermission().then(p=>{
      canNote=p==="granted";
      $("bell").textContent=canNote?"Notifications on":"Notifications blocked";
    });
  } else $("bell").textContent="Alerts stay on this page";
};
$("iClose").onclick=()=>{$("info").hidden=true};
$("list").onclick=async(ev)=>{
  const b=ev.target.closest("button");
  if(b){
    const name=prompt("Name this device",b.dataset.n||"");
    if(name===null)return;
    await fetch("/n",{method:"POST",headers:{"Content-Type":"application/x-www-form-urlencoded"},
      body:"m="+encodeURIComponent(b.dataset.m)+"&n="+encodeURIComponent(name.trim())});
    pull();
    return;
  }
  const card=ev.target.closest(".card");
  if(!card||!card.dataset.m)return;
  $("iName").textContent=card.dataset.n||card.dataset.g||"Device";
  $("iStat").textContent=card.dataset.h==="1"?"Online":"Offline";
  $("iIp").textContent=card.dataset.i||"no IP";
  $("iMac").textContent=card.dataset.m;
  $("iGuess").textContent=card.dataset.g||"";
  $("info").hidden=false;
};
pull();
setInterval(pull,2000);
</script></body></html>)HTML";

static WiFiServer server(80);
static bool enabled = false;
static bool started = false;

// Public page. The QR is a name like bore.pub, never a home IP, and the visitor never types one.
static char public_url[48];
static WiFiClient control;
static WiFiClient door[2];
static char ctrl_buf[120];
static int ctrl_n = 0;
static uint32_t tunnel_retry = 0;

static bool public_link(const char* url) {
    if (!url) return false;
    const char* host = nullptr;
    if (!strncmp(url, "https://", 8)) host = url + 8;
    else if (!strncmp(url, "http://", 7)) host = url + 7;
    else return false;
    if (!host[0] || host[0] == '/' || host[0] == ':') return false;
    bool letter = false;
    for (const char* p = host; *p && *p != '/' && *p != ':'; ++p) {
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) letter = true;
    }
    return letter;
}

static void tunnel_down() {
    control.stop();
    door[0].stop();
    door[1].stop();
    public_url[0] = 0;
    ctrl_n = 0;
    tunnel_retry = 0;
}

static bool read_frame(WiFiClient& c, char* dst, size_t n, uint32_t budget) {
    size_t i = 0;
    uint32_t t0 = millis();
    while ((int32_t)(millis() - t0) < (int32_t)budget) {
        if (!c.available()) {
            if (!c.connected()) return false;
            delay(10);
            continue;
        }
        int ch = c.read();
        if (ch == 0) {
            dst[i] = 0;
            return i > 0;
        }
        if (ch >= 32 && i + 1 < n) dst[i++] = (char)ch;
    }
    return false;
}

static void accept_visitor(const char* uuid) {
    if (!uuid || !uuid[0]) return;
    for (int i = 0; i < 2; ++i) {
        if (door[i].connected()) continue;
        door[i].stop();
        door[i].setTimeout(2000);
        if (!door[i].connect("bore.pub", 7835, 2000)) return;
        door[i].print("{\"Accept\":\"");
        door[i].print(uuid);
        door[i].print("\"}");
        door[i].write((uint8_t)0);
        return;
    }
}

static void on_control(const char* msg) {
    if (!msg) return;
    if (strstr(msg, "Error")) {
        public_url[0] = 0;
        control.stop();
        return;
    }
    const char* id = strstr(msg, "Connection");
    if (!id) return;
    id = strchr(id, ':');
    if (!id) return;
    id = strchr(id, '"');
    if (!id) return;
    id++;
    const char* end = strchr(id, '"');
    if (!end || end - id < 8 || end - id > 40) return;
    char uuid[44];
    int n = (int)(end - id);
    memcpy(uuid, id, n);
    uuid[n] = 0;
    accept_visitor(uuid);
}

static void control_pump() {
    while (control.available()) {
        int ch = control.read();
        if (ch < 0) break;
        if (ch == 0) {
            ctrl_buf[ctrl_n] = 0;
            int n = ctrl_n;
            ctrl_n = 0;
            if (n > 0) on_control(ctrl_buf);
        } else if (ctrl_n < (int)sizeof(ctrl_buf) - 1 && ch >= 32) {
            ctrl_buf[ctrl_n++] = (char)ch;
        }
    }
}

static bool tunnel_open() {
    control.stop();
    ctrl_n = 0;
    control.setTimeout(3000);
    if (!control.connect("bore.pub", 7835, 3000)) return false;
    control.print("{\"Hello\":0}");
    control.write((uint8_t)0);
    char msg[64];
    if (!read_frame(control, msg, sizeof(msg), 4000)) {
        control.stop();
        return false;
    }
    const char* p = strstr(msg, "Hello");
    p = p ? strchr(p, ':') : nullptr;
    int port = p ? atoi(p + 1) : 0;
    if (port < 1 || port > 65535) {
        control.stop();
        return false;
    }
    snprintf(public_url, sizeof(public_url), "http://bore.pub:%d/", port);
    return public_link(public_url);
}

static void tunnel_tick() {
    if (!scanner_connected() || WiFi.localIP()[0] == 0) return;
    if (!public_link(public_url)) {
        if ((int32_t)(millis() - tunnel_retry) < 0) return;
        tunnel_retry = millis() + 8000;
        if (!tunnel_open()) public_url[0] = 0;
        return;
    }
    if (!control.connected()) {
        public_url[0] = 0;
        return;
    }
    control_pump();
}

bool web_public_url(char* dst, size_t n) {
    if (!dst || n == 0) return false;
    dst[0] = 0;
    if (!public_link(public_url)) return false;
    snprintf(dst, n, "%s", public_url);
    return dst[0] == 'h';
}

void web_set(bool on) {
    enabled = on;
    if (on) {
        if (!started) {
            server.begin();
            started = true;
        }
        if (!public_url[0]) tunnel_retry = 0;
    } else {
        tunnel_down();
        if (started) {
            server.end();
            started = false;
        }
    }
}

static void send_progmem(WiFiClient& c, const char* kind, const char* body, size_t len) {
    char head[160];
    int n = snprintf(head, sizeof(head),
                     "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %u\r\n"
                     "Connection: close\r\nCache-Control: no-store\r\n\r\n",
                     kind, (unsigned)len);
    c.write((const uint8_t*)head, n);
    size_t off = 0;
    while (off < len && c.connected()) {
        char buf[384];
        size_t chunk = len - off;
        if (chunk > sizeof(buf)) chunk = sizeof(buf);
        memcpy_P(buf, body + off, chunk);
        c.write((const uint8_t*)buf, chunk);
        off += chunk;
    }
}

static void json_str(WiFiClient& c, const char* s) {
    c.print('"');
    for (const unsigned char* p = (const unsigned char*)(s ? s : ""); *p; ++p) {
        if (*p == '"' || *p == '\\') c.print('\\');
        if (*p >= 32 && *p < 127) c.write(*p);
    }
    c.print('"');
}

static void send_state(WiFiClient& c) {
    const char* ssid = scanner_ssid();
    const char* label = ui_net_label(ssid);
    int home = 0;
    c.print("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n"
            "Cache-Control: no-store\r\n\r\n{");
    c.print("\"net\":");
    json_str(c, label);
    c.print(",\"ssid\":");
    json_str(c, ssid);
    c.print(",\"d\":[");
    bool first = true;
    for (int i = 0; i < MAX_DEVICES; ++i) {
        const Device* d = scanner_device(i);
        if (!d || !scanner_on_radar(d)) continue;
        if (d->home) home++;
        if (!first) c.print(',');
        first = false;
        c.print("{\"n\":");
        json_str(c, d->name);
        c.print(",\"g\":");
        json_str(c, d->guess);
        c.print(",\"i\":");
        json_str(c, d->ip);
        c.print(",\"m\":");
        json_str(c, d->mac);
        c.print(",\"h\":");
        c.print(d->home ? 1 : 0);
        c.print(",\"f\":");
        c.print(d->fresh ? 1 : 0);
        c.print(",\"last\":");
        c.print(scanner_is_last(d) ? 1 : 0);
        c.print(",\"named\":");
        c.print(d->named ? 1 : 0);
        c.print('}');
    }
    c.print("],\"l\":[");
    int n = storage_log_count();
    if (n > 20) n = 20;
    for (int i = 0; i < n; ++i) {
        const LogLine* L = storage_log_at(i);
        if (!L) continue;
        if (i) c.print(',');
        c.print("{\"e\":");
        c.print(L->epoch);
        c.print(",\"k\":");
        c.print(L->kind);
        c.print(",\"f\":");
        c.print(L->fresh ? 1 : 0);
        c.print(",\"n\":");
        const char* who = scanner_saved_name(L->mac);
        json_str(c, (who && who[0]) ? who : L->text);
        c.print('}');
    }
    c.print("]}");
    (void)home;
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_decode(char* s) {
    char* w = s;
    for (char* p = s; *p; ++p) {
        if (*p == '+') {
            *w++ = ' ';
        } else if (*p == '%' && p[1] && p[2]) {
            int hi = hex_nibble(p[1]), lo = hex_nibble(p[2]);
            if (hi >= 0 && lo >= 0) {
                *w++ = (char)((hi << 4) | lo);
                p += 2;
            }
        } else {
            *w++ = *p;
        }
    }
    *w = 0;
}

static void apply_name(const char* src) {
    char body[80];
    snprintf(body, sizeof(body), "%s", src ? src : "");
    char* mac = nullptr;
    char* name = nullptr;
    char* p = body;
    for (; p && *p;) {
        char* amp = strchr(p, '&');
        if (amp) *amp = 0;
        if (!strncmp(p, "m=", 2)) mac = p + 2;
        else if (!strncmp(p, "n=", 2)) name = p + 2;
        p = amp ? amp + 1 : nullptr;
    }
    if (!mac) return;
    url_decode(mac);
    if (name) url_decode(name);
    int slot = scanner_find(mac);
    if (slot >= 0) scanner_rename(slot, name ? name : "");
}

static void reply(WiFiClient& c, const char* req, const char* body) {
    if (!strncmp(req, "GET /s ", 7)) {
        send_state(c);
    } else if (!strncmp(req, "POST /n ", 8)) {
        apply_name(body);
        c.print("HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok");
    } else {
        send_progmem(c, "text/html; charset=utf-8", PAGE, strlen_P(PAGE));
    }
}

static void take_client(WiFiClient& c, bool close_after) {
    c.setTimeout(1);
    char line[96];
    char body[80];
    body[0] = 0;
    int n = 0, length = 0;
    bool first = true;
    uint32_t t0 = millis();
    while (c.connected() && millis() - t0 < 500) {
        if (!c.available()) {
            delay(2);
            continue;
        }
        char ch = (char)c.read();
        if (ch == '\n') {
            line[n] = 0;
            if (first) {
                first = false;
                snprintf(body, sizeof(body), "%s", line);
            }
            if (n == 0) break;
            if (!strncmp(line, "Content-Length:", 15)) {
                length = atoi(line + 15);
                if (length < 0) length = 0;
                if (length > 79) length = 79;
            }
            n = 0;
        } else if (ch != '\r' && n < (int)sizeof(line) - 1) {
            line[n++] = ch;
        }
    }
    char form[80];
    int got = 0;
    while (got < length && c.connected() && millis() - t0 < 500) {
        if (!c.available()) {
            delay(2);
            continue;
        }
        form[got++] = (char)c.read();
    }
    form[got] = 0;
    reply(c, body, form);
    if (close_after) c.stop();
}

void web_loop() {
    if (!enabled || !started) {
        if (public_url[0]) tunnel_down();
        return;
    }
    tunnel_tick();
    for (int i = 0; i < 2; ++i) {
        if (door[i].connected() && door[i].available()) take_client(door[i], true);
    }
    WiFiClient c = server.available();
    if (c) take_client(c, true);
}
