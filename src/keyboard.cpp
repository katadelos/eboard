#include "keyboard.h"

#include <QQuickWindow>
#include <QRegularExpression>
#include <QTextBoundaryFinder>
#include <limits>

namespace EBoard {
namespace {
struct TouchKey {
    explicit TouchKey(const QVariantMap& key)
        : rect(
              key.value("x").toDouble(),
              key.value("y").toDouble(),
              key.value("width").toDouble(),
              key.value("height").toDouble()),
          value(key.value("value").toString()), action(key.value("action").toString()) {}

    QRectF rect;
    QString value;
    QString action;

    bool letter() const {
        return value.size() == 1 && value[0] >= 'a' && value[0] <= 'z';
    }

    bool contains(const QPointF& point) const {
        return point.x() >= rect.left() && point.x() < rect.right() && point.y() >= rect.top() &&
               point.y() < rect.bottom();
    }

    QPointF relativeToCenter(const QPointF& point) const {
        return {
            (point.x() - rect.x()) / rect.width() - 0.5,
            (point.y() - rect.y()) / rect.height() - 0.5};
    }
};

bool withinKeyCenter(const QPointF& delta, double radius) {
    return qAbs(delta.x()) <= radius && qAbs(delta.y()) <= radius;
}

QRectF sceneRectangle(const QQuickItem& item) {
    return item.mapRectToScene(QRectF(QPointF(), item.size()));
}

QRect clippedField(const QQuickItem* field) {
    if (!field) {
        return {};
    }
    auto area = sceneRectangle(*field);
    for (auto* parent = field->parentItem(); parent; parent = parent->parentItem()) {
        if (parent->clip()) {
            area = area.intersected(sceneRectangle(*parent));
        }
    }
    return area.toAlignedRect();
}

bool allowsTouchCorrection(const QObject* editor) {
    constexpr int literalHints = Qt::ImhHiddenText | Qt::ImhSensitiveData | Qt::ImhDigitsOnly |
                                 Qt::ImhFormattedNumbersOnly | Qt::ImhDialableCharactersOnly |
                                 Qt::ImhUrlCharactersOnly | Qt::ImhEmailCharactersOnly;
    return !editor || (!(editor->property("inputMethodHints").toInt() & literalHints) &&
                       editor->property("echoMode").toInt() == 0);
}

// A short English prior only influences taps near the border of two letter keys.
// The surrounding text is used for this tap only.
QHash<QChar, int> nextLetters(const QObject* editor, const QString& language) {
    if (!editor || language.compare("en", Qt::CaseInsensitive) ||
        (editor->property("inputMethodHints").toInt() & Qt::ImhNoPredictiveText) ||
        editor->property("selectionStart") != editor->property("selectionEnd")) {
        return {};
    }
    const auto text = editor->property("text").toString();
    const int cursor = editor->property("cursorPosition").toInt();
    if (cursor < 2 || cursor > text.size() ||
        (cursor < text.size() && text.at(cursor).isLetter())) {
        return {};
    }
    static const QRegularExpression prefixPattern(R"(\b([a-zA-Z]{2,24})$)");
    static const QRegularExpression literalToken(R"([\d@:/._\\]\S*$)");
    const auto before = text.left(cursor);
    const auto match = prefixPattern.match(before);
    if (!match.hasMatch() || literalToken.match(before).hasMatch()) {
        return {};
    }
    const auto prefix = match.captured().toLower();
    static const auto common =
        QStringLiteral(
            R"(about after again against all also always another any are around as ask at away
back be because become been before being between both but by call came can come
could day did different do does doing down each end even every few find first
for found from get give go good got great had hand has have he help her here him
his home how however i if in into is it its just keep kind know large last later
learn left let life like little long look made make many may me mean might more
most much must my name need never new next no not now number of off old on once
one only open or other our out over own part people place point put question
quite read really right said same saw say see seem set she should show since so
some something start still such take tell than that the their them then there
these they thing think this those thought three through time to together too
try turn two under until up us use used very want was way we well went were
what when where which while who why will with without word work world would
write year yes yet you young your)")
            .simplified()
            .split(' ');
    QHash<QChar, int> choices;
    const auto add = [&](const QString& word, int weight) {
        if (word.size() > prefix.size() && word.startsWith(prefix)) {
            choices[word.at(prefix.size())] += weight;
        }
    };
    for (const auto& word : common) {
        add(word, 1);
    }
    const auto nearby =
        before.left(match.capturedStart()).right(1024) + ' ' + text.mid(cursor, 1024);
    static const QRegularExpression wordPattern(R"(\b[a-z]{3,24}\b)");
    auto words = wordPattern.globalMatch(nearby.toLower());
    QSet<QString> seen;
    while (words.hasNext()) {
        const auto word = words.next().captured();
        if (!seen.contains(word)) {
            seen.insert(word);
            add(word, 2);
        }
    }
    return choices;
}

int nearestTouchKey(
    const QVector<TouchKey>& keys,
    const QPointF& point,
    const QPointF& shift,
    const QHash<QChar, int>& choices) {
    int largest = 1;
    for (int weight : choices) {
        largest = qMax(largest, weight);
    }
    int selected = -1;
    double best = std::numeric_limits<double>::infinity();
    for (int i = 0; i < keys.size(); ++i) {
        const auto& key = keys.at(i);
        if (key.rect.isEmpty()) {
            continue;
        }
        auto delta = key.relativeToCenter(point);
        if (!withinKeyCenter(delta, 0.70)) {
            continue;
        }
        if (key.letter()) {
            delta -= shift;
        }
        double score = QPointF::dotProduct(delta, delta);
        if (key.letter()) {
            score -= 0.12 * choices.value(key.value.at(0)) / largest;
        }
        if (score < best) {
            selected = i;
            best = score;
        }
    }
    return selected;
}
}

int cursorPosition(const QString& text, int position, int direction) {
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    finder.setPosition(qBound(0, position, text.size()));
    if (direction < 0) {
        return qMax(0, finder.toPreviousBoundary());
    }
    const int next = finder.toNextBoundary();
    return next < 0 ? text.size() : next;
}

KeyboardSession::KeyboardSession(QQuickItem* parent) : QQuickItem(parent) {
    geometryTimer.setSingleShot(true);
    connect(&geometryTimer, &QTimer::timeout, this, &KeyboardSession::syncGeometry);
    connect(this, &QQuickItem::windowChanged, this, &KeyboardSession::attachWindow);
    connect(this, &QQuickItem::visibleChanged, this, &KeyboardSession::updateGeometry);
    connect(this, &QQuickItem::enabledChanged, this, &KeyboardSession::updateGeometry);
    attachWindow(window());
}

void KeyboardSession::geometryChanged(const QRectF& newGeometry, const QRectF& oldGeometry) {
    QQuickItem::geometryChanged(newGeometry, oldGeometry);
    updateGeometry();
}

KeyboardSession::~KeyboardSession() {
    if (backend) {
        backend->updateSession(this, false);
    }
    const auto registered = keys;
    for (auto* key : registered) {
        key->setKeyboard(nullptr);
    }
}

void KeyboardSession::setDisplay(QObject* display) {
    auto* next = qobject_cast<Display*>(display);
    if (backend == next) {
        return;
    }
    if (backend) {
        backend->updateSession(this, false);
    }
    backend = next;
    emit displayChanged();
    updateGeometry();
}

void KeyboardSession::setTarget(QObject* target) {
    if (editor == target) {
        return;
    }
    editor = target;
    resetTouchCalibration();
    emit targetChanged();
    updateGeometry();
}

void KeyboardSession::attachWindow(QQuickWindow* window) {
    if (connectedWindow) {
        disconnect(connectedWindow, nullptr, this, nullptr);
    }
    connectedWindow = window;
    if (window) {
        connect(window, &QQuickWindow::frameSwapped, this, [this] {
            for (auto* key : keys) {
                key->frameSwapped();
            }
        });
        connect(window, &QQuickWindow::activeChanged, this, &KeyboardSession::updateGeometry);
        connect(window, &QQuickWindow::visibleChanged, this, &KeyboardSession::updateGeometry);
    }
    updateGeometry();
}

void KeyboardSession::addKey(KeyFeedback* key) {
    keys.insert(key);
    updateGeometry();
}

void KeyboardSession::removeKey(KeyFeedback* key) {
    keys.remove(key);
    updateGeometry();
}

void KeyboardSession::updateGeometry() {
    geometryTimer.start(0);
}

void KeyboardSession::syncGeometry() {
    if (!backend) {
        return;
    }
    const bool active =
        isVisible() && isEnabled() && window() && window()->isVisible() && window()->isActive();
    if (!active) {
        for (auto* key : keys) {
            key->reset();
        }
    }
    backend->updateSession(this, active);
}

void KeyboardSession::appendRegions(QVector<QRect>& rectangles, QRegion& fields) const {
    for (const auto* key : keys) {
        if (key->isVisible() && key->width() > 0 && key->height() > 0) {
            rectangles.append(key->rectangle());
        }
    }
    fields += clippedField(qobject_cast<QQuickItem*>(editor.data()));
}

void KeyboardSession::resetTouchCalibration() {
    samples = 0;
    touchOffset = {};
}

int KeyboardSession::previousGrapheme(const QString& text, int position) const {
    return cursorPosition(text, position, -1);
}

bool KeyboardSession::centeredTouch(const QPointF& delta) {
    // Only learn the offset from taps well inside a letter key.
    if (withinKeyCenter(delta, 0.25)) {
        samples = qMin(samples + 1, 32);
        touchOffset += (delta - touchOffset) * (1.0 / samples);
    }
    return withinKeyCenter(delta, 0.32);
}

int KeyboardSession::resolveTouch(
    double x,
    double y,
    const QVariantList& geometry,
    bool assisted,
    const QString& language) {
    const QPointF point(x, y);
    QVector<TouchKey> layout;
    layout.reserve(geometry.size());
    int literal = -1;
    for (const auto& entry : geometry) {
        layout.append(TouchKey(entry.toMap()));
        if (literal < 0 && layout.last().contains(point)) {
            literal = layout.size() - 1;
        }
    }
    if (!assisted) {
        return literal;
    }
    const bool adapt = allowsTouchCorrection(editor);
    if (literal >= 0) {
        const auto& key = layout.at(literal);
        if (!adapt || !key.letter() || centeredTouch(key.relativeToCenter(point))) {
            return literal;
        }
    }
    const double confidence = adapt ? qMin(1.0, samples / 24.0) : 0;
    const QPointF shift(qBound(-0.10, touchOffset.x(), 0.10), qBound(-0.10, touchOffset.y(), 0.10));
    const auto choices = adapt ? nextLetters(editor, language) : QHash<QChar, int>{};
    const int selected = nearestTouchKey(layout, point, shift * confidence, choices);
    if (selected >= 0 && !layout.at(selected).action.isEmpty() && selected != literal) {
        return literal;
    }
    return selected;
}

KeyFeedback::KeyFeedback(QQuickItem* parent) : QQuickItem(parent) {
    connect(&timer, &QTimer::timeout, this, &KeyFeedback::onTimeout);
    connect(this, &QQuickItem::visibleChanged, this, &KeyFeedback::updateGeometry);
}

void KeyFeedback::geometryChanged(const QRectF& newGeometry, const QRectF& oldGeometry) {
    QQuickItem::geometryChanged(newGeometry, oldGeometry);
    updateGeometry();
}

void KeyFeedback::updateGeometry() {
    if (session) {
        session->updateGeometry();
    }
}

KeyFeedback::~KeyFeedback() {
    if (session) {
        session->removeKey(this);
    }
}

void KeyFeedback::setKeyboard(QObject* keyboard) {
    if (session == keyboard) {
        return;
    }
    if (session) {
        session->removeKey(this);
    }
    session = qobject_cast<KeyboardSession*>(keyboard);
    if (session) {
        session->addKey(this);
    }
    emit keyboardChanged();
}

QRect KeyFeedback::rectangle() const {
    return sceneRectangle(*this).toAlignedRect();
}

void KeyFeedback::press() {
    down = true;
    if (phase == Phase::AwaitingFrame) {
        return;
    }
    timer.stop();
    age.start();
    if (phase == Phase::Presented) {
        return;
    }
    phase = Phase::AwaitingFrame;
    rendered = false;
    if (session && session->readerDisplay()) {
        frame = session->readerDisplay()->expectKey(*this);
    }
    timer.start(16);
    emit highlightedChanged();
}

void KeyFeedback::release() {
    down = false;
    if (phase == Phase::Presented) {
        scheduleRelease();
    }
}

void KeyFeedback::pulse() {
    press();
    release();
}

void KeyFeedback::frameSwapped() {
    if (phase == Phase::AwaitingFrame) {
        rendered = true;
        onTimeout();
    }
}

void KeyFeedback::onTimeout() {
    if (phase == Phase::Presented) {
        reset();
        return;
    }
    auto* display = session ? session->readerDisplay() : nullptr;
    if (age.elapsed() < 500 && (!rendered || (display && !display->keyReady(*this, frame)))) {
        return;
    }
    timer.stop();
    phase = Phase::Presented;
    age.start();
    if (!down) {
        scheduleRelease();
    }
}

void KeyFeedback::scheduleRelease() {
    const auto* display = session ? session->readerDisplay() : nullptr;
    timer.start(qMax(0, (display ? display->feedbackDelay() : 120) - int(age.elapsed())));
}

void KeyFeedback::reset() {
    timer.stop();
    down = false;
    if (highlighted()) {
        phase = Phase::Idle;
        if (session && session->readerDisplay()) {
            session->readerDisplay()->expectKey(*this);
        }
        emit highlightedChanged();
    }
}

} // namespace EBoard
