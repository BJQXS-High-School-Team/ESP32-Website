"""Compile the firmware's actual catalog builders and parse what providers receive."""
from pathlib import Path
import json
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
src = (root / 'src/AgentTools.cpp').read_text(encoding='utf8')
cfg = (root / 'include/Config.h').read_text(encoding='utf8')
code = """
#define NATIVE_TEXT_HOST_TEST
#include "NativeText.h"
#include "harness_core.h"
#include <cstdio>
struct PsramString: String { void append(const char* s,size_t n){concat(s,n);} };
"""
code += re.search(r'#define AI_AGENT_CATALOG_COMPACT \d+',cfg)[0]+'\n'
code += src[src.index('thread_local harness_mask_t'):src.index('// Pulls one string argument')]
code += src[src.index('bool catalog('):src.index('// ---------------------------------------------------------- workspace tools')]
code += """
int main(){
  PsramString full,web,limited;
  if(!catalog(full)||!catalogFetchOnly(web))return 1;
  gAllowMask=1ULL<<HARNESS_TOOL_FILE_READ;
  if(!catalog(limited))return 1;
  puts(full.c_str());puts(web.c_str());puts(limited.c_str());
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe=Path(tmp)/'catalog'
    subprocess.run(['g++','-std=c++20','-Iinclude','-Iprotocol','-x','c++','-',
                    'protocol/harness_core.c','-o',str(exe)],cwd=root,input=code.encode(),check=True)
    lines=subprocess.check_output([exe]).splitlines()
    def parse(line):
        functions=[x['function'] for x in json.loads(line)]
        for f in functions:
            p=f['parameters']
            assert set(p.get('required',[])) <= p['properties'].keys(),f
        return {f['name']:f['parameters'] for f in functions}
    full,web,limited=map(parse,lines)
    assert set(full['file_patch']['required'])=={'project','path','find','replace'}
    assert set(web)=={'web_search','fetch_url'}
    assert set(limited)=={'file_read'}
    print('PASS: %d tools, %d bytes; search-only and restricted catalogs verified'%(len(full),len(lines[0])))
