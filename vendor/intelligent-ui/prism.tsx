// Defer registration of all Prism grammars until an actual Code block renders.
// esbuild keeps this dynamic import in the same offline bundle.
import { lazy, Suspense } from "react";

const Highlighter = lazy(() => import("react-syntax-highlighter/dist/esm/prism.js"));

export function Prism(props) {
  return <Suspense fallback={<pre>{props.children}</pre>}>
    <Highlighter {...props} />
  </Suspense>;
}
