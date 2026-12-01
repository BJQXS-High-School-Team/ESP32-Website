import io,json,re,urllib.request
src=io.open('include/Secrets.h',encoding='utf-8').read()
m=re.search(r'SECRET_AI_API_KEY\s+"([^"]+)"', src.replace('\\\n',''))
key=m.group(1)
url='https://api.commandcode.ai/provider/v1/chat/completions'
def post(body):
    req=urllib.request.Request(url,data=json.dumps(body).encode(),headers={
        'Content-Type':'application/json','Authorization':'Bearer '+key,'User-Agent':'curl/8.9.1'})
    return urllib.request.urlopen(req,timeout=120)

q=[{'role':'system','content':'你是板载助手，回答控制在 40 字内。'},
   {'role':'user','content':'17 乘以 23 等于多少？先自己算一下。'}]

r=post({'model':'deepseek/deepseek-v4.1-flash','stream':False,'max_tokens':300,'messages':q})
d=json.loads(r.read().decode())
msg=d['choices'][0]['message']
print('non-stream keys:', sorted(msg.keys()))
print('reasoning_content:', repr(msg.get('reasoning_content'))[:300])
print('content:', repr(msg.get('content'))[:200])
print('usage:', d.get('usage'))
