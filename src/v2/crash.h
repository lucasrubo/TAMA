#pragma once

#include <QString>

namespace v2::crash {

// Gira o log antes de abri-lo: tamashi2.log -> tamashi2.prev.log -> tamashi2.prev2.log
// ... até tamashi2.prev<keep>.log; o mais antigo é apagado. Se a cadeia estiver presa
// (arquivo aberto por um visualizador), o log vai para tamashi2.<yyyyMMdd-HHmmss>.log.
// Retorna true se logPath ficou livre (abrir com Truncate); false se nem isso deu
// (abrir com Append: o log da execução anterior nunca é destruído).
bool rotateLog(const QString &logPath, int keep = 3);

// Instala SetUnhandledExceptionFilter, handlers de abort (SIGABRT), std::terminate e
// parâmetro inválido do CRT e um hook de qFatal (encadeado ao message handler já
// instalado). Ao cair grava em <dir>/crash/ last.txt (código em hex, endereço,
// data/hora ISO, versão, pid) e last.dmp (minidump), sobrescrevendo os anteriores.
// Chamar depois do qInstallMessageHandler do log (a linha fatal vai pro log antes) e
// não desinstalar o message handler na saída (qFatal no teardown também conta).
//
// Ausência de marcador NÃO significa saída limpa: __fastfail (/GS, CFG, heap
// corrompido), TerminateProcess vindo de fora e travamentos não passam por aqui.
void installCrashHandler(const QString &dir);

// Linha "detail: <text>" no marcador (ex.: "crash-test"). Até 255 bytes.
void setDetail(const char *text);

} // namespace v2::crash
