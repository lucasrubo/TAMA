#pragma once

// CreateProcessW fora do job do processo atual, quando o job deixa (system_win.cpp).

#include <windows.h>

namespace v2::sys {

// Tenta primeiro com `flags | CREATE_BREAKAWAY_FROM_JOB` (o filho não morre com o job de
// quem lançou, ex.: a tarefa agendada); se falhar (ERROR_ACCESS_DENIED: o job não deixa
// sair; ou qualquer outro erro), tenta de novo só com `flags`. *brokeAway diz qual valeu;
// *firstError o erro da primeira tentativa (0 se ela deu certo). Sem herdar handles.
BOOL createProcessBreakaway(const wchar_t *app, wchar_t *cmd, DWORD flags, void *env, const wchar_t *cwd,
                            PROCESS_INFORMATION *pi, bool *brokeAway = nullptr, DWORD *firstError = nullptr);

} // namespace v2::sys
