self.addEventListener("install", () => self.skipWaiting());
self.addEventListener("activate", (event) => event.waitUntil(self.clients.claim()));

self.addEventListener("push", (event) => {
  let data = {};
  try { data = event.data ? event.data.json() : {}; } catch (e) { data = { body: event.data && event.data.text() }; }
  const title = data.title || "META RADAR PRESENCE";
  event.waitUntil(self.registration.showNotification(title, {
    body: data.body || "",
    tag: data.tag || "radar",
    renotify: true,
    requireInteraction: data.tag !== "test",
    icon: "/icon.svg",
    badge: "/icon.svg",
    vibrate: [300, 120, 300, 120, 300],
    data: { url: data.url || "/m" }
  }));
});

self.addEventListener("notificationclick", (event) => {
  event.notification.close();
  const url = (event.notification.data && event.notification.data.url) || "/m";
  event.waitUntil((async () => {
    const target = new URL(url, self.location.origin);
    const wins = await self.clients.matchAll({ type: "window", includeUncontrolled: true });
    for (const w of wins) {
      if (new URL(w.url).origin === target.origin && "focus" in w) {
        await w.focus();
        return;
      }
    }
    await self.clients.openWindow(target.href);
  })());
});
