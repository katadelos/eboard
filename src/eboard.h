#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QSet>
#include <memory>

class QQmlEngine;
class QQuickWindow;

namespace EBoard {

class Display;
class Framebuffer;
class KeyboardSession;
class KeyFeedback;
class StockX11;

Display& install(QQmlEngine& engine, bool device = false, bool monochromeKeys = false);
int cursorPosition(const QString& text, int position, int direction);

class Display : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool monochromeKeys READ monochromeKeys CONSTANT)
public:
    ~Display() override;

    bool monochromeKeys() const {
        return monochrome;
    }

    Q_INVOKABLE QObject* attach(QObject* window);
    Q_INVOKABLE void close();
    void fullRefresh();
    bool waitForRefresh();
    void setInteractive(bool active);

private:
    friend Display& install(QQmlEngine&, bool, bool);
    friend class KeyboardSession;
    friend class KeyFeedback;

    Display(QQmlEngine& engine, bool device, bool monochromeKeys);
    void updateSession(KeyboardSession* session, bool active);
    void updateRegions();
    quint64 expectKey(const KeyFeedback& key);
    bool keyReady(const KeyFeedback& key, quint64 frame) const;
    int feedbackDelay() const;

    const bool monochrome;
    bool useX11 = false;
    bool closed = false;
    QPointer<QQuickWindow> window;
    std::unique_ptr<Framebuffer> framebuffer;
    QHash<QQuickWindow*, StockX11*> windows;
    QSet<KeyboardSession*> sessions;
};

} // namespace EBoard
