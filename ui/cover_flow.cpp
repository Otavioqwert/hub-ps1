#include "cover_flow.hpp"

#include <QFileInfo>
#include <QImageReader>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QWheelEvent>
#include <cmath>
#include <utility>

namespace {
void glow(QPainter& painter, QPointF center, qreal radius, QColor color) {
    QRadialGradient gradient(center, radius);
    gradient.setColorAt(0, color);
    color.setAlpha(0);
    gradient.setColorAt(1, color);
    painter.fillRect(QRectF(center.x() - radius, center.y() - radius, 2 * radius, 2 * radius),
                     gradient);
}
}

void Sky::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), QColor("#070813"));
    glow(painter, {width() * 0.47, height() * 0.46}, width() * 0.58, QColor(51, 38, 100, 195));
    glow(painter, {width() * 0.14, height() * 0.66}, width() * 0.36, QColor(64, 24, 89, 110));
    glow(painter, {width() * 0.85, height() * 0.42}, width() * 0.40, QColor(17, 49, 87, 125));
    painter.setPen(Qt::NoPen);
    painter.setRenderHint(QPainter::Antialiasing);
    for (int index = 1; index <= 155; ++index) {
        const auto x = std::fmod(index * 0.61803398875, 1.) * width();
        const auto y = std::fmod(index * index * 0.41421356237, 1.) * height();
        const auto radius = index % 19 == 0 ? 1.2 : 0.55;
        painter.setBrush(QColor(215, 211, 255, 28 + index * 17 % 125));
        painter.drawEllipse(QPointF(x, y), radius, radius);
    }
}

CoverFlow::CoverFlow(QWidget* parent) : QWidget(parent) {
    setObjectName("coverFlow");
    setAccessibleName(tr("Capas da biblioteca"));
    setAccessibleDescription(tr("Setas para navegar. Enter para jogar."));
    setMinimumHeight(232);
    setFocusPolicy(Qt::StrongFocus);
}

void CoverFlow::setGames(QList<Game> items) {
    const auto id = current() ? current()->id : 0;
    games = std::move(items);
    covers.clear();
    selected = 0;
    for (int index = 0; index < games.size(); ++index) {
        if (games[index].id == id) {
            selected = index;
            break;
        }
    }
    hitAreas.clear();
    update();
    if (changed) changed();
}

const Game* CoverFlow::current() const {
    return games.isEmpty() ? nullptr : &games[selected];
}

void CoverFlow::select(int index) {
    if (games.isEmpty()) return;
    const int count = static_cast<int>(games.size());
    const int next = (index % count + count) % count;
    if (next == selected) return;
    selected = next;
    hitAreas.clear();
    update();
    if (changed) changed();
}

void CoverFlow::selectId(qint64 id) {
    for (int index = 0; index < games.size(); ++index) {
        if (games[index].id == id) {
            select(index);
            return;
        }
    }
}

void CoverFlow::step(int delta) {
    select(selected + delta);
}

const QPixmap& CoverFlow::cover(const Game& game) {
    const auto key = QString::number(game.id);
    auto cached = covers.constFind(key);
    if (cached != covers.cend()) return cached.value();

    QPixmap art;
    const QFileInfo image(game.path);
    const auto base = image.absolutePath() + '/' + image.completeBaseName();
    const auto embedded = QStringLiteral(":/covers/%1.jpg").arg(-game.id);
    for (const auto& path : {game.demo ? embedded : base + ".jpg", base + ".png"}) {
        QImageReader reader(path);
        const auto size = reader.size();
        if (!size.isValid()) continue;
        reader.setScaledSize(size.scaled(QSize(800, 800), Qt::KeepAspectRatio));
        art = QPixmap::fromImage(reader.read());
        if (!art.isNull()) break;
    }
    // As capas ficam limitadas à janela do carrossel mesmo em bibliotecas extensas.
    if (covers.size() >= 16) covers.erase(covers.begin());
    return covers.insert(key, art).value();
}

void CoverFlow::paintCover(QPainter& painter, int offset, qreal size) {
    const int count = static_cast<int>(games.size());
    const int index = (selected + offset + count) % count;
    const auto& game = games[index];
    const auto distance = std::abs(offset);
    const auto diameter = size * (distance == 0 ? 1. : distance == 1 ? 0.73 : 0.59);
    const auto x = width() / 2.0 + offset * size * 0.86;
    const auto y = height() / 2.0 + distance * size * 0.05;
    const QRectF card(x - diameter / 2, y - diameter / 2, diameter, diameter);
    const auto hue = (qHash(game.title) % 200 + 165) % 360;

    if (offset == 0) {
        glow(painter, card.center(), size * 0.8, QColor(108, 68, 184, 115));
        painter.setPen(QPen(QColor("#514078"), 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(card.adjusted(-7, -7, 7, 7), 14, 14);
    }

    painter.save();
    painter.setOpacity(distance == 0 ? 1.0 : distance == 1 ? 0.58 : 0.28);
    QPainterPath clip;
    clip.addRoundedRect(card, 9, 9);
    painter.setClipPath(clip);

    const auto& art = cover(game);
    if (art.isNull()) {
        QLinearGradient fill(card.topLeft(), card.bottomRight());
        fill.setColorAt(0, QColor::fromHsv(hue, 138, 135));
        fill.setColorAt(1, QColor("#0b0d21"));
        painter.fillRect(card, fill);
        painter.setPen(QPen(QColor(218, 208, 255, 110), 1));
        painter.setBrush(QColor(18, 15, 38, 175));
        painter.drawEllipse(card.center(), diameter * .29, diameter * .29);
        painter.drawEllipse(card.center(), diameter * .22, diameter * .22);
        painter.drawEllipse(card.center(), diameter * .06, diameter * .06);
        painter.setPen(QColor("#f0e8ff"));
        QFont font = painter.font();
        font.setPixelSize(qMax(12, qRound(diameter * .08)));
        font.setBold(true);
        painter.setFont(font);
        const auto textBox = card.adjusted(14, diameter * .73, -14, -12);
        painter.drawText(textBox, Qt::AlignCenter | Qt::TextWordWrap,
                         game.title.left(80));
    } else {
        const auto edge = qMin(art.width(), art.height());
        painter.drawPixmap(card, art, QRectF((art.width() - edge) / 2.,
                                            (art.height() - edge) / 2., edge, edge));
    }
    painter.setClipping(false);
    painter.setPen(QPen(offset == 0 ? QColor("#d4b9ff") : QColor("#8273a9"),
                        offset == 0 ? 1.5 : 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(card, 9, 9);
    painter.restore();
    hitAreas.append({card, offset});
}

void CoverFlow::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    hitAreas.clear();
    if (games.isEmpty()) return;

    const auto size = qMin(362., qMin(height() - 38., width() * 0.47));
    if (games.size() >= 5 && width() > size * 3.65) {
        paintCover(painter, -2, size);
        paintCover(painter, 2, size);
    }
    if (games.size() > 2) paintCover(painter, -1, size);
    if (games.size() > 1) paintCover(painter, 1, size);
    paintCover(painter, 0, size);
}

void CoverFlow::keyPressEvent(QKeyEvent* event) {
    switch (event->key()) {
    case Qt::Key_Left: step(-1); return;
    case Qt::Key_Right: step(1); return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Space:
        if (!event->isAutoRepeat() && activated) activated();
        return;
    default: QWidget::keyPressEvent(event);
    }
}

void CoverFlow::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) mouseStart = event->position();
}

void CoverFlow::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    const auto delta = event->position().x() - mouseStart.x();
    if (std::abs(delta) >= 35) {
        step(delta < 0 ? 1 : -1);
        return;
    }
    for (auto iterator = hitAreas.crbegin(); iterator != hitAreas.crend(); ++iterator) {
        if (iterator->first.contains(event->position())) {
            step(iterator->second);
            return;
        }
    }
}

void CoverFlow::wheelEvent(QWheelEvent* event) {
    const auto angle = event->angleDelta();
    wheelRemainder += angle.x() ? angle.x() : angle.y();
    if (const int steps = wheelRemainder / 120; steps != 0) {
        step(-steps);
        wheelRemainder %= 120;
    }
    event->accept();
}
