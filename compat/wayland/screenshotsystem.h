#pragma once

// Captura de tela, área de transferência de imagem e posição do cursor atrás de uma
// interface (padrão do ILaunchSystem): o ScreencopyView e as rotas do area picker
// (`hyprctl cursorpos -j`, `wl-copy --type image/png < arquivo`) só falam com
// IScreenshotSystem, então os testes usam o FakeScreenshotSystem e nunca leem a tela
// nem mexem na área de transferência real.
//
// IScreenshotSystem::instance():
//  - sem TAMASHI2_SYSTEM e fora de teste: o real (screenshotsystem_win.cpp: DXGI Desktop
//    Duplication, com BitBlt+CAPTUREBLT de plano B; QClipboard com PNG + DIB; QCursor::pos);
//  - com TAMASHI2_SYSTEM, TAMASHI2_TESTING ou depois de setInstanceForTest: o falso.
//    Nenhum processo de teste constrói o real (realScreenshotSystemsCreated() == 0).

#include <QImage>
#include <QPoint>
#include <QRect>
#include <QString>

#include <memory>

class IScreenshotSystem
{
public:
    virtual ~IScreenshotSystem() = default;

    // A tela inteira em `nativeRect` (pixels físicos, coordenadas da área de trabalho
    // virtual). Imagem nula = falhou. Bloqueia (dezenas de ms): na thread do QML.
    virtual QImage capture(const QRect &nativeRect) = 0;
    // Põe o PNG do arquivo na área de transferência (PNG e bitmap). false = não leu o arquivo.
    virtual bool copyImageFile(const QString &path) = 0;
    // Cursor em coordenadas lógicas do Qt (as do ShellScreen.x/y).
    virtual QPoint cursorPos() = 0;

    static IScreenshotSystem &instance();
    static void setInstanceForTest(std::unique_ptr<IScreenshotSystem> system);
};

std::unique_ptr<IScreenshotSystem> createWinScreenshotSystem();
int realScreenshotSystemsCreated();

// `sh -c "wl-copy --type image/png < <arquivo>"` (Picker.qml) → o arquivo; vazio = não é.
QString wlCopyImagePath(const QStringList &args);
// Instala no CommandRouter as rotas do area picker (cursorpos e wl-copy de imagem).
// Idempotente; chamado ao carregar o módulo Quickshell.Wayland.
void installScreenshotRoutes();
