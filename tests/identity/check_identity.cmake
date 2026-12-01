# Uso: cmake -DREPO=<raiz> -P check_identity.cmake
# Falha se src/ ou compat/ ainda usam a identidade do v1: QSettings fora de
# src/v2/identity.* (todo QSettings do v2 vem de v2::settings()), a pasta de dados
# %LOCALAPPDATA%\Tamashi, chaves de registro ...\Tamashi (verbo do menu de contexto
# do Explorer, Software\Tamashi\Tamashi) ou a tarefa agendada "Tamashi".
# Antes, roda as mesmas regras em tests/identity/fixture e exige que peguem os
# casos ruins de lá (e deixem passar o comentário).

set(ws "[ \t\r\n]*")
set(bs "\\\\+") # uma ou mais barras invertidas (\ em comentário, \\ em literal C)
set(patterns
    "QSettings"
    "QStringLiteral[(]${ws}\"Tamashi\"${ws}[)]${ws},${ws}QStringLiteral[(]${ws}\"Tamashi\"${ws}[)]"
    "\"/Tamashi[/\"]"
    "kTaskName${ws}=${ws}QStringLiteral[(]${ws}\"Tamashi\"${ws}[)]"
    "${bs}Tamashi(${bs}|\")"
    "shell${bs}Tamashi")

# Devolve em <out> as linhas "arquivo: trecho" de cada regra violada sob <root>.
function(scan_identity root out)
    file(GLOB_RECURSE files ${root}/src/*.cpp ${root}/src/*.h ${root}/compat/*.cpp ${root}/compat/*.h)
    set(bad "")
    foreach(f IN LISTS files)
        file(RELATIVE_PATH rel ${root} ${f})
        # A identidade do v2 é o único lugar com QSettings.
        if(rel MATCHES "^src/v2/identity[.]")
            continue()
        endif()
        file(READ ${f} text)
        # Comentários de linha não contam (citam QSettings e caminhos do registro).
        string(REGEX REPLACE "//[^\n]*" "" text "${text}")
        foreach(p IN LISTS patterns)
            string(REGEX MATCH "${p}" hit "${text}")
            if(hit)
                string(APPEND bad "  ${rel}: ${hit}\n")
            endif()
        endforeach()
    endforeach()
    set(${out} "${bad}" PARENT_SCOPE)
endfunction()

# Autoteste: cada arquivo ruim do fixture tem de ser pego; o comentário, não.
scan_identity(${REPO}/tests/identity/fixture fixture_bad)
foreach(expected bare_qsettings.cpp context_menu.cpp v1_settings.cpp)
    if(NOT fixture_bad MATCHES "src/${expected}")
        message(FATAL_ERROR "check_identity nao pegou tests/identity/fixture/src/${expected}:\n${fixture_bad}")
    endif()
endforeach()
if(fixture_bad MATCHES "comment_only")
    message(FATAL_ERROR "check_identity pegou um comentario:\n${fixture_bad}")
endif()

scan_identity(${REPO} bad)
if(bad)
    message(FATAL_ERROR "identidade do v1 em codigo do v2:\n${bad}")
endif()
message(STATUS "check_identity OK")
