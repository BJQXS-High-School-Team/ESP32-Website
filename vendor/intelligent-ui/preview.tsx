// Adapted from thesysdev/open-intelligent-ui src/app/preview/preview.tsx (MIT).
import "./pad";
import { createRoot } from "react-dom/client";
import { Renderer } from "@openuidev/react-lang";
import { ThemeProvider } from "@openuidev/intelligent-ui-library";
import { library } from "./library";
import { runLibraryAction } from "./actions";
import componentsCSS from "./components/components.css";
import themeCSS from "./components/theme.css";

const style=document.createElement("style");
style.textContent=themeCSS+componentsCSS+"body{margin:0} main{overflow-wrap:anywhere} svg{max-width:100%}";
document.head.appendChild(style);
function Preview({palette,program,streaming,state}) {
  const {dark,canvas,...tokens}=palette;
  const theme=dark?"dark":"light";
  return <div data-theme={theme} style={{background:canvas,color:tokens.textNeutralPrimary,fontFamily:"var(--iui-font)"}}>
    <ThemeProvider mode={theme} lightTheme={tokens} darkTheme={tokens}>
      <main className="preview-root" style={{fontSize:16,lineHeight:1.6}}>
        <Renderer response={program} library={library} isStreaming={streaming} initialState={state} publishObservability={false}
          onStateUpdate={value=>{if(!streaming)parent.postMessage({openui:"state",value},"*")}}
          onAction={event=>{if(!runLibraryAction(event)&&event.humanFriendlyMessage)
            parent.postMessage({openui:"suggest",text:event.humanFriendlyMessage},"*")}}
          onError={errors=>{
            const err=errors.find(e=>e.severity!=="warning");
            if(streaming||!err)return;
            const where=[err.statementId,err.component,err.path].filter(Boolean).join(" / ");
            const detail=(err.message||err.code).split(" Available components:")[0];
            const message=[where,detail].filter(Boolean).join(" · ");
            parent.postMessage({openui:"error",message:message.slice(0,240)},"*");
          }} />
      </main>
    </ThemeProvider>
  </div>;
}
const root=createRoot(document.body);
// Keep the same React tree and state when the host changes theme.
let response;
addEventListener("message",e=>{
  if(e.source!==parent||!e.data?.palette)return;
  if(typeof e.data.program==="string")response=e.data;
  if(!response)return;
  const palette=e.data.palette;
  const html=document.documentElement;
  html.dataset.theme=palette.dark?"dark":"light";
  html.style.colorScheme=html.dataset.theme;
  html.style.backgroundColor=palette.canvas;
  html.style.color=palette.textNeutralPrimary;
  html.style.setProperty("--iui-canvas",palette.canvas);
  html.style.setProperty("--iui-ink",palette.textNeutralPrimary);
  html.style.setProperty("--iui-muted",palette.textNeutralSecondary);
  html.style.setProperty("--iui-faint",palette.textNeutralSecondary);
  root.render(<Preview palette={palette} program={response.program} streaming={response.streaming} state={response.state}/>);
});
new ResizeObserver(()=>parent.postMessage({openui:"height",height:document.body.offsetHeight},"*")).observe(document.body);
// The iframe load event alone cannot establish that the interpreter ran.
parent.postMessage({openui:"ready"},"*");
