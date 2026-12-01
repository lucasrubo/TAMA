#pragma once

// Usuário (SID do token) de um processo, para o cliente do --ipc conferir que o servidor
// do pipe é do mesmo usuário (compat/io/ipcserver.cpp) e para o nome do pipe
// (v2::startup::ipcPipeName).

#include <QString>
#include <QtGlobal>

namespace v2::usersid {

// SID do usuário do token do processo `pid` (0 = este processo), como "S-1-5-21-…".
// Vazio quando não dá para abrir o processo ou o token.
QString processUserSid(quint32 pid = 0);

// Pid do processo servidor do pipe nomeado `pipeHandle` (o HANDLE do lado cliente);
// 0 se não der para saber.
quint32 pipeServerProcessId(qintptr pipeHandle);

// Os dois SIDs são conhecidos (não vazios) e iguais. Desconhecido nunca é "o mesmo".
bool sameUser(const QString &a, const QString &b);

} // namespace v2::usersid
