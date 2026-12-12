#include "eboard.h"
#include "keyboard.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLibrary>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QRegion>
#include <QSocketNotifier>
#include <QStyleHints>
#include <QTimer>
#include <QtEndian>

#ifdef EBOARD_X11
#include <X11/Xlib.h>
#include <X11/extensions/Xdamage.h>
#undef Bool // Xlib also defines the name used by QMetaType::Bool in moc output.
#endif

namespace EBoard {
namespace {
template <typename Function> bool resolve(QLibrary& library, const char* name, Function& function) {
    function = reinterpret_cast<Function>(library.resolve(name));
    return function != nullptr;
}
}

class Framebuffer {
public:
    explicit Framebuffer(const QString& path) : library(path) {
        library.setLoadHints(QLibrary::PreventUnloadHint);
        resolve(library, "ereader_set_interactive_mode", interactive);
        resolve(library, "ereader_request_full_refresh", fullRefresh);
        resolve(library, "ereader_wait_for_refresh", wait);
        resolve(library, "ereader_set_typing_mode", typing);
        resolve(library, "ereader_set_keyboard_regions", regions);
        resolve(library, "ereader_keyboard_frame", frame);
        resolve(library, "ereader_keyboard_region_ready", ready);
        resolve(library, "ereader_keyboard_feedback_delay", delay);
    }

    QLibrary library;
    void (*interactive)(bool) = nullptr;
    void (*fullRefresh)() = nullptr;
    bool (*wait)() = nullptr;
    void (*typing)(bool) = nullptr;
    void (*regions)(const int*, int) = nullptr;
    quint64 (*frame)() = nullptr;
    bool (*ready)(int, int, int, int, quint64) = nullptr;
    int (*delay)() = nullptr;
};

#ifdef EBOARD_X11
class StockX11 : public QObject {
    Q_OBJECT
    // Awesome's lab126_flash fidelity IDs, independent of the panel's waveform numbers.
    enum class Fidelity : char {
        FastFull = 1,
        Grayscale = 6,
        SlowFull = 9
    };

public:
    explicit StockX11(QQuickWindow* window) : window(window) {
        if (!load() || !(display = openDisplay(nullptr))) {
            return;
        }
        int errorBase = 0;
        if (!queryDamage(display, &eventType, &errorBase)) {
            return;
        }
        windowId = window->winId();
        root = defaultRoot(display);
        flashAtom = internAtom(display, "lab126_flash", False);
        nameAtom = internAtom(display, "_NET_WM_NAME", False);
        utf8Atom = internAtom(display, "UTF8_STRING", False);
        damage = createDamage(display, windowId, XDamageReportRawRectangles);
        notifier =
            std::make_unique<QSocketNotifier>(connectionNumber(display), QSocketNotifier::Read);
        connect(notifier.get(), &QSocketNotifier::activated, this, &StockX11::drain);
        for (auto* timer : {&idle, &deadline}) {
            timer->setSingleShot(true);
            connect(timer, &QTimer::timeout, this, &StockX11::settle);
        }
        connect(window, &QQuickWindow::activeChanged, this, [this] {
            if (!eligible()) {
                pending = {};
                cleanup = Cleanup::Idle;
                idle.stop();
                deadline.stop();
            }
        });
        flush(display);
    }

    ~StockX11() override {
        close();
    }

    Q_INVOKABLE void close() {
        idle.stop();
        deadline.stop();
        setRegions({}, {});
        notifier.reset();
        if (display) {
            closeDisplay(display);
            display = nullptr;
            damage = 0;
        }
    }

    void setRegions(const QVector<QRect>& keys, const QRegion& fields) {
        if (!damage || !window) {
            return;
        }
        QRect boundary;
        for (const auto& key : keys) {
            boundary = boundary.united(key);
        }
        boundary = boundary.intersected(windowRect());
        QRegion next(boundary);
        if (!boundary.isEmpty()) {
            next += fields.intersected(windowRect());
        }
        if (boundary == keyboard && next == typingRegion) {
            return;
        }
        const auto added = next - typingRegion;
        pending += (typingRegion - next) + added;
        typingSetup = (typingSetup + added) & next;
        typingRegion = next;
        keyboard = boundary;
        auto title = window->title();
        if (!keyboard.isEmpty()) {
            // Keep the original display policy on QWindow so hiding the keyboard
            // restores it, including an application's own insets.
            auto parts = title.split('_');
            for (int i = parts.size() - 1; i >= 0; --i) {
                if (parts[i].startsWith("DM:") || parts[i].startsWith("DMINSET")) {
                    parts.removeAt(i);
                }
            }
            title = parts.join('_');
            title += QString("_DM:KB_DMINSETLEFT:%1_DMINSETTOP:%2_DMINSETRIGHT:%3_DMINSETBOTTOM:%4")
                         .arg(keyboard.x())
                         .arg(keyboard.y())
                         .arg(window->width() - keyboard.right() - 1)
                         .arg(window->height() - keyboard.bottom() - 1);
        } else {
            keyFeedback.clear();
        }
        // reader-session owns QWindow::title. The compositor's keyboard hint is X11-only.
        const auto bytes = title.toUtf8();
        changeProperty(
            display,
            windowId,
            nameAtom,
            utf8Atom,
            8,
            PropModeReplace,
            reinterpret_cast<const unsigned char*>(bytes.constData()),
            bytes.size());
        storeName(display, windowId, bytes.constData());
        flush(display);
        if (!pending.isEmpty()) {
            idle.start(120);
        }
    }

    Q_INVOKABLE void flushPending() {
        if (keyboard.isEmpty()) {
            settle();
        }
    }

    Q_INVOKABLE void requestCleanup(bool full) {
        if (!eligible()) {
            return;
        }
        sync(display, False);
        drain();
        if (full || cleanup == Cleanup::Idle) {
            cleanupMode = full ? Fidelity::SlowFull : Fidelity::FastFull;
        }
        cleanup = Cleanup::AwaitingDamage;
        idle.stop();
        deadline.stop();
    }

    void settle() {
        if (!eligible()) {
            return;
        }
        drain();
        if (cleanup == Cleanup::AwaitingDamage) {
            return;
        }
        const bool full = cleanup == Cleanup::Ready;
        const QRegion region = full
                                   ? QRegion(windowRect())
                                   : QRegion(pending.boundingRect()) - (typingRegion - typingSetup);
        cleanup = Cleanup::Idle;
        pending = {};
        typingSetup = {};
        idle.stop();
        deadline.stop();
        for (const auto& area : region) {
            flash(area.intersected(windowRect()), full ? cleanupMode : Fidelity::Grayscale);
        }
        flush(display);
    }

    quint64 frame() const {
        return generation;
    }

    void expect(const QRect& rect) {
        if (keyboard.isEmpty()) {
            return;
        }
        for (auto& key : keyFeedback) {
            if (key.rect == rect) {
                key.awaitingDamage = true;
                return;
            }
        }
        keyFeedback.append({rect, 0, true});
    }

    bool ready(const QRect& rect, quint64 frame) const {
        if (!eligible()) {
            return true;
        }
        for (const auto& key : keyFeedback) {
            if (key.rect == rect) {
                return key.submittedFrame > frame;
            }
        }
        return false;
    }

private:
    bool load() {
        return resolve(xlib, "XOpenDisplay", openDisplay) &&
               resolve(xlib, "XCloseDisplay", closeDisplay) &&
               resolve(xlib, "XDefaultRootWindow", defaultRoot) &&
               resolve(xlib, "XConnectionNumber", connectionNumber) &&
               resolve(xlib, "XInternAtom", internAtom) &&
               resolve(xlib, "XPending", pendingEvents) && resolve(xlib, "XNextEvent", nextEvent) &&
               resolve(xlib, "XFlush", flush) && resolve(xlib, "XSync", sync) &&
               resolve(xlib, "XSendEvent", sendEvent) && resolve(xlib, "XStoreName", storeName) &&
               resolve(xlib, "XChangeProperty", changeProperty) &&
               resolve(extension, "XDamageQueryExtension", queryDamage) &&
               resolve(extension, "XDamageCreate", createDamage) &&
               resolve(extension, "XDamageSubtract", subtractDamage);
    }

    bool eligible() const {
        return damage && window && window->isVisible() && window->isActive() && window->isExposed();
    }

    QRect windowRect() const {
        return QRect(QPoint(), window->size());
    }

    void recordDamage(const QRegion& current) {
        pending += current;
        if (cleanup == Cleanup::AwaitingDamage) {
            cleanup = Cleanup::Ready;
        }
        const bool settleSoon =
            cleanup == Cleanup::Ready || keyboard.isEmpty() || !typingSetup.isEmpty();
        idle.start(settleSoon ? 120 : 700);
        if (settleSoon && !deadline.isActive()) {
            deadline.start(500);
        }
        ++generation;
        for (auto& key : keyFeedback) {
            if (key.awaitingDamage && current.intersects(key.rect)) {
                key.submittedFrame = generation;
                key.awaitingDamage = false;
            }
        }
    }

    void drain() {
        if (!damage) {
            return;
        }
        QRegion current;
        bool damaged = false;
        for (int i = 0; i < 64 && pendingEvents(display); ++i) {
            XEvent event{};
            nextEvent(display, &event);
            if (event.type != eventType) {
                continue;
            }
            const auto& update = reinterpret_cast<const XDamageNotifyEvent&>(event);
            if (update.damage != damage) {
                continue;
            }
            damaged = true;
            if (eligible()) {
                const auto& area = update.area;
                current += QRect(area.x, area.y, area.width, area.height).intersected(windowRect());
            }
        }
        if (!current.isEmpty()) {
            recordDamage(current);
        }
        if (damaged) {
            subtractDamage(display, damage, 0, 0);
            flush(display);
        }
        if (pendingEvents(display)) {
            QTimer::singleShot(0, this, &StockX11::drain);
        }
    }

    void flash(const QRect& rect, Fidelity fidelity) {
        if (rect.isEmpty()) {
            return;
        }
        XEvent event{};
        event.xclient.type = ClientMessage;
        event.xclient.display = display;
        event.xclient.window = windowId;
        event.xclient.message_type = flashAtom;
        event.xclient.format = 8;
        auto* bytes = event.xclient.data.b;
        qToLittleEndian<quint16>(rect.x(), bytes);
        qToLittleEndian<quint16>(rect.y(), bytes + 2);
        qToLittleEndian<quint16>(rect.width(), bytes + 4);
        qToLittleEndian<quint16>(rect.height(), bytes + 6);
        bytes[8] = static_cast<char>(fidelity);
        sendEvent(display, root, False, SubstructureNotifyMask | SubstructureRedirectMask, &event);
    }

    QPointer<QQuickWindow> window;
    QLibrary xlib{"libX11.so.6"};
    QLibrary extension{"libXdamage.so.1"};
    decltype(&XOpenDisplay) openDisplay = nullptr;
    decltype(&XCloseDisplay) closeDisplay = nullptr;
    decltype(&XDefaultRootWindow) defaultRoot = nullptr;
    decltype(&XConnectionNumber) connectionNumber = nullptr;
    decltype(&XInternAtom) internAtom = nullptr;
    decltype(&XPending) pendingEvents = nullptr;
    decltype(&XNextEvent) nextEvent = nullptr;
    decltype(&XFlush) flush = nullptr;
    decltype(&XSync) sync = nullptr;
    decltype(&XSendEvent) sendEvent = nullptr;
    decltype(&XStoreName) storeName = nullptr;
    decltype(&XChangeProperty) changeProperty = nullptr;
    decltype(&XDamageQueryExtension) queryDamage = nullptr;
    decltype(&XDamageCreate) createDamage = nullptr;
    decltype(&XDamageSubtract) subtractDamage = nullptr;
    ::Display* display = nullptr;
    Window windowId = 0;
    Window root = 0;
    Atom flashAtom = 0;
    Atom nameAtom = 0;
    Atom utf8Atom = 0;
    Damage damage = 0;
    int eventType = 0;
    std::unique_ptr<QSocketNotifier> notifier;
    QTimer idle;
    QTimer deadline;
    QRegion pending;
    QRegion typingRegion;
    QRegion typingSetup;
    QRect keyboard;

    struct KeyFeedback {
        QRect rect;
        quint64 submittedFrame;
        bool awaitingDamage;
    };

    QVector<KeyFeedback> keyFeedback;
    quint64 generation = 0;
    enum class Cleanup {
        Idle,
        AwaitingDamage,
        Ready
    };
    Cleanup cleanup = Cleanup::Idle;
    Fidelity cleanupMode = Fidelity::SlowFull;
};
#endif

Display& install(QQmlEngine& engine, bool device, bool monochromeKeys) {
    static const int session = qmlRegisterType<KeyboardSession>("EBoard", 1, 0, "KeyboardSession");
    static const int feedback = qmlRegisterType<KeyFeedback>("EBoard", 1, 0, "KeyFeedback");
    Q_UNUSED(session)
    Q_UNUSED(feedback)
    engine.addImportPath("qrc:/eboard");
    auto* display = new Display(engine, device, monochromeKeys);
    engine.rootContext()->setContextProperty("eboardDisplay", display);
    return *display;
}

// PyQt loads the same library through QPluginLoader. Only Qt objects cross the boundary.
class Plugin : public QObject {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.katadelos.EBoard/1.0")
public slots:

    QObject* install(QObject* engine, bool device, bool monochromeKeys) {
        auto* qml = qobject_cast<QQmlEngine*>(engine);
        return qml ? &EBoard::install(*qml, device, monochromeKeys) : nullptr;
    }
};

Display::Display(QQmlEngine& engine, bool device, bool monochromeKeys)
    : QObject(&engine), monochrome(monochromeKeys) {
    connect(qApp, &QCoreApplication::aboutToQuit, this, &Display::close);
    const auto platform = QGuiApplication::platformName();
    useX11 = device && platform == "xcb";
    if (device && platform == "ereader") {
        for (const auto& path : QCoreApplication::libraryPaths()) {
            const auto library = path + "/platforms/libqereader.so";
            if (QFileInfo::exists(library)) {
                framebuffer = std::make_unique<Framebuffer>(library);
                break;
            }
        }
    }
}

Display::~Display() {
    close();
}

void Display::close() {
    if (closed) {
        return;
    }
    closed = true;
    sessions.clear();
    updateRegions();
    setInteractive(false);
    framebuffer.reset();
#ifdef EBOARD_X11
    qDeleteAll(windows);
    windows.clear();
#endif
    window.clear();
}

QObject* Display::attach(QObject* object) {
    window = qobject_cast<QQuickWindow*>(object);
#ifdef EBOARD_X11
    if (useX11 && window && !closed) {
        auto* current = window.data();
        if (!windows.contains(current)) {
            windows.insert(current, new StockX11(current));
            connect(current, &QObject::destroyed, this, [this, current] {
                delete windows.take(current);
            });
            updateRegions();
        }
        return windows.value(current);
    }
#endif
    return nullptr;
}

void Display::fullRefresh() {
#ifdef EBOARD_X11
    for (auto* refresh : windows) {
        refresh->requestCleanup(true);
    }
#endif
    if (framebuffer && framebuffer->fullRefresh) {
        framebuffer->fullRefresh();
    }
    if (window) {
        window->update();
    }
}

bool Display::waitForRefresh() {
#ifdef EBOARD_X11
    for (auto* refresh : windows) {
        refresh->settle();
    }
#endif
    return !framebuffer || !framebuffer->wait || framebuffer->wait();
}

void Display::setInteractive(bool active) {
    if (framebuffer && framebuffer->interactive) {
        framebuffer->interactive(active);
    }
}

void Display::updateSession(KeyboardSession* session, bool active) {
    if (closed) {
        return;
    }
    if (active) {
        sessions.insert(session);
    } else if (!sessions.remove(session)) {
        return;
    }
    updateRegions();
}

void Display::updateRegions() {
    // Cursor blink is application-wide, even with multiple engines during a reload.
    static QSet<Display*> owners;
    static int interval = 0;
    auto* hints = QGuiApplication::styleHints();
    if (!sessions.isEmpty()) {
        if (owners.isEmpty()) {
            interval = hints->cursorFlashTime();
            hints->setCursorFlashTime(0);
        }
        owners.insert(this);
    } else if (owners.remove(this) && owners.isEmpty() && hints->cursorFlashTime() == 0) {
        hints->setCursorFlashTime(interval);
    }
#ifdef EBOARD_X11
    for (auto it = windows.cbegin(); it != windows.cend(); ++it) {
        QVector<QRect> keys;
        QRegion fields;
        for (auto* session : sessions) {
            if (session->window() == it.key()) {
                session->appendRegions(keys, fields);
            }
        }
        it.value()->setRegions(keys, fields);
    }
#endif
    if (framebuffer && framebuffer->regions && framebuffer->typing) {
        QVector<QRect> keys;
        QRegion fields;
        for (auto* session : sessions) {
            session->appendRegions(keys, fields);
        }
        QVector<int> rectangles;
        for (const auto& key : keys) {
            rectangles << key.x() << key.y() << key.width() << key.height();
        }
        framebuffer->regions(rectangles.constData(), keys.size());
        framebuffer->typing(!keys.isEmpty());
    }
}

quint64 Display::expectKey(const KeyFeedback& key) {
#ifdef EBOARD_X11
    if (auto* refresh = windows.value(key.window())) {
        refresh->expect(key.rectangle());
        return refresh->frame();
    }
#else
    Q_UNUSED(key)
#endif
    return framebuffer && framebuffer->frame ? framebuffer->frame() : 0;
}

bool Display::keyReady(const KeyFeedback& key, quint64 frame) const {
#ifdef EBOARD_X11
    if (auto* refresh = windows.value(key.window())) {
        return refresh->ready(key.rectangle(), frame);
    }
#endif
    if (framebuffer && framebuffer->ready) {
        const auto rect = key.rectangle();
        return framebuffer->ready(rect.x(), rect.y(), rect.width(), rect.height(), frame);
    }
    return true;
}

int Display::feedbackDelay() const {
    return framebuffer && framebuffer->delay ? framebuffer->delay() : 120;
}

} // namespace EBoard

#include "display.moc"
