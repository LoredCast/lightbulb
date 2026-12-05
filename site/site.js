// Small extras. The page works without them.
(function () {
  "use strict";

  // Underline the tab of the section in view, like Studio's tab bar.
  var tabs = Array.prototype.slice.call(document.querySelectorAll(".tabs a"));
  var sections = tabs.map(function (a) { return document.querySelector(a.getAttribute("href")); });
  function mark() {
    var y = window.scrollY + 140, on = -1;
    sections.forEach(function (s, i) { if (s && s.offsetTop <= y) on = i; });
    if (window.innerHeight + window.scrollY >= document.body.scrollHeight - 4) on = sections.length - 1;
    tabs.forEach(function (a, i) {
      var was = a.classList.contains("on");
      a.classList.toggle("on", i === on);
      if (i === on && !was && a.scrollIntoView && a.parentNode.scrollWidth > a.parentNode.clientWidth) {
        a.parentNode.scrollTo({ left: a.offsetLeft - 24, behavior: "smooth" });
      }
    });
  }
  var ticking = false;
  window.addEventListener("scroll", function () {
    if (!ticking) { ticking = true; requestAnimationFrame(function () { ticking = false; mark(); }); }
  }, { passive: true });
  mark();

  // Copy buttons on code blocks.
  document.querySelectorAll(".code").forEach(function (box) {
    if (!navigator.clipboard) return;
    var b = document.createElement("button");
    b.className = "copy"; b.type = "button"; b.textContent = "Copy";
    b.addEventListener("click", function () {
      var text = box.querySelector("pre").innerText.split("\n").map(function (l) {
        return l.replace(/\s+#.*$/, "");   // drop the comments
      }).join("\n").trim();
      navigator.clipboard.writeText(text).then(function () {
        b.textContent = "Copied";
        setTimeout(function () { b.textContent = "Copy"; }, 1600);
      });
    });
    box.appendChild(b);
  });

  // Current version numbers and the BULB.TXT link, from GitHub releases.
  var KEY = "lb-releases", cached = null;
  try { cached = JSON.parse(sessionStorage.getItem(KEY) || "null"); } catch (e) { cached = null; }
  function show(rel) {
    var studio = null, os = null;
    rel.forEach(function (r) {
      if (r.draft || r.prerelease) return;
      if (!studio && r.tag_name.indexOf("studio-v") === 0) studio = r;
      if (!os && r.tag_name.indexOf("os-v") === 0) os = r;
    });
    function set(sel, text) {
      document.querySelectorAll('[data-v="' + sel + '"]').forEach(function (el) { el.textContent = text; });
    }
    if (studio) {
      var sv = studio.tag_name.slice(8);
      set("studio-num", sv);
      set("studio", "Studio " + sv);
    }
    if (os) {
      set("os-num", os.tag_name.slice(4));
      var bulb = (os.assets || []).filter(function (a) { return a.name === "BULB.TXT"; })[0];
      var link = document.querySelector('[data-v="bulb-link"]');
      if (link) link.href = bulb ? bulb.browser_download_url : os.html_url;
    }
  }
  if (cached) { show(cached); return; }
  if (!window.fetch) return;
  fetch("https://api.github.com/repos/LoredCast/lightbulb/releases?per_page=30", {
    headers: { Accept: "application/vnd.github+json" }
  }).then(function (r) { return r.ok ? r.json() : null; }).then(function (rel) {
    if (!Array.isArray(rel)) return;
    var slim = rel.map(function (r) {
      return { tag_name: r.tag_name, draft: r.draft, prerelease: r.prerelease, html_url: r.html_url,
               assets: (r.assets || []).map(function (a) { return { name: a.name, browser_download_url: a.browser_download_url }; }) };
    });
    try { sessionStorage.setItem(KEY, JSON.stringify(slim)); } catch (e) { /* private mode */ }
    show(slim);
  }).catch(function () { /* keep "latest" */ });
})();
