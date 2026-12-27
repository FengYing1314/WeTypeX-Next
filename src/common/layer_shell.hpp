#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonObject>
#include <QPluginLoader>
#include <cstdio>
#ifdef WETYPE_LAYER_SHELL
#include <LayerShellQt/Window>
#include <wayland-client.h>
#endif

namespace wetype {

#ifdef WETYPE_LAYER_SHELL
inline bool layerShellPluginAvailable() {
  for (const auto &path : QCoreApplication::libraryPaths()) {
    const QDir directory(path + "/wayland-shell-integration");
    for (const auto &file : directory.entryList(QDir::Files)) {
      QPluginLoader plugin(directory.filePath(file));
      const auto keys = plugin.metaData()
                            .value("MetaData")
                            .toObject()
                            .value("Keys")
                            .toArray();
      for (const auto &key : keys)
        if (key.toString() == "layer-shell" && plugin.load())
          return true;
    }
  }
  return false;
}
#endif

inline bool waylandSession() {
  const auto platform = qgetenv("QT_QPA_PLATFORM");
  return platform.startsWith("wayland") ||
      (platform.isEmpty() &&
       (!qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") ||
        qEnvironmentVariable("XDG_SESSION_TYPE") == "wayland"));
}

inline bool prepareLayerShell() {
  if (!waylandSession())
    return false;
#ifdef WETYPE_LAYER_SHELL
  // Probe before selecting the Qt shell plugin: unsupported compositors must
  // not be forced to use layer-shell (e.g. GNOME's xdg-shell-only sessions).
  if (layerShellPluginAvailable()) {
    if (auto *display = wl_display_connect(nullptr)) {
      bool supported = false;
      auto *registry = wl_display_get_registry(display);
      static const wl_registry_listener listener{
          [](void *data, wl_registry *, uint32_t, const char *name, uint32_t) {
            if (QByteArray(name) == "zwlr_layer_shell_v1")
              *static_cast<bool *>(data) = true;
          },
          [](void *, wl_registry *, uint32_t) {}};
      wl_registry_add_listener(registry, &listener, &supported);
      const bool ready = wl_display_roundtrip(display) >= 0;
      wl_registry_destroy(registry);
      wl_display_disconnect(display);
      if (ready && supported) {
        qputenv("QT_WAYLAND_SHELL_INTEGRATION", "layer-shell");
        if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
          qputenv("QT_QPA_PLATFORM", "wayland");
        return true;
      }
    }
  } else {
    std::fputs("WeTypeX: layer-shell Qt runtime plugin is not installed.\n",
               stderr);
  }
#endif
  return false;
}

} // namespace wetype
