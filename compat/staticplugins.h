#pragma once

// Plugins QML estáticos que o shell do Caelestia usa: módulos compat do Quickshell
// (compat/), stubs Quickshell.* (compat/stubs/), M3Shapes e o plugin C++ do Caelestia.
// Inclua em UM .cpp do executável que liga o alvo tamashi-qml-modules (CMakeLists raiz).
#include <QtQml/qqmlextensionplugin.h>

Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_IoPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_WaylandPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_HyprlandPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_WidgetsPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_BluetoothPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_Services_PipewirePlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_Services_MprisPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_Services_UPowerPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_Services_NotificationsPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_Services_SystemTrayPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_Services_PamPlugin)
Q_IMPORT_QML_PLUGIN(Tamashi_TogglesPlugin)
Q_IMPORT_QML_PLUGIN(Tamashi_UpdatePlugin)
Q_IMPORT_QML_PLUGIN(Tamashi_ClaudePlugin)
Q_IMPORT_QML_PLUGIN(M3ShapesPlugin)

Q_IMPORT_QML_PLUGIN(CaelestiaPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_ConfigPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_ComponentsPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_ServicesPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_StatePlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_MultimediaPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_ModelsPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_BlobsPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_ImagesPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_ShadersPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_I18nPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_SettingsPlugin)
