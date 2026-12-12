"use strict";
const byId = id => document.getElementById(id);
const up = byId("up");
const down = byId("down");
let activeButton = null;
const uuid = n => "6e40000" + n + "-b5a3-f393-e0a9-e50e24dcca9e";
const labels = {idle:"车板已就绪", waiting:"等待车轮停稳", forward:"正在前进", reverse:"正在倒车",
  "owner required":"这台手机尚未绑定", unavailable:"车板未应答", "drive failed":"驱动已中止"};
let device, writer, pressed = null, serial = Promise.resolve(), renewal, watchdog, phase = "offline";
let generation = 0;
let beganAt = 0, lastFrameAt = 0, lastConfirmAt = 0, maxGap = 0;
const say = value => { byId("status").textContent = value; };
const stopNames = {
  1:"内核故障", 2:"ADC 超时", 3:"PWM 超时", 4:"复位保护", 5:"左轮霍尔无效",
  6:"电流零点异常", 7:"校零时车轮移动", 8:"运行结束", 9:"母线电压越界",
  12:"左轮无霍尔跳变", 13:"转速保护", 14:"缺少测速基准", 15:"右轮霍尔无效",
  16:"右轮无霍尔跳变", 17:"收到停止指令", 18:"串口续行超时", 19:"短按时间到"
};
function describe(value) {
  if (value === "input timeout") return "Jetson 等待手机续行超时";
  const fault = /^fault (\d+)$/.exec(value);
  return fault ? (stopNames[fault[1]] || "车板故障") + " · " + fault[1] : labels[value] || value;
}
const calibrate = byId("calibrate");
let sampleTimer, latest, baseline, idleBus, finishing = false;
let counts = [0,0];
const circumferenceM = Math.PI * 0.24;
const edgesPerTurn = i => counts[i] || 90;
let peakKmh = null;
function speedField(id, value, message) {
  const field = byId(id);
  field.toggleAttribute("data-state", value === null);
  field.textContent = value === null ? message : value.toFixed(2);
}
function resetPeak() {
  peakKmh = null;
  speedField("peak",null,"等待驱动");
  byId("clear-peak").disabled = true;
}
byId("clear-peak").onclick = () => { if (pressed === null) resetPeak(); };
function showSpeed(word, driving) {
  const rpm = ["left","right"].map((id,i) => {
    const raw = word(1 + 2*i);
    const valid = raw !== 65535;
    const hz = raw / 100;
    const value = hz * 360 / edgesPerTurn(i);
    byId(id).textContent = valid ? value.toFixed(1) + " RPM" : "测量中";
    byId(id+"-hz").textContent = valid ? hz.toFixed(2) + " Hz" : "—";
    return valid ? value : null;
  });
  byId("right-note").textContent = counts[1] ? "" : "· 暂按 90 次/圈";
  if (rpm.includes(null)) {
    speedField("speed",null,rpm.every(n => n===null) ? "等待两轮数据" :
      (rpm[0]===null ? "等待左轮" : "等待右轮"));
    if (driving && peakKmh === null) speedField("peak",null,"等待有效车速");
    return;
  }
  const kmh = (rpm[0]+rpm[1]) / 2 * circumferenceM * 60 / 1000;
  speedField("speed",kmh);
  if (driving && (peakKmh === null || kmh > peakKmh)) {
    peakKmh = kmh;
    speedField("peak",kmh);
  }
  byId("clear-peak").disabled = peakKmh === null || pressed !== null;
}
function calibrationKey() {
  return "ninebot.hall.v1." + device.id;
}
function loadCalibration() {
  counts = [0,0];
  try {
    const saved = JSON.parse(localStorage.getItem(calibrationKey()));
    if (Array.isArray(saved) && saved.length===2 &&
        saved.every(n => Number.isInteger(n) && n>=0 && n<=32768 && n%6===0)) counts = saved;
  } catch {}
  resetPeak();
  byId("cal-result").textContent = "每圈霍尔跳变 · 左 " + edgesPerTurn(0) + "　右 " + (counts[1] || "90（暂估）");
}
function cancelMeasurement() {
  if (baseline) byId("cal-result").textContent = "测量中断，请停稳后重新计数";
  baseline = null;
  finishing = false;
  calibrate.textContent = "开始计数";
}
function clearReadings() {
  latest = null;
  idleBus = null;
  clearTimeout(sampleTimer);
  cancelMeasurement();
  calibrate.disabled = true;
  speedField("speed",null,writer ? "遥测超时" : "等待连接");
  for (const id of ["left","right","left-hz","right-hz","bus","current","pwm","board-stop"]) byId(id).textContent = "—";
}
calibrate.onclick = () => {
  if (!latest || pressed !== null) return;
  if (!baseline) {
    baseline = latest;
    calibrate.textContent = "完成一圈";
    byId("cal-result").textContent = "请手转一整圈，轮胎标记回到起点后点完成";
  } else {
    finishing = true;
    calibrate.disabled = true;
    calibrate.textContent = "正在读取计数…";
  }
};
function measureTurn(sample) {
  const results = ["左","右"].map((side,i) => {
    const delta = (sample.edges[i]-baseline.edges[i]+65536)%65536;
    const edges = Math.min(delta,65536-delta);
    if (sample.errors[i]!==baseline.errors[i]) return side+"轮跳变异常，请重测";
    if (!edges) return side+"轮未转";
    if (edges%6) return side+"轮 "+edges+" 次，请对齐标记重测";
    if (edges !== edgesPerTurn(i)) resetPeak();
    counts[i] = edges;
    return side+"轮 "+edges+" 次/圈";
  });
  cancelMeasurement();
  try { localStorage.setItem(calibrationKey(),JSON.stringify(counts)); }
  catch { results.push("仅本次连接有效"); }
  byId("cal-result").textContent = results.join(" · ");
}
function showSample(data) {
  const word = offset => data.getUint16(offset,true);
  latest = {edges:[word(11),word(13)],errors:[data.getUint8(15),data.getUint8(16)]};
  if (data.getUint8(9) || pressed !== null) cancelMeasurement();
  if (finishing) measureTurn(latest);
  calibrate.disabled = pressed !== null || phase !== "idle";
  showSpeed(word, data.getUint8(9) > 0);
  const code = n => n===65535 ? "—" : n+" 码";
  const bus = word(5);
  if (phase==="idle" && !baseline && bus>0 && bus<=4095) idleBus = bus;
  const change = idleBus && pressed!==null && bus<=4095 ? " ("+((bus/idleBus-1)*100).toFixed(1)+"%)" : "";
  byId("bus").textContent = code(bus)+change;
  byId("current").textContent = code(word(7));
  byId("pwm").textContent = code(data.getUint8(9));
  const stop = data.getUint8(10);
  byId("board-stop").textContent = stop ? (stopNames[stop] || "故障")+" · "+stop : "无";
  clearTimeout(sampleTimer);
  sampleTimer = setTimeout(clearReadings, 2200);
}
function write(text, currentGeneration = generation) {
  const target = writer;
  const send = async () => {
    if (!target || target !== writer || currentGeneration !== generation) return;
    const data = new TextEncoder().encode(text);
    if (/^[HBK][0-9a-f]{12}$/.test(text)) lastFrameAt = performance.now();
    if (target.writeValueWithResponse) await target.writeValueWithResponse(data);
    else await target.writeValue(data);
  };
  const result = serial.then(send);
  serial = result.catch(() => {});
  return result;
}
function end(sendStop = true, reason = "停止驱动") {
  if (pressed !== null) {
    const now = performance.now();
    const timing = lastConfirmAt ? "，距末次确认 " + Math.round(now-lastConfirmAt) +
      " ms，最长确认间隔 " + Math.round(maxGap) + " ms" : "，尚未收到续行确认";
    byId("last-stop").textContent = "上次停止 · " + reason + "（长按 " +
      ((now-beganAt)/1000).toFixed(1) + " 秒" + timing + "）";
  }
  generation++;
  pressed = null;
  byId("clear-peak").disabled = peakKmh === null;
  clearTimeout(renewal);
  clearTimeout(watchdog);
  if (activeButton) activeButton.setAttribute("aria-pressed","false");
  activeButton = null;
  up.disabled = down.disabled = true;
  if (!writer) return;
  phase = "waiting";
  if (sendStop) {
    say("正在停止驱动");
    write("STOP").catch(() => say("连接中断"));
  }
}
function armWatchdog() {
  clearTimeout(watchdog);
  watchdog = setTimeout(() => { end(true,"手机等待确认超时"); say("确认超时，请松手重试"); }, 420);
}
function notify(event) {
  const data = event.target.value;
  if (data.byteLength && data.getUint8(0)===0xd1) {
    if (data.byteLength===17) showSample(data);
    return;
  }
  const value = new TextDecoder().decode(data).trim();
  if (/^[RN][0-9a-f]{12}$/.test(value)) {
    if (pressed === null || document.hidden) return;
    const start = value[0] === "R";
    if (start && phase !== "starting" || !start && phase !== "holding") return;
    phase = "holding";
    armWatchdog();
    clearTimeout(renewal);
    const g = generation;
    const now = performance.now();
    if (!start) {
      if (lastConfirmAt) maxGap = Math.max(maxGap, now-lastConfirmAt);
      lastConfirmAt = now;
    }
    renewal = setTimeout(() => {
      if (g !== generation || pressed === null || document.hidden) return;
      const command = activeButton === down ? "B" : "H";
      write((start ? command : "K") + value.slice(1), g).catch(() => {
        if (g === generation) end(true,"蓝牙写入失败");
      });
    }, start ? 0 : Math.max(0, 55 - (now-lastFrameAt)));
    if (!start) say(activeButton === down ? "倒车中 · 松手停止" : "前进中 · 松手停止");
    return;
  }
  if (value === "idle" && phase === "starting") return;
  if (pressed !== null) end(true,describe(value));
  phase = value;
  up.disabled = down.disabled = phase !== "idle";
  say(describe(value));
}
function disconnected() {
  writer = null;
  end(false,"蓝牙断开");
  clearReadings();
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
    loadCalibration();
    speedField("speed",null,"等待读数");
    phase = "waiting";
    byId("stop").disabled = false;
    await write("LIVE");
    await write("?");
  } catch (e) {
    if (device && device.gatt.connected) device.gatt.disconnect();
    disconnected();
    say("连接未完成，请重试 · " + e.message);
  }
};
function begin(button, id) {
  if (phase !== "idle" || pressed !== null || !writer || document.hidden) return;
  pressed = id;
  byId("clear-peak").disabled = true;
  cancelMeasurement();
  calibrate.disabled = true;
  activeButton = button;
  beganAt = performance.now();
  lastConfirmAt = lastFrameAt = maxGap = 0;
  phase = "starting";
  generation++;
  button.setAttribute("aria-pressed","true");
  (button === up ? down : up).disabled = true;
  armWatchdog();
  const g = generation;
  write("READY",g).catch(() => { if (g === generation) end(true,"启动请求写入失败"); });
}
for (const button of [up, down]) {
  button.onpointerdown = e => {
    if (!e.isPrimary || e.button !== 0 || button.disabled) return;
    e.preventDefault();
    button.setPointerCapture(e.pointerId);
    begin(button, e.pointerId);
  };
  button.onpointermove = e => {
    if (pressed !== e.pointerId || activeButton !== button) return;
    const r = button.getBoundingClientRect();
    if (e.clientX<r.left || e.clientX>r.right || e.clientY<r.top || e.clientY>r.bottom) end(true,"手指滑出按钮");
  };
  button.onpointerup = button.onpointercancel = button.onlostpointercapture = e => {
    if (activeButton === button && pressed === e.pointerId) end(true, e.type === "pointerup" ? "手指松开" :
      (e.type === "pointercancel" ? "系统取消触摸" : "失去触摸捕获"));
  };
  button.oncontextmenu = e => e.preventDefault();
  button.onkeydown = e => {
    if (![" ","Enter"].includes(e.key)) return;
    e.preventDefault();
    if (!e.repeat) begin(button, "key");
  };
  button.onkeyup = button.onblur = () => {
    if (activeButton === button && pressed === "key") end(true,"按键松开");
  };
}
byId("stop").onclick = () => end();
function leave() { if (pressed !== null) end(true,"页面失去焦点或进入后台"); }
window.addEventListener("blur",leave);
window.addEventListener("pagehide",leave);
document.addEventListener("visibilitychange",() => { if (document.hidden) leave(); });
let polling = false;
setInterval(async () => {
  if (!writer || pressed !== null || document.hidden || polling) return;
  polling = true;
  try { await write("?"); } catch { say("车板状态未确认"); } finally { polling=false; }
}, 900);
if (byId("version")) byId("version").textContent = "V6";
speedField("speed",null,"等待连接");
resetPeak();
if ("serviceWorker" in navigator) {
  navigator.serviceWorker.register("./sw.js").then(() => navigator.serviceWorker.ready)
    .then(() => { byId("offline").textContent="此页已缓存，可用同一地址离线打开。"; })
    .catch(() => { byId("offline").textContent="此浏览器未缓存页面，户外使用时请保持页面打开。"; });
}
