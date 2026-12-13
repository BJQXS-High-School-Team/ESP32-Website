import {build} from "esbuild";
import {resolve} from "node:path";
import {gzipSync} from "node:zlib";
import {readFileSync,writeFileSync,existsSync} from "node:fs";
const notices=new Set(["LICENSE.CopilotKit","LICENSE.Thesys"]);
for(const [name,input] of [["openui","preview.tsx"],["copilot","copilot.ts"]]){
  const result=await build({entryPoints:[input],bundle:true,write:false,minify:true,metafile:true,
    plugins:[{name:"lazy-prism",setup(b){
      // Chromium 66 has no BigInt. Zod eagerly builds limits even for plain number schemas.
      b.onLoad({filter:/zod[\\/]v4[\\/]core[\\/]util\.js$/},({path})=>({
        contents:readFileSync(path,"utf8").replace(/\bBigInt\(([^)]*)\)/g,'(typeof BigInt==="function"?BigInt($1):undefined)'),
        loader:"js"
      }));
      b.onResolve({filter:/^react-syntax-highlighter$/},()=>({path:resolve("prism.tsx")}));
    }}],
    jsx:"automatic",loader:{".css":"text"},target:"chrome66",legalComments:"inline",
    define:{"process.env.NODE_ENV":'"production"'}});
  // The browser combines this static script with a small isolated HTML shell.
  const js=result.outputFiles[0].text;
  const bytes=gzipSync(name==="openui"?js.replace(/<\/script/gi,"<\\/script"):js,{level:9});
  writeFileSync(name+".js.gz",bytes);
  console.log(name,bytes.length,"bytes gzip");
  for(const [path,entry] of Object.entries(Object.values(result.metafile.outputs)[0].inputs)){
    const pkg=path.match(/^node_modules\/(?:@[^/]+\/)?[^/]+/);
    if(!pkg||!entry.bytesInOutput)continue;
    const license=["LICENSE","LICENSE.md","LICENSE.txt","license","LICENSE-MIT"].map(f=>pkg[0]+"/"+f).find(existsSync);
    if(license)notices.add(license);
    else if(pkg[0]==="node_modules/react-remove-scroll-bar")notices.add("LICENSE.scrollbar");
    else throw Error("Missing license for "+pkg[0]);
  }
}
writeFileSync("NOTICE.txt",[...notices].sort().map(n=>n+"\n"+readFileSync(n,"utf8").trim()).join("\n\n")+"\n");
