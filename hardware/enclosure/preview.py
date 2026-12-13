from PIL import Image,ImageChops
import glob
for f in glob.glob('review/*bmp'):
 i=Image.open(f).convert('RGB')
 i.thumbnail((620,390));i.save(f[:-3]+'png')
