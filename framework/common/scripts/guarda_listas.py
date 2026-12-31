# guarda_listas.py <ficheiro.cpp> [...]: só para provas, numa CÓPIA do motor. Cada leitura fora de uma lista (vector, string, span...) pára o programa ali mesmo, em vez de passar despercebida.
# Serve com o clang e a libc++ (llvm-mingw). A paragem é a saída 132. Correr as cenas e as lutas com este motor antes de cada versão (framework.md 6.2). Nunca vai num zip: custa tempo.
import sys
L = '#define _LIBCPP_HARDENING_MODE _LIBCPP_HARDENING_MODE_FAST'
for p in sys.argv[1:]:
    raw = open(p, encoding='utf-8', newline='').read()
    if L in raw: print(p, 'já a tinha'); continue
    nl = '\r\n' if '\r\n' in raw else '\n'; open(p, 'w', encoding='utf-8', newline='').write(L + nl + raw); print(p, 'guarda posta')
