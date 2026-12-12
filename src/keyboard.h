#pragma once

#include "eboard.h"

#include <QElapsedTimer>
#include <QQuickItem>
#include <QSet>
#include <QTimer>

namespace EBoard {

class KeyboardSession : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(QObject* display READ display WRITE setDisplay NOTIFY displayChanged)
    Q_PROPERTY(QObject* target READ target WRITE setTarget NOTIFY targetChanged)
public:
    explicit KeyboardSession(QQuickItem* parent = nullptr);
    ~KeyboardSession() override;

    QObject* display() const {
        return backend;
    }

    QObject* target() const {
        return editor;
    }

    void setDisplay(QObject* display);
    void setTarget(QObject* target);

    Display* readerDisplay() const {
        return backend;
    }

    void appendRegions(QVector<QRect>& rectangles, QRegion& fields) const;
    void addKey(KeyFeedback* key);
    void removeKey(KeyFeedback* key);
    Q_INVOKABLE void updateGeometry();
    Q_INVOKABLE void resetTouchCalibration();
    Q_INVOKABLE int previousGrapheme(const QString& text, int position) const;
    Q_INVOKABLE int resolveTouch(
        double x,
        double y,
        const QVariantList& keys,
        bool assisted,
        const QString& language);

signals:
    void displayChanged();
    void targetChanged();

protected:
    void geometryChanged(const QRectF& newGeometry, const QRectF& oldGeometry) override;

private:
    void attachWindow(QQuickWindow* window);
    void syncGeometry();
    bool centeredTouch(const QPointF& delta);

    QPointer<Display> backend;
    QPointer<QObject> editor;
    QPointer<QQuickWindow> connectedWindow;
    QSet<KeyFeedback*> keys;
    QTimer geometryTimer;
    int samples = 0;
    QPointF touchOffset;
};

class KeyFeedback : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(QObject* keyboard READ keyboard WRITE setKeyboard NOTIFY keyboardChanged)
    Q_PROPERTY(bool highlighted READ highlighted NOTIFY highlightedChanged)
public:
    explicit KeyFeedback(QQuickItem* parent = nullptr);
    ~KeyFeedback() override;

    QObject* keyboard() const {
        return session;
    }

    void setKeyboard(QObject* keyboard);

    bool highlighted() const {
        return phase != Phase::Idle;
    }

    QRect rectangle() const;
    Q_INVOKABLE void press();
    Q_INVOKABLE void release();
    Q_INVOKABLE void pulse();
    Q_INVOKABLE void reset();

signals:
    void keyboardChanged();
    void highlightedChanged();

protected:
    void geometryChanged(const QRectF& newGeometry, const QRectF& oldGeometry) override;

private:
    enum class Phase {
        Idle,
        AwaitingFrame,
        Presented
    };
    friend class KeyboardSession;
    void updateGeometry();
    void onTimeout();
    void frameSwapped();
    void scheduleRelease();

    QPointer<KeyboardSession> session;
    QTimer timer;
    QElapsedTimer age;
    quint64 frame = 0;
    Phase phase = Phase::Idle;
    bool down = false;
    bool rendered = false;
};

} // namespace EBoard
