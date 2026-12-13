// Only the parent loads this trusted adapter. Model HTML goes into an opaque sandbox.
import { buildFinalFrameContent, MEASUREMENT_JS, CSP_META_TAG } from "./frame-content";
import { processPartialHtml } from "./process-partial-html";
import type { OpenGenUIContent } from "./schema";
window.copilotDocument = function(source:string,partial:boolean) {
  const activity=source.trimLeft().startsWith("{") ? JSON.parse(source) : {html:[source]};
  const data:OpenGenUIContent=activity.content ?? activity;
  if(!Array.isArray(data.html)||!data.html.every(part=>typeof part==="string"))throw Error("html 应为字符串数组");
  const html=data.html?.join("")||"";
  if(!html)throw Error("缺少 html");
  const body=partial?processPartialHtml(html):html;
  const code=partial?"":[data.jsFunctions||"",...(data.jsExpressions||[])].join("\n;\n");
  const scripts=code?"<script>"+code.replace(/<\/script/gi,"<\\/script")+"</script>":"";
  return "<!doctype html>"+CSP_META_TAG+buildFinalFrameContent(body,data.css)+scripts+"<script>"+MEASUREMENT_JS+"</script>";
};
