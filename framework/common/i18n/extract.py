import re, json
def lit_seq(s, i, wide):
    parts=[]; j=i
    while True:
        while j < len(s) and s[j] in ' \t\r\n': j+=1
        pre = 'L"' if wide else '"'
        if not s.startswith(pre, j): break
        k=j+len(pre)
        while s[k] != '"':
            k += 2 if s[k]=='\\' else 1
        parts.append(s[j+len(pre):k]); j=k+1
    return (parts if parts else None), j
def decode(parts, wide):
    out=b'' if not wide else ''
    for p in parts:
        i=0
        while i < len(p):
            c=p[i]
            if c=='\\':
                n=p[i+1]
                if n=='x':
                    m=re.match(r'[0-9A-Fa-f]+', p[i+2:]); h=m.group(0)
                    v=int(h,16)
                    out += bytes([v]) if not wide else chr(v); i+=2+len(h); continue
                if n=='u':
                    v=int(p[i+2:i+6],16); out += (chr(v).encode('utf-8') if not wide else chr(v)); i+=6; continue
                mp={'n':'\n','t':'\t','"':'"','\\':'\\',"'":"'"}
                ch=mp[n]; out += ch.encode() if not wide else ch; i+=2; continue
            out += c.encode('utf-8') if not wide else c; i+=1
    return out.decode('utf-8') if not wide else out
def pairs(path, fn, wide):
    s=open(path,encoding='utf-8').read(); out=[]
    for m in re.finditer(r'\b'+fn+r'\(', s):
        if s[m.start()-1:m.start()] in ('_',) : continue
        en,j = lit_seq(s, m.end(), wide)
        if en is None: continue
        while s[j] in ' \t\r\n': j+=1
        if s[j] != ',': continue
        pt,j2 = lit_seq(s, j+1, wide)
        if pt is None: continue
        out.append((decode(en,wide),decode(pt,wide)))
    return out
def arrays(path, pairs_of_names):
    s=open(path,encoding='utf-8').read(); res=[]
    for en_name, pt_name in pairs_of_names:
        def arr(name):
            m=re.search(r'static const char \*const '+re.escape(name)+r'\[[^\]]*\] = \{', s)
            i=m.end(); items=[]
            while True:
                while s[i] in ' \t\r\n,': i+=1
                if s[i]=='}': break
                parts,i=lit_seq(s,i,False); items.append(decode(parts,False))
            return items
        res += list(zip(arr(en_name), arr(pt_name)))
    return res
game=[]; seen=set()
def add(lst, items):
    for en,pt in items:
        if en not in seen and en.strip(): seen.add(en); lst.append([en,pt])
for f in ['window.cpp','quickmenu.cpp','keymap.cpp']: add(game, pairs(f,'tr',False))
for f in ['window.cpp']: add(game, pairs(f,'trf',False))
add(game, arrays('keymap.cpp', [('names','nomes'),('labels','rotulos')]))
# shape and sharp arrays named kNames/kNomes appear twice (keymap shape, quickmenu sharp): parse by context
ks=open('keymap.cpp',encoding='utf-8').read()
add(game, [("Stretch to window","Esticar à janela")])
add(game, [("Soft","Suave"),("Sharp","Nítido"),("Sharpest","Muito nítido")])
add(game, [("GAME","JOGO"),("SETTINGS","DEFINIÇÕES")])
starts=[("Saved (F5)","Guardado (F5)"),("Loaded (F8)","Carregado (F8)"),("No quick save yet. Press F5 to make one.","Ainda não há save rápido. Carrega em F5 para criar um."),("Problem noted (F9), thank you","Problema registado (F9), obrigado"),("Could not save (F5)","Não foi possível guardar (F5)"),("Could not load the quick save; the game goes on where it was","Não foi possível carregar o save rápido; o jogo continua onde estava")]
add(game, starts)
launcher=[]; seen=set()
add(launcher, pairs('launcher.cpp','T',True))
add(launcher, pairs('launcher.cpp','say',True))   # the sidebar's texts (21/12: one was missing in fr/es/de)
json.dump({'game':game,'launcher':launcher}, open('/mnt/user-data/outputs/i18n/strings2.json','w',encoding='utf-8'), ensure_ascii=False, indent=1)
print(len(game), len(launcher))
