# Ícones originais (temas do FFX, desenho próprio, sem arte da Square Enix) para os 42 troféus do FFX Recomp.
import subprocess, os
CAT={'story':('#2f6fd2','#0b1d4f'),'aeon':('#7d4fd8','#200c4a'),'side':('#1ea59b','#06353a'),
     'dark':('#8a1424','#12030a'),'boss':('#d9962a','#4a1c04'),'mini':('#4bb244','#0d3812'),'end':('#f0c54a','#6b2b06')}
def M(d,fill,extra=''):  # path + mirror around x=128
    return f'<path d="{d}" fill="{fill}" {extra}/><path d="{d}" fill="{fill}" {extra} transform="translate(256,0) scale(-1,1)"/>'
def P(d,fill,extra=''): return f'<path d="{d}" fill="{fill}" {extra}/>'
FG='#f4f7ff'
def frame(cat,body,defs=''):
    a,b=CAT[cat]
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256" width="256" height="256">
<defs><linearGradient id="bg" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="{a}"/><stop offset="1" stop-color="{b}"/></linearGradient>
<radialGradient id="vig" cx="50%" cy="45%" r="65%"><stop offset="0.6" stop-color="#000" stop-opacity="0"/><stop offset="1" stop-color="#000" stop-opacity="0.45"/></radialGradient>
<radialGradient id="halo" cx="50%" cy="50%" r="50%"><stop offset="0" stop-color="#fff" stop-opacity="0.35"/><stop offset="1" stop-color="#fff" stop-opacity="0"/></radialGradient>
<filter id="sh" x="-20%" y="-20%" width="140%" height="140%"><feDropShadow dx="0" dy="4" stdDeviation="4" flood-color="#000" flood-opacity="0.55"/></filter>
<filter id="gl" x="-50%" y="-50%" width="200%" height="200%"><feGaussianBlur stdDeviation="5"/></filter>
<filter id="rim" x="-20%" y="-20%" width="140%" height="140%"><feMorphology in="SourceAlpha" operator="dilate" radius="2.5" result="d"/><feFlood flood-color="#ff3b4e"/><feComposite in2="d" operator="in" result="r"/><feGaussianBlur in="r" stdDeviation="1.2" result="rb"/><feMerge><feMergeNode in="rb"/><feMergeNode in="SourceGraphic"/></feMerge></filter>
<clipPath id="cl"><rect x="6" y="6" width="244" height="244" rx="44"/></clipPath>{defs}</defs>
<rect x="6" y="6" width="244" height="244" rx="44" fill="url(#bg)"/>
<g clip-path="url(#cl)"><circle cx="128" cy="124" r="96" fill="url(#halo)"/><g filter="url(#sh)">{body}</g><rect x="0" y="0" width="256" height="256" fill="url(#vig)"/>
<ellipse cx="128" cy="-10" rx="170" ry="80" fill="#fff" fill-opacity="0.10"/></g>
<rect x="6" y="6" width="244" height="244" rx="44" fill="none" stroke="#fff" stroke-opacity="0.45" stroke-width="3"/>
<rect x="14" y="14" width="228" height="228" rx="37" fill="none" stroke="#000" stroke-opacity="0.25" stroke-width="2"/></svg>'''

# ---- motivos reutilizados ----
def bird(c=FG,eye='#ffd34d'):
    w='M124,128 C104,96 72,74 28,70 C46,84 58,92 66,100 C50,100 38,104 30,112 C52,112 66,114 76,120 C62,126 52,134 48,146 C72,136 96,134 118,146 Z'
    body='M128,98 C120,100 116,112 117,128 C118,150 122,170 128,196 Z'
    tail='M128,180 L112,214 L128,204 Z'
    head='M128,84 C121,84 117,90 118,98 L128,104 Z'
    return M(w,c)+M(body,c)+M(tail,c)+M(head,c)+P('M128,84 L128,76 L136,90 Z',c)+f'<circle cx="124" cy="92" r="2.6" fill="{eye}"/><circle cx="132" cy="92" r="2.6" fill="{eye}"/>'
def beast(c=FG,eye='#ffcc33',flame=True):
    f=''
    if flame:
        f=M('M128,214 C96,206 62,186 60,150 C70,166 80,168 84,164 C76,144 82,120 96,104 C96,122 102,130 108,132 C104,110 112,82 128,62 Z','#ff8a2a','opacity="0.9"')
    horn='M106,112 C86,104 70,86 72,56 C82,76 96,88 116,98 Z'
    head='M128,96 C110,96 98,108 96,126 C94,148 104,168 116,178 L128,190 Z'
    jaw='M128,168 L112,172 L118,186 L128,182 Z'
    return f+M(horn,'#e8dcc8')+M(head,c)+M(jaw,'#d9dde8')+P('M106,134 L120,140 L106,144 Z',eye)+P('M150,134 L136,140 L150,144 Z',eye)
def horse(c=FG,eye='#ffe14d',bolt='#ffe14d'):
    head='M168,206 C172,180 170,152 160,130 C152,114 138,104 120,102 C104,100 88,108 76,124 L58,146 C54,152 58,160 66,158 L90,152 C98,160 104,176 100,206 Z'
    horn='M140,100 L182,40 L150,108 Z'
    mane='M160,130 L190,118 L170,140 L198,138 L174,158 L196,164 L170,174 Z'
    return P(head,c)+P(horn,'#fff6c8')+P(mane,'#c9d6ff')+f'<circle cx="112" cy="122" r="4" fill="{eye}"/>'+P('M58,62 L84,62 L72,86 L92,86 L56,128 L66,96 L48,96 Z',bolt)
def crystal(c='#dff6ff',accent='#7fd6ff'):
    s=''
    for (x,y,w,h,r) in [(128,60,26,120,0),(96,92,20,90,-22),(160,92,20,90,22),(76,128,14,60,-38),(180,128,14,60,38)]:
        s+=f'<g transform="rotate({r} 128 190)"><path d="M{x},{y} L{x+w/2},{y+18} L{x+w/2},{y+h} L{x-w/2},{y+h} L{x-w/2},{y+18} Z" fill="{c}"/><path d="M{x},{y} L{x+w/2},{y+18} L{x+w/2},{y+h} L{x},{y+h} Z" fill="{accent}" opacity="0.6"/></g>'
    return s+'<ellipse cx="128" cy="196" rx="70" ry="10" fill="#bfe9ff" opacity="0.5"/>'
def dragon(c=FG,eye='#ffb03a',ring='#ffd45a'):
    rg=f'<circle cx="128" cy="112" r="78" fill="none" stroke="{ring}" stroke-width="6" opacity="0.85"/><circle cx="128" cy="112" r="66" fill="none" stroke="{ring}" stroke-width="2" stroke-dasharray="6 6" opacity="0.85"/>'
    wing='M120,124 C100,90 70,68 26,60 L42,90 L28,102 L54,116 L40,136 L68,140 L60,164 C84,150 104,146 120,150 Z'
    body='M128,90 C118,98 114,126 117,152 C120,176 124,196 128,216 Z'
    head='M128,70 C120,72 114,80 116,92 L128,100 Z'
    horn='M118,78 L100,56 L122,72 Z'
    return rg+M(wing,c)+M(body,c)+M(head,c)+M(horn,'#e8dcc8')+f'<circle cx="122" cy="84" r="2.6" fill="{eye}"/><circle cx="134" cy="84" r="2.6" fill="{eye}"/>'
def coins_katana(c='#ffd45a'):
    s=f'<g transform="rotate(-40 128 128)"><rect x="122" y="30" width="12" height="150" rx="3" fill="#e9eef8"/><rect x="128" y="30" width="6" height="150" fill="#b9c3d6"/><rect x="104" y="178" width="48" height="10" rx="4" fill="#c9a24a"/><rect x="121" y="188" width="14" height="44" rx="4" fill="#5a2a1a"/></g>'
    for i,(x,y) in enumerate([(92,196),(92,184),(92,172),(150,196),(150,184),(122,204)]):
        s+=f'<ellipse cx="{x}" cy="{y}" rx="24" ry="9" fill="#a8740f"/><ellipse cx="{x}" cy="{y-4}" rx="24" ry="9" fill="{c}"/><ellipse cx="{x}" cy="{y-4}" rx="12" ry="4" fill="none" stroke="#a8740f" stroke-width="2"/>'
    return s
def eye_chains(c=FG,iris='#c43a5a'):
    s='<circle cx="128" cy="124" r="70" fill="none" stroke="#9aa3b8" stroke-width="10" stroke-dasharray="18 8"/>'
    s+='<path d="M60,124 C88,82 168,82 196,124 C168,166 88,166 60,124 Z" fill="'+c+'"/>'
    s+=f'<circle cx="128" cy="124" r="26" fill="{iris}"/><circle cx="128" cy="124" r="11" fill="#14040a"/><circle cx="120" cy="116" r="5" fill="#fff"/>'
    s+='<path d="M40,40 L80,80 M216,40 L176,80 M40,208 L80,168 M216,208 L176,168" stroke="#9aa3b8" stroke-width="9" stroke-dasharray="14 7"/>'
    return s
def three(c1='#ff8fc0',c2='#ffd75a',c3='#7fb6ff'):
    def gem(x,y,s,c): return f'<path d="M{x},{y-s} L{x+s*0.62},{y} L{x},{y+s*1.3} L{x-s*0.62},{y} Z" fill="{c}"/><path d="M{x},{y-s} L{x+s*0.62},{y} L{x},{y+s*1.3} Z" fill="#fff" opacity="0.25"/>'
    return gem(84,132,38,c1)+gem(172,132,38,c3)+gem(128,108,48,c2)
def darken(svgbody): return svgbody
# ---- cenas ----
D={}
D['story_start']=('story','<defs/>' , '''<rect x="0" y="0" width="256" height="170" fill="url(#sky)"/><circle cx="128" cy="150" r="40" fill="#ffd27a"/>
<path d="M30,170 L30,110 L44,104 L46,170 Z M58,170 L62,76 L74,70 L76,170 Z M88,170 L90,120 L104,118 L104,170 Z M150,170 L150,96 L166,88 L170,170 Z M178,170 L184,60 L194,66 L196,170 Z M206,170 L206,118 L222,124 L222,170 Z" fill="#26143a"/>
<path d="M60,90 C90,60 160,60 190,84" fill="none" stroke="#26143a" stroke-width="7"/>
<rect x="0" y="170" width="256" height="90" fill="#1a1440"/><path d="M96,182 L160,182 M106,196 L150,196 M116,210 L140,210" stroke="#ffd27a" stroke-width="4" opacity="0.7"/>''')
D['aeon_valefor']=('aeon','',bird())
D['aeon_ifrit']=('aeon','',beast())
D['reach_luca']=('story','','''<rect x="0" y="176" width="256" height="80" fill="#0f3a7a"/>
<path d="M40,190 L72,150 L184,150 L216,190 Z" fill="#c9d6ec"/><rect x="104" y="128" width="48" height="26" fill="#a9b8d4"/>
<circle cx="128" cy="92" r="56" fill="#3fb7ff" opacity="0.85"/><circle cx="128" cy="92" r="56" fill="none" stroke="#e8f8ff" stroke-width="4"/>
<ellipse cx="108" cy="70" rx="22" ry="12" fill="#fff" opacity="0.55"/><path d="M76,104 C100,92 150,116 180,100" stroke="#e8f8ff" stroke-width="4" fill="none" opacity="0.7"/>
<path d="M30,214 L226,214 M50,228 L206,228" stroke="#7fc8ff" stroke-width="3"/>''')
D['highroad_end']=('story','','''<rect x="0" y="0" width="256" height="140" fill="#5aa0e8"/><circle cx="182" cy="74" r="22" fill="#fff2b0"/>
<path d="M0,140 C60,110 120,130 170,112 C210,100 240,112 256,108 L256,256 L0,256 Z" fill="#3c8a3a"/>
<path d="M122,128 L134,128 L210,256 L46,256 Z" fill="#d8c08a"/><path d="M128,140 L128,150 M128,168 L128,184 M128,204 L128,228" stroke="#fff" stroke-width="5"/>
<path d="M40,150 L40,110 M216,150 L216,104" stroke="#2a5a28" stroke-width="6"/>''')
D['aeon_ixion']=('aeon','',horse())
D['aeon_shiva']=('aeon','',crystal())
D['boss_seymour']=('story','','''<path d="M48,206 L48,110 L128,58 L208,110 L208,206 Z" fill="#dde3f2"/><path d="M48,110 L128,58 L208,110 Z" fill="#b7c2dc"/>
<rect x="66" y="118" width="12" height="80" fill="#8f9bb8"/><rect x="178" y="118" width="12" height="80" fill="#8f9bb8"/><path d="M104,206 L104,150 C104,126 152,126 152,150 L152,206 Z" fill="#2a3560"/>
<g transform="rotate(35 128 170)"><rect x="124" y="96" width="9" height="120" fill="#ffd45a"/><rect x="110" y="190" width="37" height="7" fill="#c98a1e"/></g>
<g transform="rotate(-35 128 170)"><rect x="124" y="96" width="9" height="120" fill="#ffd45a"/><rect x="110" y="190" width="37" height="7" fill="#c98a1e"/></g>''')
D['aeon_bahamut']=('aeon','',dragon())
D['boss_natus']=('story','','''<circle cx="180" cy="66" r="26" fill="#e8ecff"/><circle cx="192" cy="58" r="24" fill="#16245a"/>
<path d="M128,46 L136,70 L160,62 L146,82 L170,92 L146,98 L156,120 L134,108 L128,130 L122,108 L100,120 L110,98 L86,92 L110,82 L96,62 L120,70 Z" fill="#8fe0ff" opacity="0.7"/>
<path d="M128,92 C112,92 104,104 104,118 L92,214 L164,214 L152,118 C152,104 144,92 128,92 Z" fill="#dfe6f5"/><path d="M128,92 C116,92 110,100 110,110 L146,110 C146,100 140,92 128,92 Z" fill="#9db0d8"/>
<path d="M176,104 L176,214" stroke="#ffd45a" stroke-width="7"/><circle cx="176" cy="98" r="10" fill="none" stroke="#ffd45a" stroke-width="5"/>''')
D['boss_flux']=('story','','''<path d="M0,214 L70,96 L104,140 L146,62 L256,214 Z" fill="#dfe8f6"/><path d="M146,62 L170,96 L156,94 L148,112 L136,96 L124,104 Z M70,96 L84,120 L72,116 L64,126 L58,116 Z" fill="#fff"/>
<path d="M0,214 L70,96 L104,140 L146,62 L146,214 Z" fill="#000" opacity="0.12"/><rect x="0" y="210" width="256" height="50" fill="#9fb6d8"/>''')
D['pilgrimage_end']=('story','','''<path d="M128,40 L128,214" stroke="#e6d4a0" stroke-width="9"/><circle cx="128" cy="56" r="22" fill="none" stroke="#ffd45a" stroke-width="7"/>
<path d="M106,56 C90,74 90,96 106,108 M150,56 C166,74 166,96 150,108" fill="none" stroke="#ffd45a" stroke-width="6"/>
<g fill="#bff3ff"><circle cx="66" cy="150" r="8"/><circle cx="84" cy="110" r="5"/><circle cx="190" cy="140" r="9"/><circle cx="176" cy="96" r="5"/><circle cx="58" cy="194" r="6"/><circle cx="200" cy="190" r="6"/><circle cx="160" cy="176" r="4"/><circle cx="96" cy="176" r="4"/></g>''')
D['enter_sin']=('story','','''<g fill="none" stroke-linecap="round"><path d="M128,126 m-8,0 a8,8 0 1,1 16,0 a16,16 0 1,1 -32,0 a28,28 0 1,1 56,0 a42,42 0 1,1 -84,0 a58,58 0 1,1 116,0 a74,74 0 1,1 -148,0" stroke="#cfe4ff" stroke-width="9"/></g>
<circle cx="128" cy="126" r="10" fill="#ffffff"/>''')
D['game_end']=('end','','''<path d="M0,200 C60,190 196,190 256,200 L256,256 L0,256 Z" fill="#7a3a08" opacity="0.6"/>
<g fill="#fffbe2"><circle cx="128" cy="178" r="10"/><circle cx="104" cy="148" r="8"/><circle cx="150" cy="128" r="9"/><circle cx="118" cy="104" r="7"/><circle cx="142" cy="80" r="6"/><circle cx="126" cy="58" r="5"/><circle cx="84" cy="114" r="5"/><circle cx="176" cy="160" r="6"/><circle cx="168" cy="98" r="4"/><circle cx="90" cy="184" r="4"/></g>
<path d="M128,30 L133,44 L148,44 L136,53 L140,67 L128,59 L116,67 L120,53 L108,44 L123,44 Z" fill="#fff"/>''')
D['aeon_yojimbo']=('aeon','',coins_katana())
D['aeon_anima']=('aeon','',eye_chains())
D['aeon_magus']=('aeon','',three())
def glyphs(x0,y0):
    s=''
    import random; r=random.Random(7)
    for row in range(4):
        x=x0
        for k in range(4):
            g=r.choice(['M0,0 L10,0 L10,14','M0,0 L0,14 L10,14','M0,7 L10,7 M5,0 L5,14','M0,0 L10,14 M10,0 L0,14','M0,0 L10,0 L0,14 L10,14'])
            s+=f'<path d="{g}" transform="translate({x},{y0+row*22})" fill="none" stroke="#3a2a64" stroke-width="3"/>'; x+=16
    return s
D['primers_all']=('side','','''<path d="M128,72 C104,60 66,58 38,66 L38,196 C66,188 104,190 128,202 Z" fill="#f6efd8"/><path d="M128,72 C152,60 190,58 218,66 L218,196 C190,188 152,190 128,202 Z" fill="#fffaea"/>
<path d="M128,72 L128,202" stroke="#c9b98a" stroke-width="3"/>'''+glyphs(54,92)+glyphs(144,92))
D['jecht_spheres']=('side','','''<circle cx="128" cy="122" r="74" fill="#5fd0ff" opacity="0.9"/><circle cx="128" cy="122" r="74" fill="none" stroke="#e8fbff" stroke-width="5"/>
<ellipse cx="102" cy="88" rx="28" ry="14" fill="#fff" opacity="0.5"/>
<g fill="#0b3550"><ellipse cx="110" cy="148" rx="11" ry="17"/><ellipse cx="146" cy="110" rx="11" ry="17"/><circle cx="106" cy="126" r="4"/><circle cx="116" cy="124" r="4"/><circle cx="142" cy="88" r="4"/><circle cx="152" cy="86" r="4"/></g>''')
D['lightning_200']=('mini','','''<path d="M70,214 L80,120 L96,120 L100,214 Z" fill="#9db0c8"/><rect x="72" y="110" width="26" height="12" fill="#c9d6e8"/>
<path d="M150,34 L196,34 L166,100 L204,100 L120,220 L144,128 L108,128 Z" fill="#ffe94d"/><path d="M150,34 L196,34 L166,100 L150,100 Z" fill="#fff" opacity="0.4"/>''')
D['celestial_one']=('side','','''<circle cx="128" cy="170" r="30" fill="#ffd45a" opacity="0.35" filter="url(#gl)"/>
<path d="M128,28 L140,48 L140,160 L116,160 L116,48 Z" fill="#eef3ff"/><path d="M128,28 L140,48 L140,160 L128,160 Z" fill="#b8c4dc"/>
<rect x="84" y="158" width="88" height="14" rx="6" fill="#ffd45a"/><rect x="120" y="172" width="16" height="40" rx="4" fill="#6a3b1a"/><circle cx="128" cy="218" r="8" fill="#ffd45a"/>
<circle cx="128" cy="165" r="9" fill="#5fe0ff" stroke="#fff" stroke-width="2"/>''')
def ring7():
    import math; s='<circle cx="128" cy="126" r="66" fill="none" stroke="#bff5ec" stroke-width="3" opacity="0.6"/>'
    cols=['#ff6b6b','#ffd45a','#6bff9a','#5fd0ff','#c38bff','#ff9de2','#ffffff']
    for i in range(7):
        a=-math.pi/2+i*2*math.pi/7; x=128+66*math.cos(a); y=126+66*math.sin(a)
        s+=f'<path d="M{x:.1f},{y-16:.1f} L{x+11:.1f},{y:.1f} L{x:.1f},{y+16:.1f} L{x-11:.1f},{y:.1f} Z" fill="{cols[i]}" stroke="#fff" stroke-width="2"/>'
    return s+'<path d="M128,100 L134,118 L152,118 L138,129 L143,147 L128,136 L113,147 L118,129 L104,118 L122,118 Z" fill="#fff"/>'
D['celestial_all']=('side','',ring7())
D['arena_first']=('side','','''<g stroke="#b9c6d8" stroke-width="9"><path d="M54,40 L54,216 M92,40 L92,216 M130,40 L130,216 M168,40 L168,216 M206,40 L206,216"/></g>
<rect x="40" y="34" width="180" height="12" fill="#d8e2f0"/><rect x="40" y="210" width="180" height="12" fill="#d8e2f0"/>
<g fill="#ff5a4a"><path d="M70,90 C110,100 150,130 186,176 L176,182 C146,142 110,114 68,100 Z"/><path d="M60,116 C100,126 140,156 170,198 L160,204 C134,168 100,140 58,126 Z"/><path d="M82,66 C120,76 160,104 198,150 L190,156 C156,118 118,90 80,76 Z"/></g>''')
for k in ['valefor','ifrit','ixion','shiva','bahamut','yojimbo','anima','magus']:
    pass
DK='#1c0a10'
class _R:
    def __add__(self,o): return '<g filter="url(#rim)">'+o+'</g>'
RIM=_R()
D['dark_valefor']=('dark','',RIM+bird(DK,'#ff2a2a'))
D['dark_ifrit']=('dark','',RIM+beast(DK,'#ff2a2a'))
D['dark_ixion']=('dark','',RIM+horse(DK,'#ff2a2a','#ff5a5a'))
D['dark_shiva']=('dark','',RIM+crystal('#5a1a2a','#c0304a'))
D['dark_bahamut']=('dark','',RIM+dragon(DK,'#ff2a2a','#ff3b4e'))
D['dark_yojimbo']=('dark','',RIM+coins_katana('#8a6a2a'))
D['dark_anima']=('dark','',RIM+eye_chains('#3a1420','#ff2a2a'))
D['dark_magus']=('dark','',RIM+three('#7a1e34','#8a4a1e','#3a2466'))
def grid():
    import math; s=''; pts=[]
    for i in range(6):
        a=math.pi/6+i*math.pi/3; pts.append((128+70*math.cos(a),126+70*math.sin(a)))
    for i in range(6):
        x,y=pts[i]; x2,y2=pts[(i+1)%6]; s+=f'<line x1="{x:.1f}" y1="{y:.1f}" x2="{x2:.1f}" y2="{y2:.1f}" stroke="#bff5ec" stroke-width="5"/><line x1="128" y1="126" x2="{x:.1f}" y2="{y:.1f}" stroke="#bff5ec" stroke-width="5"/>'
    cols=['#ff6b6b','#ffd45a','#6bff9a','#5fd0ff','#c38bff','#ff9de2']
    for i,(x,y) in enumerate(pts): s+=f'<circle cx="{x:.1f}" cy="{y:.1f}" r="14" fill="{cols[i]}" stroke="#fff" stroke-width="3"/>'
    return s+'<circle cx="128" cy="126" r="18" fill="#fff"/>'
D['expert_grid']=('side','',grid())
D['chocobo_zero']=('mini','','''<path d="M70,214 C60,160 80,96 150,40 C140,86 150,130 126,176 C112,200 92,212 70,214 Z" fill="#ffd84a"/><path d="M70,214 C90,160 112,110 150,40" stroke="#c99a1a" stroke-width="4" fill="none"/>
<circle cx="178" cy="162" r="40" fill="#f4f7ff"/><circle cx="178" cy="162" r="40" fill="none" stroke="#2a3a2a" stroke-width="5"/><rect x="170" y="112" width="16" height="12" rx="3" fill="#f4f7ff"/>
<path d="M178,162 L178,134" stroke="#2a3a2a" stroke-width="6" stroke-linecap="round"/><text x="178" y="190" font-family="DejaVu Sans" font-weight="bold" font-size="16" text-anchor="middle" fill="#2a3a2a">0.0</text>''')
D['butterflies']=('mini','','''<path d="M126,124 C104,66 52,56 44,86 C38,110 70,128 122,130 Z" fill="#9fe8ff"/><path d="M126,132 C96,140 66,172 82,192 C96,208 120,178 126,140 Z" fill="#6fc8ff"/>
<path d="M130,124 C152,66 204,56 212,86 C218,110 186,128 134,130 Z" fill="#9fe8ff"/><path d="M130,132 C160,140 190,172 174,192 C160,208 136,178 130,140 Z" fill="#6fc8ff"/>
<rect x="124" y="104" width="8" height="72" rx="4" fill="#123a5a"/><path d="M126,106 L112,78 M130,106 L144,78" stroke="#123a5a" stroke-width="3"/>
<circle cx="76" cy="92" r="8" fill="#fff" opacity="0.7"/><circle cx="180" cy="92" r="8" fill="#fff" opacity="0.7"/>''')
BALL='''<circle cx="{x}" cy="{y}" r="{r}" fill="#1d8fd1"/><circle cx="{x}" cy="{y}" r="{r}" fill="url(#ballg)"/>
<path d="M{x0},{yb} C{x1},{ya} {x2},{yc} {x3},{yb}" stroke="#f2b53a" stroke-width="{bw}" fill="none" clip-path="url(#bc)"/>
<circle cx="{x}" cy="{y}" r="{r}" fill="none" stroke="#062a5c" stroke-width="3"/><ellipse cx="{hx}" cy="{hy}" rx="{hr}" ry="{hr2}" fill="#fff" opacity="0.5"/>'''
def ball(x,y,r):
    return f'<clipPath id="bc"><circle cx="{x}" cy="{y}" r="{r}"/></clipPath>'+BALL.format(x=x,y=y,r=r,x0=x-r,x1=x-r*0.4,x2=x+r*0.4,x3=x+r,ya=y-r*0.5,yb=y+r*0.1,yc=y+r*0.6,bw=r*0.18,hx=x-r*0.3,hy=y-r*0.4,hr=r*0.4,hr2=r*0.22)
BALLDEF='<radialGradient id="ballg" cx="35%" cy="30%" r="75%"><stop offset="0" stop-color="#8fefff"/><stop offset="0.5" stop-color="#1d8fd1" stop-opacity="0.6"/><stop offset="1" stop-color="#062a5c"/></radialGradient>'
D['blitz_cup']=('mini',BALLDEF,'''<path d="M78,92 L178,92 C178,140 158,164 128,168 C98,164 78,140 78,92 Z" fill="#ffd45a"/><path d="M78,104 C50,104 50,140 86,146 M178,104 C206,104 206,140 170,146" fill="none" stroke="#ffd45a" stroke-width="9"/>
<rect x="118" y="166" width="20" height="24" fill="#d9a22a"/><rect x="92" y="190" width="72" height="18" rx="4" fill="#ffd45a"/><path d="M128,92 L178,92 C178,140 158,164 128,168 Z" fill="#000" opacity="0.12"/>'''+ball(128,64,30))
D['overdrive_full']=('side','','''<rect x="34" y="112" width="188" height="34" rx="10" fill="#0b2a2e" stroke="#e8fffb" stroke-width="4"/>
<rect x="42" y="119" width="172" height="20" rx="6" fill="#ff7a2a"/><rect x="42" y="119" width="172" height="8" rx="4" fill="#ffd45a"/>
<g fill="#fff3b0"><path d="M206,70 L214,98 L242,106 L214,114 L206,142 L198,114 L170,106 L198,98 Z"/></g>
<path d="M60,184 L100,184 M120,184 L196,184" stroke="#e8fffb" stroke-width="6" stroke-linecap="round" opacity="0.7"/>''')
D['boss_nemesis']=('boss','','''<path d="M128,66 C96,66 74,90 70,122 L56,214 L200,214 L186,122 C182,90 160,66 128,66 Z" fill="#2a1406"/>
<path d="M88,90 C66,76 50,52 54,28 C70,48 84,60 100,72 Z M168,90 C190,76 206,52 202,28 C186,48 172,60 156,72 Z" fill="#2a1406"/>
<path d="M104,118 L124,128 L104,134 Z M152,118 L132,128 L152,134 Z" fill="#ffe14d"/><path d="M96,164 L160,164 L150,182 L106,182 Z" fill="#ff7a2a" opacity="0.8"/>''')
D['damage_99999']=('boss','','''<path d="M128,28 L146,78 L198,56 L174,104 L228,118 L178,142 L210,190 L154,174 L148,228 L118,184 L76,222 L84,168 L30,164 L72,130 L32,92 L88,94 L84,40 Z" fill="#fff1c2"/>
<text x="128" y="146" font-family="DejaVu Sans" font-weight="bold" font-size="50" text-anchor="middle" fill="#7a2a04" stroke="#fff" stroke-width="2">99999</text>''')
D['boss_penance']=('boss','','''<circle cx="128" cy="118" r="54" fill="#2a1406"/><path d="M80,130 C50,150 36,186 40,224 L56,224 C56,192 70,162 96,148 Z M176,130 C206,150 220,186 216,224 L200,224 C200,192 186,162 160,148 Z" fill="#2a1406"/>
<circle cx="128" cy="118" r="22" fill="#ff5a3a"/><circle cx="128" cy="118" r="9" fill="#2a0a04"/>
<g fill="#2a1406"><path d="M128,50 L120,64 L136,64 Z M78,80 L80,96 L92,88 Z M178,80 L176,96 L164,88 Z"/></g>''')
D['boss_omega']=('boss','','''<path d="M80,214 L92,150 L70,120 L92,92 L128,74 L164,92 L186,120 L164,150 L176,214 L150,214 L140,170 L116,170 L106,214 Z" fill="#2a1406"/>
<path d="M92,92 L58,52 L100,80 Z M164,92 L198,52 L156,80 Z" fill="#2a1406"/><rect x="108" y="104" width="40" height="12" rx="4" fill="#ff5a3a"/>
<path d="M70,120 L34,130 L40,146 L76,138 Z M186,120 L222,130 L216,146 L180,138 Z" fill="#2a1406"/>''')
D['destruction_all']=('side','','''<path d="M56,140 L200,140 L190,212 L66,212 Z" fill="#7a4a1e"/><path d="M56,140 L200,140 L190,212 L66,212 Z" fill="none" stroke="#ffd45a" stroke-width="5"/>
<path d="M60,140 L72,92 L184,92 L196,140 Z" fill="#9a5f28"/><rect x="118" y="146" width="20" height="24" rx="4" fill="#ffd45a"/>
<circle cx="128" cy="96" r="34" fill="#9ff5ff" opacity="0.5" filter="url(#gl)"/><path d="M128,62 L150,92 L128,128 L106,92 Z" fill="#7fe8ff" stroke="#fff" stroke-width="3"/><path d="M128,62 L150,92 L128,128 Z" fill="#fff" opacity="0.3"/>''')
D['luca_win']=('mini',BALLDEF,'''<g stroke="#e8f4ff" stroke-width="3" opacity="0.8"><path d="M40,60 L40,200 M70,60 L70,200 M100,60 L100,200 M40,60 L216,60 M40,95 L130,95 M40,130 L130,130 M40,165 L130,165"/></g>
<rect x="34" y="54" width="10" height="152" fill="#f4f7ff"/>'''+ball(156,130,52)+'<path d="M150,206 L176,230 L222,180" stroke="#ffd45a" stroke-width="14" fill="none" stroke-linecap="round" stroke-linejoin="round"/>')
SKY='<linearGradient id="sky" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#3a2a7a"/><stop offset="0.6" stop-color="#e0605a"/><stop offset="1" stop-color="#ffb35a"/></linearGradient>'
ORDER=['story_start','aeon_valefor','aeon_ifrit','reach_luca','highroad_end','aeon_ixion','aeon_shiva','boss_seymour','aeon_bahamut','boss_natus','boss_flux','pilgrimage_end','enter_sin','game_end','aeon_yojimbo','aeon_anima','aeon_magus','primers_all','jecht_spheres','lightning_200','celestial_one','celestial_all','arena_first','dark_valefor','dark_ifrit','dark_ixion','dark_shiva','dark_bahamut','dark_yojimbo','dark_anima','dark_magus','expert_grid','chocobo_zero','butterflies','blitz_cup','overdrive_full','boss_nemesis','damage_99999','boss_penance','boss_omega','destruction_all','luca_win']
assert set(ORDER)==set(D) and len(ORDER)==42
for name in ORDER:
    cat,defs,body=D[name]
    if defs=='<defs/>': defs=SKY
    svg=frame(cat,body,defs)
    open(f'svg/{name}.svg','w').write(svg)
    subprocess.run(['rsvg-convert','-w','256','-h','256',f'svg/{name}.svg','-o',f'png/{name}.png'],check=True)
print('ok')
