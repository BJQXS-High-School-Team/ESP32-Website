from build import *
import struct,collections
def validate(name,upper):
 raw=(root/(name+'.STL')).read_bytes()
 ts=[];edges=collections.Counter()
 for f in struct.iter_unpack('<12fH',raw[84:]):
  pts=[(f[i]-9,f[i+1]-3,f[i+2]-(0 if upper else 8)) for i in (3,6,9)]
  ts.append(pts)
  for a,b in zip(pts,pts[1:]+pts[:1]):edges[tuple(sorted((a,b)))]+=1
 assert all(n==2 for n in edges.values())
 def heights(x,y):
  hits=set()
  for (a,b,c),(d,e,f),(g,h,i) in ts:
   det=(d-a)*(h-b)-(g-a)*(e-b)
   if abs(det)<1e-9:continue
   u=((x-a)*(h-b)-(y-b)*(g-a))/det;v=((y-b)*(d-a)-(x-a)*(e-b))/det
   if min(u,v,1-u-v)>=-1e-7:hits.add(round(c+u*(f-c)+v*(i-c),3))
  return sorted(hits)
 samples={}
 def test(x,y,expected):
  z=heights(x,y);assert z==expected,(x,y,z,expected)
  samples[f'{x},{y}']=z
 for x,y in bolts+(keys if upper else []):test(x,y,[])
 for x,y,l in (vents if upper else inlets):
  for dx in (0,l/2-.2,-l/2+.2):test(x+dx,y,[])
  test(x+l/2+.2,y,[6,8] if upper else [-8,-6])
 for x,y in [(20.2,-1),(31.3,43)]:
  for u in [-7.4,0,7.4]:test(x+u,y,[5,8] if upper else [-8,-2.6])
 for x,y in [(.6,8),(.6,34),(47.6,9),(47.6,37)]:test(x,y,[0,8] if upper else [-8,-1.1])
 for x,y in [(46.8,6.1),(54.54,21),(-5.85,21),(24,21)]:test(x,y,[6,8] if upper else [-8,-6])
 if not upper:
  for a,b,c,d in rests:
   sign=1 if a<0 else -1
   edge=-.25 if a<0 else 48.25
   test(edge-sign*.02,(b+d)/2,[-8,0])
   test(edge+sign*.02,(b+d)/2,[-8,-1.1])
   x=.6 if a<0 else 47.6
   for y in [b-.02,d+.02]:test(x,y,[-8,-6])
  for a,b,c,d in stops:
   sign=1 if b<0 else -1
   edge=d if b<0 else b
   test((a+c)/2,edge-sign*.02,[-8,0])
   test((a+c)/2,edge+sign*.02,[-8,-6])
 if upper:
  for x in (1.9,16.6):
   for y in (30.1,42):test(x,y,[])
 print(name,len(ts),len(samples))
 return dict(triangles=len(ts),closed_edges=True,z_intersections_mm=samples)
(root/'review/sections.json').write_text(json.dumps({n:validate(n,n=='Cover') for n in ['Tray','Cover']},indent=2))
