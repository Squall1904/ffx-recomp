Ícones de botões por layout (framework 4.4): xbox/, playstation/, nintendo/, nintendo_b/, keyboard/, steam/.

xbox/ — ícones nossos (não são do jogo), postos por cima das texturas do jogo quando os ícones são Xbox (keys.ini "icons", menu F1, launcher):
- 5b206f1c97633c05-00005e14.hd.png / .1x.png: o atlas dos botões (PSMT4 256x128; △ ○ × □, L1 L2 R1 R2, SELECT, START → Y B A X, LB LT RB RT, VIEW, MENU).
  .hd por cima da imagem do pack HD (4x), .1x por cima das texels do jogo quando não há pack. Alpha 1 = texel limpo.
- any-00002653.1x.png / .ref.png: o comando das páginas de ajuda (PSMT8 512x512, um por página). Encontrado pelas texels (.ref); o
  DualShock 2 passa a um comando estilo Xbox (corpo, gatilhos LT/RT, LB/RB, sticks assimétricos, Y B A X, View, botão central, Menu;
  sem logótipos). Só muda as texels iguais a .ref: as linhas e textos de cada página ficam.
- any-00002213.1x.png / .ref.png: a coluna CTB da batalha (atlas PSMT8 256x256 em tbp 3f00). As caixas "R 1" / "R 2" são montadas com os
  glifos "R", "1" e "2" deste atlas; "21" passa a "TB" (R1 → RB, R2 → RT). O atlas também tem os retratos da batalha, por isso o hash muda
  de batalha para batalha: é encontrado pelas texels dessas duas caixas (.ref), e só essas texels mudam. Nenhum outro texto usa estes glifos.
Gerados por framework/ps2/tools (make_button_icons.py, make_keyboard_icons.py, make_help_pad.py).
nintendo/ — como na versão Switch do jogo (A, à direita, confirma; B cancela; X é o triângulo, Y o quadrado): keys.ini nintendo_layout = on.
nintendo_b/ — pelos sítios dos botões (B, em baixo, confirma): nintendo_layout = off. Os mesmos ficheiros da xbox/; na coluna CTB a caixa
  "R 1" fica "R" e a "R 2" fica como está (as duas usam o mesmo "R", não dá "ZR"). No comando da ajuda as letras seguem o que cada sítio faz.
playstation/ — os quatro símbolos, L/R, SELECT e START desenhados de novo (os do jogo ficavam ásperos ao lado dos outros): só com uma opção
  HD ligada; sem HD ficam os ícones do jogo, tal como estão.
steam/ — o Steam Controller (2026) e a Steam Deck: Y B A X a branco, L1 L2 R1 R2, View e Menu, e a cruz. Desenhos nossos
  (make_button_icons.py steam), sem logótipos. Sem any-00002213: na coluna CTB o "R1" / "R2" do jogo já é o que está escrito no comando.
  Sem any-00002653: as páginas de ajuda ficam com o comando do jogo.
keyboard/ — o molde das teclas (a base e a tampa): o motor escreve em cada uma o nome da tecla que o jogador lhe deu (keymap/quickmenu).
  O ficheiro traz as teclas de origem desenhadas. "Auto" segue o que se está a usar: comando ou teclado.

Sem texels do jogo (desde a 1.0.10): em vez de `any-*.ref.png` (que eram texels do jogo e iam nos zips até à 1.0.9) há `any-*.find.txt`.
- `any-00002653.find.txt`: o motor faz a imagem de referência a partir do disco do jogador na 1.ª página de ajuda (os 3 ficheiros LZ das
  páginas, a texel mais escura de cada uma, como o make_help_pad.py fazia), só em memória.
- `any-00002213.find.txt`: o atlas é encontrado por um hash dos índices da paleta das caixas (iguais em todas as batalhas).
Nos `.1x.png` só há texels nossos (alpha 0 = fica o texel do jogo).
