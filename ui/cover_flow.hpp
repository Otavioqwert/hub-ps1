#pragma once

#include <QHash>
#include <QList>
#include <QPixmap>
#include <QWidget>
#include <functional>

struct Game {
    qint64 id;
    QString title;
    QString format;
    QString path;
    qint64 extractBytes = 0;
    bool available = true;
    bool demo = false;
};

class Sky : public QWidget {
public:
    using QWidget::QWidget;

protected:
    void paintEvent(QPaintEvent*) override;
};

class CoverFlow final : public QWidget {
public:
    explicit CoverFlow(QWidget* parent = nullptr);
    void setGames(QList<Game> games);
    const Game* current() const;
    void step(int delta);
    void selectId(qint64 id);
    std::function<void()> changed;
    std::function<void()> activated;

protected:
    void paintEvent(QPaintEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;

private:
    void select(int index);
    void paintCover(QPainter& painter, int offset, qreal size);
    const QPixmap& cover(const Game& game);
    QList<Game> games;
    QHash<QString, QPixmap> covers;
    QList<QPair<QRectF, int>> hitAreas;
    QPointF mouseStart;
    int selected = 0;
    int wheelRemainder = 0;
};
