from build import *
from reportlab.pdfgen.canvas import Canvas
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.lib.colors import HexColor
import fitz
pdfmetrics.registerFont(TTFont('CN','C:/Windows/Fonts/simhei.ttf'))
c=Canvas('Dimensions.pdf',pagesize=(842,595))
ink='#182f44';teal='#006f77'
def label(x,y,s,size=10,color=ink):
 c.setFont('CN',size);c.setFillColor(HexColor(color));c.drawString(x,y,s)
label(30,548,'ESP32 S3 + C5    /    通风保护壳',22)
label(613,550,'48 × 42 × 0.8    |    试装版    |    mm',11,teal)
label(30,521,'俯视 · 元件面朝上，C5 USB 朝下。坐标原点取 PCB 左下角，X 向右、Y 向上，分壳面 Z = 0。',11)
def plot(x0,upper):
 c.saveState();c.translate(x0,326);c.scale(3.35,3.35);c.setLineWidth(.27)
 c.setStrokeColor(HexColor(ink));c.roundRect(-9,-3,66,48,4)
 c.setStrokeColor(HexColor(teal))
 for x,y in bolts:c.circle(x,y,1.75)
 if upper:
  for x,y in keys:c.circle(x,y,1.8)
  c.rect(1.8,30,14.9,12.1)
 for x,y,l in (vents if upper else inlets):c.roundRect(x-l/2,y-1,l,2,1)
 if not upper:
  for a,b,e,f in stops:c.rect(a,b,e-a,f-b)
  for a,b,e,f in rests:
   x=-.25 if a<0 else a
   c.rect(x,b,(e if a<0 else 48.25)-x,f-b)
 c.setDash(1,.7);c.setStrokeColor(HexColor('#909aa2'));c.rect(0,0,48,42)
 c.rect(12.7,-3,15,2.4);c.rect(23.8,42.6,15,2.4)
 c.restoreState()
plot(62,True);plot(322,False)
label(30,490,'01   上盖  /  Cover',12,teal);label(292,490,'02   底壳  /  Tray',12,teal)
label(552,490,'03   Z 向截面  /  经过 USB1 中心',11,teal)
for i,t in enumerate(['+8 至 +6   顶板厚 2','+5 至 -2.6  前壁插头开口',' 0          上下壳接缝','-0.3 至 -1.1  PCB 名义位置','-1.1        四处支承面','-6 至 -8    底板厚 2','板上净高 6.3，板下净高 4.9','灰虚线为板框及侧开口投影']):label(552,465-i*19,t)
rows=[
('外形 / 每半壳','66 × 48 × 8，外角 R4','X -9 至 57，Y -3 至 45。内角 R2，左 / 右 / 前后壁厚 2 / 1.6 / 2.4'),
('固定 / 每半壳','4 × Ø3.5 通孔，柱 Ø7 高 6','X = -4、52 与 Y = 4、38 的四组组合。建议 M3 × 20 螺栓配螺母，外露头部另计'),
('USB-C / 前后壁','各 1 × 15 宽 × 7.6 高','前壁 X 中心 20.2，后壁 31.3。Z -2.6 至 +5，贯穿侧壁'),
('按键 / 上盖','4 × Ø3.6 通孔','X = 39.4、44.9 与 Y = 2、40 的四组组合。用绝缘细杆操作'),
('排针 / 上盖','1 × 14.9 × 12.1 通窗','X 1.8 至 16.7，Y 30 至 42.1，覆盖 J1 至 J5'),
('排风 / 上盖','12 × 宽 2，端 R1','X 中心 10、38。Y = 13、28 总长 16，Y = 16、19、22、25 总长 20'),
('进风 / 底壳','8 × 总长 14，宽 2，端 R1','X 中心 10、38，Y = 15、19、23、27。长轴均平行 X'),
('托台 / 每半壳','4 处，沿 Y 长 2.4','左 X -4 至 1.4，Y 中心 7.5、34.5。右 X 47.1 至 52，Y 中心 9.1、37.3'),
('前后限位 / 底壳','4 处，宽 3，内凸 0.35','前 X 中心 5.5、33.5，止面 Y -0.25。后 X 中心 5.5、20.5，止面 Y 42.25。Z -6 至 0'),
('PCB 定位','48.5 × 42.5 × 1.1','X -0.25 至 48.25，Y -0.25 至 42.25。板厚 0.8，垂直余量 0.3，平面每侧余量 0.25')]
for i,row in enumerate(rows):
 y=288-i*22
 c.setStrokeColor(HexColor('#c2d3d9'));c.line(30,y+16,810,y+16)
 for x,t in zip((30,163,340),row):label(x,y,t,9.4,teal if x==30 else ink)
label(30,49,'打印建议   外平面贴平台，建议层高 0.1 mm。先试装底壳，核实打印收缩、板边和焊脚间隙。底部进风口下方留空。',10)
label(30,28,'依据   ESP32S3C5-48x42.epro  /  PCB 封装与板框。无完整元件高度模型，未做实物、温升或射频验证。图示不按比例。',9,teal)
c.save()
d=fitz.open('Dimensions.pdf');d[0].get_pixmap().save('review/dims.png')

