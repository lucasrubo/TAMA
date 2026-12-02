# Atalhos globais do Caelestia no Windows

No Linux os atalhos do Caelestia vêm do Hyprland (`bind = ..., global, caelestia:<nome>`); o shell
só declara `CustomShortcut { name; onPressed; onReleased }` (= `GlobalShortcut { appid: "caelestia" }`).
No Windows, `GlobalShortcut` é o tipo C++ de `globalshortcut.*` (módulo `Quickshell.Hyprland`) e quem
dispara é o hook de teclado de `keyboardhook.*`, com o mapa `caelestia-keys.json`.

## De onde veio o mapa

- Repositório: https://github.com/caelestia-dots/caelestia (o README do shell aponta para
  `hypr/hyprland/keybinds.lua`).
- Commit: `01d2df329240be60148d25804690779a078c6378` (2026-11-03, "chore(hypr): remove temporary
  launcher bind patch (#549)"), o último que mexeu em `hypr/hyprland/keybinds.lua`
  (API `commits?path=hypr/hyprland/keybinds.lua&per_page=1`), baixado em 2026-11-17.
- Arquivos lidos (como texto, nunca executados):
  - `hypr/hyprland/keybinds.lua` (sha256 `0017726b0aeef4eb95122fbb568243213ed73644b18c82e2c573cc0bf0e81864`);
  - `hypr/variables.lua` (sha256 `8a4cf0301a7aec78ee50e6c7a24057510b1b5870554f731abc5f1d7e3f87af8a`).
    O `keybinds.lua` atual é Lua e quase todas as teclas são `vars.kb*`; sem o `variables.lua` só
    sobrariam as teclas XF86. Os dois são do mesmo commit.
- Extração: só as chamadas `create_bind(<teclas>, hl.dsp.global("caelestia:<nome>")[, flags])`.
  Tradução: `SUPER`→`Win`, `ALT`→`Alt`, `CTRL`→`Ctrl`, `SHIFT`→`Shift`; `SUPER + SUPER_L` (o
  launcher, com a flag `release`) vira `Win` só modificador. Cada entrada guarda o original
  (`hyprland`, `origin`, `flags`) ao lado do `chord`.

O extrator é `tools/extract_caelestia_keys.py` (lê os `.lua` como texto, nunca avalia nada; bind
`caelestia:` que não der para ler é pulado e listado em `UNREADABLE`). Com os dois arquivos fixados
acima ele reproduz o `caelestia-keys.json` commitado byte a byte:

```
python -I tools/extract_caelestia_keys.py <pasta>/keybinds.lua <pasta>/variables.lua     compat/shortcuts/caelestia-keys.json --commit 01d2df329240be60148d25804690779a078c6378 --fetched 2026-11-17
```

Para atualizar: baixar os dois arquivos de um commit novo numa pasta nova e vazia, rodar o extrator
(com `--commit`/`--fetched` novos; o sha256 sai no bloco `source`), atualizar commit/sha256 aqui e
rodar `tst_shortcuts` (`keysFileValid` confere que cada nome existe num `CustomShortcut` do
`caelestia/`, inclusive os adiados).

## Mapeados (`caelestia-keys.json`)

Ligados:

| Atalho do shell | Hyprland | Windows |
|---|---|---|
| launcher | `SUPER + SUPER_L` (release) | `Win` sozinho |
| sidebar | `SUPER + N` | `Win+N` |
| clearNotifs | `CTRL + ALT + C` | `Ctrl+Alt+C` |
| showall | `SUPER + K` | `Win+K` |
| screenshotFreeze | `SUPER + SHIFT + S` | `Shift+Win+S` |
| screenshot | `SUPER + SHIFT + ALT + S` | `Alt+Shift+Win+S` |

### Adiados (`"deferred"`)

Estão no JSON, mas o registro não liga a tecla (ela continua com o Windows) porque o backend do
Caelestia ainda é stub; a lista sai uma vez no log da subida.

| Atalho do shell | Windows | Fase | Por quê |
|---|---|---|---|
| mediaToggle | `Ctrl+Win+Space` | fase 3 | Mpris é stub; e Ctrl+Win+Space é troca de idioma/teclado no Windows |
| mediaNext / mediaPrev / mediaStop | `Ctrl+Win+Equal` / `Minus` / `Backspace` | fase 3 | Mpris é stub |

Para reativar: tirar o nome de `DEFERRED` em `tools/extract_caelestia_keys.py` e gerar de novo (ou
apagar o campo `"deferred"` da entrada no JSON).

`launcherInterrupt` não tem tecla no commit lido (no Hyprland a flag `release` do launcher já
cuida disso). Aqui o matcher o dispara (pressed+released) quando outra tecla é apertada com o
`Win` do launcher segurado, antes do `released` do launcher, e o `Shortcuts.qml` do shell então
não abre o launcher. Vale para todo atalho só de modificador: `<nome>Interrupt`.

## Deixados de fora

`global` do Caelestia:

| Atalho | Tecla | Por quê |
|---|---|---|
| session | `CTRL + ALT + Delete` | reservado pelo Windows (SAS); nunca é engolido |
| lock | `SUPER + L` | reservado pelo Windows (bloqueio); nunca é engolido |
| (nenhum) | `CTRL + ALT + SHIFT + E` | atalho de emergência do watchdog (`RegisterHotKey`); nenhum binding pode usá-lo (é recusado com aviso no log) e ele nunca é engolido |
| lock | `SUPER + ALT + L` (kbRestoreLock) | função Lua que faz `exec_cmd("caelestia shell -d")` + `global` (não é `global` puro) |
| brightnessUp / brightnessDown | `XF86MonBrightnessUp/Down` | teclas de brilho ficam com o Windows enquanto o backend de brilho é stub (fase 3) |
| mediaToggle | `XF86AudioPlay`, `XF86AudioPause` | teclas de mídia ficam com o Windows enquanto o Mpris é stub (fase 3); engolir quebraria o play/pause do Windows |
| mediaNext / mediaPrev / mediaStop | `XF86AudioNext/Prev/Stop` | idem |

`exec` (comandos de Linux; fase 3 decide o equivalente no Windows):

| Tecla | Comando |
|---|---|
| `CTRL + SUPER + SHIFT + R` | `caelestia shell -k` |
| `CTRL + SUPER + ALT + R` | `caelestia shell -r -d` |
| `SUPER + T` / `W` / `C` / `E` | terminal / navegador / editor / gerenciador de arquivos (`vars.*`) |
| `CTRL + ALT + V` | `vars.audioSettings` |
| `Print` | `caelestia screenshot` |
| `CTRL + ALT + R` / `SUPER + ALT + R` / `SUPER + SHIFT + ALT + R` | `caelestia record` / `-s` / `-r` |
| `SUPER + SHIFT + C` | `hyprpicker -a` |
| `SUPER + SHIFT + M`, `XF86AudioMute` | `wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle` |
| `XF86AudioMicMute` | `wpctl set-mute @DEFAULT_AUDIO_SOURCE@ toggle` |
| `XF86AudioRaiseVolume` / `XF86AudioLowerVolume` | `wpctl set-volume ...` |
| `SUPER + SHIFT + L` | `vars.sleepGestureCmd` |
| `SUPER + V` / `SUPER + ALT + V` | `caelestia clipboard` / `-d` |
| `SUPER + Period` | `caelestia emoji -p` |
| `CTRL + SHIFT + ALT + V` | `ydotool type ...` (colar o último do histórico) |
| `SUPER + ALT + F12` | `notify-send ...` (notificação de teste) |

Fora de escopo (não são `global` nem `exec`): workspaces, foco/movimento/redimensionamento de
janela, grupos, workspaces especiais, mouse (`mouse:272/273`, roda).

## Comportamento do hook

- Política: o hook só é instalado com o takeover ligado (Explorer fora) ou com `tamashi2.exe
  --shortcuts` (teste manual). Sem nenhum dos dois o v2 se comporta como na fase 1 — nenhum hook
  de teclado — porque com o Explorer vivo engolir o Win quebraria o Iniciar. Nunca com `--no-ui`;
  sempre depois de o `shell.qml` carregar (`src/main.cpp::runShell`, `keys::hookWanted`).
- Combinação com tecla normal: `pressed` quando a combinação completa é apertada (modificadores
  exatamente iguais, como no Hyprland), `released` quando ela se desfaz — a tecla principal ou um
  modificador dela solto, o que vier primeiro, uma vez só. A tecla principal é engolida nas duas
  pontas; repetição (tecla segurada) é engolida sem disparar de novo.
- `Win` sozinho (launcher): `pressed` no `Win↓`, `released` no `Win↑`. Outra tecla, clique ou roda
  do mouse no meio: `launcherInterrupt` (pressed+released) e então `released` na hora, e a tecla
  segue para o Windows (`Win+E` continua abrindo o que o Windows abre). O hook do mouse
  (`WH_MOUSE_LL`) só observa: nunca engole.
- Modificador NUNCA é engolido, nem apertado nem solto. Para o Windows não ver um Win/Alt "tocado
  sozinho" (Iniciar, menu do app), o hook injeta `E8↓ E8↑` (tecla sem uso, marcada) logo depois
  da tecla principal engolida (atalho com Win ou Alt) e logo depois do `Win↓` do launcher. O retorno
  do `SendInput` é conferido; se falhar (UIPI com janela elevada na frente), só conta e a thread
  principal loga — no pior caso o Iniciar abre, nada fica preso.
- Teclas soltas que o hook não viu (hook caído até a reinstalação de 10 s, UAC/área segura, janela
  elevada, `Win↑` injetado): antes de casar uma tecla comum o matcher ressincroniza os modificadores
  com `GetAsyncKeyState(...) & 0x8000` (L/R de Win, Ctrl, Alt, Shift); ao apertar um modificador,
  ressincroniza também as teclas comuns que achava seguradas, e um `Win↓` novo esquece as teclas
  comuns. Assim um `N` solto nunca vira `Win+N`. Com uma janela elevada na frente o
  `GetAsyncKeyState` pode vir zerado (UIPI): aí os atalhos com tecla simplesmente não disparam.
- Soltar de tecla comum: engolido se e só se o apertar dela foi engolido, nenhum apertar dela
  passou para o Windows desde então e o estado físico (quando há) não diz que o Windows a vê
  apertada. Tecla engolida nunca é "esquecida" pela ressincronização (para o Windows ela sempre
  parece solta), então apertar e soltar dela são engolidos juntos ou passam juntos. Tecla cujo
  apertar passou não começa atalho até o soltar dela passar (um soltar perdido custa no máximo um
  atalho). Assim nenhuma tecla fica presa no Windows por causa do hook.
- AltGr (ABNT2 e afins) chega como `LCtrl` sintético (scan `0x21D`) + `RAlt`: o `LCtrl` sintético é
  ignorado (e tirado do estado físico), então `AltGr+C` não casa `Ctrl+Alt+C`.
- `Ctrl+Alt+Del` e `Win+L` nunca entram no mapa nem são engolidos; ao passarem, o estado do matcher
  zera (a tela segura come os soltar).
- `Ctrl+Alt+Shift+E` (com ou sem `Win`) é o atalho de emergência do watchdog: o hook de baixo
  nível vê a tecla ANTES do `RegisterHotKey`, então se o hook a engolisse a emergência não
  dispararia. Ela nunca entra no mapa (binding recusado com aviso) e sempre passa, sem zerar o
  estado do matcher (`ChordMatcher::emergencyHotkey`).
- Se o `PostMessageW` que acorda a thread principal falhar (fila cheia), o hook não fica esperando:
  o próximo disparo pede acordar de novo e a principal loga quantos avisos falharam.
- Os callbacks não alocam, não logam, não pegam trava e não chamam Qt: classificam com o
  `ChordMatcher`, põem os disparos numa fila sem trava e voltam. Para acordar a thread principal
  o callback faz `PostMessageW` numa janela só-de-mensagens dela (Win32 puro; nenhuma trava
  compartilhada com a principal — nada de `invokeMethod`/`postEvent` na thread do hook). A thread do hook nunca loga
  (`tst_shortcuts::hookThreadNeverLogs` confere a região marcada de `keyboardhook.cpp`); tudo que
  precisa de log (queda do kill-switch, fila cheia, máscara que falhou, erro de instalação) vira
  marca/contador atômico e a thread principal loga.
- Kill-switch: um disparo que a thread principal não consome em 2 s desarma o hook (nada mais é
  engolido). Quando a principal volta, ela loga a queda e a volta, rearma com o estado zerado e
  descarta os `pressed` mais velhos que 2 s (os `released` são entregues).
- O hook roda numa thread própria (prioridade máxima) e se reinstala a cada 10 s, porque o Windows
  tira em silêncio um hook que estourou o `LowLevelHooksTimeout`. Ao sair, se a thread não responder
  ao `WM_QUIT` em 2 s, os hooks são removidos da thread principal, ela não espera para sempre e o
  estado do hook (`HookCore`) é vazado de propósito (a thread presa pode estar num callback com ele).

## Eventos injetados

Eventos com `LLKHF_INJECTED` (SendInput/keybd_event de outros processos: teclado virtual, área de
trabalho remota, macros, testes) são ignorados: passam direto para o Windows e não alimentam o
matcher. Com `TAMASHI2_ACCEPT_INJECTED_KEYS=1` eles contam, mas SÓ com o sistema falso
(`TAMASHI2_SYSTEM` definida, testes) ou com `tamashi2.exe --shortcuts` (verificação manual); numa
execução comum (inclusive `--takeover` pela tarefa agendada) a variável é ignorada e o hook loga
que a ignorou — um ambiente "sujo" não pode fazer teclado virtual ou macro disparar atalhos. Quando
vale, o hook loga um aviso. A máscara que o próprio hook injeta leva `dwExtraInfo = 'TAM2'` e é
sempre ignorada.

Teste do hook real: `TST_SHORTCUTS_HOOK=1 tst_shortcuts realHookSmoke` (opcional; liga só
`Ctrl+Alt+Shift+F11` e sai do hook no fim).

## Win+Shift+S (2026-11-24)

Win+Shift+S volta a ser o `screenshotFreeze` do Caelestia: o area picker (`modules/areapicker`) congela a tela (ScreencopyView real, DXGI Desktop Duplication em `compat/wayland/screenshotsystem_win.cpp`), arrasta-se um retângulo (ou clica numa janela), e o PNG vai para `Imagens\Screenshots\Screenshot AAAA-MM-DD hhmmss.png` e para a área de transferência. `screenshot` (Alt+Shift+Win+S) é o mesmo sem congelar. A Ferramenta de Captura do Windows (`ms-screenclip:`, antigo `windowsScreenClip`) saiu. Win+E e Win+V morrem com o takeover (quem os atende é o Explorer).

Win+E (2026-11-24): `windowsExplorer` abre o Explorador de Arquivos (`explorer.exe /separate,shell:::{679f85cb-0220-4080-b29b-5540cc05aab6}`); testado com o takeover: só janela de pasta (`/factory,... -Embedding`), nenhuma Shell_TrayWnd do Explorer. Win+V segue sem solução.

Win+seta (2026-12-01): `tileMoveLeft/Right/Up/Down` (`Win+Left/Right/Up/Down`) mandam `movewindow l|r|u|d` (sintaxe do Hyprland) para o tiling: a janela ativa encaixada troca de lugar com a vizinha naquela direção (o tile mais perto daquele lado, preferindo os que se sobrepõem no outro eixo); sem vizinha no monitor, entra no monitor ao lado pelo lado de frente. Janela fora do tiling (solta, tiling desligado): o hook já engoliu a seta, então o backend a reenvia ao Windows (`IWindowSystem::forwardWinArrow`, SendInput; o hook ignora injetadas) e o encaixe nativo acontece, no modo Explorer. Só reenvia com o Win ainda pressionado. Atenção: o hook também roda no modo Explorer (não só com o takeover).
