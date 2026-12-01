#pragma once

#include <QObject>
#include <QString>
#include <QUrl>

#include <initializer_list>

// Abrir apps, arquivos e links como o usuário comum. Com o Tamashi rodando
// como administrador (Config > Sistema), um ShellExecute direto passaria o
// administrador para tudo o que a ilha abre (o navegador, um jogo...): aí
// quem abre é o próprio Explorer, pelo objeto Shell.Application dele.
namespace launch {

// Este processo roda elevado (administrador).
bool isElevated();

// ShellExecute "open" (ou outro verbo) sem elevar. Com o Tamashi comum, é o
// ShellExecute de sempre; o verbo "runas" eleva de propósito e vai direto.
bool shellExecute(const QString &file, const QString &args = {}, const QString &dir = {},
                  const QString &verb = {});

// O mesmo, numa thread à parte. Para o que um clique da ilha abre: o
// ShellExecute (e, elevado, a chamada COM ao Explorer) roda um laço de
// mensagens próprio, e nele a ilha recolhia (o app aberto pega o foco) e
// destruía o item cujo onClicked ainda estava rodando: o Qt aborta o
// processo (qFatal "destroyed while one of its QML signal handlers is in
// progress"); e, demorando, travava a ilha. Sem resultado: falha só vai
// para o log.
void openLater(const QString &file, const QString &args = {}, const QString &dir = {},
               const QString &verb = {});

// Elevado, o Windows barra as mensagens que apps comuns mandam para as nossas
// janelas (UIPI): os ícones da bandeja, o "Fixar no Tamashi" do Explorer, o
// login do site. Libera só estas, nesta janela.
void allowMessages(void *hwnd, std::initializer_list<unsigned> messages);

// Elevado: links e pastas abertos pelo QDesktopServices / Qt.openUrlExternally
// também passam por shellExecute (http, https, file, mailto, ms-settings...).
void installUrlHandlers();

class UrlOpener : public QObject
{
    Q_OBJECT
public slots:
    void open(const QUrl &url);
};

} // namespace launch
