importScripts("match.js");

const match = globalThis.webThemesMatch;
const OVERLAY_KEY = "enabledOverlay";
const cssCache = new Map();
let cachedRevision = "";

function extText(path, bust) {
  return fetch(chrome.runtime.getURL(path) + "?v=" + bust, { cache: "reload" }).then((response) => {
    if (!response.ok) throw new Error(path + " " + response.status);
    return response.text();
  });
}

async function loadOverlay() {
  try {
    const data = await chrome.storage.local.get(OVERLAY_KEY);
    const overlay = data[OVERLAY_KEY];
    if (overlay && typeof overlay === "object") return overlay;
  } catch {
    /* ignore */
  }
  return { siteEnabled: {} };
}

async function readCatalog(bust) {
  const token = bust || String(Date.now());
  const [catalogText, enabledText, overlay] = await Promise.all([
    extText("catalog.json", token),
    extText("enabled", token).catch(() => ""),
    loadOverlay(),
  ]);
  const catalog = match.applyOverlay(match.applyEnabledFlag(JSON.parse(catalogText), enabledText), overlay);
  chrome.action.setBadgeText({ text: "" });
  return catalog;
}

async function cssForHost(catalog, colors, hostname, revision) {
  if (!catalog || catalog.enabled === false || !hostname) return { site: null, css: "" };
  const site = match.enabledSiteForHost(catalog, hostname);
  if (!site || !site.css) return { site, css: "" };
  if (revision !== cachedRevision) {
    cssCache.clear();
    cachedRevision = revision;
  }
  let siteCss = cssCache.get(site.css);
  if (siteCss === undefined) {
    siteCss = await extText(site.css, revision).catch(() => "");
    cssCache.set(site.css, siteCss);
  }
  return { site, css: [colors, siteCss].filter(Boolean).join("\n") };
}

async function cssReplyForHost(host) {
  const bust = String(Date.now());
  const [catalog, revision] = await Promise.all([
    readCatalog(bust),
    extText("revision", bust).catch(() => bust),
  ]);
  const colors = await extText("colors.css", revision).catch(() => "");
  const { site, css } = await cssForHost(catalog, colors, host, revision);
  return {
    ok: true,
    css: css || "",
    key: revision + "\n" + (site ? site.id + "\n" + site.css : ""),
  };
}

chrome.runtime.onConnect.addListener((port) => {
  port.onDisconnect.addListener(() => {});
});

chrome.runtime.onMessage.addListener((msg, _sender, sendResponse) => {
  if (!msg || typeof msg !== "object") {
    sendResponse({ ok: false, error: "invalid message" });
    return false;
  }
  if (msg.type === "list") {
    readCatalog()
      .then((catalog) => sendResponse(Object.assign({ ok: true, type: "list" }, catalog)))
      .catch((err) => sendResponse({ ok: false, error: String(err && err.message ? err.message : err) }));
    return true;
  }
  if (msg.type === "css-for-host") {
    cssReplyForHost(String(msg.host || ""))
      .then((reply) => sendResponse(reply))
      .catch((err) => sendResponse({ ok: false, error: String(err && err.message ? err.message : err) }));
    return true;
  }
  sendResponse({ ok: false, error: "unsupported" });
  return false;
});

chrome.runtime.onStartup.addListener(() => chrome.action.setBadgeText({ text: "" }));
chrome.runtime.onInstalled.addListener(() => chrome.action.setBadgeText({ text: "" }));
chrome.action.setBadgeText({ text: "" });
