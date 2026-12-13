from pathlib import Path
import sys,json
root=Path(__file__).resolve().parent
sys.path.insert(0,str(Path.home()/'.codex/skills/solidworks-automation/scripts'))
from sw_session import SolidWorksSession
import sw_part as sp,sw_review as rev,sw_assembly as asm
bolts=[(x,y) for x in (-4,52) for y in (4,38)]
keys=[(x,y) for x in (39.4,44.9) for y in (2,40)]
vents=[(x,y,16 if y in (13,28) else 20) for x in (10,38) for y in range(13,29,3)]
inlets=[(x,y,14) for x in (10,38) for y in (15,19,23,27)]
rests=[(-4,6.3,1.4,8.7),(-4,33.3,1.4,35.7),(47.1,7.9,52,10.3),(47.1,36.1,52,38.5)]
stops=[(4,-1,7,-.25),(32,-1,35,-.25),(4,42.25,7,43),(19,42.25,22,43)]
plan=dict(units='mm',pcb=[48,42,0.8],seat=[48.5,42.5,1.1],rests=rests,stops=stops,envelope=[66,48,16],base=8,lid=8,wall=[2,1.6,2.4,2.4],bolts=bolts,buttons=keys,exhaust=vents,intake=inlets,usb=[20.2,31.3],header=[1.8,30,16.7,42.1])
(root/'design_plan.json').write_text(json.dumps(plan,indent=2))
def checked(v):
 if v is None or v is False:raise RuntimeError('SolidWorks operation failed')
 return v
def draw(fn,*v):checked(fn(m,*[i*.001 for i in v]))
def box(*v):draw(sp.sketch_corner_rectangle,*v)
def circ(x,y,r):draw(sp.sketch_circle,x,y,r)
def line(*v):draw(sp.sketch_line,*v)
def arc(*v):draw(sp.sketch_arc,*v)
def rounded(a,b,c,d,r):
 line(a+r,b,c-r,b);arc(c-r,b+r,c-r,b,c,b+r)
 line(c,b+r,c,d-r);arc(c-r,d-r,c,d-r,c-r,d)
 line(c-r,d,a+r,d);arc(a+r,d-r,a+r,d,a,d-r)
 line(a,d-r,a,b+r);arc(a+r,b+r,a,b+r,a+r,b)
def slot(x,y,l):
 a=x-l/2+1;b=x+l/2-1
 line(a,y-1,b,y-1);arc(b,y,b,y-1,b,y+1)
 line(b,y+1,a,y+1);arc(a,y,a,y+1,a,y-1)
def feat(name,h,fn,boss=False):
 print(name,flush=True)
 with sp.sketch(m,'Front Plane') as sk:
  m.SketchManager.AddToDB=True
  try:fn()
  finally:m.SketchManager.AddToDB=False
 if boss:f=sp.extrude_boss(m,sk,h*.001,direction=not lid)
 else:
  sp._ensure_sketch_selected(m,sk)
  # sw_part.extrude_cut with Dir set for the upper half
  f=m.FeatureManager.FeatureCut4(True,False,lid,0,0,h*.001,0,False,False,False,False,0.,0.,False,False,False,False,False,True,True,True,True,False,0,0,False,False)
 checked(f).Name=name
 m.ClearSelection2(True)
def part():
 feat('Outer R4',8,lambda:rounded(-9,-3,57,45,4),True)
 feat('Cavity R2',6,lambda:rounded(-7,-.6,55.4,42.6,2))
 feat('Corner posts',7,lambda:[circ(x,y,3.5) for x,y in bolts],True)
 feat('Edge rests',7,lambda:[box(*v) for v in rests],True)
 if not lid:
  feat('Board seat',plan['seat'][2],lambda:box(-.25,-.25,48.25,42.25))
  feat('End stops',7,lambda:[box(*v) for v in stops],True)
 feat('M3 clearance',9,lambda:[circ(x,y,1.75) for x,y in bolts])
 feat('Dual Type C',5 if lid else 2.6,lambda:(box(12.7,-4,27.7,-.45),box(23.8,42.45,38.8,46)))
 if lid:
  feat('Reset and boot',9,lambda:[circ(x,y,1.8) for x,y in keys])
  feat('J1 to J5',9,lambda:box(*plan['header']))
 feat('Ventilation',9,lambda:[slot(*v) for v in (vents if lid else inlets)])
def save(name,ext):
 m.ForceRebuild3(False);m.ClearSelection2(True);m.ShowNamedView2('',7);m.ViewZoomtofit2()
 files=[str(root/(name+'.'+e)) for e in [ext,'step']+(['stl'] if ext=='SLDPRT' else [])]
 checked(S.save(m,files[0]))
 for path in files[1:]:checked(S.export(m,path))
 assert all(Path(p).stat().st_size>500 for p in files)
 report,_=rev.run_review(m,str(root/'review'),basename=name,views=['isometric','front','top','right'],expected_outputs=files)
 print(report['evaluation'])
 if ext=='SLDPRT':
  g=rev.collect_geometry_measurements(m)
  holes=[dict(position_mm=[x,y,0],diameter_mm=d) for x,y,d in ([(x,y,3.5) for x,y in bolts]+([(x,y,3.6) for x,y in keys] if lid else []))]
  g['check']=rev.validate_hole_positions(g,holes)
  print(g['envelope_mm'],str(g['check'])[:180])
  (root/'review'/(name+'.json')).write_text(json.dumps(g,indent=2))
if __name__=='__main__':
 S=SolidWorksSession()
 for name in sys.argv[1:]:
  if name=='Shell':
   m=S.new_assembly()
   for n in ['Tray','Cover']:
    c=checked(asm.add_component(m,str(root/(n+'.SLDPRT')),sw=S.sw))
    print(c.Transform2.ArrayData)
    if any(abs(t)>1e-7 for t in c.Transform2.ArrayData[9:12]):checked(asm.apply_component_transform_x(c,0,0,0))
    print(c.Transform2.ArrayData)
   save(name,'SLDASM')
  else:
   lid=name=='Cover'
   m=S.new_part();part();save(name,'SLDPRT')



