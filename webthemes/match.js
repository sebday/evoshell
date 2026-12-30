function patternHost(pattern) {
  const match = String(pattern || "").match(/^[^:]+:\/\/([^/]+)/);
  return match ? match[1] : "";
}

function hostMatches(pattern, hostname) {
  const hostPat = patternHost(pattern);
  if (!hostPat) return false;
  if (hostPat === "*") return true;
  if (hostPat.startsWith("*.")) {
    const suffix = hostPat.slice(1);
    const bare = hostPat.slice(2);
    return hostname === bare || hostname.endsWith(suffix);
  }
  return hostname === hostPat;
}

function siteForHost(sites, hostname, onlyEnabled) {
  const list = Array.isArray(sites) ? sites : sites && Array.isArray(sites.sites) ? sites.sites : [];
  for (let i = 0; i < list.length; i++) {
    const site = list[i];
    if (!site || (onlyEnabled && site.enabled === false)) continue;
    const matches = Array.isArray(site.matches) ? site.matches : [];
    for (let j = 0; j < matches.length; j++) {
      if (hostMatches(matches[j], hostname)) return site;
    }
  }
  return null;
}

function enabledSiteForHost(catalogOrSites, hostname) {
  return siteForHost(catalogOrSites, hostname, true);
}

function applyEnabledFlag(catalog, flagText) {
  if (!catalog || typeof flagText !== "string") return catalog;
  const trimmed = flagText.trim();
  if (trimmed === "false") catalog.enabled = false;
  else if (trimmed === "true") catalog.enabled = true;
  return catalog;
}

function applyOverlay(catalog, overlay) {
  if (!catalog || !overlay) return catalog;
  if (typeof overlay.enabled === "boolean") catalog.enabled = overlay.enabled;
  const map = overlay.siteEnabled && typeof overlay.siteEnabled === "object" ? overlay.siteEnabled : {};
  const sites = Array.isArray(catalog.sites) ? catalog.sites : [];
  for (let i = 0; i < sites.length; i++) {
    const site = sites[i];
    if (!site || !site.id || !Object.prototype.hasOwnProperty.call(map, site.id)) continue;
    site.enabled = map[site.id] !== false;
  }
  return catalog;
}

if (typeof globalThis !== "undefined") {
  globalThis.webThemesMatch = {
    patternHost,
    hostMatches,
    siteForHost,
    enabledSiteForHost,
    applyEnabledFlag,
    applyOverlay,
  };
}
