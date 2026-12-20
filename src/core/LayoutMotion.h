#pragma once
#include <QObject>
#include <QTimer>
#include <atomic>

// Ein Zustand fuer "die Breite der Ansichten aendert sich gerade" (Teiler, Fensterrand). Solange er gilt, zeigt jede
// Ansicht ihre guenstige Vorschau; endet er, beginnen alle im selben Bild mit der scharfen Auslegung.
class LayoutMotion : public QObject {
    Q_OBJECT
public:
    static LayoutMotion& instance();

    // Auch aus dem Renderfaden lesbar.
    bool moving() const { return m_bewegt.load(std::memory_order_relaxed); }
    // Ein Schritt. Ohne `settle()` (Fensterrand, Zeiger haelt an) endet die Bewegung nach kRuheMs ohne weiteren.
    void poke();
    // Losgelassen: sofort zu Ende.
    void settle();

    static constexpr int kRuheMs = 150;

signals:
    void movingChanged(bool moving);

private:
    LayoutMotion();
    QTimer m_ruhe;
    std::atomic<bool> m_bewegt{false};
};
