const globalToggle = document.getElementById("global");
const globalDesc = document.getElementById("global-desc");
const meta = document.getElementById("meta");
const countEl = document.getElementById("count");
const hero = document.querySelector(".hero");
const errorEl = document.getElementById("error");
const currentCard = document.getElementById("current");
const currentHost = document.getElementById("current-host");
const currentStatus = document.getElementById("current-status");
const siteEnable = document.getElementById("site-enable");
const siteToggle = document.getElementById("site-toggle");
const siteDesc = document.getElementById("site-desc");
const statEnabled = document.getElementById("stat-enabled");
const statBundled = document.getElementById("stat-bundled");
const statMine = document.getElementById("stat-mine");
const statTotal = document.getElementById("stat-total");

let tabHost = "";
let desktopTheme = "Desktop";
let currentSite = null;

WebthemeUI.injectColors();
WebthemeUI.keepAlive();

function openAllSites(event) {
  if (event) event.preventDefault();
  chrome.tabs.create({ url: chrome.runtime.getURL("sites.html") });
}

function showError(text) {
  errorEl.hidden = !text;
  errorEl.textContent = text || "";
}

function render(reply) {
  const sites = Array.isArray(reply.sites) ? reply.sites : [];
  const on = reply.enabled !== false;
  const enabledCount = sites.filter((site) => site.enabled !== false).length;
  const bundledCount = sites.filter((site) => site && site.source !== "user" && site.source !== "override").length;
  const mineCount = sites.filter((site) => site && (site.source === "user" || site.source === "override")).length;
  globalToggle.checked = on;
  globalDesc.textContent = on ? "Pause all site CSS" : "Theming is paused";
  meta.textContent = on ? "sites themed" : "Paused";
  countEl.textContent = on ? String(enabledCount) : "0";
  hero.classList.toggle("is-paused", !on);
  statEnabled.textContent = String(enabledCount);
  statBundled.textContent = String(bundledCount);
  statMine.textContent = String(mineCount);
  statTotal.textContent = String(sites.length);

  const current = tabHost ? WebthemeUI.siteForHost(sites, tabHost) : null;
  if (!tabHost) {
    currentCard.hidden = true;
    siteEnable.hidden = true;
    currentSite = null;
    return;
  }

  currentHost.textContent = tabHost;
  currentSite = current;
  if (current) {
    siteEnable.hidden = false;
    currentCard.hidden = true;
    siteToggle.checked = current.enabled !== false;
    if (!on) siteDesc.textContent = tabHost + " · paused";
    else if (current.enabled !== false) siteDesc.textContent = tabHost + " · " + desktopTheme;
    else siteDesc.textContent = tabHost + " · off";
  } else {
    currentCard.hidden = false;
    siteEnable.hidden = true;
    currentStatus.textContent = "No package for this host. Add one under sites/ and run ./setup.";
    currentSite = null;
  }
}

async function load() {
  try {
    const [name, catalog] = await Promise.all([
      WebthemeUI.themeName(),
      WebthemeUI.catalogPayload(),
    ]);
    desktopTheme = name;
    render(catalog);
  } catch (err) {
    meta.textContent = "Failed to load";
    showError(String(err && err.message ? err.message : err));
  }
}

globalToggle.addEventListener("change", async () => {
  showError("");
  const reply = await WebthemeUI.call({ type: "enabled", enabled: globalToggle.checked });
  if (!reply || reply.ok === false) {
    globalToggle.checked = !globalToggle.checked;
    showError((reply && reply.error) || "Could not update theming");
    return;
  }
  await load();
});

siteToggle.addEventListener("change", async () => {
  if (!currentSite) return;
  showError("");
  siteToggle.disabled = true;
  const reply = await WebthemeUI.call({
    type: "set-enabled",
    siteId: currentSite.id,
    enabled: siteToggle.checked,
  });
  siteToggle.disabled = false;
  if (!reply || reply.ok === false) {
    siteToggle.checked = !siteToggle.checked;
    showError((reply && reply.error) || "Could not update site");
    return;
  }
  await load();
});

document.getElementById("all-sites").addEventListener("click", openAllSites);
meta.addEventListener("click", openAllSites);
meta.title = "Open all sites";
meta.style.cursor = "pointer";

async function init() {
  try {
    const tabs = await chrome.tabs.query({ active: true, currentWindow: true });
    const tab = tabs && tabs[0];
    const url = tab && tab.url ? tab.url : "";
    tabHost = url && /^https?:/i.test(url) ? new URL(url).hostname : "";
  } catch {
    tabHost = "";
  }
  await load();
}

init();
