#pragma once
#include <QColor>
#include <QFont>
#include <QList>
#include <QPointer>
#include <QQuickItem>
#include <QTextLayout>
#include <algorithm>
#include <memory>
#include <vector>

#include "editor/MarkdownView.h"

// MarkdownToc - Inhaltsverzeichnis neben der gerenderten Markdown-Ansicht: EIN Item, eine Handvoll Knoten.
namespace mg::editor {

// Der Abschnitt, in dem `oben` liegt: letzte Ueberschrift mit y <= oben, -1 davor. `ys` aufsteigend.
inline int tocAktiv(const QList<qreal>& ys, qreal oben) {
    return int(std::upper_bound(ys.cbegin(), ys.cend(), oben) - ys.cbegin()) - 1;
}

class MarkdownToc : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(mg::editor::MarkdownView* markdownView READ view WRITE setView NOTIFY viewChanged)
    //  Oberkante des Sichtfensters in Koordinaten der TextEdit, wie `MarkdownGrid::viewTop`.
    Q_PROPERTY(qreal viewTop READ viewTop WRITE setViewTop NOTIFY viewTopChanged)
    Q_PROPERTY(QString title READ title WRITE setTitle NOTIFY lookChanged)
    Q_PROPERTY(QColor textColor READ textColor WRITE setTextColor NOTIFY lookChanged)
    Q_PROPERTY(QColor mutedColor READ mutedColor WRITE setMutedColor NOTIFY lookChanged)
    Q_PROPERTY(QColor lineColor READ lineColor WRITE setLineColor NOTIFY lookChanged)
    Q_PROPERTY(int count READ count NOTIFY entriesChanged)
    Q_PROPERTY(int active READ active NOTIFY activeChanged)
    //  Namen wie beim Flickable: `SmoothWheelArea` rollt die Spalte wie jede andere Flaeche.
    Q_PROPERTY(qreal contentY READ scroll WRITE rollen NOTIFY scrollChanged)
    Q_PROPERTY(qreal contentHeight READ contentHeight NOTIFY contentHeightChanged)
    Q_PROPERTY(qreal headHeight READ headHeight NOTIFY contentHeightChanged)

public:
    explicit MarkdownToc(QQuickItem* parent = nullptr);

    MarkdownView* view() const { return m_view; }
    void setView(MarkdownView* v);
    qreal viewTop() const { return m_top; }
    void setViewTop(qreal v);
    QString title() const { return m_title; }
    void setTitle(const QString& t);
    QColor textColor() const { return m_textColor; }
    void setTextColor(const QColor& c);
    QColor mutedColor() const { return m_mutedColor; }
    void setMutedColor(const QColor& c);
    QColor lineColor() const { return m_lineColor; }
    void setLineColor(const QColor& c);
    int count() const { return int(m_eintraege.size()); }
    int active() const { return m_aktiv; }
    qreal scroll() const { return m_scroll; }
    qreal contentHeight() const { return m_hoehe + m_kopfHoehe; }
    qreal headHeight() const { return m_kopfHoehe; }
    //  Fuer Pruefungen: Eintrag unter einem Punkt des Items, -1 daneben.
    Q_INVOKABLE int entryAt(qreal x, qreal y) const;
    QString shownTitle() const { return m_dokTitel.isEmpty() ? m_title : m_dokTitel; }

signals:
    void viewChanged();
    void viewTopChanged();
    void lookChanged();
    void entriesChanged();
    void activeChanged();
    void scrollChanged();
    void contentHeightChanged();
    //  Die Liste stellt sich selbst um: eine laufende Radbewegung endet.
    void jumped();
    //  Klick auf einen Eintrag: Dokumentstelle der Ueberschrift.
    void activated(int position);

protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData*) override;
    void geometryChange(const QRectF& neu, const QRectF& alt) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void hoverMoveEvent(QHoverEvent* e) override;
    void hoverLeaveEvent(QHoverEvent* e) override;

private:
    struct Eintrag {
        int position;
        int level;
        QString text;
        qreal x = 0, y = 0, h = 0;   // Zeile samt Innenabstand, y ab Oberkante der Liste
        std::unique_ptr<QTextLayout> tl;
    };
    QPointer<MarkdownView> m_view;
    QList<QMetaObject::Connection> m_conns;
    std::vector<Eintrag> m_eintraege;
    QList<qreal> m_ys;            // Oberkante je Ueberschrift im Dokument
    int m_revision = -1;
    qreal m_top = 0;
    qreal m_scroll = 0;
    qreal m_hoehe = 0;            // aller Eintraege
    qreal m_ausgelegtFuer = -1;   // Breite der Layouts
    int m_aktiv = -1;
    int m_hover = -1;
    int m_druck = -1;
    //  Angeklickter Eintrag gilt, solange die Ansicht am Sprungziel steht: am Dateiende erreicht seine Ueberschrift die
    //  Oberkante nie, und sonst bliebe ein anderer markiert.
    int m_sprung = -1;
    qreal m_sprungTop = 0;
    QString m_title;
    QString m_dokTitel;           // einziges H1 der Datei ersetzt `m_title`
    qreal m_kopfHoehe = 0;        // Titelzeilen bis zur Liste
    QColor m_textColor, m_mutedColor, m_lineColor;
    QFont m_schrift, m_kopfSchrift, m_titelSchrift;
    std::unique_ptr<QTextLayout> m_kopf;

    void eintraegeLesen();
    void lagenLesen();
    void auslegen();
    void faerben(int i);
    void kopfAuslegen();
    void aktivSetzen();
    void rollen(qreal s);
    qreal flaeche() const;
    QColor farbe(int i) const;
};

}  // namespace mg::editor
