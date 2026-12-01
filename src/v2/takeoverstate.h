#pragma once

// Estado do que o --takeover desligou (<stateDir>/takeover.json): a memória da rede
// de segurança que restaura o Explorer e a área de trabalho. Ler nunca lança nem
// cai, seja o que for que esteja no disco.

#include "v2/paths.h"

#include <QDateTime>
#include <QList>
#include <QRect>
#include <QString>
#include <QStringList>

#include <optional>

namespace v2 {

struct MonitorWorkArea {
    QString device;
    QRect monitor; // coordenadas físicas
    QRect work;
};

struct TakeoverState {
    int version = 1;
    qint64 pid = 0; // do v2 que fez o takeover
    QDateTime startedUtc;
    bool explorerWasRunning = false;
    // Valor de HKCU\...\Explorer\Advanced\SeparateProcess; vazio = não existia.
    std::optional<quint32> separateProcessOriginal;
    QList<MonitorWorkArea> workAreas; // originais, antes de qualquer mudança
    QStringList killedProcesses;      // nomes de exe que existiam e foram fechados
    // Fase 2b: pids dos explorer.exe donos da barra quando o takeover começou (lidos antes
    // do 0x5B4). Chave opcional no JSON (mesma versão): ausente = vazio (arquivo da fase 2).
    // Só esses pids, nascidos antes de startedUtc, podem ser encerrados no restore.
    QList<quint32> shellPids;
    // Task 4: shells que o Windows (Winlogon) religou DURANTE o takeover e o v2 fechou de
    // novo, com a hora em que nasceram (gravados antes do 0x5B4). Nasceram depois de
    // startedUtc, então a guarda de shellPids não serve: o restore só encerra um destes se o
    // pid ainda é um explorer.exe com exatamente essa hora de criação (pid reaproveitado
    // nasce depois e é recusado também no próprio encerramento). Chave opcional no JSON
    // ("respawnShells": [{"pid", "createdUtc"}]); ausente = vazio.
    struct RespawnShell {
        quint32 pid = 0;
        QDateTime createdUtc;
        bool operator==(const RespawnShell &o) const { return pid == o.pid && createdUtc == o.createdUtc; }
    };
    QList<RespawnShell> respawnShells;
};

enum class LoadStatus { Missing, Ok, Corrupt, UnknownVersion };

struct LoadResult {
    LoadStatus status = LoadStatus::Missing;
    TakeoverState state;
};

QString takeoverStatePath(const QString &dir = v2::stateDir());
LoadResult loadTakeoverState(const QString &dir = v2::stateDir());
bool saveTakeoverState(const TakeoverState &s, const QString &dir = v2::stateDir()); // QSaveFile (atômico)
void clearTakeoverState(const QString &dir = v2::stateDir());
// Apaga só se o arquivo ainda for o mesmo takeover (pid + startedUtc): quem desfez um
// estado antigo nunca apaga o estado novo que outro processo acabou de gravar.
// Devolve se apagou.
bool clearTakeoverStateIf(qint64 pid, const QDateTime &startedUtc, const QString &dir = v2::stateDir());

} // namespace v2
