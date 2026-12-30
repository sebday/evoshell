const match = globalThis.webThemesMatch;

const WebthemeUI = {
  injectColors() {
    fetch(chrome.runtime.getURL("colors.css") + "?v=" + Date.now(), { cache: "reload" })
      .then((response) => (response.ok ? response.text() : ""))
      .then((css) => {
        if (!css) return;
        const style = document.createElement("style");
        style.textContent = css;
        document.head.appendChild(style);
      })
      .catch(() => {});
  },

  async themeName() {
    try {
      const data = await fetch(chrome.runtime.getURL("theme.json") + "?v=" + Date.now(), {
        cache: "reload",
      }).then((response) => (response.ok ? response.json() : null));
      return data && data.name ? data.name : "Desktop";
    } catch {
      return "Desktop";
    }
  },

  async overlayFromStorage() {
    try {
      const data = await chrome.storage.local.get("enabledOverlay");
      const overlay = data.enabledOverlay;
      if (overlay && typeof overlay === "object") return overlay;
    } catch {
      /* ignore */
    }
    return { siteEnabled: {} };
  },

  async enabledFlagFromFiles() {
    try {
      const text = await fetch(chrome.runtime.getURL("enabled") + "?v=" + Date.now(), {
        cache: "reload",
      }).then((response) => (response.ok ? response.text() : ""));
      return text || "";
    } catch {
      return "";
    }
  },

  async catalogPayload() {
    const bust = Date.now();
    const [catalog, enabledText, overlay] = await Promise.all([
      fetch(chrome.runtime.getURL("catalog.json") + "?v=" + bust, { cache: "reload" }).then((response) => {
        if (!response.ok) throw new Error("catalog " + response.status);
        return response.json();
      }),
      this.enabledFlagFromFiles(),
      this.overlayFromStorage(),
    ]);
    match.applyOverlay(match.applyEnabledFlag(catalog, enabledText), overlay);
    return {
      ok: true,
      enabled: catalog.enabled !== false,
      sites: Array.isArray(catalog.sites) ? catalog.sites : [],
    };
  },

  siteForHost(sites, hostname) {
    return match.siteForHost(sites, hostname, false);
  },

  hostsLabel(site) {
    return (site.matches || [])
      .map((item) => String(item).replace(/^https?:\/\//, "").replace(/\/\*$/, ""))
      .join(", ");
  },

  keepAlive() {
    try {
      if (this._alive && this._alive.name) return;
      this._alive = chrome.runtime.connect({ name: "ui" });
      this._alive.onDisconnect.addListener(() => {
        this._alive = null;
        setTimeout(() => this.keepAlive(), 1000);
      });
    } catch {
      /* service worker may be missing */
    }
  },

  async rememberOverlay(msg) {
    const overlay = await this.overlayFromStorage();
    if (msg.type === "enabled") {
      overlay.enabled = msg.enabled !== false;
    } else if (msg.type === "set-enabled" && msg.siteId) {
      overlay.siteEnabled = overlay.siteEnabled || {};
      overlay.siteEnabled[msg.siteId] = msg.enabled !== false;
    }
    try {
      await chrome.storage.local.set({ enabledOverlay: overlay });
    } catch {
      /* ignore */
    }
  },

  async paintOpenTabs() {
    if (!chrome.tabs || !chrome.tabs.query) return;
    const bust = Date.now();
    const [catalog, colors, tabs] = await Promise.all([
      this.catalogPayload(),
      fetch(chrome.runtime.getURL("colors.css") + "?v=" + bust, { cache: "reload" })
        .then((response) => (response.ok ? response.text() : ""))
        .catch(() => ""),
      chrome.tabs.query({}),
    ]);
    const on = catalog.enabled !== false;
    const siteCssCache = new Map();
    for (const tab of tabs) {
      if (tab.id === undefined || !tab.url || !/^https?:/i.test(tab.url)) continue;
      let host = "";
      try {
        host = new URL(tab.url).hostname;
      } catch {
        continue;
      }
      const site = on ? match.enabledSiteForHost(catalog.sites, host) : null;
      let css = "";
      if (site && site.css) {
        let siteCss = siteCssCache.get(site.css);
        if (siteCss === undefined) {
          siteCss = await fetch(chrome.runtime.getURL(site.css) + "?v=" + bust, { cache: "reload" })
            .then((response) => (response.ok ? response.text() : ""))
            .catch(() => "");
          siteCssCache.set(site.css, siteCss);
        }
        css = [colors, siteCss].filter(Boolean).join("\n");
      }
      const key = String(bust) + "\n" + (site ? site.id + "\n" + site.css : "");
      chrome.tabs.sendMessage(tab.id, { type: "web-themes-reload", css, key }, () => {
        void chrome.runtime.lastError;
      });
    }
  },

  async call(msg) {
    if (msg.type !== "enabled" && msg.type !== "set-enabled") {
      return { ok: false, error: "unsupported" };
    }
    await this.rememberOverlay(msg);
    this.paintOpenTabs().catch(() => {});
    return { ok: true };
  },

  row(site, currentId, opts) {
    const el = document.createElement("label");
    el.className = "toggle-row" + (site.id === currentId ? " current" : "");
    el.innerHTML =
      "<div class='toggle-copy'><strong></strong><span></span></div>" +
      "<input type='checkbox' class='switch-input' />" +
      "<span class='switch' aria-hidden='true'></span>";
    el.querySelector("strong").textContent = site.name || site.id;
    el.querySelector("span").textContent = this.hostsLabel(site);
    const box = el.querySelector("input");
    box.checked = site.enabled !== false;
    box.addEventListener("change", async () => {
      if (opts && opts.onError) opts.onError("");
      const reply = await this.call({
        type: "set-enabled",
        siteId: site.id,
        enabled: box.checked,
      });
      if (!reply || reply.ok === false) {
        box.checked = !box.checked;
        if (opts && opts.onError) opts.onError((reply && reply.error) || "Could not update site");
        return;
      }
      if (opts && opts.onChanged) await opts.onChanged();
    });
    return el;
  },
};
