# eboard

eboard is an on-screen Qt Quick keyboard for Kindle and Kobo applications.
It provides text editing, touch assistance, configurable styling, and e-paper
key feedback. Desktop previews are also supported.

The native Qt 5.15 library embeds the `EBoard 1.0` QML module. C++ and
PyQt5 applications use the same keyboard, touch resolver and display code.

## C++

Build with Qt 5 qmake and a C++17 compiler. For a local desktop installation
choose a prefix and add its `include` and `lib` directories to your project.

```sh
mkdir -p build && cd build
qmake ../eboard.pro PREFIX="$HOME/.local"
make -j4
make install
```

Link with `-leboard`. On the e-reader SDK, install `eboard` on the device
and use the matching SDK sysroot. The Kindle build uses `CONFIG+=kindle`
for stock X11 display support. Framebuffer support uses the Qt e-reader
platform on both Kindle and Kobo.

```cpp
#include <eboard.h>

QQmlApplicationEngine engine;
auto& display = EBoard::install(engine, device, family == "kindle");
engine.load(QUrl("qrc:/Main.qml"));
if (engine.rootObjects().isEmpty())
    return 1;
display.attach(engine.rootObjects().first());
```

The engine owns the display. Set `device` to false for desktop previews.
`setInteractive(bool)`, `fullRefresh()` and `waitForRefresh()` coordinate
reader updates. X11 observes drawing submission and cannot confirm physical
panel completion. `EBoard::cursorPosition(text, position, direction)` moves
one grapheme at a time, backward for negative directions and forward otherwise.

## Python

Use Python 3.9+ and PyQt5 5.15.6 or later in the 5.x series. The SDK package
includes the Python binding when PyQt5 is enabled. For desktop builds, put
Qt 5 qmake on PATH or set `QMAKE` and run `python3 -m pip install .`.
After creating the application, register EBoard before loading QML.

```python
import eboard
from PyQt5.QtQml import QQmlApplicationEngine

engine = QQmlApplicationEngine()
display = eboard.install(engine)
engine.load("Main.qml")
display.attach(engine.rootObjects()[0])
```

The default is a desktop preview. On a reader, pass `device=True` and
`family="kindle"` or `family="kobo"` to `install()`.
Call `display.close()` before destroying or replacing the engine;
application shutdown also closes it.

## QML

In a QML item containing a `TextInput` or `TextEdit` named `searchField`:

```qml
import QtQuick 2.15
import EBoard 1.0

Keyboard {
    width: parent.width
    height: 288
    target: searchField
    submitLabel: "Done"
    onSubmitRequested: visible = false
}
```

Set `paper`, `ink`, `fontFamily`, and the key styling properties to match your app.
The available properties and signals are in [Keyboard.qml](eboard/qml/EBoard/Keyboard.qml).
Use black and white key colours when `monochromeKeys` is true.

For a custom editor, leave `target` unset and handle `textEntered(text)` and
`backspaceRequested()`. `reset(numeric)` resets the layout; `handleAction(action)`
accepts `left`, `right`, `up`, `down`, and `select` for physical navigation.
Set `touchAssistance: false` to use literal key hitboxes.
For an uppercase identifier field, set both `Qt.ImhUppercaseOnly` and
`Qt.ImhLatinOnly` on the target. The keyboard shows A–Z and 0–9 together
and uses literal key hitboxes for identifiers.

## License

[MIT](LICENSE).
