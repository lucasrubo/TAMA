#pragma once

// Nomes das variáveis que o tamashi2.exe põe no próprio ambiente (src/main.cpp). Um lugar
// só: o main.cpp as define com estes nomes e sys::addedEnvVars() (system_win.cpp) os tira
// do ambiente de um Explorer relançado (I1 da revisão final da fase 2). Variável nova que
// o main.cpp passar a definir entra AQUI.

namespace v2::envvars {

// defaultEnv (as `//@ pragma DefaultEnv` do shell.qml do Caelestia)
inline constexpr char kQsNoReloadPopup[] = "QS_NO_RELOAD_POPUP";
inline constexpr char kQsDropExpensiveFonts[] = "QS_DROP_EXPENSIVE_FONTS";
inline constexpr char kQsgRenderLoop[] = "QSG_RENDER_LOOP";
inline constexpr char kQtQuickFlickableWheelDeceleration[] = "QT_QUICK_FLICKABLE_WHEEL_DECELERATION";
// setupXdgEnv
inline constexpr char kXdgConfigHome[] = "XDG_CONFIG_HOME";
inline constexpr char kXdgCacheHome[] = "XDG_CACHE_HOME";
inline constexpr char kXdgStateHome[] = "XDG_STATE_HOME";
inline constexpr char kXdgRuntimeDir[] = "XDG_RUNTIME_DIR";
inline constexpr char kQmlDiskCachePath[] = "QML_DISK_CACHE_PATH";

inline constexpr const char *kAll[] = {
    kQsNoReloadPopup, kQsDropExpensiveFonts, kQsgRenderLoop, kQtQuickFlickableWheelDeceleration,
    kXdgConfigHome, kXdgCacheHome, kXdgStateHome, kXdgRuntimeDir, kQmlDiskCachePath,
};

// Além destas, toda TAMASHI2_* (ganchos de teste) também sai do ambiente do Explorer.
inline constexpr char kTestPrefix[] = "TAMASHI2_";

} // namespace v2::envvars
