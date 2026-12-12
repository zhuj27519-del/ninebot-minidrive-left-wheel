const cacheName = "ninebot-ble-hold-v5";
const scope = self.registration.scope;
const index = new URL("index.html",scope).href;
const script = new URL("control.js",scope).href;
self.addEventListener("install", event => event.waitUntil(
  caches.open(cacheName).then(cache => cache.addAll([index,script].map(url => new Request(url,{cache:"reload"})))).then(() => self.skipWaiting())
));
self.addEventListener("activate", event => event.waitUntil(
  Promise.all([self.clients.claim(), caches.delete("ninebot-ble-hold-v4")])
));
self.addEventListener("fetch",event => {
  if (event.request.method !== "GET") return;
  const url = new URL(event.request.url);
  if (![scope,index,script].includes(url.origin + url.pathname)) return;
  const key = url.pathname.endsWith("control.js") ? script : index;
  event.respondWith(caches.open(cacheName).then(async cache => (await cache.match(key)) || fetch(event.request)));
});
