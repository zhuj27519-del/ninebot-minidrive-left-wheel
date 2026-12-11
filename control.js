"use strict";
const byId = id => document.getElementById(id);
const up = byId("up");
const uuid = n => "6e40000" + n + "-b5a3-f393-e0a9-e50e24dcca9e";
const labels = {idle:"车板已就绪", waiting:"等待车轮停稳", forward:"正在前进",
  "owner required":"这台手机尚未绑定", unavailable:"车板未应答", "drive failed":"驱动已中止"};
let device, writer, pressed = null, serial = Promise.resolve(), renewal, watchdog, phase = "offline";
let generation = 0;
const say = value => { byId("status").textContent = value; };
function write(text, currentGeneration = generation) {
  const target = writer;
  const send = async () => {
    if (!target || target !== writer || currentGeneration !== generation) return;
    const data = new TextEncoder().encode(text);
    if (target.writeValueWithResponse) await target.writeValueWithResponse(data);
    else await target.writeValue(data);
  };
  const result = serial.then(send);
  serial = result.catch(() => {});
  return result;
}
function end(sendStop = true) {
  generation++;
  pressed = null;
  clearTimeout(renewal);
  clearTimeout(watchdog);
  up.setAttribute("aria-pressed","false");
  up.disabled = true;
  if (!writer) return;
  phase = "waiting";
  if (sendStop) {
    say("正在停止驱动");
    write("STOP").catch(() => say("连接中断"));
  }
}
function armWatchdog() {
  clearTimeout(watchdog);
  watchdog = setTimeout(() => { end(); say("确认超时，请松手重试"); }, 420);
}
function notify(event) {
  const value = new TextDecoder().decode(event.target.value).trim();
  if (/^[RN][0-9a-f]{12}$/.test(value)) {
    if (pressed === null || document.hidden) return;
    const start = value[0] === "R";
    if (start && phase !== "starting" || !start && phase !== "holding") return;
    phase = "holding";
    armWatchdog();
    clearTimeout(renewal);
    const g = generation;
    renewal = setTimeout(() => {
      if (g !== generation || pressed === null || document.hidden) return;
      write((start ? "H" : "K") + value.slice(1), g).catch(() => end());
    }, start ? 0 : 55);
    if (!start) say("按住中 · 松手停止");
    return;
  }
  if (value === "idle" && phase === "starting") return;
  if (pressed !== null) end();
  phase = value;
  up.disabled = phase !== "idle";
  say(labels[value] || value);
}
function disconnected() {
  writer = null;
  end(false);
  phase = "offline";
  byId("connect").disabled = false;
  byId("stop").disabled = true;
  say("蓝牙已断开");
}
byId("connect").onclick = async () => {
  if (!navigator.bluetooth) { say("请用 iPhone 上的 Bluefy 打开此页"); return; }
  byId("connect").disabled = true;
  say("请选择 Ninebot-Car");
  try {
    device = await navigator.bluetooth.requestDevice({filters:[{services:[uuid(1)]}]});
    device.addEventListener("gattserverdisconnected",disconnected,{once:true});
    const server = await device.gatt.connect();
    const service = await server.getPrimaryService(uuid(1));
    const rx = await service.getCharacteristic(uuid(2));
    const tx = await service.getCharacteristic(uuid(3));
    tx.addEventListener("characteristicvaluechanged",notify);
    await tx.startNotifications();
    writer = rx;
    phase = "waiting";
    byId("stop").disabled = false;
    await write("?");
  } catch (e) {
    if (device && device.gatt.connected) device.gatt.disconnect();
    disconnected();
    say("连接未完成，请重试 · " + e.message);
  }
};
function begin(id) {
  if (phase !== "idle" || pressed !== null || !writer || document.hidden) return;
  pressed = id;
  phase = "starting";
  generation++;
  up.setAttribute("aria-pressed","true");
  armWatchdog();
  write("READY").catch(() => end());
}
up.onpointerdown = e => {
  if (!e.isPrimary || e.button !== 0 || up.disabled) return;
  e.preventDefault(); up.setPointerCapture(e.pointerId); begin(e.pointerId);
};
up.onpointermove = e => {
  if (pressed !== e.pointerId) return;
  const r=up.getBoundingClientRect();
  if (e.clientX<r.left || e.clientX>r.right || e.clientY<r.top || e.clientY>r.bottom) end();
};
up.onpointerup = up.onpointercancel = up.onlostpointercapture = e => {
  if (pressed === e.pointerId) end();
};
up.oncontextmenu = e => e.preventDefault();
up.onkeydown = e => { if ([" ","Enter"].includes(e.key)) { e.preventDefault(); if(!e.repeat) begin("key"); } };
up.onkeyup = () => { if (pressed === "key") end(); };
byId("stop").onclick = () => end();
function leave() { if (pressed !== null) end(); }
window.addEventListener("blur",leave);
window.addEventListener("pagehide",leave);
document.addEventListener("visibilitychange",() => { if (document.hidden) leave(); });
let polling = false;
setInterval(async () => {
  if (!writer || pressed !== null || document.hidden || polling) return;
  polling = true;
  try { await write("?"); } catch { say("车板状态未确认"); } finally { polling=false; }
}, 900);
if ("serviceWorker" in navigator) {
  navigator.serviceWorker.register("./sw.js").then(() => navigator.serviceWorker.ready)
    .then(() => { byId("offline").textContent="此页已缓存，可用同一地址离线打开。"; })
    .catch(() => { byId("offline").textContent="此浏览器未缓存页面，户外使用时请保持页面打开。"; });
}
