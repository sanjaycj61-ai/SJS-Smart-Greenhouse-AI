// AI Thinker ESP32-CAM: live camera and UART link to Arduino Nano sensors.
// All other outputs disabled by design. No Arduino WebServer loop is required.
#include <Arduino.h>
#include <WiFi.h>
#include <time.h>
#include <cstring>
#include "esp_camera.h"
#include "esp_http_server.h"
#include "camera_pins.h"

#include "secrets.h"
// UART1 communicates with the Arduino Nano; ESP32 GPIO14 RX, GPIO13 TX.
// Nano TX requires a 5V-to-3.3V logic divider before GPIO14.
static HardwareSerial nanoUART(1);
static const int NANO_RX = 14;
static const int NANO_TX = 13;
static char nanoLine[112];
static uint8_t nanoLineLen = 0;
static unsigned long lastNanoPacket = 0;
static bool nanoOnline = false;
static bool lightOn = false, buzzerOn = false, clockValid = false;
static char lightMode = 'A';
static int flameRaw = -1;
static int flameLevel = LOW;
static unsigned long lastTimeSend = 0;
static httpd_handle_t pageServer = nullptr, videoServer = nullptr;
static volatile uint32_t streamFrames = 0;
static float temperature = NAN, humidity = NAN;
static bool dhtOK = false, soilOK = false;
static int soilRaw = -1;
static int dryLevel = LOW; // matches Nano: LOW=DRY
static unsigned long lastWifiAttempt = 0;

// ADMIN SETUP: update when your laptop Wi-Fi address changes. This URL is not displayed
// in the customer dashboard. Browser network tools can still inspect it because the
// current architecture sends images directly from browser to laptop.
#define GREENHOUSE_AI_SERVER_URL "http://10.77.243.213:5000"
static const char PAGE[] PROGMEM = R"WEBPAGE(
<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>Smart Greenhouse · CCTV & AI</title>
<style>*{box-sizing:border-box}body{margin:0;background:#091b13;color:#ecf9ef;font:16px Arial,sans-serif}header{background:#123726;padding:17px 22px;border-bottom:1px solid #3b6849}h1{font-size:22px;margin:0 0 4px}small,.hint{color:#bfdfc8}main{max-width:1180px;margin:20px auto;padding:0 12px;display:grid;grid-template-columns:minmax(0,1.45fr) minmax(300px,1fr);gap:16px}.card{border:1px solid #386848;background:#153322;border-radius:15px;padding:18px;min-width:0}h2{font-size:19px;margin:0 0 14px}.screen{min-height:240px;background:#04120b;border-radius:10px;display:flex;align-items:center;justify-content:center;overflow:hidden;position:relative}.screen img{display:block;width:100%;height:auto;max-height:500px;object-fit:contain}.screen span{position:absolute;left:14px;top:14px;font-size:13px;background:#091b13c9;padding:6px 9px;border-radius:6px}button{background:#2d8655;color:white;border:0;border-radius:8px;padding:11px 13px;margin:7px 5px 0 0;font-weight:bold;cursor:pointer;min-height:43px}button:disabled{opacity:.5;cursor:wait}input{width:100%;padding:11px;border-radius:8px;border:1px solid #577d61;background:#0b1c14;color:#fff;font-size:16px;margin:6px 0}button:focus-visible,input:focus-visible{outline:2px solid #d1ffe3}.grid{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:10px}.stat{background:#204633;border-radius:9px;padding:14px}.stat strong{display:block;font-size:24px;margin-top:8px;overflow-wrap:anywhere}.note{font-size:13px;line-height:1.5;color:#c0dfc8}.row{margin-top:19px}.status{padding:11px;border-radius:8px;border:1px solid #4a7858;margin:12px 0;overflow-wrap:anywhere}.warn{color:#ffd392}.ok{color:#a8fbc6}.result{background:#0b2618;border-radius:8px;padding:13px;min-height:60px;white-space:pre-wrap;overflow-wrap:anywhere}label{font-size:14px}.buttons{display:flex;flex-wrap:wrap}.buttons button{flex-shrink:0}#still{max-width:100%;margin-top:10px;border-radius:8px;display:none}@media(max-width:850px){main{grid-template-columns:1fr}}@media(max-width:400px){.grid{grid-template-columns:1fr}}</style></head>
<body><header><h1>🌱 Smart Greenhouse</h1><small>Live Monitoring · Smart Irrigation · Plant Health Analysis</small></header><main><section class="card"><h2>Live Plant CCTV</h2><div class="screen"><img id="cam" alt="Live camera feed"><span id="camBadge">Starting…</span></div><div class="buttons"><button id="start">Start CCTV</button><button id="stop">Stop CCTV</button><button id="capture">Capture Photo</button></div><div class="note" id="camState">Live monitoring is available.</div><img id="still" alt="Captured plant image"><div class="row"><h2>AI Plant Health Analysis</h2><div class="buttons"><button id="analyze">📷 Capture & Analyze Plant</button></div><div class="row"><label for="photos">Upload 1–5 plant photos (phone, laptop, or downloaded examples)</label><input id="photos" type="file" accept="image/*" multiple><div class="buttons"><button id="uploadAnalyze">📤 Analyze Uploaded Photos</button><button id="combinedAnalyze">📷 + 📤 Combined Analysis</button></div><div class="note">Upload close-ups and a whole-plant view. Online photos are examples, not proof of your own plant health.</div></div><div id="aiStatus" class="note">Ready for plant health analysis.</div><div id="aiResult" class="result">No AI analysis yet.</div></div><div class="row"><h2>Water Pump Control</h2><div class="buttons"><button data-pump="auto">AUTO</button><button data-pump="on">ON (5 sec)</button><button data-pump="off">OFF</button></div><div id="pumpState" class="note">Loading control status…</div><p class="note">AUTO: starts after 2 seconds continuously DRY, stops when WET. 10-second safety limit; must detect WET before another AUTO cycle. Manual ON: 5-second test, then OFF. Web status reports Nano command state, not actual pump rotation.</p></div><div class="row"><h2>Street Light</h2><div class="buttons"><button data-light="auto">AUTO</button><button data-light="on">ON</button><button data-light="off">OFF</button></div><div id="lightState" class="note">Loading control status…</div><p class="note">AUTO: ON 6:30 PM–6:00 AM IST after NTP time synchronization.</p></div></section>
<section class="card"><h2>Live Greenhouse Readings</h2><div class="grid"><div class="stat">Temperature<strong id="temp">--</strong></div><div class="stat">Humidity<strong id="hum">--</strong></div><div class="stat">Soil Moisture<strong id="soil">--</strong></div><div class="stat">Flame Sensor<strong id="flame">--</strong></div></div><div class="row"><h2>Flame Alert Buzzer</h2><p id="alarm" class="note">Waiting…</p><button id="buzzEnable">Enable Alerts</button><button id="buzzDisable">Mute Alerts</button></div><div id="status" class="status">Connecting…</div><p class="note">Plant monitoring is informational; fire alerts are not a certified alarm system.</p></section></main>
<script>
(()=>{'use strict';const $=id=>document.getElementById(id),cam=$('cam');const AI_SERVER_URL=")WEBPAGE" GREENHOUSE_AI_SERVER_URL R"WEBPAGE(";let streaming=false,updating=false,soilLevel=1,flameLevel=0,busy=false,photoUrl=null;let retryTimer=null,failures=0,lastFrames=-1,lastFramesAt=Date.now();
function streamUrl(){return 'http://'+location.hostname+':81/stream?nocache='+Date.now()}
function stop(){streaming=false;clearTimeout(retryTimer);cam.removeAttribute('src');$('camBadge').textContent='CCTV stopped';}
// Avoid artificial 22-second reconnect cycles: a continuous MJPEG stream stays connected.
// Retry only on actual IMG errors or confirmed lack of frames.
function openStream(){if(!streaming)return;clearTimeout(retryTimer);cam.removeAttribute('src');$('camBadge').textContent='Connecting CCTV…';retryTimer=setTimeout(()=>{if(streaming){cam.src=streamUrl();lastFrames=-1;lastFramesAt=Date.now();}},1300);}
function start(){if(streaming)return;streaming=true;openStream();}
cam.onload=()=>{if(streaming){$('camBadge').textContent='● LIVE CCTV';$('camState').textContent='MJPEG connected';}};
cam.onerror=()=>{if(!streaming)return;$('camBadge').textContent='CCTV reconnecting…';clearTimeout(retryTimer);retryTimer=setTimeout(openStream,2400);};
$('start').onclick=start;$('stop').onclick=stop;
async function fetchTimeout(url,options={},ms=10000){const ac=new AbortController();const t=setTimeout(()=>ac.abort(),ms);try{return await fetch(url,{...options,signal:ac.signal,cache:'no-store'});}finally{clearTimeout(t)}}
async function takePhoto(){const was=streaming;stop();await new Promise(r=>setTimeout(r,900));try{let res=await fetchTimeout('/capture?ts='+Date.now(),{},12000);if(!res.ok)throw Error('Camera HTTP '+res.status);const blob=await res.blob();if(blob.size<1000)throw Error('Empty camera image');if(photoUrl)URL.revokeObjectURL(photoUrl);photoUrl=URL.createObjectURL(blob);$('still').src=photoUrl;$('still').style.display='block';return blob;}finally{if(was)setTimeout(start,900)}}
$('capture').onclick=async()=>{if(busy)return;busy=true;try{const blob=await takePhoto();const a=document.createElement('a');a.href=photoUrl;a.download='greenhouse-'+Date.now()+'.jpg';a.click();$('camState').textContent='Photo saved ('+blob.size+' bytes)';}catch(e){$('camState').textContent='Photo error: '+e.message}finally{busy=false}};
$('analyze').onclick=async()=>{if(busy)return;busy=true;$('analyze').disabled=true;$('aiStatus').textContent='Capturing image…';try{const blob=await takePhoto();$('aiStatus').textContent='Analyzing photo…';const server=aiServer();const response=await fetchTimeout(server+'/analyze?esp='+encodeURIComponent(location.origin),{method:'POST',headers:{'Content-Type':'image/jpeg'},body:blob},90000);let data=await response.json();if(!response.ok)throw Error(data.error||'AI server HTTP '+response.status);showAi(data);}catch(e){$('aiStatus').textContent='Analysis unavailable. Please contact the administrator if the issue persists.';$('aiResult').textContent='Please try again later.'}finally{busy=false;$('analyze').disabled=false}};
function aiServer(){return AI_SERVER_URL.replace(/\/$/,'');}
function showAi(data){const lines=['Health: '+(data.health||'Unknown'),'Plant: '+(data.plant||'Not identified'),'Possible issue: '+(data.issue||'Unknown'),'Observations: '+(data.observations||'Not available'),'Advice: '+(data.advice||'No advice'),'Image count: '+(data.image_count||1)];$('aiResult').textContent=lines.join('\n');$('aiStatus').textContent='Analysis received'+(data.lcd_sent?' · Display updated':' · Display update pending');}
async function uploadAi(includeCamera){if(busy)return;busy=true;$('uploadAnalyze').disabled=true;$('combinedAnalyze').disabled=true;$('aiStatus').textContent='Preparing images…';try{const chosen=Array.from($('photos').files);if(!includeCamera&&!chosen.length)throw Error('Select at least one photo');if(chosen.length+(includeCamera?1:0)>5)throw Error('Maximum five photos total');const form=new FormData();if(includeCamera){const blob=await takePhoto();form.append('photos',blob,'esp32cam.jpg');}for(const [i,file] of chosen.entries()){if(!file.type.startsWith('image/'))throw Error('Only images allowed');form.append('photos',file,file.name||('plant'+i+'.jpg'));}$('aiStatus').textContent='Analyzing '+(chosen.length+(includeCamera?1:0))+' photo(s)…';const r=await fetchTimeout(aiServer()+'/analyze?esp='+encodeURIComponent(location.origin),{method:'POST',body:form},120000);const data=await r.json();if(!r.ok)throw Error(data.error||'AI HTTP '+r.status);showAi(data);}catch(e){$('aiStatus').textContent='Analysis unavailable. Please contact the administrator if the issue persists.';}finally{busy=false;$('uploadAnalyze').disabled=false;$('combinedAnalyze').disabled=false;}}
$('uploadAnalyze').onclick=()=>uploadAi(false);$('combinedAnalyze').onclick=()=>uploadAi(true);
async function command(url){try{let r=await fetchTimeout(url,{},4500);if(!r.ok)throw Error('HTTP '+r.status);$('status').textContent='Command sent; waiting for controller confirmation…';setTimeout(update,500)}catch(e){$('status').textContent='Command failed: '+e.message}};
document.querySelectorAll('[data-pump]').forEach(b=>b.onclick=async()=>{$('pumpState').textContent='Sending '+b.dataset.pump.toUpperCase()+' command…';await command('/api/pump?mode='+b.dataset.pump);});document.querySelectorAll('[data-light]').forEach(b=>b.onclick=()=>command('/api/light?mode='+b.dataset.light));$('buzzEnable').onclick=()=>command('/api/buzzer?enable=1');$('buzzDisable').onclick=()=>command('/api/buzzer?enable=0');
async function update(){if(updating)return;updating=true;try{let r=await fetchTimeout('/api/status?t='+Date.now(),{},4500);if(!r.ok)throw Error('HTTP '+r.status);let d=await r.json();failures=0;soilLevel=d.soilDryLevel;flameLevel=d.flameActiveLevel;const live=d.nano;$('temp').textContent=live&&d.dht?Number(d.temperature).toFixed(1)+' °C':'--';$('hum').textContent=live&&d.dht?Number(d.humidity).toFixed(1)+' %':'--';$('soil').textContent=live&&d.soilRaw>=0?(d.soilRaw===soilLevel?'DRY':'WET'):'--';$('flame').textContent=live&&d.flameRaw>=0?(d.flameRaw===flameLevel?'DETECTED':'NO FLAME'):'--';$('pumpState').textContent=live?('Mode: '+d.pumpMode+' · Relay command: '+(d.pumpOn?'ON':'OFF')+' · Physical pump operation not measured'):'Control connection unavailable';$('lightState').textContent='Mode: '+d.lightMode+' · LED: '+(live?(d.lightOn?'ON':'OFF'):'unknown')+' · Clock: '+(d.timeOK?'Synced':'Not synced');$('alarm').textContent='Alerts: '+(d.alerts?'Enabled':'Muted')+' · Buzzer: '+(d.buzzerOn?'ON':'OFF');$('status').textContent=live?'System connected · Monitoring active':'Sensor connection unavailable';$('status').className='status '+(live?'ok':'warn');
// A stream may look frozen without firing <img> onerror. Check actual frame count.
if(streaming){if(d.frames!==lastFrames){lastFrames=d.frames;lastFramesAt=Date.now();}else if(Date.now()-lastFramesAt>15000){$('camState').textContent='CCTV stalled; reconnecting…';openStream();lastFramesAt=Date.now();}}}
catch(e){failures++;if(failures>=3){$('status').textContent='Sensor HTTP requests failing ('+failures+'); last readings retained';$('status').className='status warn';}}finally{updating=false}}
async function poll(){await update();setTimeout(poll,1100)}poll();start();})();
</script></body></html>
)WEBPAGE";
static esp_err_t homepage(httpd_req_t* req) {
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, PAGE, HTTPD_RESP_USE_STRLEN);
}
static bool alertsEnabled = true;
static bool pumpOn = false; static int pumpMode = 2;
static void sendNano(const char* message) { nanoUART.print(message); nanoUART.print('\n'); }
static esp_err_t statusPage(httpd_req_t* req) {
  const bool online = (millis()-lastNanoPacket < 4000UL) && lastNanoPacket > 0;
  char buf[620];
  snprintf(buf, sizeof(buf),
    "{\"nano\":%s,\"dht\":%s,\"temperature\":%.1f,\"humidity\":%.1f,\"soilRaw\":%d,\"soilDryLevel\":%d,\"flameRaw\":%d,\"flameActiveLevel\":%d,\"lightOn\":%s,\"buzzerOn\":%s,\"lightMode\":\"%c\",\"pumpOn\":%s,\"pumpMode\":\"%s\",\"alerts\":%s,\"timeOK\":%s,\"frames\":%lu,\"heap\":%u,\"rssi\":%d,\"uptime\":%lu}",
    online?"true":"false", dhtOK?"true":"false", dhtOK?temperature:0.0f, dhtOK?humidity:0.0f,
    soilRaw, dryLevel, flameRaw, flameLevel, lightOn?"true":"false", buzzerOn?"true":"false",
    lightMode, pumpOn?"true":"false", pumpMode==0?"AUTO":pumpMode==1?"ON":"OFF", alertsEnabled?"true":"false", clockValid?"true":"false",(unsigned long)streamFrames, (unsigned)ESP.getFreeHeap(), (int)WiFi.RSSI(), (unsigned long)(millis()/1000UL));
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, buf, HTTPD_RESP_USE_STRLEN);
}
static bool queryValue(httpd_req_t* req, const char* key, char* result, size_t len) {
  char query[100];
  if (!httpd_req_get_url_query_len(req) || httpd_req_get_url_query_len(req) >= sizeof(query)) return false;
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) return false;
  return httpd_query_key_value(query,key,result,len)==ESP_OK;
}
// Compatible with ESP32 Arduino cores without httpd_resp_send_400().
static esp_err_t httpd_resp_send_400(httpd_req_t* req) {
  httpd_resp_set_status(req, "400 Bad Request");
  httpd_resp_set_type(req, "text/plain");
  return httpd_resp_send(req, "Invalid request parameter", HTTPD_RESP_USE_STRLEN);
}
static esp_err_t lightCommand(httpd_req_t* req) {
  char m[12];
  if (!queryValue(req,"mode",m,sizeof(m))) return httpd_resp_send_400(req);
  if (!strcmp(m,"auto")) sendNano("L,A");
  else if (!strcmp(m,"on")) sendNano("L,1");
  else if (!strcmp(m,"off")) sendNano("L,0");
  else return httpd_resp_send_400(req);
  return statusPage(req);
}
static esp_err_t pumpCommand(httpd_req_t* req) {
  char m[12];
  if (!queryValue(req,"mode",m,sizeof(m))) return httpd_resp_send_400(req);
  if (millis()-lastNanoPacket >= 4000UL || lastNanoPacket == 0) { httpd_resp_set_status(req,"503 Service Unavailable"); return httpd_resp_send(req,"Nano offline; command not sent",HTTPD_RESP_USE_STRLEN); }
  if (!strcmp(m,"auto")) sendNano("R,A");
  else if (!strcmp(m,"on")) sendNano("R,1");
  else if (!strcmp(m,"off")) sendNano("R,0");
  else return httpd_resp_send_400(req);
  return statusPage(req);
}
static esp_err_t soilCommand(httpd_req_t* req) {
  char v[6];
  if (!queryValue(req,"dry",v,sizeof(v)) || (strcmp(v,"0") && strcmp(v,"1"))) return httpd_resp_send_400(req);
  dryLevel = atoi(v); char cmd[16];snprintf(cmd,sizeof(cmd),"P,S,%d",dryLevel); sendNano(cmd);
  return statusPage(req);
}
static esp_err_t flameCommand(httpd_req_t* req) {
  char v[6];
  if (!queryValue(req,"active",v,sizeof(v)) || (strcmp(v,"0") && strcmp(v,"1"))) return httpd_resp_send_400(req);
  flameLevel = atoi(v);char cmd[16];snprintf(cmd,sizeof(cmd),"P,F,%d",flameLevel);sendNano(cmd);
  return statusPage(req);
}
static esp_err_t buzzerCommand(httpd_req_t* req) {
  char v[6];
  if (!queryValue(req,"enable",v,sizeof(v)) || (strcmp(v,"0") && strcmp(v,"1"))) return httpd_resp_send_400(req);
  alertsEnabled = atoi(v)!=0;sendNano(alertsEnabled?"B,1":"B,0");
  return statusPage(req);
}

// Laptop server posts a concise ASCII plant health message to this endpoint.
// It is relayed to Nano for the 16x2 LCD; no API credentials are stored on ESP32.
static esp_err_t aiLcdResult(httpd_req_t* req) {
  if (req->content_len <= 0 || req->content_len > 60) return httpd_resp_send_400(req);
  char raw[64] = {};
  int got = httpd_req_recv(req, raw, req->content_len);
  if (got != req->content_len) return httpd_resp_send_500(req);
  char clean[33]; size_t n = 0;
  for (int i = 0; i < got && n < 16; ++i) {
    const char c = raw[i];
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == ' ' || c == '-') clean[n++] = c;
  }
  clean[n] = 0;
  char cmd[37]; snprintf(cmd, sizeof(cmd), "A,%s", clean[0] ? clean : "UNKNOWN");
  sendNano(cmd);
  httpd_resp_set_type(req, "text/plain");
  return httpd_resp_send(req, "LCD command sent", HTTPD_RESP_USE_STRLEN);
}
static void readNano() {
  while (nanoUART.available()) {
    char c = (char)nanoUART.read();
    if (c=='\r') continue;
    if (c=='\n') {
      nanoLine[nanoLineLen]=0;
      float t,h; int soil,flame,led,buzz,valid,timed,mode,pump,pmode;
      if (sscanf(nanoLine,"S,%f,%f,%d,%d,%d,%d,%d,%d,%d,%d,%d",&t,&h,&soil,&flame,&led,&buzz,&valid,&timed,&mode,&pump,&pmode)==11 &&
          (soil==0||soil==1) && (flame==0||flame==1)) {
        temperature=t;humidity=h;soilRaw=soil;flameRaw=flame; pumpOn=pump!=0; pumpMode=pmode;
        lightOn=led!=0;buzzerOn=buzz!=0;dhtOK=valid!=0;soilOK=true;
        clockValid=timed!=0;lightMode=mode==1?'1':mode==2?'0':'A';
        lastNanoPacket=millis();nanoOnline=true;
      }
      nanoLineLen=0;
    } else if (nanoLineLen < sizeof(nanoLine)-1) nanoLine[nanoLineLen++]=c;
    else nanoLineLen=0;
  }
}
static esp_err_t capture(httpd_req_t* req) {
  camera_fb_t* fb = esp_camera_fb_get();
  if (!fb) return httpd_resp_send_500(req);
  if (fb->format != PIXFORMAT_JPEG) { esp_camera_fb_return(fb); return httpd_resp_send_500(req); }
  httpd_resp_set_type(req, "image/jpeg");
  httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=greenhouse.jpg");
  esp_err_t result = httpd_resp_send(req, (const char*)fb->buf, fb->len);
  esp_camera_fb_return(fb);
  return result;
}
static esp_err_t stream(httpd_req_t* req) {
  static const char* boundary = "\r\n--frame\r\n";
  if (httpd_resp_set_type(req, "multipart/x-mixed-replace;boundary=frame") != ESP_OK) return ESP_FAIL;
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  esp_err_t result = ESP_OK;
  while (WiFi.status() == WL_CONNECTED) {
    camera_fb_t* fb = esp_camera_fb_get();
    if (!fb) { result = ESP_FAIL; break; }
    char hdr[72];
    int n = snprintf(hdr, sizeof(hdr), "Content-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n", (unsigned)fb->len);
    result = httpd_resp_send_chunk(req, boundary, strlen(boundary));
    if (result == ESP_OK) result = httpd_resp_send_chunk(req, hdr, n);
    if (result == ESP_OK) result = httpd_resp_send_chunk(req, (const char*)fb->buf, fb->len);
    esp_camera_fb_return(fb);  // mandatory: return buffer even after transmit error
    if (result != ESP_OK) break;
    ++streamFrames;
    // Yield between frames without an artificial FPS-limiting delay.
    vTaskDelay(1);
  }
  // Keep streaming until the client disconnects or the connection fails.
  if(result == ESP_OK) httpd_resp_send_chunk(req, nullptr, 0);
  return result;
}
static void registerRoute(httpd_handle_t h, const char* path, esp_err_t (*fn)(httpd_req_t*), httpd_method_t method = HTTP_GET) {
  httpd_uri_t uri = {};
  uri.uri = path;
  uri.method = method;
  uri.handler = fn;
  httpd_register_uri_handler(h, &uri);
}
static void startServers() {
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.server_port = 80;
  cfg.ctrl_port = 32768;
  cfg.max_open_sockets = 5;
  cfg.stack_size = 6144;
  cfg.send_wait_timeout = 3;
  cfg.recv_wait_timeout = 3;
  if (httpd_start(&pageServer, &cfg) == ESP_OK) {
    registerRoute(pageServer, "/", homepage);
    registerRoute(pageServer, "/api/status", statusPage);
    registerRoute(pageServer, "/api/light", lightCommand);
    registerRoute(pageServer, "/api/pump", pumpCommand);
    registerRoute(pageServer, "/api/soil", soilCommand);
    registerRoute(pageServer, "/api/flame", flameCommand);
    registerRoute(pageServer, "/api/buzzer", buzzerCommand);
    registerRoute(pageServer, "/capture", capture);
    registerRoute(pageServer, "/api/ai-lcd", aiLcdResult, HTTP_POST);
    Serial.println("[WEB] Dashboard on port 80");
  } else Serial.println("[WEB] Port 80 startup FAILED");
  cfg.server_port = 81;
  cfg.ctrl_port = 32769;
  cfg.stack_size = 6144;
  cfg.max_open_sockets = 3;
  cfg.send_wait_timeout = 3;
  cfg.recv_wait_timeout = 3;
  if (httpd_start(&videoServer, &cfg) == ESP_OK) {
    registerRoute(videoServer, "/stream", stream);
    Serial.println("[CAM] MJPEG server on port 81");
  } else Serial.println("[CAM] Port 81 startup FAILED");
}
void setup() {
  Serial.begin(115200);
  delay(400);
  Serial.println("\n=== GREENHOUSE: CAMERA + ARDUINO NANO SENSOR BOARD ===");
  Serial.println("[BOOT] Pump relay on Nano D6 (5 sec maximum). Nano UART RX=14 TX=13, 9600 baud");
  Serial.printf("[BOOT] free heap=%u PSRAM=%s\n", (unsigned)ESP.getFreeHeap(), psramFound()?"yes":"no");
  Serial.println("[CAM] Initializing 15MHz single-buffer QVGA camera...");
  camera_config_t cfg = {};
  cfg.ledc_channel = LEDC_CHANNEL_0;
  cfg.ledc_timer = LEDC_TIMER_0;
  cfg.pin_d0 = Y2_GPIO_NUM; cfg.pin_d1 = Y3_GPIO_NUM;
  cfg.pin_d2 = Y4_GPIO_NUM; cfg.pin_d3 = Y5_GPIO_NUM;
  cfg.pin_d4 = Y6_GPIO_NUM; cfg.pin_d5 = Y7_GPIO_NUM;
  cfg.pin_d6 = Y8_GPIO_NUM; cfg.pin_d7 = Y9_GPIO_NUM;
  cfg.pin_xclk = XCLK_GPIO_NUM; cfg.pin_pclk = PCLK_GPIO_NUM;
  cfg.pin_vsync = VSYNC_GPIO_NUM; cfg.pin_href = HREF_GPIO_NUM;
  cfg.pin_sccb_sda = SIOD_GPIO_NUM; cfg.pin_sccb_scl = SIOC_GPIO_NUM;
  cfg.pin_pwdn = PWDN_GPIO_NUM; cfg.pin_reset = RESET_GPIO_NUM;
  cfg.xclk_freq_hz = 15000000;  // trial: 15 MHz; revert to 10000000 if unstable
  cfg.pixel_format = PIXFORMAT_JPEG;
  cfg.frame_size = FRAMESIZE_QVGA;
  cfg.jpeg_quality = 10;  // improved detail; XCLK remains exactly 15 MHz, QVGA/one buffer retained
  cfg.fb_count = 1;
  cfg.grab_mode = CAMERA_GRAB_WHEN_EMPTY;
  cfg.fb_location = psramFound() ? CAMERA_FB_IN_PSRAM : CAMERA_FB_IN_DRAM;
  esp_err_t err = esp_camera_init(&cfg);
  if (err != ESP_OK) {
    Serial.printf("[CAM] INIT FAILED 0x%x (check power and camera ribbon)\n", err);
    // Preserve boot diagnostics and retry only after physical intervention.
    return;
  }
  sensor_t* sensor = esp_camera_sensor_get();
  if (sensor && sensor->id.PID == OV3660_PID) {
    sensor->set_vflip(sensor, 1);
    sensor->set_brightness(sensor, 1);
    sensor->set_saturation(sensor, -2);
  }
  Serial.printf("[CAM] READY, 15MHz QVGA 1 buffer; free heap=%u; PSRAM=%s\n", (unsigned)ESP.getFreeHeap(), psramFound()?"yes":"no");
  nanoUART.begin(9600, SERIAL_8N1, NANO_RX, NANO_TX);
  Serial.println("[NANO] UART started after camera initialization");
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("[WiFi] Connecting");
  const unsigned long begun = millis();
  while (WiFi.status()!=WL_CONNECTED && millis()-begun < 20000UL) { delay(400); Serial.print("."); }
  Serial.println();
  configTime(0,0,"pool.ntp.org","time.google.com");
  startServers();
  if (WiFi.status()==WL_CONNECTED) Serial.printf("[READY] Open http://%s/\n", WiFi.localIP().toString().c_str());
  else Serial.println("[WiFi] Not connected. Check 2.4GHz hotspot and power.");
}
void loop() {
  readNano();
  const unsigned long now = millis();
  // Periodically send UTC time to Nano for automatic IST street lighting.
  if (now - lastTimeSend >= 60000UL || lastTimeSend == 0) {
    lastTimeSend = now;
    time_t epoch = time(nullptr);
    if (epoch > 1700000000) {
      char msg[28]; snprintf(msg,sizeof(msg),"T,%lu",(unsigned long)epoch);
      sendNano(msg);
    }
  }
  if (WiFi.status() != WL_CONNECTED && now - lastWifiAttempt >= 15000UL) {
    lastWifiAttempt = now;
    WiFi.reconnect();
    Serial.println("[WiFi] Reconnecting...");
  }
  static bool reported = false;
  if (WiFi.status() == WL_CONNECTED && !reported) {
    reported = true;
    Serial.printf("[WiFi] Connected http://%s/\n", WiFi.localIP().toString().c_str());
  } else if (WiFi.status() != WL_CONNECTED) reported = false;
  static bool wasOnline = false;
  bool online = lastNanoPacket && (now-lastNanoPacket < 4000UL);
  if (online != wasOnline) { Serial.println(online?"[NANO] Sensor link OK":"[NANO] No sensor packets received"); wasOnline=online; }
  delay(5);
}
