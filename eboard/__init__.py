"""PyQt5 entry point for the native EBoard Qt Quick keyboard."""

from pathlib import Path

from PyQt5.QtCore import QPluginLoader
from PyQt5.QtQuick import QQuickWindow


class _Refresh:
    def __init__(self, window):
        self._window = window

    def request_cleanup(self, full=True):
        self._window.requestCleanup(full)

    def flush_pending(self):
        self._window.flushPending()

    def close(self):
        self._window.close()


class _Display:
    def __init__(self, display):
        self._display = display

    def attach(self, window: QQuickWindow):
        refresh = self._display.attach(window)
        return _Refresh(refresh) if refresh is not None else None

    def close(self):
        self._display.close()


def install(engine, *, device=False, family=None):
    """Register the keyboard before loading QML and return its display control."""
    # Wheels bundle the plugin. The SDK shares it in lib alongside pythonX.Y/.
    directory = Path(__file__).parent
    if not any(directory.glob("libeboard.*")):
        directory = directory.parents[2]
    loader = QPluginLoader(str(directory / "libeboard"))
    plugin = loader.instance()
    if plugin is None:
        raise ImportError(loader.errorString())
    return _Display(plugin.install(engine, device, family == "kindle"))
