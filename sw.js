const cacheName = "ninebot-ble-hold-v6";
const scope = self.registration.scope;
const index = new URL("index.html",scope).href;
const script = new URL("control.js?v=6",scope).href;
async function installPage() {
  // The CDN can serve different revisions of the HTML and JS during a deploy.
  const cache = await caches.open(cacheName);
  const [html,js] = await Promise.all([index,script].map(url=>fetch(url,{cache:"no-store"})));
  if (!html.ok || !js.ok || !(await html.clone().text()).includes('src="control.js?v=6"') ||
      !(await js.clone().text()).includes('byId("version").textContent = "V6"')) {
    throw new Error("Waiting for the matching V6 controller files");
  }
  await Promise.all([cache.put(index,html),cache.put(script,js)]);
  await self.skipWaiting();
}
self.addEventListener("install", event => event.waitUntil(installPage()));
self.addEventListener("activate", event => event.waitUntil(
  Promise.all([self.clients.claim(), caches.delete("ninebot-ble-hold-v4"),
    caches.delete("ninebot-ble-hold-v5")])
));
self.addEventListener("fetch",event => {
  if (event.request.method !== "GET") return;
  const url = new URL(event.request.url);
  const isPage = [scope,index].includes(url.origin + url.pathname);
  if (!isPage && url.href!==script) return;
  const key = isPage ? index : script;
  event.respondWith(caches.open(cacheName).then(async cache => (await cache.match(key)) || fetch(event.request)));
});
