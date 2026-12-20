#pragma once
#include <QQuickItem>

// Der Griff zwischen den Haelften. Eine Maus meldet bis zu 1000 Lagen je Sekunde, jede legte beide Haelften neu aus;
// hier zaehlt je Bild nur die letzte, gesetzt im Polieren, also im selben Bild. Schon nach der Uebergabe des vorigen
// Bilds gesetzt, zeigte der Teiler eine aeltere Lage und das Zeichnen wurde nicht schneller.
class PaneDivider : public QQuickItem {
    Q_OBJECT
public:
    explicit PaneDivider(QQuickItem* parent = nullptr) : QQuickItem(parent) {}

    Q_INVOKABLE void moveTo(qreal split);
    // Losgelassen: die letzte Lage sofort, dann das Ende.
    Q_INVOKABLE void drop();

signals:
    void stepped(qreal split);
    void dropped();

protected:
    void updatePolish() override;

private:
    qreal m_ziel = 0;
    bool  m_offen = false;
};
