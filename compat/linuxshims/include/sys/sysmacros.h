// <sys/sysmacros.h> falso para compilar Services/storage.cpp (upstream) no Windows.
// Nenhum caminho de volume do Windows começa com '/', então resolveToPhysicalDisks
// devolve vazio antes de chegar aqui; os stubs só fazem o código compilar.
// Fase 3: Storage real via GetDiskFreeSpaceEx / src/system/hardware.
#pragma once

#include <sys/stat.h>

inline unsigned int major(unsigned int) { return 0; }
inline unsigned int minor(unsigned int) { return 0; }

#ifndef S_ISBLK
#define S_ISBLK(m) false
#endif
