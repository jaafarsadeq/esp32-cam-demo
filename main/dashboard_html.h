// Auto-served at GET / — single-file dashboard with no external dependencies.
// Kept as a concatenated string literal so the compiler can merge it into
// rodata without needing SPIFFS or a separate flash partition.

#pragma once

static const char DASHBOARD_HTML[] =
"<!DOCTYPE html>"
"<html lang='en'>"
"<head>"
"<meta charset='utf-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>ESP32-CAM AI</title>"
"<style>"
"*{box-sizing:border-box;margin:0;padding:0}"
"body{background:#0d0d0d;color:#e0e0e0;font-family:monospace;padding:16px;min-height:100vh}"
"h1{color:#44aaff;margin-bottom:16px;font-size:1.15em;letter-spacing:.05em}"
".grid{display:grid;grid-template-columns:1fr 1fr;gap:14px}"
"@media(max-width:640px){.grid{grid-template-columns:1fr}}"
".card{background:#181818;border:1px solid #2a2a2a;border-radius:8px;padding:14px}"
".card h2{font-size:.72em;color:#666;margin-bottom:10px;text-transform:uppercase;letter-spacing:.12em}"
"img#stream{width:100%;border-radius:4px;background:#000;display:block}"
".pct{font-size:2.4em;font-weight:bold;color:#44aaff;text-align:center;padding:6px 0;line-height:1}"
".badge{display:block;text-align:center;padding:5px 0;border-radius:4px;font-size:.85em;font-weight:bold;margin-top:6px}"
".ok{background:#0d2b0d;color:#44dd44}"
".alert{background:#2b0d0d;color:#ff4444;animation:pulse 1s infinite}"
".idle{background:#1e1e1e;color:#555;border:1px solid #2a2a2a}"
"@keyframes pulse{0%,100%{opacity:1}50%{opacity:.5}}"
"button{background:#44aaff;color:#000;border:none;border-radius:4px;padding:8px 0;"
        "cursor:pointer;font-family:monospace;font-size:.88em;width:100%;margin-top:6px;font-weight:bold}"
"button:hover{background:#66ccff}"
"button:disabled{background:#222;color:#555;cursor:not-allowed}"
"#ai-out{margin-top:8px;font-size:.82em;color:#aaa;min-height:2.4em;line-height:1.5;word-break:break-word}"
".row{display:flex;justify-content:space-between;align-items:center;"
      "padding:5px 0;border-bottom:1px solid #222;font-size:.82em}"
".row:last-child{border:none}"
".val{color:#44aaff}"
"#err{display:none;background:#2b0d0d;color:#ff4444;border-radius:4px;"
      "padding:6px 10px;font-size:.8em;margin-bottom:10px}"
"</style>"
"</head>"
"<body>"
"<div id='err'></div>"
"<h1>ESP32-CAM AI Dashboard</h1>"
"<div class='grid'>"

  /* ── left column: stream ── */
  "<div class='card' style='grid-row:span 2'>"
    "<h2>Live Stream</h2>"
    "<img id='stream' src='/jpg_stream' alt='No JPEG stream — check pixel format'>"
  "</div>"

  /* ── right col top: motion ── */
  "<div class='card'>"
    "<h2>On-Device Motion</h2>"
    "<div class='pct' id='mpct'>--</div>"
    "<div class='badge idle' id='mbadge'>Waiting&hellip;</div>"
  "</div>"

  /* ── right col mid: cloud AI ── */
  "<div class='card'>"
    "<h2>Cloud AI Vision</h2>"
    "<button id='aibtn' onclick='runAI()'>&#x1F50D; Analyse Frame</button>"
    "<div id='ai-out'>Press the button to send the current frame to the AI.</div>"
  "</div>"

"</div>" /* end .grid */

/* ── full-width status bar ── */
"<div class='card' style='margin-top:14px'>"
  "<h2>Device Status</h2>"
  "<div style='display:grid;grid-template-columns:repeat(auto-fit,minmax(160px,1fr));gap:4px' id='sbox'>"
    "<div class='row'><span>IP</span><span class='val' id='sip'>…</span></div>"
    "<div class='row'><span>Resolution</span><span class='val' id='sres'>…</span></div>"
    "<div class='row'><span>Format</span><span class='val' id='sfmt'>…</span></div>"
    "<div class='row'><span>Free heap</span><span class='val' id='sheap'>…</span></div>"
  "</div>"
"</div>"

"<script>"
/* --- helpers --- */
"function showErr(m){var e=document.getElementById('err');e.textContent=m;e.style.display=m?'block':'none';}"

/* --- motion poll (1 s) --- */
"function pollMotion(){"
  "fetch('/ai/motion')"
  ".then(function(r){return r.json();})"
  ".then(function(d){"
    "document.getElementById('mpct').textContent=d.changed_pct.toFixed(1)+'%';"
    "var b=document.getElementById('mbadge');"
    "if(d.motion){b.textContent='MOTION DETECTED';b.className='badge alert';}"
    "else{b.textContent='No Motion';b.className='badge ok';}"
  "})"
  ".catch(function(){showErr('Motion endpoint unreachable — is the camera in grayscale mode?');});"
"}"

/* --- status poll (5 s) --- */
"function pollStatus(){"
  "fetch('/status')"
  ".then(function(r){return r.json();})"
  ".then(function(d){"
    "document.getElementById('sip').textContent=d.ip;"
    "document.getElementById('sres').textContent=d.camera_w+'x'+d.camera_h;"
    "document.getElementById('sfmt').textContent=d.pixel_format;"
    "document.getElementById('sheap').textContent=Math.round(d.free_heap/1024)+'KB';"
    "showErr('');"
  "})"
  ".catch(function(){showErr('Cannot reach /status');});"
"}"

/* --- cloud AI on demand --- */
"function runAI(){"
  "var btn=document.getElementById('aibtn');"
  "var out=document.getElementById('ai-out');"
  "btn.disabled=true;btn.textContent='Analysing…';"
  "out.textContent='Sending frame to cloud AI…';"
  "fetch('/ai/cloud')"
  ".then(function(r){return r.json();})"
  ".then(function(d){"
    "out.textContent=d.result||d.error||'(empty response)';"
    "btn.disabled=false;btn.textContent='\\u1F50D Analyse Frame';"
  "})"
  ".catch(function(e){"
    "out.textContent='Request failed: '+e;"
    "btn.disabled=false;btn.textContent='\\u1F50D Analyse Frame';"
  "});"
"}"

/* --- startup --- */
"pollStatus();"
"setInterval(pollMotion,1000);"
"setInterval(pollStatus,5000);"
"</script>"
"</body></html>"
;
