#pragma once

// Same-origin gateway shim. Injected immediately after <base>, before any page
// script executes. Everything the browser would send to an upstream origin is
// mapped to the portal: documents stay in /__ifly/web?u=..., resources and APIs
// use the path-shaped /https://... proxy, forms use a path-shaped target, and
// fetch/XHR/beacon keep their method/body. The board replays the request with
// the server-side cookie jar.
inline constexpr char kGatewayShim[] = R"GATEWAY(<script>(function(){
var GW="/__ifly/web";
function dec(s){try{return decodeURIComponent(s.replace(/\+/g," "));}catch(e){return "";}}
function gwTarget(p,s){
 try{
  if(p===GW||p==="/__ifly/go"||p==="/web/gateway"||p==="/web/gateway/"||p===GW+"/"){
   var q=s.charAt(0)==="?"?s.substring(1):"";if(!q)return null;
   var ps=q.split("&");for(var i=0;i<ps.length;i++){var j=ps[i].indexOf("=");if(j<1)continue;
    var k=dec(ps[i].substring(0,j));if(k==="u"||k==="__gw_u")return dec(ps[i].substring(j+1));}
   return null;
  }
  if(p.indexOf(GW+"/")===0)return dec(p.substring(GW.length+1));
 }catch(e){}return null;
}
function up(h){
 if(h===undefined||h===null)return null;
 try{
  h=String(h);
  if(/^(#|javascript:|data:|mailto:|tel:|about:|blob:|cid:)/i.test(h))return null;
  if(/^\/(?:(?:raw|text|fresh)\/)*(?:https?:)\/\//i.test(h))return new URL(h.substring(h.search(/https?:/i)));
  // Our own gateway links are root-relative on the portal. They must be
  // resolved against location, not window.__gwUp (which is the upstream
  // site): otherwise a rewritten link looks like an upstream path and gets
  // wrapped again on every MutationObserver pass, growing without bound.
  if(/^\/(?:__ifly\/(?:web|go)(?:[\/?]|$)|web\/gateway(?:[\/?]|$))/i.test(h)){
   var g=new URL(h,location.href);
   if(g.origin===location.origin){var t=gwTarget(g.pathname,g.search);if(t)return new URL(t.split("#")[0]+(g.hash||""));}
   return null;
  }
  var u;
  if(/^[a-z][a-z0-9+.-]*:/i.test(h)||h.indexOf("//")===0)u=new URL(h,window.__gwBase||window.__gwUp||location.href);
  else u=new URL(h,window.__gwBase||window.__gwUp||document.baseURI);
  if(u.origin===location.origin){
   var t=gwTarget(u.pathname,u.search);
   if(t)return new URL(t.split("#")[0]+(u.hash||""));
   var m=u.pathname.match(/^\/(?:(?:raw|text|fresh)\/)*(https?:)\/\//i);
   if(m)return new URL(u.pathname.substring(u.pathname.search(/https?:/i))+u.search+u.hash);
   return null;
  }
  return (u.protocol==="http:"||u.protocol==="https:")?u:null;
 }catch(e){return null;}
}
function px(u){return "/"+u.protocol+"//"+u.host+u.pathname+u.search+u.hash;}
function gw(u){return GW+"?u="+encodeURIComponent(u.href.split("#")[0])+u.hash;}
function formUrl(u){return GW+"/"+encodeURIComponent(u.href.split("#")[0])+u.hash;}
function set(el,a,n){if(el&&n&&el.getAttribute(a)!==n)el.setAttribute(a,n);}
function ownGateway(u){return /^\/(?:__ifly\/(?:web|go)(?:[\/?]|$)|web\/gateway(?:[\/?]|$))/i.test(u.pathname);}
function sameDoc(a){try{var b=new URL(window.__gwUp||location.href);a=new URL(a);
 return a.protocol===b.protocol&&a.host===b.host&&a.pathname===b.pathname&&a.search===b.search;
}catch(e){return false;}}
// Sites such as music.163.com inspect location.pathname and rewrite or route
// with location.href / location.replace. A gateway page has the portal's path,
// not the upstream path, so those navigation APIs need a small adapter. Keep
// the gateway and every same-document hash route local; send real page changes
// back through the gateway. Re-evaluate every destination, including those
// produced by this adapter, so it can never wrap a gateway URL recursively.
if(window.navigation&&window.navigation.addEventListener){
 window.navigation.addEventListener("navigate",function(e){
  try{
   if(!e.cancelable||!e.destination)return;
   var d=new URL(e.destination.url,location.href);
   if(d.protocol!=="http:"&&d.protocol!=="https:")return;
   var here=new URL(location.href);
   if(d.origin===location.origin){
    var h=d.hash||"";
    if(/^#\/?(?:__ifly\/(?:web|go)|web\/gateway)(?:[\/?]|$)/i.test(h)){e.preventDefault();return;}
    // Query/hash edits and native history routing do not reload the document.
    if(d.pathname===here.pathname&&d.search===here.search)return;
    if(ownGateway(d)||d.pathname==="/web")return;
    // The music site's desktop fallback executes location.replace(origin+'/#/...').
    // It only wants a hash view of this already-loaded document. Do not reload
    // the portal root (or rewrap it as another upstream page): update the hash
    // on the current gateway route instead.
    if((d.pathname==="/"||d.pathname==="/index.html")&&/^#\//.test(h)){
     e.preventDefault();
     var local=here.pathname+here.search+h;
     if(local!==here.pathname+here.search+here.hash)location.replace(local);
     return;
    }
    var a=up(d.pathname+d.search+d.hash);
    if(a){
     if(sameDoc(a)){e.preventDefault();return;}
     e.preventDefault();location.href=gw(a);
    }
    return;
   }
   var a=up(d.href);
   if(a){
    if(sameDoc(a)){e.preventDefault();return;}
    e.preventDefault();location.href=gw(a);
   }
  }catch(err){}
 });
}
function fixMeta(m){
 if(!m||!m.getAttribute)return;
 var he=String(m.getAttribute("http-equiv")||"").toLowerCase();if(he!=="refresh")return;
 var v=m.getAttribute("content")||"",g=v.split(/url\s*=/i);if(g.length<2)return;
 var raw=g[1].replace(/^[\s'"]+|[\s'"]+$/g,""),u=up(raw);if(u)set(m,"content",g[0]+"url="+gw(u));
}
function fixForm(f){
 if(!f||!f.getAttribute)return;
 var v=f.getAttribute("action");
 var u=v?up(v):(window.__gwUp?new URL(window.__gwUp):null);
 if(!u)return;
 // A path-shaped target survives a GET form's query string unchanged.
 set(f,"action",formUrl(u));
}
function fixLink(a){
 if(!a||!a.getAttribute||a.hasAttribute("data-board-home"))return;
 var u=up(a.getAttribute("href"));if(!u)return;
 set(a,"href",a.hasAttribute("download")?px(u):gw(u));
}
function srcset(v){
 return String(v).replace(/(^|,\s*)([^\s,]\S*?)(?=,?(?:\s|$))/g,function(_,sep,ref){
  var u=up(ref);return sep+(u?px(u):ref);
 });
}
function fixResource(e){
 if(!e||e.nodeType!==1||!e.getAttribute)return;
 var tag=e.tagName?e.tagName.toLowerCase():"";
 var attrs=["src","poster","data-src"];
 if(tag==="object")attrs.push("data");
 if(e.hasAttribute("formaction")){var dest=up(e.getAttribute("formaction"));if(dest)set(e,"formaction",formUrl(dest));}
 for(var k=0;k<attrs.length;k++){
  var a=attrs[k],v=e.getAttribute(a);if(!v)continue;var u=up(v);if(!u)continue;
  set(e,a,(tag==="iframe"||tag==="frame")&&a==="src"?gw(u):px(u));
 }
 var s=e.getAttribute("srcset");if(s){set(e,"srcset",srcset(s));}
 var ds=e.getAttribute("data-srcset");if(ds){set(e,"data-srcset",srcset(ds));}
 if(tag==="link"){var h=e.getAttribute("href");if(h){var u=up(h);if(u)set(e,"href",px(u));}}
}
function scan(r){
 if(!r||!r.querySelectorAll)return;
 var a=r.querySelectorAll("a[href],area[href]");for(var i=0;i<a.length;i++)fixLink(a[i]);
 var f=r.querySelectorAll("form");for(var i=0;i<f.length;i++)fixForm(f[i]);
 var m=r.querySelectorAll("meta[http-equiv]");for(var i=0;i<m.length;i++)fixMeta(m[i]);
 var l=r.querySelectorAll("img,script,link,iframe,frame,video,audio,source,track,embed,object,input,button[formaction]");
 for(var i=0;i<l.length;i++)fixResource(l[i]);
}
function fixNode(n){
 if(!n||n.nodeType!==1)return;
 var t=n.tagName?n.tagName.toLowerCase():"";
 if(t==="a"||t==="area")fixLink(n);
 if(t==="form")fixForm(n);if(t==="meta")fixMeta(n);fixResource(n);scan(n);
}
document.addEventListener("submit",function(e){fixForm(e.target);},true);
scan(document);
if(window.MutationObserver)new MutationObserver(function(ms){
 for(var i=0;i<ms.length;i++){
  var m=ms[i];
  if(m.type==="attributes"){fixNode(m.target);continue;}
  for(var j=0;j<m.addedNodes.length;j++)fixNode(m.addedNodes[j]);
 }
}).observe(document.documentElement,{childList:true,subtree:true,attributes:true,
  attributeFilter:["href","action","formaction","src","data","poster","data-src","srcset","data-srcset","content"]});
if(window.fetch){var F=window.fetch;window.fetch=function(i,n){
 try{
  if(typeof i==="string"||(window.URL&&i instanceof URL)){var u=up(String(i));if(u)i=px(u);}
  else if(i&&i.url){var u=up(i.url);if(u)i=new Request(px(u),i);}
 }catch(e){}
 return F.call(this,i,n);
};}
if(window.XMLHttpRequest){var X=XMLHttpRequest.prototype,XO=X.open;
 X.open=function(m,u){try{var a=up(String(u));if(a)u=px(a);}catch(e){}arguments[1]=u;return XO.apply(this,arguments);};}
if(navigator.sendBeacon){var SB=navigator.sendBeacon;navigator.sendBeacon=function(u,d){
 var a=up(String(u));if(a){try{return SB.call(navigator,px(a),d);}catch(e){}}
 return SB.call(navigator,u,d);};}
function syncAddress(){
 var t=gwTarget(location.pathname,location.search);
 if(t){try{window.__gwUp=new URL(t.split("#")[0]+location.hash).href;}catch(e){}}
}
window.addEventListener("popstate",syncAddress);
if(window.History){["pushState","replaceState"].forEach(function(k){
 var o=history[k];if(!o)return;history[k]=function(s,t,u){
   if(u!==undefined&&u!==null){
    try{
     var v=String(u),here=new URL(location.href),n=new URL(v,here);
     if(n.origin===here.origin&&ownGateway(n))u=v;
     else if(n.origin===here.origin&&(n.pathname==="/"||n.pathname==="/index.html")&&/^#\//.test(n.hash||""))
      u=here.pathname+here.search+n.hash;
     else{var a=up(v);if(a)u=gw(a);}
    }catch(e){}
   }
  var result=o.call(this,s,t,u);
  syncAddress();
  return result;
 };});
}
if(window.open){var WO=window.open;window.open=function(u){var a=up(String(u));if(a)u=gw(a);
 arguments[0]=u;return WO.apply(window,arguments);};}
})();</script>)GATEWAY";
