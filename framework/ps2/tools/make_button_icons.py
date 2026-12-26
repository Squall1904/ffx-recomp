# Usage: python make_button_icons.py <output folder> [xbox | nintendo | nintendo_b]  (FFX: our icons over the button atlas 5b206f1c97633c05-00005e14, at 4x and 1x)
# Button icons for the FFX icon atlas (5b206f1c97633c05, 256x128 at 1x): an overlay at 4x and one at 1x. The Nintendo ones are
# laid out as in the game's Switch version: A, at the right, confirms, B cancels, X is the menu (window.cpp face_button);
# nintendo_b: by the buttons' places, B, at the bottom, confirms (keys.ini nintendo_layout = off).
from PIL import Image, ImageDraw, ImageFont
import sys
F='/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf'
FC='/usr/share/fonts/truetype/dejavu/DejaVuSansCondensed-Bold.ttf'
S=4
W,H=256*S,128*S
ov=Image.new('RGBA',(W,H),(0,0,0,0))
d=ImageDraw.Draw(ov)
# the cells of the buttons are cleared first (alpha 1: the runtime makes those texels transparent), then drawn
for (x,y,w,h) in [(0,56,18,18),(24,56,18,18),(48,56,18,18),(72,56,18,18),(128,56,21,17),(152,56,21,17),(176,56,21,17),(200,56,21,17),(0,80,42,16),(48,80,42,16)]:   # (SELECT and START are 16 rows: right under them lie the words MP and MISS)
    d.rectangle((x*S,y*S,(x+w)*S-1,(y+h)*S-1),fill=(0,0,0,1))
def face(x,y,letter,col):
    # 1x cell 18x18 at (x,y)
    x0,y0,x1,y1=x*S,y*S,(x+18)*S-1,(y+18)*S-1
    d.ellipse((x0+1,y0+1,x1-1,y1-1),fill=(28,30,33,255),outline=(96,100,106,255),width=S)
    d.ellipse((x0+S+3,y0+S+3,x1-S-3,y1-S-3),outline=(52,55,59,255),width=2)
    f=ImageFont.truetype(F,int(13*S))
    bb=d.textbbox((0,0),letter,font=f)
    tw,th=bb[2]-bb[0],bb[3]-bb[1]
    d.text(((x0+x1)/2-tw/2-bb[0],(y0+y1)/2-th/2-bb[1]),letter,font=f,fill=col)
def plate(x,y,w,h,text,size):
    x0,y0,x1,y1=x*S,y*S,(x+w)*S-1,(y+h)*S-1
    d.rounded_rectangle((x0+1,y0+1,x1-1,y1-1),radius=3*S,fill=(46,49,53,255),outline=(110,114,120,255),width=S)
    f=ImageFont.truetype(FC,int(size*S))
    bb=d.textbbox((0,0),text,font=f)
    tw,th=bb[2]-bb[0],bb[3]-bb[1]
    d.text(((x0+x1)/2-tw/2-bb[0],(y0+y1)/2-th/2-bb[1]),text,font=f,fill=(232,232,232,255))
def sign(x,y,w,h,plus):  # the - and + buttons: a plate with the sign drawn, not a letter
    plate(x,y,w,h,'',11)
    cx,cy,r,k=(x+w/2)*S,(y+h/2)*S,5*S,1.1*S
    d.rounded_rectangle((cx-r,cy-k,cx+r,cy+k),radius=k/2,fill=(232,232,232,255))
    if plus: d.rounded_rectangle((cx-k,cy-r,cx+k,cy+r),radius=k/2,fill=(232,232,232,255))
kind=sys.argv[2] if len(sys.argv)>2 else 'xbox'
if kind!='xbox':
    for x,letter in ((0,'X'),(24,'A' if kind=='nintendo' else 'B'),(48,'B' if kind=='nintendo' else 'A'),(72,'Y')): face(x,56,letter,(236,238,242,255))   # triangle, cross, circle, square
    plate(128,56,20,16,'L',11); plate(152,56,20,16,'ZL',10); plate(176,56,20,16,'R',11); plate(200,56,20,16,'ZR',10)
    sign(0,80,42,16,False); sign(48,80,42,16,True)
else:
    face(0,56,'Y',(242,194,27,255))   # triangle
    face(24,56,'A',(96,190,43,255))   # cross
    face(48,56,'B',(225,55,47,255))   # circle
    face(72,56,'X',(47,127,214,255))  # square
    plate(128,56,20,16,'LB',10); plate(152,56,20,16,'LT',10); plate(176,56,20,16,'RB',10); plate(200,56,20,16,'RT',10)
    plate(0,80,42,16,'VIEW',11); plate(48,80,42,16,'MENU',11)
ov.save(sys.argv[1]+'/5b206f1c97633c05-00005e14.hd.png')
lo=ov.resize((256,128),Image.BOX)
import numpy as np
a=np.asarray(lo).copy(); big=np.asarray(ov)[...,3].reshape(128,4,256,4).max(axis=(1,3))
a[...,3]=np.where((a[...,3]==0)&(big>0),1,a[...,3])  # a cleared cell stays cleared
Image.fromarray(a).save(sys.argv[1]+'/5b206f1c97633c05-00005e14.1x.png')
