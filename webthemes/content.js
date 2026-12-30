(function () {
  "use strict";

  const STYLE_ID = "web-themes-style";
  const SHADOW_STYLE_ID = "web-themes-shadow-style";
  const CACHE_KEY = "__wt_css_v1";
  const match = globalThis.webThemesMatch || {};

  let styleEl = null;
  let lastKey = "";
  let lastRevision = "";
  let appliedCss = "";
  let isThemedSite = false;
  let paused = false;
  let stopped = false;
  let updateGen = 0;
  let pollTimer = 0;
  let observer = null;
  let observerTarget = null;
  let observerSubtree = false;
  let ensureQueued = false;
  let paintQueued = false;

  function runtimeAlive() {
    try {
      return !!(chrome.runtime && chrome.runtime.id);
    } catch {
      return false;
    }
  }

  function stopPoll() {
    if (pollTimer) {
      clearInterval(pollTimer);
      pollTimer = 0;
    }
  }

  function startPoll() {
    if (stopped || pollTimer || window !== window.top || !isThemedSite) return;
    pollTimer = setInterval(pollRevision, 800);
  }

  function stopObserver() {
    if (observer) {
      observer.disconnect();
      observerTarget = null;
      observerSubtree = false;
    }
  }

  function stop() {
    if (stopped) return;
    stopped = true;
    paused = true;
    stopPoll();
    stopObserver();
  }

  function readCachedCss() {
    try {
      const raw = localStorage.getItem(CACHE_KEY);
      if (!raw) return null;
      const parsed = JSON.parse(raw);
      return parsed && typeof parsed.css === "string" ? parsed : null;
    } catch {
      return null;
    }
  }

  function writeCachedCss(css, rev) {
    try {
      if (!css) localStorage.removeItem(CACHE_KEY);
      else localStorage.setItem(CACHE_KEY, JSON.stringify({ css, rev: rev || "" }));
    } catch {
      /* ignore quota / sandboxed frames */
    }
  }

  function onLiveView() {
    return location.hostname === "admin.shopify.com" && location.pathname.indexOf("/analytics/live") !== -1;
  }

  function themeTextColor() {
    try {
      const value = getComputedStyle(document.documentElement).getPropertyValue("--text-primary").trim();
      if (value) return value;
    } catch {
      /* fallback */
    }
    return "#fff";
  }

  function injectShadow(root, css) {
    if (!root || root.__wtShadow === css) return;
    let el = null;
    try {
      el = root.getElementById(SHADOW_STYLE_ID);
    } catch {
      return;
    }
    if (!el) {
      el = document.createElement("style");
      el.id = SHADOW_STYLE_ID;
      try {
        root.appendChild(el);
      } catch {
        return;
      }
    }
    el.textContent = css;
    root.__wtShadow = css;
    let nodes = [];
    try {
      nodes = root.querySelectorAll("*");
    } catch {
      return;
    }
    for (let i = 0; i < nodes.length; i++) {
      if (nodes[i].shadowRoot) injectShadow(nodes[i].shadowRoot, css);
    }
  }

  function clearShadowStyles(root) {
    if (!root) return;
    try {
      const el = root.getElementById && root.getElementById(SHADOW_STYLE_ID);
      if (el) el.remove();
      root.__wtShadow = "";
      const nodes = root.querySelectorAll("*");
      for (let i = 0; i < nodes.length; i++) {
        if (nodes[i].shadowRoot) clearShadowStyles(nodes[i].shadowRoot);
      }
    } catch {
      /* ignore */
    }
  }

  function darkFill(value) {
    const m = String(value || "").match(/rgba?\((\d+),\s*(\d+),\s*(\d+)/);
    return m ? (+m[1] + +m[2] + +m[3]) / 3 < 170 : false;
  }

  function clearPaint(root) {
    let nodes = [];
    try {
      nodes = root.querySelectorAll ? root.querySelectorAll("*") : [];
    } catch {
      return;
    }
    for (let i = 0; i < nodes.length; i++) {
      const node = nodes[i];
      if (node.shadowRoot) clearPaint(node.shadowRoot);
      if (!node.__wtPaint) continue;
      node.style.removeProperty("color");
      node.style.removeProperty("-webkit-text-fill-color");
      node.__wtPaint = 0;
    }
  }

  function paintDarkText(root) {
    let nodes = [];
    try {
      nodes = root.querySelectorAll ? root.querySelectorAll("*") : [];
    } catch {
      return;
    }
    const text = themeTextColor();
    for (let i = 0; i < nodes.length; i++) {
      const node = nodes[i];
      if (node.shadowRoot) paintDarkText(node.shadowRoot);
      if (node.__wtPaint) continue;
      node.__wtPaint = 1;
      let color = "";
      let fill = "";
      try {
        const cs = getComputedStyle(node);
        color = cs.color;
        fill = cs.webkitTextFillColor;
      } catch {
        continue;
      }
      if (!darkFill(color) && !darkFill(fill)) continue;
      node.style.setProperty("color", text, "important");
      node.style.setProperty("-webkit-text-fill-color", text, "important");
    }
  }

  function schedulePaint() {
    if (paintQueued) return;
    paintQueued = true;
    requestAnimationFrame(() => {
      paintQueued = false;
      if (!onLiveView()) return;
      paintDarkText(document);
    });
  }

  function pierceShadows(css) {
    if (!css || location.hostname !== "admin.shopify.com") return;
    if (!onLiveView()) {
      clearShadowStyles(document);
      clearPaint(document);
      return;
    }
    const text = themeTextColor();
    const extra =
      ":host,:host *,*,*::before,*::after{--p-color-text:" +
      text +
      " !important;--p-color-text-secondary:" +
      text +
      " !important;--p-color-text-disabled:" +
      text +
      " !important;--p-color-text-inverse:" +
      text +
      " !important;--p-color-text-inverse-secondary:" +
      text +
      " !important;color:" +
      text +
      " !important;-webkit-text-fill-color:" +
      text +
      " !important;}";
    let nodes = [];
    try {
      nodes = document.querySelectorAll("*");
    } catch {
      return;
    }
    for (let i = 0; i < nodes.length; i++) {
      if (nodes[i].shadowRoot) injectShadow(nodes[i].shadowRoot, extra);
    }
    schedulePaint();
  }

  function startObserver() {
    if (stopped || !appliedCss) return;
    const needSubtree = onLiveView();
    const target = needSubtree ? document.documentElement : document.head || document.documentElement;
    if (!target) return;
    if (observer && observerTarget === target && observerSubtree === needSubtree) return;
    if (!observer) {
      observer = new MutationObserver(() => {
        if (stopped || ensureQueued) return;
        ensureQueued = true;
        requestAnimationFrame(() => {
          ensureQueued = false;
          ensureStyle();
        });
      });
    } else {
      observer.disconnect();
    }
    observerTarget = target;
    observerSubtree = needSubtree;
    observer.observe(target, { childList: true, subtree: needSubtree });
  }

  function injectCSS(css) {
    let el = styleEl && styleEl.isConnected ? styleEl : document.getElementById(STYLE_ID);
    if (!el) {
      el = document.createElement("style");
      el.id = STYLE_ID;
    }
    if (el.textContent !== css) el.textContent = css;
    const parent = document.head || document.documentElement;
    if (parent && el.parentNode !== parent) parent.appendChild(el);
    styleEl = el;
    startObserver();
    try {
      pierceShadows(css);
    } catch {
      /* page sheet is already in place */
    }
  }

  function clearStyle() {
    appliedCss = "";
    lastKey = "";
    paused = true;
    stopObserver();
    const el = styleEl || document.getElementById(STYLE_ID);
    if (el) el.remove();
    styleEl = null;
    writeCachedCss("", "");
    try {
      clearShadowStyles(document);
      clearPaint(document);
    } catch {
      /* ignore */
    }
  }

  function removeCSS() {
    updateGen += 1;
    clearStyle();
  }

  function stylePresent() {
    return !!(styleEl && styleEl.isConnected);
  }

  function ensureStyle() {
    if (paused || !appliedCss) return;
    if (!stylePresent()) {
      injectCSS(appliedCss);
    } else if (document.head && styleEl.parentNode !== document.head) {
      document.head.appendChild(styleEl);
      startObserver();
    } else if (onLiveView()) {
      try {
        pierceShadows(appliedCss);
      } catch {
        /* ignore */
      }
    }
  }

  function applyPayload(css, key, rev) {
    if (!css) {
      removeCSS();
      return;
    }
    if (key && key === lastKey && css === appliedCss && stylePresent()) return;
    paused = false;
    appliedCss = css;
    lastKey = key || "";
    injectCSS(css);
    writeCachedCss(css, rev || lastRevision);
  }

  function fetchText(url) {
    if (!url) return Promise.reject(new Error("extension context invalidated"));
    return fetch(url, { cache: "reload" }).then((response) => {
      if (!response.ok) throw new Error(url + " " + response.status);
      return response.text();
    });
  }

  function extUrl(path, token) {
    if (!runtimeAlive()) {
      stop();
      return "";
    }
    try {
      return chrome.runtime.getURL(path) + "?v=" + encodeURIComponent(token);
    } catch {
      stop();
      return "";
    }
  }

  function loadOverlay() {
    if (!runtimeAlive()) return Promise.resolve({ siteEnabled: {} });
    try {
      if (!chrome.storage || !chrome.storage.local) return Promise.resolve({ siteEnabled: {} });
      return chrome.storage.local
        .get("enabledOverlay")
        .then((data) => {
          const overlay = data && data.enabledOverlay;
          return overlay && typeof overlay === "object" ? overlay : { siteEnabled: {} };
        })
        .catch(() => ({ siteEnabled: {} }));
    } catch {
      stop();
      return Promise.resolve({ siteEnabled: {} });
    }
  }

  function checkForUpdate(force) {
    if (stopped || !runtimeAlive()) {
      stop();
      return;
    }
    const hostname = location.hostname;
    const token = String(Date.now());
    const gen = ++updateGen;

    Promise.all([
      fetchText(extUrl("catalog.json", token)),
      fetchText(extUrl("revision", token)).catch(() => token),
      loadOverlay(),
      fetchText(extUrl("enabled", token)).catch(() => ""),
    ])
      .then(([catalogText, revision, overlay, enabledText]) => {
        if (gen !== updateGen) return;
        lastRevision = revision;
        const catalog = match.applyOverlay(
          match.applyEnabledFlag(JSON.parse(catalogText), enabledText),
          overlay
        );
        const configured = match.siteForHost ? match.siteForHost(catalog, hostname, false) : null;
        isThemedSite = !!configured;
        if (isThemedSite) startPoll();
        else stopPoll();

        if (!catalog || catalog.enabled === false) {
          clearStyle();
          return;
        }
        const site = match.enabledSiteForHost ? match.enabledSiteForHost(catalog, hostname) : null;
        if (!site || !site.css) {
          clearStyle();
          return;
        }
        const key = revision + "\n" + site.id + "\n" + site.css + "\n" + String(site.enabled !== false);
        if (!force && key === lastKey && appliedCss && stylePresent()) return;
        return Promise.all([
          fetchText(extUrl("colors.css", revision || token)).catch(() => ""),
          fetchText(extUrl(site.css, revision || token)).catch(() => ""),
        ]).then(([colors, siteCss]) => {
          if (gen !== updateGen) return;
          applyPayload([colors, siteCss].filter(Boolean).join("\n"), key, revision);
        });
      })
      .catch((err) => {
        const message = err && err.message ? err.message : String(err || "");
        if (/invalidated|context/i.test(message)) {
          stop();
          return;
        }
        console.warn("web themes:", message);
      });
  }

  function pollRevision() {
    if (stopped || window !== window.top || !isThemedSite) return;
    if (!runtimeAlive()) {
      stop();
      return;
    }
    if (document.visibilityState !== "visible") return;
    fetchText(extUrl("revision", Date.now()))
      .then((rev) => {
        if (rev === lastRevision) return;
        checkForUpdate(true);
      })
      .catch(() => {});
  }

  // Paint cached theme CSS synchronously at document_start to avoid FOUC.
  const cached = readCachedCss();
  if (cached && cached.css) {
    appliedCss = cached.css;
    lastRevision = cached.rev || "";
    injectCSS(cached.css);
  }

  try {
    chrome.runtime.onMessage.addListener((msg) => {
      if (stopped || !msg || msg.type !== "web-themes-reload") return;
      if (typeof msg.css === "string") {
        applyPayload(msg.css, msg.key || String(Date.now()));
        return;
      }
      checkForUpdate(true);
    });
  } catch {
    stop();
  }

  try {
    if (chrome.storage && chrome.storage.onChanged) {
      chrome.storage.onChanged.addListener((changes, area) => {
        if (stopped) return;
        if (area === "local" && changes.enabledOverlay) checkForUpdate(true);
      });
    }
  } catch {
    stop();
  }

  document.addEventListener("visibilitychange", () => {
    if (document.visibilityState === "visible") pollRevision();
  });

  ["astro:after-swap", "astro:page-load", "turbo:load", "turbo:render"].forEach((name) => {
    document.addEventListener(name, ensureStyle);
  });
  window.addEventListener("pageshow", ensureStyle);

  if (window === window.top && location.hostname === "admin.shopify.com") {
    let lastPath = location.pathname;
    const onPath = () => {
      if (location.pathname === lastPath) return;
      lastPath = location.pathname;
      startObserver();
      if (!onLiveView()) {
        clearShadowStyles(document);
        clearPaint(document);
      } else if (appliedCss) {
        pierceShadows(appliedCss);
      }
    };
    const pushState = history.pushState;
    const replaceState = history.replaceState;
    history.pushState = function () {
      const result = pushState.apply(this, arguments);
      onPath();
      return result;
    };
    history.replaceState = function () {
      const result = replaceState.apply(this, arguments);
      onPath();
      return result;
    };
    window.addEventListener("popstate", onPath);
  }

  checkForUpdate(true);
})();
