// OpenUI runs in its own sandbox, so these shims never touch the host page.
import "core-js/modules/es.global-this.js";
import "core-js/modules/es.object.from-entries.js";
import "core-js/modules/es.object.has-own.js";
import "core-js/modules/es.array.flat.js";
import "core-js/modules/es.array.flat-map.js";
import "core-js/modules/es.array.at.js";
import "core-js/modules/es.array.to-sorted.js";
import "core-js/modules/es.string.match-all.js";
import "core-js/modules/es.string.trim-start.js";
import "core-js/modules/es.string.trim-end.js";
import "core-js/modules/es.string.replace-all.js";
import "core-js/modules/web.queue-microtask.js";

const probe=document.createElement("div");
probe.style.cssText="position:absolute;visibility:hidden;display:flex;flex-direction:column;row-gap:1px";
probe.append(document.createElement("div"),document.createElement("div"));
document.body.appendChild(probe);
if(probe.scrollHeight!==1)document.documentElement.classList.add("pad-gap");
probe.remove();
