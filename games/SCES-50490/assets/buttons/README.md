Ícones de botões por layout (framework 4.4): xbox/, playstation/, nintendo/.

xbox/ — ícones nossos (não são do jogo), postos por cima das texturas do jogo quando os ícones são Xbox (keys.ini "icons", menu F1, launcher):
- 5b206f1c97633c05-00005e14.hd.png / .1x.png: o atlas dos botões (PSMT4 256x128; △ ○ × □, L1 L2 R1 R2, SELECT, START → Y B A X, LB LT RB RT, VIEW, MENU).
  .hd por cima da imagem do pack HD (4x), .1x por cima das texels do jogo quando não há pack. Alpha 1 = texel limpo.
- any-00002653.1x.png / .ref.png: o comando das páginas de ajuda (PSMT8 512x512, um por página). Encontrado pelas texels (.ref); o
  DualShock 2 passa a um comando estilo Xbox (corpo, gatilhos LT/RT, LB/RB, sticks assimétricos, Y B A X, View, botão central, Menu;
  sem logótipos). Só muda as texels iguais a .ref: as linhas e textos de cada página ficam.
- any-00002213.1x.png / .ref.png: a coluna CTB da batalha (atlas PSMT8 256x256 em tbp 3f00). As caixas "R 1" / "R 2" são montadas com os
  glifos "R", "1" e "2" deste atlas; "21" passa a "TB" (R1 → RB, R2 → RT). O atlas também tem os retratos da batalha, por isso o hash muda
  de batalha para batalha: é encontrado pelas texels dessas duas caixas (.ref), e só essas texels mudam. Nenhum outro texto usa estes glifos.
Gerados por framework/ps2/tools (make_button_icons.py, make_help_pad.py).
playstation/ — vazio: os ícones do jogo. nintendo/ — por fazer.

Repositório público: os `any-*.ref.png` não vão (são texels do jogo). Sem eles, o comando das páginas de ajuda e as caixas R1/R2 da
coluna CTB ficam como o jogo os desenha; o resto dos ícones Xbox funciona igual. Nos `.1x.png` só há texels nossos (alpha 0 = fica o
texel do jogo).
