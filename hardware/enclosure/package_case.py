from pathlib import Path
from PIL import Image
import json,zipfile
sheet=Image.new('RGB',(1080,510),'white')
for i,n in enumerate(['Tray','Cover','Shell']):
 r=json.loads(Path(f'review/{n}_review_report.json').read_text(encoding='utf-8'))
 assert r['evaluation']['status']=='pass'
 if i<2:
  g=json.loads(Path(f'review/{n}.json').read_text(encoding='utf-8'))
  assert g['check']['status']=='pass'
 for j,v in enumerate(['isometric','front','top','right']):
  pic=Image.open(f'review/{n}_{v}.bmp')
  sheet.paste(pic.resize((270,170)),(270*j,170*i))
sheet.save('review/check.png')
with zipfile.ZipFile('ESP32S3C5-Case.zip','w',zipfile.ZIP_DEFLATED) as z:
 for mask in ['*.SLDPRT','*.SLDASM','*.step','*.STL','Dimensions.pdf','review/*_isometric.png','review/sections.json','design_plan.json']:
  for p in Path('.').glob(mask):
   if not p.name.startswith('~'):z.write(p)
with zipfile.ZipFile('ESP32S3C5-Case.zip') as z:
 assert z.testzip() is None and len(z.namelist())==14
 print(z.namelist())
