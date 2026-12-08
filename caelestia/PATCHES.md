# Patches locais sobre o Caelestia upstream

Este arquivo lista toda mudanca local feita em relacao ao upstream
(`caelestia-dots/shell`, commit registrado em `UPSTREAM`). Qualquer arquivo
de `caelestia/` que difira do upstream DEVE ter uma entrada aqui.

`scripts/caelestia-sync.ps1` usa esta lista: depois de atualizar a arvore para
um novo commit, ele imprime os arquivos abaixo para que os patches sejam
reaplicados a mao.

Formato de cada entrada: caminho, motivo e resumo do diff.

## shell.qml

- **Motivo:** o v2 usa a tela de bloqueio real do Windows (`LockWorkStation`)
  em vez do lock do Caelestia.
- **Resumo do diff:**
  - removido `import qs.modules.lock`;
  - removido o bloco `Lock { id: lock }`;
  - removida a propriedade `lock: lock` dentro de `IdleMonitors {}`
    (o `IdleMonitors {}` em si permanece).

## daemons/IdleMonitors.qml

- **Motivo:** o `Lock` do Caelestia foi removido (ver `shell.qml`); o v2 usa o
  bloqueio real do Windows. Sem isso a propriedade `required` ficaria sem valor
  e o shell falharia ao carregar.
- **Resumo do diff:**
  - removidos `import qs.modules.lock` e `required property Lock lock`;
  - acao `"lock"`, `onAboutToSleep` e `onLockRequested` agora chamam
    `Quickshell.execDetached(["loginctl", "lock-session"])` (o roteador de
    compatibilidade mapeia para `LockWorkStation()`);
  - acao `"unlock"` e `onUnlockRequested` viraram no-ops (o Windows desbloqueia sozinho).

## plugin/CMakeLists.txt

- **Motivo:** no Windows nao ha pkg-config nem libqalculate/libpipewire/aubio/cava/
  lm-sensors. O plugin e compilado por `compat/caelestia-plugin.cmake`, que cria
  alvos vazios com os mesmos nomes (`PkgConfig::*`, `Sensors::Sensors`) e troca os
  .cpp que usam essas libs por shims de `compat/linuxshims/`.
- **Resumo do diff:**
  - `find_package(PkgConfig)`, os `pkg_check_modules(...)` e
    `include(cmake/sensorslib.cmake)` ficaram dentro de `if(NOT WIN32) ... endif()`.

## plugin/cmake/qml-module.cmake

- **Motivo:** (1) symlink exige privilegio de administrador/modo desenvolvedor no
  Windows; (2) o MSVC precisa de bibliotecas estaticas (o codigo upstream nao tem
  `__declspec(dllexport)` e os modulos usam classes uns dos outros).
- **Resumo do diff:**
  - `qt_add_qml_module(${arg_TARGET} ${CAELESTIA_QML_MODULE_TYPE} ...)`: variavel
    vazia no upstream (nada muda no Linux); `compat/caelestia-plugin.cmake` define
    `STATIC`;
  - o link `include/<INCLUDE_PREFIX>` -> diretorio do modulo e criado com
    `mklink /J` (junction) no `WIN32`; fora do Windows continua `file(CREATE_LINK ... SYMBOLIC)`.

## plugin/src/Caelestia/Blobs/CMakeLists.txt

- **Motivo:** no Windows o Qt Quick roda em Direct3D 11, que precisa de HLSL nos
  .qsb; so com GLSL o pipeline nao monta ("No HLSL (shader model 5.0) code found")
  e o item fica invisivel (teste `tst_render`).
- **Resumo do diff:**
  - `qt_add_shaders`: `NOHLSL` trocado por `HLSL 50` (demais flags iguais ao upstream).

## plugin/src/Caelestia/Components/CMakeLists.txt

- **Motivo:** no Windows o Qt Quick roda em Direct3D 11, que precisa de HLSL nos
  .qsb; so com GLSL o pipeline nao monta ("No HLSL (shader model 5.0) code found")
  e o item fica invisivel (teste `tst_render`).
- **Resumo do diff:**
  - `qt_add_shaders`: `NOHLSL` trocado por `HLSL 50` (demais flags iguais ao upstream).

## plugin/src/Caelestia/Shaders/CMakeLists.txt

- **Motivo:** no Windows o Qt Quick roda em Direct3D 11, que precisa de HLSL nos
  .qsb; so com GLSL o pipeline nao monta ("No HLSL (shader model 5.0) code found")
  e o item fica invisivel (teste `tst_render`).
- **Resumo do diff:**
  - `qt_add_shaders`: `NOHLSL` trocado por `HLSL 50` (demais flags iguais ao upstream).

## plugin/src/Caelestia/Config/common.cpp

- **Motivo:** no Linux o `QStandardPaths::GenericConfigLocation` segue
  `XDG_CONFIG_HOME`; no Windows ele e sempre `%LOCALAPPDATA%`, entao a config do
  plugin iria para `%LOCALAPPDATA%\caelestia` enquanto o QML (`Paths.config`) usa
  `XDG_CONFIG_HOME`. O `tamashi2` define `XDG_CONFIG_HOME=%LOCALAPPDATA%\Tamashi2`
  e os dois lados leem `%LOCALAPPDATA%\Tamashi2\caelestia`.
- **Resumo do diff:**
  - `configDir()`: no `Q_OS_WIN`, se `XDG_CONFIG_HOME` estiver definido, devolve
    `<XDG_CONFIG_HOME>/caelestia` (`#include <qdir.h>` para `fromNativeSeparators`).

## plugin/src/Caelestia/Multimedia/imagecache.cpp

- **Motivo:** no Windows o `QStandardPaths::GenericCacheLocation` e sempre
  `%LOCALAPPDATA%` (ignora `XDG_CACHE_HOME`), entao o cache de imagens (.ktx) ia
  para `%LOCALAPPDATA%\cache\caelestia`, fora de `%LOCALAPPDATA%\Tamashi2`. O
  `tamashi2` define `XDG_CACHE_HOME=%LOCALAPPDATA%\Tamashi2\cache`.
- **Resumo do diff:**
  - `cacheDir()`: no `Q_OS_WIN`, se `XDG_CACHE_HOME` estiver definido, devolve
    `<XDG_CACHE_HOME>/caelestia/multimedia/image` (`#include <qdir.h>`).

## plugin/src/Caelestia/State/common.cpp

- **Motivo:** mesmo caso do cache: no Windows `GenericStateLocation` e
  `%LOCALAPPDATA%` e `RuntimeLocation` e a pasta do usuario, ignorando
  `XDG_STATE_HOME`/`XDG_RUNTIME_DIR`. O `tamashi2` define os dois dentro de
  `%LOCALAPPDATA%\Tamashi2` (`state` e `runtime`, este limpo a cada subida).
- **Resumo do diff:**
  - `stateDir()` e `runtimeDir()`: no `Q_OS_WIN`, se `XDG_STATE_HOME` /
    `XDG_RUNTIME_DIR` estiver definido, devolvem `<var>/caelestia` (`#include <qdir.h>`).

## modules/dashboard/media/LyricsAndSelector.qml

- **Motivo:** o Lucas pediu para tirar as letras do dashboard de mídia (e
  assim nada mais consulta o lrclib.net com artista e título da música).
- **Resumo do diff:**
  - removidos a linha de título "Lyrics" (ícone, texto e `LyricsInfo {}`) e
    o `LyricList {}`;
  - no lugar entra um `Item` que preenche a altura, para o seletor de player
    (`SplitButton`) continuar embaixo, como antes.

## modules/utilities/cards/Toggles.qml

- **Motivo:** o Lucas pediu para tirar o botão de microfone dos quick toggles
  (ele muta o microfone de verdade no Windows e o efeito fica depois de fechar
  o Tamashi).
- **Resumo do diff:** no filtro de `quickToggles`, o item com `id === "mic"`
  é descartado (o `DelegateChoice` do `mic` continua no arquivo, sem uso).

## modules/nexus/WindowFactory.qml

Tamashi v2 (2026-11-24): `create()` abre as configurações embutidas na barra da tela ativa (`ShellState.componentsForActive().panels.popouts.detach("appearance")`), igual ao "Open settings" dos popouts. A janela solta (FloatingWindow) só é criada se a barra não existir. Motivo: abrir pela janela solta deixava várias janelas empilhadas e numa página diferente.

## modules/nexus/Nexus.qml

Tamashi v2 (2026-11-24): o botão do canto só fecha (ícone `close`); não solta mais o painel numa janela (`WindowFactory.create()` removido do clique).

## modules/bar/components/StatusIcons.qml

Tamashi v2 (2026-11-24): os ícones da bandeja do Windows (`SystemTray.items`, `TrayItem` em 16 px, o tamanho do ícone pequeno do Windows) entram na pill de status no lugar das entradas `network`, `bluetooth` e `battery`.

## modules/bar/Bar.qml

Tamashi v2 (2026-11-24): a entrada `tray` da barra sai (a bandeja está na pill de status); passar o mouse sobre a bandeja na pill não abre popout.

Tamashi v2 (2026-11-24, `modules/utilities/cards/Toggles.qml`): o toggle `gameMode` também sai dos quick toggles, a pedido do Lucas.

Tamashi v2 (2026-11-24, `modules/nexus/WindowFactory.qml`): sem popout aberto, `create()` põe `currentCenter` no meio da altura antes do `detach`, para as configurações não virem de baixo (de onde o último popout estava). Elas continuam abrindo no meio da tela.

## services/Notifs.qml

Tamashi v2 (2026-11-24): notificações do Windows. O `NotificationServer` do compat (`compat/stubs/notifications/`) lê a Central do Windows; as que já estavam lá ao abrir (`notif.lastGeneration`) entram sem popup, o `time` do `NotifData` vem de `notif.time` (extensão do compat: quando chegou ao Windows) e o `notifs.json` não é mais recarregado no start (duplicaria as que continuam na Central).

## daemons/Shortcuts.qml

Tamashi v2 (2026-11-24): o `CustomShortcut` `windowsScreenClip` (Ferramenta de Captura do Windows por `ms-screenclip:`) saiu de novo: com o takeover ela não funciona (testado em 24/11). Win+Shift+S volta a ser o `screenshotFreeze` do areapicker (ver `modules/areapicker/Picker.qml`).

Tamashi v2 (2026-11-24, `daemons/Shortcuts.qml`): `CustomShortcut` `windowsExplorer` (Win+E) abre o Explorador de Arquivos do Windows com `explorer.exe /separate,shell:::{679f85cb-…}` (Início). Com o takeover o Windows não atende a tecla; `/separate` vira só janela de pasta (testado: nenhuma barra do Windows sobe).

## modules/areapicker/Picker.qml

Tamashi v2 (2026-11-24): `save()` grava em `${Paths.pictures}/Screenshots/Screenshot AAAA-MM-DD hhmmss.png` (Imagens\Screenshots, como o Recorte do Windows; era `/tmp`) e, nos dois modos, copia o PNG com `sh -c "wl-copy --type image/png < \"<arquivo>\""` (roteado pelo compat para a área de transferência do Windows, PNG + bitmap); sem `swappy` nem `notify-send` (não existem no Windows). Se o PNG não grava, só fecha. `import qs.utils` para o `Paths`. O `hyprctl cursorpos -j` continua e é roteado pelo compat (posição do cursor); o `ScreencopyView` é real (`compat/wayland/screencopyview.cpp`, DXGI Desktop Duplication).

## modules/dashboard/Content.qml, modules/dashboard/NotificationsTab.qml (novo), modules/notifications/*, modules/drawers/Panels.qml

Tamashi v2 (2026-11-24): a pedido do Lucas, a lista de notificações fica numa aba nova "Notifications" do dashboard do meio (depois de Weather, sempre ligada): `NotificationsTab` lista `Notifs.notClosed` (ícone do app, nome, hora, título, corpo em até 3 linhas), clique no cartão abre o app, X dispensa, "Clear all" dispensa todas e o sino alterna o DND. Nada de sino na barra nem sidebar. Os popups também nascem do meio do topo: `Panels.qml` ancora `notifications` em `horizontalCenter` (era `right`), o `Wrapper` usa só a largura do conteúdo (era a da sidebar), o `Content` tira a margem direita reduzida da borda e não mostra popups com o dashboard aberto, e o `Notification` aparece por opacidade em vez de deslizar da direita (`x: implicitWidth`). Para o cartão caber no recorte no meio: largura do cartão = `implicitWidth - padding * 2` (margem igual dos dois lados), `border.width: 0` no `ClippingWrapperRectangle` (o Rectangle do compat tem borda de 1 px que encolhia o recorte) e o `Wrapper` soma à altura os 5 px do `topMargin` do `Content`. Os ícones da aba pedem 64 px e reduzem para 24 px com mipmap.

## modules/bar/components/TrayItem.qml

Tamashi v2 (2026-11-24): o clique direito abre o menu do Tamashi (popout `traymenuN` da barra: Abrir, Menu do app, Esconder ícone, Mostrar ícones escondidos), não o menu nativo do app direto. O menu vem do `SystemTrayItem.menu` do compat (QsMenuHandle com `entries`). Em `modules/bar/Bar.qml`, passar o mouse na bandeja não fecha esse menu.

## modules/bar/popouts/ActiveWindow.qml

Tamashi v2 (2026-11-24): a pedido do Lucas, o popout do widget de janela ativa lista todas as janelas do workspace atual (`Hypr.focusedWorkspace.toplevels`): ícone do app + título, a ativa destacada, janelas minimizadas esmaecidas. Clique na linha foca a janela (`focuswindow`, restaura se minimizada) e o botão de minimizar usa `minimizewindow address:0x…` (dispatch novo do compat). Sai o preview `ScreencopyView` e o botão de detach para `winfo` (não existem no Windows).

Tamashi v2 (2026-11-24, `modules/bar/popouts/ActiveWindow.qml`): o ícone de cada janela vem da própria janela (`image://appicon/<hwnd>`, o mesmo ícone da barra do Windows) em vez de `Icons.getAppIcon(class)`, que falhava ou ficava feio (RDP, Discord, PWAs); botão do meio do mouse numa linha fecha a janela (`killwindow`).

Tamashi v2 (2026-11-24, `modules/bar/popouts/ActiveWindow.qml`): o ícone da janela é um `Image` que pede 64 px e reduz para 20 px com mipmap (o `IconImage` pedia no tamanho exibido e ficava borrado).

Tamashi v2 (2026-11-24, `modules/bar/popouts/ActiveWindow.qml`): sem botões de maximizar/flutuar na linha (saíram da b23a38d): duplo clique na linha = `focusalone` (minimiza as outras janelas da área, via `onDoubleClicked` do `StateLayer`), botão direito = `togglefloating` (no mesmo `MouseArea` do botão do meio). Clique simples foca, o do meio fecha e o botão de minimizar continua. O duplo clique usa o endereço capturado no primeiro clique (`root.clickedAddress`): o `focuswindow` do 1o clique pode reordenar a lista antes do 2o, e a linha sob o mouse seria outra janela.


## modules/utilities/Content.qml

Tamashi v2 (2026-11-24): o cartão `IdleInhibit` (keep awake) sai dos utilitários, a pedido do Lucas.


## modules/utilities/cards/Toggles.qml (controles do Windows)

Tamashi v2 (2026-11-24): os quick toggles ganham os controles das Configurações rápidas do Windows, pelo singleton `WinToggles` do módulo novo `Tamashi.Toggles` (`compat/stubs/toggles/`, real + falso). Estado ao vivo (lido a cada 2 s e ao abrir o card).

- `wifi` e `bluetooth` passam a usar `WinToggles` (rádios do Windows) no lugar de `Nmcli` e `Quickshell.Bluetooth` (o import `Quickshell.Bluetooth` saiu do arquivo).
- Novos ids: `airplane`, `energySaver`, `nightLight`, `accessibility`, `liveCaptions`, `nearbyShare`, `cast`, `hotspot`. `accessibility` e `cast` não ligam nada: abrem uma sublista embaixo dos botões (Lupa, Filtros de cor, Narrador, Legendas ao vivo, Teclas de aderência; e os modos de projeção do Win+P + "Wireless display").
- `wifi`, `bluetooth`, `hotspot` e `nightLight` somem quando o PC não tem o recurso (`WinToggles.available`).
- As linhas agora têm até 6 botões cada (antes eram no máximo 2 linhas, cortadas ao meio).
- Todo botão mostra o nome num `ToolTip` ao passar o mouse.
- `dnd` continua sendo só dos popups do Tamashi (o Foco do Windows não tem API pública); `mic` e `gameMode` continuam fora.

## plugin/src/Caelestia/Config/utilitiesconfig.hpp

Tamashi v2 (2026-11-24): a lista padrão `quickToggles` ganha `airplane`, `energySaver`, `nightLight`, `accessibility`, `liveCaptions`, `nearbyShare`, `cast` e `hotspot` (na ordem das Configurações rápidas do Windows), depois de `wifi`/`bluetooth`.

## modules/dashboard/media/LyricsAndSelector.qml (saída de áudio)

Tamashi v2 (2026-11-24): um segundo `SplitButton` acima do seletor de player escolhe a saída de áudio (`Audio.sinks`, `Audio.setAudioSink`), a pedido do Lucas (ele ouve pelo fone USB e o monitor também é saída).

## modules/launcher/items/AppItem.qml

Tamashi v2 (2026-11-24): o ícone do app é um `Image` de 28 px que pede 64 px e reduz com mipmap (o `IconImage` no tamanho exibido ficava borrado no Windows).

Tamashi v2 (2026-11-24, `modules/utilities/cards/Toggles.qml`): o título do cartão vira "Controles".

Tamashi v2 (2026-11-24, `modules/utilities/cards/Toggles.qml`): o toggle `wallpaperPlaying` também sai dos controles.

## modules/notifications/Notification.qml

Tamashi v2 (2026-11-24): o ícone do app na notificação é um `Image` que pede 64 px e reduz com mipmap (o `ColouredIcon` ficava quebrado com os ícones do Windows); a imagem da notificação pede o dobro do tamanho, também com mipmap.

## services/Hypr.qml

Tamashi v2 (2026-11-24): dois `Binding` ligam `HyprBackend.tilingActiveBorder`/`tilingInactiveBorder` a `m3primary`/`m3outline`, para a borda das janelas encaixadas seguir o tema.

## plugin/src/Caelestia/Config/borderconfig.hpp

Tamashi v2 (2026-11-24): o raio padrão do bezel `border.rounding` cai de 25 para 8 (`CONFIG_PROPERTY(int, rounding, 8)`), a pedido do Lucas. Um `border.rounding` no `shell.json` do usuário vence o padrão.

Tamashi v2 (2026-11-24, `daemons/Shortcuts.qml`): o atalho `sidebar` (Win+N) abre o dashboard na aba de notificações (a última) em vez da sidebar; apertar de novo fecha.

## modules/bar/components/workspaces/Workspace.qml

Tamashi v2 (2026-11-25): os ícones das janelas de cada área são o ícone da própria janela (`image://appicon/<hwnd>`), colorido na cor do tema pelo `ColouredIcon`, no lugar do ícone de categoria (que virava "terminal" para quase tudo no Windows).

Tamashi v2 (2026-11-25, `modules/bar/components/workspaces/Workspace.qml`): os ícones passam a ser em tons de cinza (`MultiEffect` com `saturation: -1`) em vez do `ColouredIcon`, que virava um borrão na cor do tema.

Tamashi v2 (2026-11-26): na área ativa os ícones ficam com a cor original (`saturation: 0`); nas outras continuam cinza. `Workspace` expõe `windowsItem` e o `ActiveIndicator.qml` redesenha esses ícones por cima da pílula com um `ShaderEffectSource`: o `Colouriser` dele pintava a cópia inteira na cor do tema e os ícones viravam manchas escuras.

## components/Logo.qml (+ plugin/src/Caelestia/Shaders/mesh-gradient.frag, cutils.hpp/.cpp)

Tamashi v2 (2026-11-26): o logo do Caelestia vira um fantasminha ("Tama"): forma de fantasma com gradiente mesh animado (shader novo `mesh-gradient.frag`, 5 cores: #FFB3D9, #87CEEB, #4A90E2, #2C3E50, #1A1A2E), olhos brancos, balanço de 2,8 s, piscada a cada 3 s e olhos que seguem o mouse (`CUtils.cursorPos()`, novo, devolve `QCursor::pos()`). `topColour`/`bottomColour` ficam só por compatibilidade. As animações só rodam com o logo visível.

## modules/nexus/pages/AboutPage.qml

Tamashi v2 (2026-11-26): o `AnimatedLogo` dá lugar ao `Logo` (o fantasma) e o nome "Caelestia" vira "Tama".

## modules/lock/Fetch.qml

Tamashi v2 (2026-11-26): o título "caelestiafetch.sh" vira "tamafetch.sh".

## modules/bar/components/OsIcon.qml

Tamashi v2 (2026-11-26): com o logo padrão (o fantasma) o ícone ocupa `innerWidth - 6` (34 px) em vez de ~1,2× a fonte; o fantasma pequeno mal aparecia.

## modules/bar/components/ActiveWindow.qml

Tamashi v2 (2026-11-26): no lugar do ícone de categoria (`MaterialIcon`), o ícone do próprio app em 18 px (`image://appicon/<hwnd>`, `retainWhileLoading` para não piscar ao trocar de janela); sem janela ativa, o ícone `desktop_windows`.

## plugin/src/Caelestia/Config/barconfig.hpp

Tamashi v2 (2026-11-26): `BarClock.showIcon` passa a ser `false` por padrão (sem o ícone de calendário acima da hora).

## plugin/src/Caelestia/Services/storage.cpp (+ cpu/memory em compat/linuxshims/services)

Tamashi v2 (2026-11-26): o painel de hardware do dashboard ficava zerado (tudo vinha de `/proc` e `/sys`). `cpu.cpp` e `memory.cpp` são trocados por shims Windows (`GetSystemTimes`, registro, `GlobalMemoryStatusEx`) em `compat/caelestia-plugin.cmake`; no `storage.cpp`, com `#ifdef Q_OS_WIN`, cada letra de unidade é um "disco" e a unidade do sistema (`%SystemDrive%`) é a raiz.

## modules/dashboard/Wrapper.qml, Content.qml, Dash.qml, dash/User.qml

Tamashi v2 (2026-11-26): a troca de foto do perfil usa o seletor de arquivos do Windows (`CUtils.pickFile`, novo: `IFileOpenDialog` numa thread STA própria; o `FileDialog` do `QtQuick.Dialogs` caía no diálogo genérico do Qt) em vez do seletor do Caelestia; a cópia usa URLs `file:///` (o `Qt.resolvedUrl("C:/...")` virava o esquema `c:` e falhava). `facePicker` passa a ser `var` nos três arquivos, e o `User.qml` acrescenta `?v=<revision>` à URL da foto para ela recarregar depois da troca.

## utils/SysInfo.qml

Tamashi v2 (2026-11-26): o uptime vem de `CUtils.uptimeSeconds()` (novo; `std::chrono::steady_clock`, que conta desde o boot) em vez do `FileView` de `/proc/uptime`; o dashboard mostrava só "up".

## modules/nexus/pages/ServicesPage.qml

Tamashi v2 (2026-11-26): seção "Sistema" com "Iniciar com o Windows" e "Executar como administrador", ligados ao singleton `Tamashi.Autostart` (`src/v2/autostartsettings.*`), que cria ou remove a tarefa agendada Tamashi2 rodando o próprio `tamashi2.exe --install-autostart [--admin]` / `--uninstall-autostart` (com o UAC quando a tarefa é elevada).

## modules/drawers/Exclusions.qml

Tamashi v2 (2026-11-26): as quatro `ExclusionZone` ganham `reserveOnly: true` (propriedade do PanelWindow do compat): só reservam a zona pelo ReservationHub e nunca aparecem. Antes cada uma era uma janela 1×1 com thread de render e dispositivo D3D11 próprios (memória do driver de vídeo à toa).

## modules/utilities/Content.qml (gravador de tela)

Tamashi v2 (2026-11-26): o cartão "Screen recorder" sai do painel de utilitários (`active: false`, como o "keep awake").

## modules/utilities/cards/Toggles.qml (blocos de rede, Bluetooth e teclado)

Tamashi v2 (2026-11-26): na frente da fileira de ícones, botões do mesmo tamanho dos redondos com uma seta à direita (componente `SplitToggle`: o ícone liga/desliga ou troca, a seta abre a lista): Wi-Fi e Ethernet (seta abre a sublista de redes: placas com fio e Wi-Fi ao alcance, clicar num Wi-Fi conecta/desconecta, o que pede senha abre o painel de redes do Windows), Bluetooth (liga/desliga pelo rádio; seta abre os aparelhos pareados, que conectam/desconectam ali, mais "Adicionar dispositivo" pelo `DevicePairingWizard.exe`) e Teclado (troca o layout; seta abre a lista dos layouts instalados). Wi-Fi e Bluetooth saem da fileira de ícones. Os dados vêm do `WinToggles` (`ethernet`, `bluetoothAdapter`, `keyboards`, `keyboard`, `setKeyboard`).

## Painel de Controles abria devagar e animava errado (2026-11-26)

- `shell.qml`: `import Tamashi.Toggles` e `WinToggles.refresh()` na subida. O singleton só nascia na 1ª abertura do painel e a primeira leitura do Windows demora: o painel abria só com o título e os botões chegavam depois.
- `modules/utilities/Wrapper.qml`: `Loader` do conteúdo síncrono (era `asynchronous: true`); os botões nasciam aos poucos durante a animação.

## Janela piscando na barra do Windows (2026-11-26)

- `modules/bar/components/workspaces/Workspace.qml`: o ícone da janela que está piscando (`lastIpcObject.flashing`, vem do HyprBackend) ganha um anel vermelho pulsando em volta, até ela ganhar o foco.
- (C++, fora do `caelestia/`; ignora o pisca de qualquer janela de um processo que o Tamashi focou/mostrou/escondeu nos últimos 8 s, todo pisca por 8 s depois de trocar de área e por 3 s depois de qualquer mudança de foco; mstsc/msrdc nunca contam) `IWindowSystem::setFlashHandler` (gancho SHELLHOOK/HSHELL_FLASH), `HyprBackend` marca `flashing` na lista de janelas (só o ícone da barra pulsa; a borda do tiling não muda).

## Aba Media do dashboard: travadinha ao entrar (2026-11-26)

- `modules/dashboard/Media.qml`: sem o `BackgroundShapes` (formas flutuando no fundo, a pedido do Lucas) e o `CoverVisualiser` dentro de `Loader { asynchronous: true }` (a parte da direita já era assíncrona).

## Win com jogo/vídeo em tela cheia (2026-11-26)

- `daemons/Shortcuts.qml`: o atalho `launcher` (Win) não é mais ignorado com janela em tela cheia.
- `modules/drawers/ContentWindow.qml`: `fullscreenWindow` = tem janela em tela cheia (fecha os painéis quando muda); `hasFullscreen` = `fullscreenWindow && !launcher`. Com o launcher aberto pelo Win em tela cheia a moldura inteira volta (borda, barra, máscara `regions`) na camada `Overlay`.
- (C++) `compat/wayland/panelwindow.cpp`: `OnDemand` também toma o teclado ao ser pedido, então a pesquisa do launcher já abre com foco.
- (2026-12-02) No compat a área ativa é a mesma em todos os monitores, então um jogo em tela cheia num monitor escondia a barra (e as workspaces) de todos e não dava pra trocar de área. `ContentWindow.qml`: `hasFullscreenOnNormalWs` só conta janela deste monitor (`t.monitor === monitor`). `daemons/Shortcuts.qml`: `hasFullscreen` = a janela com o foco está em tela cheia.
- (2026-12-07, C++, fora do `caelestia/`) Com um jogo em tela cheia, Win + clique/scroll numa workspace trocava de área e voltava na hora: ao fechar o launcher, `PanelWindow::giveKeyboardBack` (`compat/wayland/panelwindow.cpp`) devolvia o foco ao jogo, que ficou na área anterior, e o `SetForegroundWindow` fazia o Windows voltar pra ela. Agora não devolve o foco a janela cloaked (noutra área de trabalho).

## Sem a aba Media; saída de áudio no card do Dashboard (2026-11-30)

- `modules/dashboard/Content.qml`: a aba "Media" sai (pesada: visualizador, letras, formas). `Media.qml` e `media/` ficam no repositório, sem uso.
- `modules/dashboard/dash/Media.qml`: no lugar do bongocat (`AnimatedImage`) entra o seletor da saída de áudio (`SplitButton` com `Audio.sinks`, o mesmo da aba removida). O `ServiceRef` do `Audio.beatTracker` sai junto (só servia ao gif).

## Bandeja agrupada num ícone (2026-11-30)

- `modules/bar/components/StatusIcons.qml`: com `bar.tray.compact` ligado, a entrada "tray" vira um ícone só (`apps`) chamado `traylist`; passar o mouse abre o popout com todos os itens.
- `modules/bar/popouts/TrayList.qml` (novo) e `modules/bar/popouts/Content.qml` (`Popout { name: "traylist" }`): grade com os ícones da bandeja; clique abre o app, clique direito abre o menu do Tamashi (`traymenuN`).
- `modules/nexus/pages/panels/taskbar/BarTray.qml`: subtexto do "Compact" explicando o agrupamento.

## Botão de desligar no painel de volume/brilho; sessão com dois cliques (2026-11-30)

- `modules/bar/Bar.qml`: a entrada "power" não aparece mais na barra.
- `modules/osd/Content.qml`: botão redondo de desligar embaixo dos sliders; abre/fecha o menu de sessão.
- `modules/session/Content.qml`: toda ação pede dois cliques (ou Enter duas vezes): o primeiro arma o botão (fica vermelho), o segundo em até 2 s executa; desarma ao fechar o menu.

## Clicar fora fecha a sessão e a pesquisa (2026-11-30)

- (C++, fora do `caelestia/`) `compat/stubs/hyprland/focusgrab.{h,cpp}` troca o stub QML `HyprlandFocusGrab.qml`: enquanto `active`, um gancho `WH_MOUSE_LL` olha cada botão apertado e, se o ponto não cai em nenhuma das `windows` (retângulo, visível, sem `WS_EX_TRANSPARENT` — que o PanelWindow liga fora da máscara de entrada), emite `cleared` na fila. Com isso o `focusGrab` do `modules/drawers/ContentWindow.qml` fecha launcher, sessão, sidebar e dashboard ao clicar fora, como no Hyprland.

## Esquemas de cor pela Config; Grafite de padrão (2026-11-30)

- `services/SchemeCatalog.qml` (novo, gerado por `scripts/schemes/gen-schemes.py` a partir de `scripts/schemes/grafite.json`): os esquemas embutidos. Grafite (o esquema do Lucas) e variações com um matiz por cima (Oceano, Floresta, Ametista, Âmbar, Rosa, Ardósia); todos escuros.
- `services/Colours.qml`: `setScheme(name)` grava o `scheme.json` (o `FileView` relê e o shell troca na hora); sem `scheme.json` (primeira subida) nasce com a Grafite.
- `modules/nexus/pages/wallandstyle/ColourSelect.qml`: a página "Colours" (era "em construção") vira a grade de cartões dos esquemas.
- `modules/launcher/services/Schemes.qml`: o `>scheme` do launcher lista o `SchemeCatalog` e troca por `Colours.setScheme` (no Linux era `caelestia scheme list/get/set`).
- `modules/nexus/pages/WallpaperAndStyle.qml`: "Dark theme" escondido (sem esquemas claros nem `caelestia scheme set -m`).

## Correções: troca de cores e opções da bandeja (2026-11-30)

- `services/Colours.qml`: `setScheme` também aplica as cores na hora (`load`). O `FileView` do compat não emite `fileChanged`/`loaded` para as próprias gravações, então a troca só aparecia ao reabrir o shell.
- `modules/bar/components/StatusIcons.qml`: "Background" da bandeja liga/desliga o fundo redondo da pílula de status, onde a bandeja mora agora (antes valia só para o `Tray.qml`, que não é mais usado).
- `modules/bar/components/TrayItem.qml`: "Recolour" sem o `ColouredIcon`/`ImageAnalyser`: `IconImage` com `MultiEffect` (brilho 1 + colorização) vira silhueta na cor `m3secondary`; lê `GlobalConfig.bar.tray.recolour`.

## Página "Updates" (2026-11-30)

- `modules/nexus/pages/UpdatesPage.qml` (novo) e `modules/nexus/PageCompRegistry.qml`: a entrada "Updates" da Config (era "em construção") mostra o estado do `Updater` (módulo `Tamashi.Update`, `compat/stubs/update/`). Tem os botões de verificar e instalar, as notas da próxima versão (o texto do Release, uma linha por item), o fantasma do TAMA no topo e as opções "verificar automaticamente" (a cada 6 h, ligada) e "instalar automaticamente" (desligada: nada instala sem o clique).

## Barra: aba ativa opcional, posição das workspaces e janelas no hover (2026-11-30)

- `plugin/src/Caelestia/Config/barconfig.hpp`: `bar.activeWindow.show` (padrão desligado), `bar.workspaces.alignment` ("top" | "center" | "bottom", padrão "center") e `bar.workspaces.windowsOnHover` (padrão ligado).
- `modules/bar/Bar.qml`: a lista de entradas tira a aba ativa quando `show` é falso e põe as workspaces no topo (depois do logo), no centro (entre os dois espaços) ou na base (antes do relógio). O hover nas workspaces abre o popout `activewindow` (as janelas da workspace) centrado nela.
- `modules/nexus/pages/panels/taskbar/BarWorkspaces.qml`: "Position" e "Windows on hover". `BarActiveWindow.qml`: "Show". `BarClock.qml`: "Position".
- `bar.workspaces.background` (padrão ligado; `components/workspaces/Workspaces.qml`) liga/desliga o fundo da pill das workspaces. O popout do hover fica centrado na pill inteira.
- `bar.clock.alignment` (padrão "bottom") move o relógio do mesmo jeito que as workspaces.
- O hover vale para a pill inteira das workspaces (2026-12-01): passar o mouse em qualquer ponto dela abre as janelas da workspace ativa, não só em cima da ativa.

## Padrões do TAMA (2026-11-30)

A config do Lucas virou o padrão de quem instala:
- `barconfig.hpp`: aba ativa compacta, bandeja compacta, relógio com data, sem janelas nas workspaces especiais.
- `dashboardconfig.hpp`: relógio com segundos, sem desempenho e sem clima.
- `serviceconfig.hpp`: relógio 24 h, temperatura em Celsius.
- O resto já era igual ao padrão: transparência desligada, papel de parede ligado e esquema Grafite (`SchemeCatalog`).

## Config: páginas Network e Connected devices no Windows (2026-12-01)

- `modules/nexus/pages/NetworkPage.qml` e `BluetoothPage.qml` usavam o `Nmcli` (comando do Linux) e o `Quickshell.Bluetooth` (stub sem adaptador no Windows): abriam vazias. Agora usam o `WinToggles` (`Tamashi.Toggles`), o mesmo dos blocos de rede e Bluetooth do card de controles.
- Network: interruptor do Wi-Fi (`WinToggles.set("wifi")`), lista das placas com fio e das redes ao alcance (`WinToggles.networks`, conectadas primeiro; clicar num Wi-Fi conecta/desconecta, o que pede senha abre `ms-availablenetworks:`), "Refresh", e atalhos para a lista de redes, a VPN (`ms-settings:network-vpn`) e as configurações de rede do Windows. A seção de VPN do Caelestia saiu (o serviço `VPN` é do Linux).
- Connected devices: interruptor do Bluetooth (desligado quando o PC não tem a API de rádio), aparelhos pareados (`WinToggles.bluetoothDevices`; os de áudio conectam/desconectam no clique), "Pair new device" pelo `DevicePairingWizard.exe` e as configurações de Bluetooth do Windows. "Discoverable" e "Pairable" saíram (o Windows não expõe isso).
- As sub-páginas antigas (detalhes de rede, VPN, pareamento) continuam no `PageCompRegistry`, mas nenhuma página as abre.
- (2026-12-01) A aba ativa não abre mais popout (nem clique nem hover): `ActiveWindow.qml` perdeu a MouseArea do clique e `Bar.qml` o ramo `activeWindow` do hover. A lista de janelas é só do hover das workspaces (Workspaces → "Windows on hover", `bar.workspaces.windowsOnHover`). Os interruptores "Show on hover" e "Popout on hover" saíram da página Active window (`bar.activeWindow.showOnHover` e `bar.popouts.activeWindow` ficam no config sem uso).

## Barra: aba ativa compacta mostra o nome do app (2026-12-01)

- `modules/bar/components/ActiveWindow.qml`: com `bar.activeWindow.compact`, o texto é o nome do app no menu Iniciar (`DesktopEntries.heuristicLookup` com a `class` da janela, que é o exe ou o AUMID, igual ao `startupClass`). Antes pegava o último pedaço do título depois de " - ", e no Windows isso falha (ex.: "GitHub - repo: descrição" mostrava "repo: descrição"). Sem app no menu Iniciar, volta ao pedaço do título e, por fim, ao nome do exe.

## Barra: calendário no hover do relógio (2026-12-01)

- `plugin/src/Caelestia/Config/barconfig.hpp`: `bar.clock.calendarOnHover` (padrão ligado).
- `modules/bar/popouts/CalendarPopout.qml` (novo) mostra o `Calendar` do dashboard (`modules/dashboard/dash`) com o `ScreenState` da tela (`ShellState.forScreen`), sempre aberto no mês atual. `Content.qml` registra o popout `calendar` e `Bar.qml` abre ele no hover do relógio, centrado no relógio.
- `modules/nexus/pages/panels/taskbar/BarClock.qml`: interruptor "Calendar on hover".
- Eventos locais (2026-12-01): `services/CalendarEvents.qml` (novo) guarda os eventos em `<state>/calendar-events.json` (`[{id, date: "yyyy-MM-dd", time: "HH:mm" ou "", title}]`), sem sincronizar com nada. No `modules/dashboard/dash/Calendar.qml` os dias com evento ganham um ponto (também no dashboard); com `showEvents` (só no popout), clicar num dia escolhe o dia e embaixo aparecem os eventos dele, com hora opcional, um campo para criar e uma lixeira em cada um. O `Wrapper.qml` dos popouts dá teclado ao popout `calendar`, como já dava ao da senha do Wi-Fi.
- Balão de evento (2026-12-01): o formulário fixo embaixo do calendário saiu. Clicar num dia abre um balão de pensamento (cartão + duas bolinhas apontando para o dia, acima ou abaixo conforme o espaço) com "New event on <data>?", título, hora opcional e ✓; Enter cria, Esc ou clique fora fecha. A lista embaixo do calendário só aparece quando o dia tem eventos.

## Correção: teclado "morto" com o calendário no hover (2026-12-01)

- Das 2.2.4 à 2.2.6 o popout `calendar` pedia teclado só por abrir (hover no relógio). No Windows pedir teclado traz o painel pra frente (`PanelWindow::takeKeyboard`) e, ao fechar, ele continuava sendo a janela da frente: tudo o que se digitava ia pra ele.
- `PopoutState.wantsKeyboard` (novo): o `CalendarPopout.qml` liga só com o balão de evento aberto e desliga quando o popout sai da tela; o `Wrapper.qml` só dá teclado ao `calendar` com ele.
- `compat/wayland/panelwindow.cpp`: `takeKeyboard` guarda a janela de outro processo que estava na frente e, ao voltar para `NoFocus`, `giveKeyboardBack` devolve o foco a ela (se a frente ainda for nossa). Vale para todo painel que pede teclado (launcher, senha do Wi-Fi).

## Claude Code no TAMA: responder pela barra, sessões e uso (2026-12-07)

Porta a integração do Claude do Tamashi v1 (`src/claude/` e `qml/island/Claude*`, `qml/tabs/Claude*` do branch `master` do repo `tamashi`). O núcleo C++ fica fora do `caelestia/`, no módulo `Tamashi.Claude` (`compat/claude/`, singletons `ClaudeSessions`, `ClaudeUsage` e `ClaudeConfig`): o `tamashi2-hook.exe` (ao lado do `tamashi2.exe`) recebe os hooks do Claude Code e fala com o TAMA pelo pipe `tamashi2-claude`; as opções ficam em `<state>/claude.json`.

- `services/Claude.qml` (novo): estado compartilhado (sessão ao vivo, aviso pendente, "pronto" por 5 s, cor, barra de progresso, relógio) e `openChat`, que foca a janela da sessão por `Hypr.dispatch("focuswindow address:...")`.
- `modules/claude/` (novo): `ClaudeGlyph.qml` (asterisco do Claude girando / ponto amarelo esperando / check verde), `ClaudeCard.qml` (permissão com Permitir / Sempre permitir / Negar, pergunta com as opções e "Outra resposta", pronto com resumo, resposta rápida e "Abrir chat") e `SessionRow.qml` (uma sessão com a forma vazada do status em `StatusShape.qml`, atividade, contexto %, tempo e tarefas em segundo plano).
- `modules/bar/components/ActiveWindow.qml`: enquanto o Claude trabalha, espera você ou acabou de terminar (`Claude.inBar`), o espaço da aba ativa mostra o asterisco no lugar do ícone do app e uma barra de progresso vertical no lugar do título (contexto % da sessão, limite de 5 h ou da semana, Config > Claude). Clicar abre o chat da sessão.
- `modules/bar/Bar.qml`: a aba ativa entra na barra com o Claude ativo mesmo com `bar.activeWindow.show` desligado; o hover nela abre o popout `claude`; um aviso novo do `ClaudeSessions` abre o popout sozinho (preso) só na barra do monitor em foco e nunca com app em tela cheia nele; com o card preso, passar o mouse em outros itens não troca o popout.
- `modules/bar/popouts/ClaudePopout.qml` (novo) e `Content.qml`: o popout `claude` (card do aviso ou o status das sessões rodando). Marca o aviso como mostrado (`ClaudeSessions.shown`) só quando está na tela.
- `modules/bar/popouts/PopoutState.qml`: `pinned` (novo). `Wrapper.qml`: alias `pinned`, `close()` solta, e o `claude` pede teclado só com o campo de texto em uso (`wantsKeyboard`, como o calendário). `modules/drawers/Interactions.qml`: tirar o mouse da barra não fecha o popout preso.
- `modules/dashboard/ClaudeTab.qml` (novo) e `Content.qml`: aba "Claude" do dashboard (quando há `~/.claude`): limites de 5 h e da semana com quando reiniciam, tokens de hoje / 5 h / 7 dias com o gráfico por dia, a lista "Agora" das sessões e o botão de instalar a integração quando ela falta.
- `modules/nexus/pages/ClaudePage.qml` (novo), `PageRegistry.qml` e `PageCompRegistry.qml`: Config > Claude (categoria System, depois de Updates): instalar / atualizar / remover os hooks (substitui os do Tamashi v1), barra, avisos por tipo, tempo que o TAMA segura o Claude, contexto no card, botões, som, silêncio em tela cheia, sessões do Claude Desktop (experimental, desligado), limites, cor, o que a lista mostra e projetos escondidos.
- (2026-12-07) Na barra, o fantasma do TAMA (`components/Logo.qml`, nova `meshColours`; padrão igual) fica no lugar do asterisco, com degradê laranja trabalhando, amarelo esperando você e verde quando termina (`Claude.ghostColours`). No popout (hover) o asterisco do Claude gira no cabeçalho; na lista e nas páginas o status não gira (a sessão usa a forma vazada do `StatusShape.qml`). Trabalhando, o degradê do fantasma corre 3× mais rápido (`Logo.meshSpeed`, `time` agora avança por `FrameAnimation`). A forma vazada da sessão tem 12 px: losango de borda branca trabalhando, quadrado amarelo esperando, círculo verde pronto. O fantasma do topo (`modules/bar/components/OsIcon.qml`, nova `bar`; o wrapper do logo ganhou `z: 1` em `Bar.qml`) desce pela barra, gingando, até o espaço do Claude quando ele começa e o fantasma do `ActiveWindow` some (`ghostWalks`); quando termina ele sobe e fica verde até o clique, que abre o chat da sessão resolvida (`Claude.resolvedSession` / `openResolved()`) em vez do launcher. Enquanto o fantasma está lá embaixo, o espaço dele no topo fecha (`OsIcon.collapse`, com o espaçamento tirado pelo `Layout.bottomMargin` do wrapper) e as workspaces sobem animadas. O % da barra e da sessão passa a ser o progresso da lista de tarefas do Claude (TodoWrite, TaskCreate/TaskUpdate ou o plano do app desktop, lidos no PreToolUse em `compat/claude/sessiontracker.cpp`; `tasksDone`/`tasksTotal` na sessão, `Claude.taskRatio()`), com o contexto quando não há lista; nova opção "Task progress" (padrão) em Config > Claude. A barrinha embaixo do fantasma ficou horizontal (22 × 4). Ela só aparece quando o fantasma chega lá embaixo (`OsIcon.arrived`, 1,4 s depois de começar a descer; `ActiveWindow.ghostHere`) e some na hora em que ele começa a subir. Na aba Claude do Dashboard, as barras dos 7 dias viraram o ano em quadradinhos como o gráfico de contribuições do GitHub (53 semanas, domingo em cima, cor pelo uso do dia, hover mostra o dia; `ClaudeUsage.year`/`tokensYear`, com os dias de mais de 8 dias guardados como total por dia em `compat/claude/claudeusage.cpp`). A sessão sai da lista quando o processo do Claude dela encerra (terminal fechado sem SessionEnd; `ClaudeSessions::watchLife`), e uma notificação só marca "esperando você" quando é pedido de permissão ou pergunta (`notification_type`).
