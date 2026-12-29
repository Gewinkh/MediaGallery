#include "editor/MarkdownRender.h"

#include "editor/LanguageTable.h"
#include "editor/SyntaxScanner.h"

#include <algorithm>
#include <QAbstractTextDocumentLayout>
#include <QFontMetrics>
#include <QFontMetricsF>
#include <QtMath>
#include <QGlyphRun>
#include <QTextLayout>
#include <QDir>
#include <QElapsedTimer>
#include <QHash>
#include <QRawFont>
#include <QFileInfo>
#include <QImageReader>
#include <QTextBlock>
#include <QTextBoundaryFinder>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextList>
#include <QTextTable>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace mg::editor::md {
namespace {

QColor mix(const QColor& a, const QColor& b, qreal t) {
    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t),
                            float(a.greenF() + (b.greenF() - a.greenF()) * t),
                            float(a.blueF() + (b.blueF() - a.blueF()) * t));
}

// Festbreite ohne Formung: der teuerste Teil des Auslegens faellt weg. Das Bild bleibt gleich, solange nichts da ist,
// was Formung braucht; ab U+0300 beginnen kombinierende Zeichen, Arabisch und Emoji-Folgen.
// `[!typ]` vorn im ersten Absatz eines Zitats, wahlweise `+`/`-` (Obsidian: klappbar), dann der Titel bis zum Zeilenende.
bool calloutKopf(QStringView text, QString& typ, QString& titel, QString& rest) {
    if (!text.startsWith(u"[!")) return false;
    const qsizetype zu = text.indexOf(u']');
    if (zu < 3) return false;
    const QStringView t = text.mid(2, zu - 2);
    for (const QChar ch : t)
        if (!ch.isLetterOrNumber() && ch != u'-' && ch != u'_') return false;
    qsizetype i = zu + 1;
    if (i < text.size() && (text[i] == u'+' || text[i] == u'-')) ++i;
    const qsizetype nl = text.indexOf(u'\n', i);
    const QStringView zeile = nl < 0 ? text.mid(i) : text.mid(i, nl - i);
    if (!zeile.isEmpty() && !zeile.front().isSpace()) return false;
    typ = t.toString();
    titel = zeile.trimmed().toString();
    rest = nl < 0 ? QString() : text.mid(nl + 1).toString();
    return true;
}

bool brauchtKeineFormung(QStringView text) {
    for (const QChar c : text)
        if (c.unicode() >= 0x0300) return false;
    return true;
}

struct Ctx {
    int  indent = 0;        // Listentiefe im aktuellen Rahmen
    bool tight = false;
    bool muted = false;     // Zitat
    int  quoteDepth = 0;
};

class Builder {
public:
    Builder(RenderedDocument* d, const Document& md, const RenderStyle& st, const std::atomic<bool>* abort);
    void run();

private:
    RenderedDocument* m_doc;
    const Document& m_md;
    const RenderStyle& m_st;
    const std::atomic<bool>* m_abort;
    QTextCursor m_cur;
    // Der Block unter dem Cursor ist leer und noch unbenutzt: der erste eines Rahmens oder der hinter einem Rahmen.
    bool m_fresh = true;
    // Abstaende an Rahmen: Qt malt den Hintergrund eines Rahmens ueber dessen Aussenabstand, und leere Bloecke
    // sowie Blockabstaende direkt an einem Rahmen wirken nicht. Verlaesslich ist nur ein Block mit einem
    // Leerzeichen und fester Zeilenhoehe - der Abstandshalter.
    bool m_afterFrame = false;
    qreal m_gap = 0;
    qreal m_px;
    tex::Vorrat m_formeln;   // Masse aller Formeln des Dokuments
    qreal m_indentPx;
    QColor m_text, m_muted, m_border, m_codeBg, m_link, m_heading, m_codeFg, m_mark;
    QTextCharFormat m_cfText, m_cfMuted;
    QHash<QString, int> m_slugs;
    qint64 m_imageBytes = 0;
    int m_imageNo = 0;
    int m_zeile = -1;   // Quellzeile, die der naechste Block bekommt

    bool aborted() const { return m_abort && m_abort->load(std::memory_order_relaxed); }
    QTextCharFormat charFormat(const Ctx& c) const;
    QTextCharFormat kapitaelchen() const;
    void beginBlock(const QTextBlockFormat& bf, const QTextCharFormat& cf);
    void afterFrame(QTextFrame* f, qreal gap);
    void beforeFrame();
    void spacer(qreal height);
    void setLastBottom(qreal px);
    void merkeZeile();

    void blocks(const QList<Block>& bl, const Ctx& c);
    void paragraph(const QString& text, const Ctx& c, QTextBlockFormat bf);
    void heading(const Block& b, const Ctx& c);
    void code(const Block& b, const Ctx& c);
    void diagramm(mmd::Diagramm d, const Ctx& c, const QString& quelle);
    void formel(const QString& quelle, const QTextCharFormat& base, bool anzeige, bool block);
    void formelBlock(const QString& quelle, const Ctx& c);
    void quote(const Block& b, const Ctx& c);
    void calloutAnfang(const QString& typ, const QString& titel, const QString& rest, const Ctx& c);
    void list(const Block& b, const Ctx& c);
    void table(const Block& b, const Ctx& c);
    void rule(const Ctx& c, qreal top, qreal bottom);
    void details(const Block& b, const Ctx& c);
    void frontMatter(const Block& b);
    void footnotes();
    void inlines(const QList<Run>& runs, const QTextCharFormat& base);
    void image(const Run& r, const QTextCharFormat& base);
    struct Box {
        QTextFrame* innen = nullptr;
        QTextFrame* aussen = nullptr;
    };
    Box box(const Ctx& c, const QColor& bg, qreal pad);
    void closeBox(const Box& b, qreal gap);
    void farbbereiche();
};

Builder::Builder(RenderedDocument* d, const Document& md, const RenderStyle& st, const std::atomic<bool>* abort)
    : m_doc(d), m_md(md), m_st(st), m_abort(abort), m_cur(d) {
    m_px = st.body.pixelSize() > 0 ? st.body.pixelSize() : 15;
    m_indentPx = qRound(m_px * 1.7);
    const SyntaxPalette& p = st.palette;
    m_text = p.text;
    m_muted = mix(p.text, p.background, 0.35);
    m_border = mix(p.text, p.background, 0.78);
    m_codeBg = mix(p.background, p.text, 0.055);
    m_link = p.colorFor(Tok::Link);
    m_heading = p.colorFor(Tok::Heading);
    m_codeFg = p.colorFor(Tok::CodeSpan);
    m_mark = p.colorFor(Tok::Number);
    m_mark.setAlphaF(0.3f);
    d->quoteLine = mix(p.text, p.background, 0.6);
    //  Deckend: das Bild deckt seinen Grund, der Software-Renderer kopiert es dann ohne Mischen.
    d->diagrammFarben = {m_text, mix(p.text, p.background, 0.5), m_codeBg, m_border, mix(p.background, p.text, 0.02),
                         mix(p.text, p.background, 0.86), p.background, m_muted, m_link};
    d->diagrammeGeschwungen = st.diagramsCurved;
    d->accent = m_codeFg;
    d->fullTables = st.fullTables;
    //  Die Flaeche liegt ueber dem Text und hat seine Farbe: Buchstaben bleiben, nur der Grund wird getoent.
    d->tableHead = st.fullTables ? p.text : mix(m_codeFg, p.background, 0.5);
    if (st.fullTables) d->tableHead.setAlphaF(0.07f);
    //  Einmal gebaut: `setFont` setzt jede Schrifteigenschaft einzeln, und das je Absatz und Tabellenzelle.
    m_cfText.setFont(m_st.body);
    m_cfText.setForeground(m_text);
    m_cfMuted = m_cfText;
    m_cfMuted.setForeground(m_muted);
}

QTextCharFormat Builder::charFormat(const Ctx& c) const { return c.muted ? m_cfMuted : m_cfText; }

QTextCharFormat Builder::kapitaelchen() const {
    QFont klein = m_st.body;
    klein.setPixelSize(qMax(8, qRound(m_px * 0.72)));
    klein.setCapitalization(QFont::AllUppercase);
    klein.setLetterSpacing(QFont::AbsoluteSpacing, 0.6);
    klein.setWeight(QFont::DemiBold);
    QTextCharFormat f;
    f.setFont(klein);
    f.setForeground(m_muted);
    return f;
}

void Builder::spacer(qreal height) {
    QTextBlockFormat bf;
    bf.setLineHeight(qMax<qreal>(1, height), QTextBlockFormat::FixedHeight);
    QTextCharFormat cf;
    QFont winzig = m_st.body;
    winzig.setPixelSize(1);
    cf.setFont(winzig);
    m_cur.setBlockFormat(bf);
    m_cur.setBlockCharFormat(cf);
    m_cur.insertText(QStringLiteral(" "), cf);
    m_fresh = false;
    m_afterFrame = false;
    m_gap = 0;
}

void Builder::beginBlock(const QTextBlockFormat& bf, const QTextCharFormat& cf) {
    if (m_fresh && m_afterFrame) {
        spacer(m_gap - bf.topMargin());
        m_cur.insertBlock(bf, cf);
    } else if (m_fresh) {
        m_cur.setBlockFormat(bf);
        m_cur.setBlockCharFormat(cf);
    } else {
        m_cur.insertBlock(bf, cf);
    }
    m_fresh = false;
    merkeZeile();
}

void Builder::merkeZeile() {
    if (m_zeile < 0) return;
    if (m_doc->sourceLines.isEmpty() || m_doc->sourceLines.last().second < m_zeile)
        m_doc->sourceLines.append({m_cur.block().position(), m_zeile});
    m_zeile = -1;
}

void Builder::afterFrame(QTextFrame* f, qreal gap) {
    m_cur = f->lastCursorPosition();
    m_cur.movePosition(QTextCursor::NextBlock);
    m_fresh = true;
    m_afterFrame = true;
    m_gap = gap;
}

// Vor jedem Rahmen ein Abstandshalter: der untere Abstand des Blocks davor wirkt dann, direkt am Rahmen nicht.
void Builder::beforeFrame() {
    if (!m_fresh) {
        m_cur.insertBlock();
        m_fresh = true;
    }
    spacer(m_afterFrame ? m_gap : 1);
}

void Builder::setLastBottom(qreal px) {
    if (m_fresh) {
        if (m_afterFrame) m_gap = qMax(m_gap, px);
        return;
    }
    QTextBlockFormat bf = m_cur.blockFormat();
    if (bf.bottomMargin() >= px) return;
    bf.setBottomMargin(px);
    m_cur.setBlockFormat(bf);
}

// Kein Rand: ein Rahmen mit `border` > 0, der keine Tabelle ist, bringt die QML-Textflaeche beim Zeichnen zum
// Absturz (QQuickTextNodeEngine, Qt 6.11). Eingerueckt wird ueber einen AEUSSEREN Rahmen ohne Hintergrund - den
// eigenen Aussenabstand wuerde der Hintergrund mit uebermalen.
Builder::Box Builder::box(const Ctx& c, const QColor& bg, qreal pad) {
    beforeFrame();
    Box b;
    if (c.indent > 0) {
        QTextFrameFormat of;
        of.setBorder(0);
        of.setPadding(0);
        of.setMargin(0);
        of.setLeftMargin(c.indent * m_indentPx);
        b.aussen = m_cur.insertFrame(of);
        m_fresh = true;
        m_afterFrame = false;
        spacer(0);
    }
    QTextFrameFormat ff;
    ff.setBackground(bg);
    ff.setBorder(0);
    ff.setPadding(pad);
    ff.setMargin(0);
    b.innen = m_cur.insertFrame(ff);
    if (!b.aussen) b.aussen = b.innen;
    m_fresh = true;
    m_afterFrame = false;
    return b;
}

// Der Pflichtblock hinter einem inneren Rahmen stuende sonst in voller Zeilenhoehe am Ende des Kastens.
void Builder::closeBox(const Box& b, qreal gap) {
    if (m_fresh && m_afterFrame) spacer(0);
    if (b.aussen != b.innen) {
        afterFrame(b.innen, 0);
        spacer(0);
    }
    afterFrame(b.aussen, gap);
}

void Builder::inlines(const QList<Run>& runs, const QTextCharFormat& base) {
    for (const Run& r : runs) {
        if (r.kind == Run::Break) {
            m_cur.insertText(QString(QChar::LineSeparator), base);
            continue;
        }
        if (r.kind == Run::Image) {
            image(r, base);
            continue;
        }
        if (r.kind == Run::Math) {
            QTextCharFormat f = base;
            if (!r.href.isEmpty()) {
                f.setAnchor(true);
                f.setAnchorHref(r.href);
                f.setForeground(m_link);
            }
            formel(r.text, f, r.anzeige, false);
            continue;
        }
        QTextCharFormat f = base;
        if (r.flags & Bold) f.setFontWeight(QFont::Bold);
        if (r.flags & Italic) f.setFontItalic(true);
        if (r.flags & Strike) f.setFontStrikeOut(true);
        if (r.flags & Underline) f.setFontUnderline(true);
        if (r.flags & (Code | Kbd)) {
            f.setFontFixedPitch(true);
            QFont mono = m_st.mono;
            mono.setPixelSize(qMax(8, qRound(base.font().pixelSize() * 0.9)));
            f.setFont(mono, QTextCharFormat::FontPropertiesSpecifiedOnly);
            f.setFontWeight(r.flags & Bold ? QFont::Bold : QFont::Normal);
            f.setBackground(m_codeBg);
            if (!(r.flags & Kbd)) f.setForeground(m_codeFg);
            if (brauchtKeineFormung(r.text)) f.setFontStyleStrategy(QFont::PreferNoShaping);
        }
        if (r.flags & Sub) f.setVerticalAlignment(QTextCharFormat::AlignSubScript);
        if (r.flags & Sup) f.setVerticalAlignment(QTextCharFormat::AlignSuperScript);
        if (r.flags & Mark) f.setBackground(m_mark);
        if (r.flags & Balken) f.setBackground(m_link);
        if (r.flags & BalkenRest) f.setBackground(m_border);
        if (!r.href.isEmpty()) {
            f.setAnchor(true);
            f.setAnchorHref(r.href);
            f.setForeground(m_link);
            // Hochgestellt (Fussnote) laege der Strich auf der Grundlinie, unter nichts.
            f.setFontUnderline(!(r.flags & (Sup | Sub)));
        }
        m_cur.insertText(r.text, f);
    }
}

void Builder::image(const Run& r, const QTextCharFormat& base) {
    const QUrl url(r.src);
    QString pfad;
    if (url.isLocalFile()) pfad = url.toLocalFile();
    else if (url.scheme().isEmpty()) pfad = QDir(m_st.baseDir).filePath(QUrl::fromPercentEncoding(r.src.toUtf8()));

    QImage img;
    if (!pfad.isEmpty() && m_imageBytes < m_st.imageBudget) {
        QImageReader reader(pfad);
        reader.setAutoTransform(true);
        const QSize s = reader.size();
        if (s.isValid() && s.width() > m_st.maxImageWidth)
            reader.setScaledSize(s.scaled(m_st.maxImageWidth, s.height(), Qt::KeepAspectRatio));
        if (s.isValid() && qint64(s.width()) * s.height() <= 100'000'000) img = reader.read();
    }
    if (img.isNull() || m_imageBytes + img.sizeInBytes() > m_st.imageBudget) {
        // Nicht ladbar (fern, fehlt, zu gross): Alternativtext als Verweis auf die Quelle.
        QTextCharFormat f = base;
        f.setFontItalic(true);
        f.setForeground(m_link);
        f.setAnchor(true);
        f.setAnchorHref(r.src);
        m_cur.insertText(r.text.isEmpty() ? r.src : r.text, f);
        return;
    }
    m_imageBytes += img.sizeInBytes();
    const QString name = QStringLiteral("mg-img:%1").arg(m_imageNo++);
    m_doc->addResource(QTextDocument::ImageResource, QUrl(name), img);
    QTextImageFormat f;
    f.setName(name);
    f.setWidth(img.width());
    f.setHeight(img.height());
    f.setMaximumWidth(QTextLength(QTextLength::PercentageLength, 100));
    if (!r.href.isEmpty()) {
        f.setAnchor(true);
        f.setAnchorHref(r.href);
    }
    m_cur.insertImage(f);
}

void Builder::paragraph(const QString& text, const Ctx& c, QTextBlockFormat bf) {
    bf.setBottomMargin(c.tight ? m_px * 0.2 : m_px * 0.8);
    if (!bf.hasProperty(QTextFormat::ObjectIndex)) bf.setIndent(c.indent);
    const QTextCharFormat cf = charFormat(c);
    beginBlock(bf, cf);
    inlines(parseInlines(text, m_md.refs, m_md.footnotes), cf);
}

//  Sprungziel fuer `[text](#ziel)`: die Ansicht liest `kAnchorProperty`, der PDF-Schreiber nur `anchorNames` -
//  ohne sie zeigte ein Verweis im PDF auf ein Ziel, das es nicht gibt. Nur das erste Zeichen, ein Ziel je Name.
void sprungziel(const QTextBlock& block, const QString& name) {
    if (block.length() < 2) return;
    QTextCursor k(block);
    k.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
    QTextCharFormat f;
    f.setAnchor(true);
    f.setAnchorNames({name});
    k.mergeCharFormat(f);
}

void Builder::heading(const Block& b, const Ctx& c) {
    static constexpr qreal kScale[] = {2.0, 1.55, 1.28, 1.1, 1.0, 0.9};
    const int lvl = qBound(1, b.level, 6);
    const QList<Run> runs = parseInlines(b.text, m_md.refs, m_md.footnotes);

    QString slug = slugify(plainText(runs));
    const int n = m_slugs.value(slug, 0);
    m_slugs.insert(slug, n + 1);
    if (n > 0) slug += QLatin1Char('-') + QString::number(n);

    QTextBlockFormat bf;
    bf.setHeadingLevel(lvl);
    bf.setTopMargin(m_doc->isEmpty() ? 0 : m_px * (lvl <= 2 ? 1.5 : 1.15));
    bf.setBottomMargin(m_px * (lvl <= 2 ? 0.3 : 0.5));
    bf.setIndent(c.indent);
    bf.setProperty(kAnchorProperty, slug);
    QTextCharFormat cf = charFormat(c);
    QFont f = m_st.body;
    f.setPixelSize(qRound(m_px * kScale[lvl - 1]));
    f.setBold(true);
    cf.setFont(f);
    if (!c.muted) cf.setForeground(lvl == 6 ? m_muted : m_heading);
    beginBlock(bf, cf);
    if (c.indent == 0 && c.quoteDepth == 0)
        m_doc->headings.append({lvl, m_cur.block().position(), plainText(runs).simplified()});
    inlines(runs, cf);
    sprungziel(m_cur.block(), slug);
    if (lvl <= 2) {
        QTextBlockFormat knapp = m_cur.blockFormat();
        knapp.setBottomMargin(m_px * 0.25);
        m_cur.setBlockFormat(knapp);
        rule(c, m_px * 0.25, m_px * 0.7);
    }
}

// Eine Linie ist ein Rahmen von 1 px Hoehe mit Hintergrund. Qts Linien-Eigenschaft am Block zeichnet die
// QML-Textflaeche nicht.
void Builder::rule(const Ctx& c, qreal top, qreal bottom) {
    setLastBottom(top);
    beforeFrame();
    QTextFrameFormat ff;
    ff.setHeight(1);
    ff.setBackground(m_border);
    ff.setBorder(0);
    ff.setPadding(0);
    ff.setMargin(0);
    ff.setLeftMargin(c.indent * m_indentPx);
    QTextFrame* f = m_cur.insertFrame(ff);
    QTextCharFormat winzig;
    QFont klein = m_st.body;
    klein.setPixelSize(1);
    winzig.setFont(klein);
    QTextBlockFormat leer;
    leer.setLineHeight(1, QTextBlockFormat::FixedHeight);
    m_cur.setBlockFormat(leer);
    m_cur.setBlockCharFormat(winzig);
    afterFrame(f, bottom);
}

// Die Raender der Zeilen halten den Platz: runde Ecken, Kopfleiste und Kopier-Knopf kann die QML-Textflaeche nicht
// zeichnen, das tut die Oberflaeche dahinter. Der Abstandshalter davor traegt den oberen Rand, sonst fiele er mit
// dem unteren des Blocks davor zusammen.
void Builder::code(const Block& b, const Ctx& c) {
    if (b.info.section(QLatin1Char(' '), 0, 0, QString::SectionSkipEmpty).compare(u"math", Qt::CaseInsensitive) == 0
        && !b.text.trimmed().isEmpty()) {
        formelBlock(b.text, c);
        return;
    }
    if (b.info.section(QLatin1Char(' '), 0, 0, QString::SectionSkipEmpty).compare(u"mermaid", Qt::CaseInsensitive) == 0) {
        if (auto d = mmd::zerlege(b.text)) {
            diagramm(std::move(*d), c, b.text);
            return;
        }
    }
    beforeFrame();
    //  Ganze Pixel: ein Bruchteil setzte den Text zwischen die Pixelzeilen und schob die Folge je Kasten um 0,5 px.
    const qreal pad = qRound(m_px * 0.75);
    const LanguageDef& def = languageForId(languageForFence(b.info));
    QTextCharFormat plain;
    QFont mono = m_st.mono;
    mono.setPixelSize(qMax(8, qRound(m_px * 0.88)));
    plain.setFont(mono);
    plain.setForeground(m_text);
    QTextCharFormat tokFmt[int(Tok::Count)];
    QTextCharFormat tokSchlicht[int(Tok::Count)];
    for (int t = 0; t < int(Tok::Count); ++t) {
        tokFmt[t] = plain;
        tokFmt[t].setForeground(m_st.palette.colorFor(Tok(t)));
        if (Tok(t) == Tok::Heading) tokFmt[t].setFontWeight(QFont::Bold);
        tokSchlicht[t] = tokFmt[t];
        tokSchlicht[t].setFontStyleStrategy(QFont::PreferNoShaping);
    }
    QTextCharFormat plainSchlicht = plain;
    plainSchlicht.setFontStyleStrategy(QFont::PreferNoShaping);
    QTextBlockFormat bf;
    bf.setLeftMargin(c.indent * m_indentPx + pad);
    bf.setRightMargin(pad);
    int state = 0;
    SpanList spans;
    const QStringList lines = b.text.split(QLatin1Char('\n'));
    CodeBox kasten;
    kasten.padding = pad;
    kasten.language = b.info;
    //  Zeilen im selben Block: Qt laeuft bei jedem Neuzeichnen ueber alle Bloecke und haelt je Block ein Layout. Die
    //  Grenze haelt das Neuzeichnen langer Kaesten klein, denn Qt zeichnet nur ganze Bloecke.
    constexpr qsizetype kZeilenJeBlock = 64;
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString& line = lines[i];
        if (i % kZeilenJeBlock == 0) {
            QTextBlockFormat teil = bf;
            if (i == 0) teil.setTopMargin(kCodeHeader + pad);
            if (i + kZeilenJeBlock >= lines.size()) teil.setBottomMargin(pad);
            beginBlock(teil, plain);
            if (i == 0) kasten.first = m_cur.block();
        } else {
            m_cur.insertText(QString(QChar::LineSeparator), plainSchlicht);
        }
        const bool schlicht = brauchtKeineFormung(line);
        const QTextCharFormat& grund = schlicht ? plainSchlicht : plain;
        const QTextCharFormat* tok = schlicht ? tokSchlicht : tokFmt;
        spans.clear();
        state = def.kind == ScannerKind::PlainText ? 0 : scanLine(line, def, state, spans);
        qsizetype pos = 0;
        for (const Span& s : spans) {
            if (s.start < pos || s.start + s.length > line.size()) continue;
            if (s.start > pos) m_cur.insertText(line.mid(pos, s.start - pos), grund);
            m_cur.insertText(line.mid(s.start, s.length), tok[int(s.tok)]);
            pos = s.start + s.length;
        }
        if (pos < line.size()) m_cur.insertText(line.mid(pos), grund);
    }
    kasten.last = m_cur.block();
    m_doc->codeBoxes.append(std::move(kasten));
    //  Derselbe Zustand wie hinter einem Rahmen: der naechste Block kommt mit Abstandshalter, sein oberer Rand wirkt
    //  so nicht gegen den unteren der letzten Zeile.
    m_cur.insertBlock(QTextBlockFormat(), QTextCharFormat());
    m_fresh = true;
    m_afterFrame = true;
    m_gap = m_px * 0.8;
}

// Ein Pixel Platzhalter: Qt zeichnet Bilder im PDF selbst, dort soll es nichts zeigen; ohne Eintrag suchte Qt
// eine Datei dieses Namens.
const QImage& leerBild() {
    static const QImage leer = [] {
        QImage i(1, 1, QImage::Format_ARGB32_Premultiplied);
        i.fill(Qt::transparent);
        return i;
    }();
    return leer;
}

void Builder::formel(const QString& quelle, const QTextCharFormat& base, bool anzeige, bool block) {
    QFont schrift = m_st.body;
    const int px = base.font().pixelSize();
    schrift.setPixelSize(px > 0 ? px : int(m_px));
    tex::Formel f = tex::setze(quelle, schrift, anzeige, &m_formeln);
    if (f.breite <= 0 || f.oben + f.unten <= 0) {
        m_cur.insertText(quelle, base);
        return;
    }
    FormelBild fb;
    fb.farbe = base.hasProperty(QTextFormat::ForegroundBrush) ? base.foreground().color() : m_text;
    const QString name = kFormelSchema + QString::number(m_doc->formeln.size());
    m_doc->addResource(QTextDocument::ImageResource, QUrl(name), leerBild());
    QTextImageFormat bf;
    bf.setFont(schrift);
    if (base.isAnchor()) {
        bf.setAnchor(true);
        bf.setAnchorHref(base.anchorHref());
    }
    qreal oben = f.oben, unten = f.unten;
    if (block) {
        fb.oben = oben + unten;
        bf.setMaximumWidth(QTextLength(QTextLength::PercentageLength, 100));
    } else {
        //  Qt rechnet mit der ganzzahligen x-Hoehe der Schrift am Format (in einem Treiber nachgemessen).
        const qreal hx = QFontMetrics(schrift).xHeight() / 2.0;
        if (oben - unten >= hx) unten = oben - hx;
        else oben = unten + hx;
        fb.oben = oben;
        bf.setVerticalAlignment(QTextCharFormat::AlignMiddle);
    }
    fb.grundlinie = oben;
    fb.groesse = QSizeF(std::ceil(f.breite), oben + unten);
    bf.setName(name);
    bf.setWidth(fb.groesse.width());
    bf.setHeight(fb.groesse.height());
    fb.position = m_cur.position();
    fb.formel = std::move(f);
    m_cur.insertImage(bf);
    m_doc->formeln.append(std::move(fb));
}

void Builder::formelBlock(const QString& quelle, const Ctx& c) {
    QTextBlockFormat bf;
    bf.setAlignment(Qt::AlignHCenter);
    bf.setTopMargin(m_px * 0.3);
    bf.setBottomMargin(m_px * 0.8);
    bf.setIndent(c.indent);
    const QTextCharFormat cf = charFormat(c);
    beginBlock(bf, cf);
    formel(quelle, cf, true, true);
}

void Builder::diagramm(mmd::Diagramm d, const Ctx& c, const QString& quelle) {
    QFont schrift = m_st.body;
    schrift.setPixelSize(qMax(8, qRound(m_px * 0.875)));
    mmd::auslegen(d, schrift);
    const QString name = kDiagrammSchema + QString::number(m_doc->diagramme.size());
    m_doc->addResource(QTextDocument::ImageResource, QUrl(name), leerBild());
    QTextBlockFormat bf;
    bf.setAlignment(Qt::AlignHCenter);
    bf.setBottomMargin(m_px * 0.8);
    bf.setIndent(c.indent);
    beginBlock(bf, charFormat(c));
    QTextImageFormat f;
    f.setName(name);
    f.setWidth(std::ceil(d.groesse.width()));
    f.setHeight(std::ceil(d.groesse.height()));
    f.setMaximumWidth(QTextLength(QTextLength::PercentageLength, 100));
    m_cur.insertImage(f);
    const mmd::Farben& fa = m_doc->diagrammFarben;
    size_t schluessel = qHashMulti(0, quelle, schrift.toString(), m_doc->diagrammeGeschwungen);
    for (const QColor& farbe : {fa.text, fa.linie, fa.flaeche, fa.rahmen, fa.gruppe, fa.gruppenRahmen, fa.grund, fa.leise, fa.akzent})
        schluessel = qHashMulti(schluessel, farbe.rgba());
    m_doc->diagramme.append({m_cur.block(), std::move(d), schrift, schluessel});
}

// Das Zitat ist ein getoenter Kasten; den Balken am linken Rand zeichnet `MarkdownGrid` aus `quotes`, denn Qts Rahmen
// mit Rand stuerzen in der QML-Textflaeche ab.
void Builder::quote(const Block& b, const Ctx& c) {
    QString typ, titel, rest;
    const bool hinweis = !b.children.isEmpty() && b.children.first().kind == Block::Paragraph &&
                         calloutKopf(b.children.first().text, typ, titel, rest);
    // Durchscheinend: ein Code-Kasten der Oberflaeche liegt darunter und bliebe sonst verdeckt.
    QColor toenung = hinweis ? m_codeFg : m_st.palette.text;
    toenung.setAlphaF(float(hinweis ? 0.07 : 0.04 * (c.quoteDepth + 1)));
    const Box kasten = box(c, toenung, m_px * 0.9);
    m_doc->quotes.append({kasten.innen, hinweis});
    Ctx innen;
    innen.muted = true;
    innen.quoteDepth = c.quoteDepth + 1;
    if (hinweis) {
        calloutAnfang(typ, titel, rest, innen);
        blocks(b.children.mid(1), innen);
    } else {
        blocks(b.children, innen);
    }
    if (!m_fresh) {
        QTextBlockFormat letzter = m_cur.blockFormat();
        letzter.setBottomMargin(0);
        m_cur.setBlockFormat(letzter);
    }
    closeBox(kasten, m_px * 0.8);
}

//  Etikett in Kapitaelchen, darunter der Titel fett in eigener Zeile wie in der Quelle, dann der Rest des Absatzes.
void Builder::calloutAnfang(const QString& typ, const QString& titel, const QString& rest, const Ctx& c) {
    QTextBlockFormat bf;
    bf.setBottomMargin(m_px * 0.3);
    QTextCharFormat cf = m_cfText;
    QFont f = m_st.body;
    f.setPixelSize(qRound(m_px * 0.72));
    f.setBold(true);
    f.setCapitalization(QFont::AllUppercase);
    f.setLetterSpacing(QFont::AbsoluteSpacing, 1);
    cf.setFont(f);
    cf.setForeground(m_codeFg);
    beginBlock(bf, cf);
    m_cur.insertText(typ, cf);
    const QTextCharFormat grund = charFormat(c);
    if (!titel.isEmpty()) {
        QTextBlockFormat kopf;
        kopf.setBottomMargin(rest.isEmpty() ? m_px * 0.8 : m_px * 0.3);
        kopf.setIndent(c.indent);
        QTextCharFormat fett = m_cfText;
        fett.setFontWeight(QFont::Bold);
        beginBlock(kopf, fett);
        inlines(parseInlines(titel, m_md.refs, m_md.footnotes), fett);
    }
    if (rest.isEmpty()) return;
    QTextBlockFormat absatz;
    absatz.setBottomMargin(c.tight ? m_px * 0.2 : m_px * 0.8);
    absatz.setIndent(c.indent);
    beginBlock(absatz, grund);
    inlines(parseInlines(rest, m_md.refs, m_md.footnotes), grund);
}

void Builder::list(const Block& b, const Ctx& c) {
    QTextListFormat lf;
    if (b.ordered) {
        lf.setStyle(QTextListFormat::ListDecimal);
        lf.setStart(b.start);
    } else {
        static constexpr QTextListFormat::Style kStil[] = {
            QTextListFormat::ListDisc, QTextListFormat::ListCircle, QTextListFormat::ListSquare};
        lf.setStyle(kStil[c.indent % 3]);
    }
    lf.setIndent(c.indent + 1);
    QTextList* liste = nullptr;

    Ctx inner = c;
    inner.indent = c.indent + 1;
    inner.tight = b.tight;

    for (const Block& item : b.children) {
        if (aborted()) return;
        if (item.line >= 0) m_zeile = item.line;
        QTextBlockFormat bf;
        bf.setBottomMargin(b.tight ? m_px * 0.2 : m_px * 0.6);
        if (item.task >= 0)
            bf.setMarker(item.task ? QTextBlockFormat::MarkerType::Checked
                                   : QTextBlockFormat::MarkerType::Unchecked);
        const bool mitText = !item.children.isEmpty()
                          && (item.children.first().kind == Block::Paragraph
                              || item.children.first().kind == Block::Heading);
        if (mitText) paragraph(item.children.first().text, inner, bf);
        else beginBlock(bf, charFormat(inner));
        QTextBlockFormat eigen = m_cur.blockFormat();
        eigen.setBottomMargin(bf.bottomMargin());
        eigen.setIndent(0);
        m_cur.setBlockFormat(eigen);
        //  Zeichen und Nummer gedaempft; Qt (PDF) und die eigene Zeichnung lesen beide das Zeichenformat des Blocks.
        QTextCharFormat marke = m_cur.blockCharFormat();
        marke.setForeground(m_muted);
        m_cur.setBlockCharFormat(marke);
        if (!liste) liste = m_cur.createList(lf);
        else liste->add(m_cur.block());

        const QList<Block> rest = mitText ? item.children.mid(1) : item.children;
        blocks(rest, inner);
    }
    if (c.indent == 0) setLastBottom(m_px * 0.8);
}

void Builder::table(const Block& b, const Ctx& c) {
    const int rows = int(b.rows.size());
    const int cols = int(b.aligns.size());
    if (rows == 0 || cols == 0) return;
    QTextTableFormat tf;
    // Ohne zusammenfallende Raender, dafuer Zellabstand -1: dieselbe Einzellinie, aber Qt spart die Randberechnung
    // je Zelle (gemessen an 527 Tabellenzeilen: Layout 187 -> 90 ms, erstes Bild 87 -> 70 ms).
    tf.setBorderCollapse(false);
    tf.setBorder(kTableLine);
    tf.setBorderBrush(m_border);
    //  Der Rand bleibt im Layout; ohne Stil malt ihn nur Qts Textflaeche nicht mehr.
    tf.setBorderStyle(m_st.qtTableLines ? QTextFrameFormat::BorderStyle_Solid : QTextFrameFormat::BorderStyle_None);
    tf.setCellSpacing(-1);
    //  Schlank im PDF: Qt zeichnet Zellraender je Seite nur zusammenfallend, dort traegt jede Zelle ihre Unterkante.
    const bool zellRaender = m_st.qtTableLines && !m_st.fullTables;
    if (zellRaender) {
        tf.setBorderCollapse(true);
        tf.setBorder(0);
    }
    tf.setCellPadding(m_px * 0.4);
    tf.setHeaderRowCount(1);
    tf.setMargin(0);
    tf.setLeftMargin(c.indent * m_indentPx);
    beforeFrame();
    QTextTable* t = m_cur.insertTable(rows, cols, tf);
    m_doc->tables.append(t);
    m_doc->tableLine = m_border;

    Ctx inner = c;
    inner.indent = 0;
    for (int r = 0; r < rows; ++r) {
        if (aborted()) break;
        for (int col = 0; col < cols; ++col) {
            // Keine Zellhintergruende: die QML-Textflaeche malt sie nur hinter die Buchstaben.
            m_cur = t->cellAt(r, col).firstCursorPosition();
            if (col == 0 && b.line >= 0) {
                m_zeile = r == 0 ? b.line : b.line + r + 1;
                merkeZeile();
            }
            QTextBlockFormat bf;
            switch (b.aligns[col]) {
            case Align::Center: bf.setAlignment(Qt::AlignHCenter); break;
            case Align::Right:  bf.setAlignment(Qt::AlignRight); break;
            default:            bf.setAlignment(Qt::AlignLeft); break;
            }
            QTextCharFormat cf = r > 0 || m_st.fullTables ? charFormat(inner) : kapitaelchen();
            if (r == 0 && m_st.fullTables) cf.setFontWeight(QFont::Bold);
            if (m_st.qtTableLines && (zellRaender || (r == 0 && m_st.fullTables))) {
                QTextTableCell zelle = t->cellAt(r, col);
                QTextTableCellFormat zf = zelle.format().toTableCellFormat();
                if (zellRaender) {
                    zf.setBottomBorder(kTableLine);
                    zf.setBottomBorderStyle(QTextFrameFormat::BorderStyle_Solid);
                    zf.setBottomBorderBrush(r == 0 ? m_doc->tableHead : m_border);
                    for (auto s : {&QTextTableCellFormat::setTopBorder, &QTextTableCellFormat::setLeftBorder,
                                   &QTextTableCellFormat::setRightBorder})
                        (zf.*s)(0);
                } else {
                    zf.setBackground(m_doc->tableHead);
                }
                zelle.setFormat(zf);
            }
            m_cur.setBlockFormat(bf);
            //  Kein Blockzeichenformat: es landete in der Zellmarke, und Qt kopiert die bei jeder Lagefrage einer Zelle,
            //  beim Rollen fuer jede Zelle oberhalb des Sichtfensters. Leere Zellen nehmen die Grundschrift, gleich hoch.
            inlines(parseInlines(b.rows[r][col], m_md.refs, m_md.footnotes), cf);
        }
    }
    afterFrame(t, m_px * 0.9);
}

// Die Summary steht in einem eigenen Rahmen: Blockhintergruende malt die QML-Textflaeche nur hinter den Text.
void Builder::details(const Block& b, const Ctx& c) {
    const bool offen = b.open != m_st.flipped.contains(b.id);
    const QString href = QString(kDetailsScheme) + QString::number(b.id);
    const Box kasten = box(c, m_codeBg, m_px * 0.35);
    QTextCharFormat cf = charFormat(c);
    beginBlock(QTextBlockFormat(), cf);
    QTextCharFormat lf = cf;
    lf.setFontWeight(QFont::Bold);
    lf.setAnchor(true);
    lf.setAnchorHref(href);
    lf.setForeground(m_link);
    QList<Run> runs = parseInlines(b.text.isEmpty() ? QStringLiteral("Details") : b.text, m_md.refs,
                                   m_md.footnotes);
    for (Run& r : runs) r.href = href;
    inlines(runs, lf);
    QTextCharFormat hint = cf;
    hint.setForeground(m_muted);
    hint.setAnchor(true);
    hint.setAnchorHref(href);
    m_cur.insertText(QStringLiteral("   ") + (offen ? m_st.hideLabel : m_st.showLabel), hint);
    closeBox(kasten, offen ? m_px * 0.5 : m_px * 0.8);
    if (offen) blocks(b.children, c);
}

// Die Frontmatter als Zeilen Schluessel/Wert buendig mit dem Text, darunter eine Linie; eine Tabelle ohne Linien,
// Listen und einzelne Woerter werden zu Etiketten.
void Builder::frontMatter(const Block& b) {
    QTextTableFormat tf;
    tf.setBorder(0);
    tf.setCellSpacing(0);
    tf.setCellPadding(m_px * 0.2);
    tf.setMargin(0);
    beforeFrame();
    QTextTable* t = m_cur.insertTable(int(b.pairs.size()), 2, tf);

    const QTextCharFormat schluessel = kapitaelchen();
    QTextCharFormat wert;
    QFont normal = m_st.body;
    normal.setPixelSize(qMax(8, qRound(m_px * 0.9)));
    wert.setFont(normal);
    wert.setForeground(m_text);
    QTextCharFormat etikett = wert;
    etikett.setBackground(mix(m_st.palette.background, m_st.palette.text, 0.11));
    QTextCharFormat luecke = wert;

    for (int r = 0; r < b.pairs.size(); ++r) {
        // Mittig: der kleinere Schluessel saesse sonst hoeher als der Wert daneben.
        for (int col = 0; col < 2; ++col) {
            QTextTableCell zelle = t->cellAt(r, col);
            QTextTableCellFormat zf = zelle.format().toTableCellFormat();
            zf.setVerticalAlignment(QTextCharFormat::AlignMiddle);
            if (col == 0) {
                zf.setLeftPadding(0);
                zf.setRightPadding(m_px * 1.2);
            }
            zelle.setFormat(zf);
        }
        QTextCursor kc = t->cellAt(r, 0).firstCursorPosition();
        kc.insertText(b.pairs[r].first, schluessel);

        QTextCursor vc = t->cellAt(r, 1).firstCursorPosition();
        const QString v = b.pairs[r].second.trimmed();
        QStringList teile;
        if (v.size() >= 2 && v.front() == u'[' && v.back() == u']') {
            for (const QString& x : v.mid(1, v.size() - 2).split(u',', Qt::SkipEmptyParts))
                if (!x.trimmed().isEmpty()) teile << x.trimmed();
        } else if (!v.isEmpty() && !v.contains(u' ') && v.size() <= 32) {
            teile << v;
        }
        if (teile.isEmpty()) {
            vc.insertText(v, wert);
            continue;
        }
        // Schmale Leerzeichen innen geben dem Etikett Luft; Qt malt den Zeichenhintergrund nur hinter die Zeichen.
        for (int i = 0; i < teile.size(); ++i) {
            if (i) vc.insertText(QStringLiteral("  "), luecke);
            vc.insertText(QString(QChar(0x2009)) + teile[i] + QChar(0x2009), etikett);
        }
    }
    afterFrame(t, m_px * 0.7);
    rule(Ctx{}, m_px * 0.7, m_px * 1.4);
}

void Builder::footnotes() {
    if (m_md.footnotes.isEmpty()) return;
    rule(Ctx{}, m_px * 0.6, m_px * 0.6);
    QTextListFormat lf;
    lf.setStyle(QTextListFormat::ListDecimal);
    lf.setIndent(1);
    QTextList* liste = nullptr;
    Ctx c;
    c.muted = true;
    c.tight = true;
    for (const Footnote& fn : m_md.footnotes) {
        QTextBlockFormat bf;
        bf.setProperty(kAnchorProperty, QStringLiteral("fn-") + fn.label);
        paragraph(fn.text, c, bf);
        sprungziel(m_cur.block(), QStringLiteral("fn-") + fn.label);
        QTextBlockFormat eigen = m_cur.blockFormat();
        eigen.setIndent(0);
        m_cur.setBlockFormat(eigen);
        if (!liste) liste = m_cur.createList(lf);
        else liste->add(m_cur.block());
    }
}

void Builder::blocks(const QList<Block>& bl, const Ctx& c) {
    for (const Block& b : bl) {
        if (aborted()) return;
        if (b.line >= 0) m_zeile = b.line;
        switch (b.kind) {
        case Block::Paragraph:   paragraph(b.text, c, QTextBlockFormat()); break;
        case Block::Heading:     heading(b, c); break;
        case Block::Code:        code(b, c); break;
        case Block::Quote:       quote(b, c); break;
        case Block::List:        list(b, c); break;
        case Block::Item:        blocks(b.children, c); break;
        case Block::Table:       table(b, c); break;
        case Block::Rule:        rule(c, m_px * 0.6, m_px * 1.2); break;
        case Block::Details:     details(b, c); break;
        case Block::FrontMatter: frontMatter(b); break;
        case Block::Term: {
            //  Begriff fett mit Luft darueber, seine Definitionen eng und eingerueckt darunter.
            QTextBlockFormat bf;
            bf.setTopMargin(m_px * 0.5);
            bf.setBottomMargin(m_px * 0.15);
            bf.setIndent(c.indent);
            QTextCharFormat cf = charFormat(c);
            cf.setFontWeight(QFont::Bold);
            beginBlock(bf, cf);
            inlines(parseInlines(b.text, m_md.refs, m_md.footnotes), cf);
            break;
        }
        case Block::Definition: {
            QTextBlockFormat bf;
            bf.setLeftMargin(m_px * 1.6);
            Ctx eng = c;
            eng.tight = true;
            paragraph(b.text, eng, bf);
            break;
        }
        }
    }
}

void Builder::run() {
    QTextFrameFormat root = m_doc->rootFrame()->frameFormat();
    root.setMargin(0);
    m_doc->rootFrame()->setFrameFormat(root);
    m_doc->setDocumentMargin(0);
    m_doc->setIndentWidth(m_indentPx);
    m_doc->setDefaultFont(m_st.body);
    // Ein Bearbeitungsblock um den ganzen Aufbau: sonst berechnet jedes `insertText` die Cursorspalte neu und
    // zerlegt dafuer den wachsenden Absatz jedes Mal ganz (gemessen: 580-KB-Datei 869 -> 30 ms).
    QTextCursor klammer(m_doc);
    klammer.beginEditBlock();
    blocks(m_md.blocks, Ctx{});
    footnotes();
    m_doc->text = m_text;
    m_doc->background = m_st.palette.background;
    if (!m_st.qtTableLines) farbbereiche();
    klammer.endEditBlock();
}

//  Die Ansicht zeichnet den Text selbst, und Qts Textknoten kennt Farben nur aus den Zusatzformaten der Zeilen. Gesetzt
//  vor dem Auslegen: danach liefe jede Zeile neu. Text in der Grundfarbe bekommt keinen Bereich.
void Builder::farbbereiche() {
    QHash<quint64, QTextCharFormat> geteilt;   // ein Format je Farbpaar, damit alle Bereiche dieselben Daten teilen
    QList<QTextLayout::FormatRange> r;
    for (QTextBlock b = m_doc->begin(); b.isValid(); b = b.next()) {
        r.clear();
        for (auto it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment frag = it.fragment();
            const QTextCharFormat cf = frag.charFormat();
            QRgb vorne = cf.hasProperty(QTextFormat::ForegroundBrush) ? cf.foreground().color().rgba()
                                                                           : m_text.rgba();
            const QRgb hinten = cf.hasProperty(QTextFormat::BackgroundBrush) ? cf.background().color().rgba() : 0;
            const auto lage = cf.verticalAlignment();
            //  Hoch- und Tiefgestelltes verschiebt die Ansicht selbst; an der Grundlinie bleibt es unsichtbar.
            if (lage == QTextCharFormat::AlignSuperScript || lage == QTextCharFormat::AlignSubScript) vorne = 0;
            if (vorne == m_text.rgba() && qAlpha(hinten) == 0) continue;
            const quint64 key = (quint64(vorne) << 32) | hinten;
            auto f = geteilt.find(key);
            if (f == geteilt.end()) {
                QTextCharFormat neu;
                neu.setForeground(QColor::fromRgba(vorne));
                if (qAlpha(hinten) && m_st.eigeneToenung) neu.setProperty(kHintergrund, uint(hinten));
                else if (qAlpha(hinten)) neu.setBackground(QColor::fromRgba(hinten));
                f = geteilt.insert(key, neu);
            }
            const int start = frag.position() - b.position();
            if (!r.isEmpty() && r.last().start + r.last().length == start && r.last().format == *f)
                r.last().length += frag.length();
            else
                r.append({start, frag.length(), *f});
        }
        if (!r.isEmpty()) b.layout()->setFormats(r);
    }
}

}  // namespace

QString languageForFence(const QString& info) {
    const QString w = info.toLower();
    if (w.isEmpty() || w == u"text" || w == u"txt" || w == u"plain" || w == u"plaintext" || w == u"output")
        return {};
    static const QHash<QString, QString> alias = {
        {QStringLiteral("c"), QStringLiteral("cpp")},       {QStringLiteral("c++"), QStringLiteral("cpp")},
        {QStringLiteral("h"), QStringLiteral("cpp")},       {QStringLiteral("nasm"), QStringLiteral("asm")},
        {QStringLiteral("gas"), QStringLiteral("asm")},     {QStringLiteral("x86asm"), QStringLiteral("asm")},
        {QStringLiteral("assembly"), QStringLiteral("asm")}, {QStringLiteral("sh"), QStringLiteral("shell")},
        {QStringLiteral("bash"), QStringLiteral("shell")},  {QStringLiteral("zsh"), QStringLiteral("shell")},
        {QStringLiteral("console"), QStringLiteral("shell")}, {QStringLiteral("make"), QStringLiteral("shell")},
        {QStringLiteral("makefile"), QStringLiteral("shell")}, {QStringLiteral("py"), QStringLiteral("python")},
        {QStringLiteral("javascript"), QStringLiteral("js")}, {QStringLiteral("typescript"), QStringLiteral("js")},
        {QStringLiteral("ts"), QStringLiteral("js")},       {QStringLiteral("html"), QStringLiteral("xml")},
        {QStringLiteral("md"), QStringLiteral("markdown")}, {QStringLiteral("yml"), QStringLiteral("yaml")},
        {QStringLiteral("rs"), QStringLiteral("rust")},     {QStringLiteral("cs"), QStringLiteral("csharp")},
    };
    const QString id = alias.value(w, w);
    if (languageForId(id).kind != ScannerKind::PlainText) return id;
    const LanguageDef& perEndung = languageForPath(QStringLiteral("x.") + w);
    return perEndung.kind != ScannerKind::PlainText ? QString(perEndung.id) : QString();
}

const FormelBild* formelZu(const RenderedDocument& doc, const QString& name) {
    if (!name.startsWith(kFormelSchema)) return nullptr;
    bool ok = false;
    const int i = QStringView(name).mid(kFormelSchema.size()).toInt(&ok);
    return ok && i >= 0 && i < doc.formeln.size() ? &doc.formeln[i] : nullptr;
}

QRectF formelLage(const RenderedDocument& doc, const FormelBild& f) {
    const QTextBlock b = doc.findBlock(f.position);
    const QTextLayout* tl = b.isValid() ? b.layout() : nullptr;
    if (!tl || tl->lineCount() == 0 || f.groesse.isEmpty()) return {};
    const int rel = f.position - b.position();
    const QTextLine z = tl->lineForTextPosition(rel);
    if (!z.isValid()) return {};
    const qreal a = z.cursorToX(rel), e = z.cursorToX(rel + 1);
    const qreal s = std::abs(e - a) / f.groesse.width();
    const QPointF pos = doc.documentLayout()->blockBoundingRect(b).topLeft();
    return {pos.x() + std::min(a, e), pos.y() + z.y() + z.ascent() - f.oben * s, f.groesse.width() * s,
            f.groesse.height() * s};
}

void maleFormel(QPainter& p, const FormelBild& f, const QRectF& ziel) {
    if (ziel.isEmpty() || f.groesse.isEmpty()) return;
    p.save();
    p.translate(ziel.topLeft());
    const qreal s = ziel.width() / f.groesse.width();
    p.scale(s, s);
    tex::male(p, f.formel, QPointF(0, f.grundlinie), f.farbe);
    p.restore();
}

QImage formelBild(const FormelBild& f, qreal massstab) {
    const QSize px(qMax(1, qCeil(f.groesse.width() * massstab - 0.01)), qMax(1, qCeil(f.groesse.height() * massstab - 0.01)));
    QImage img(px, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.scale(massstab, massstab);
    tex::male(p, f.formel, QPointF(0, f.grundlinie), f.farbe);
    return img;
}

const DiagrammBild* diagrammZu(const RenderedDocument& doc, const QString& name) {
    if (!name.startsWith(kDiagrammSchema)) return nullptr;
    bool ok = false;
    const int i = QStringView(name).mid(kDiagrammSchema.size()).toInt(&ok);
    return ok && i >= 0 && i < doc.diagramme.size() ? &doc.diagramme[i] : nullptr;
}

// Wie Qts Bildzeichen: die Breite steht in der Zeile (bei schmalem Text verkleinert), die Hoehe folgt dem Verhaeltnis.
QRectF diagrammLage(const RenderedDocument& doc, const DiagrammBild& d) {
    const QTextLayout* tl = d.block.layout();
    if (!tl || tl->lineCount() == 0 || d.diagramm.groesse.isEmpty()) return {};
    const QTextLine z = tl->lineForTextPosition(0);
    if (!z.isValid()) return {};
    const qreal a = z.cursorToX(0), e = z.cursorToX(1);
    const qreal w = std::abs(e - a);
    const QTextImageFormat f = d.block.begin().fragment().charFormat().toImageFormat();
    const qreal h = f.isValid() && f.width() > 0 ? f.height() * w / f.width()
                                                  : std::ceil(d.diagramm.groesse.height()) * w
                                                        / std::ceil(d.diagramm.groesse.width());
    const QPointF pos = doc.documentLayout()->blockBoundingRect(d.block).topLeft();
    return {pos.x() + std::min(a, e), pos.y() + z.y() + z.ascent() - h, w, h};
}

QRectF diagrammKasten(const DiagrammBild& d, const QRectF& zeile, qreal zeilenBreite, qreal zoom, qreal raum) {
    if (zoom <= kDiagrammGezoomt) return zeile;
    const QTextBlockFormat bf = d.block.blockFormat();
    const bool frei = bf.indent() == 0 && bf.leftMargin() == 0 && bf.rightMargin() == 0 && !d.block.textList()
                      && d.block.document()->frameAt(d.block.position()) == d.block.document()->rootFrame();
    //  In Viererschritten: auch bei 1,25 oder 1,75 bleiben Kante und Breite auf ganzen Geraetepixeln.
    const qreal rand = 4 * std::floor(((frei ? std::max(zeilenBreite, raum) : zeilenBreite) - zeile.width()) / 8);
    return rand > 0 ? zeile.adjusted(-rand, 0, rand, 0) : zeile;
}

qreal diagrammGrund(const QTextImageFormat& f, qreal kastenBreite) {
    return f.width() > 0 ? f.property(kDiagrammGrund).toReal() * kastenBreite / f.width() : 0;
}

void maleDiagramm(QPainter& p, const RenderedDocument& doc, const DiagrammBild& d, const QRectF& ziel,
                  const DiagrammSicht* sicht, qreal grund) {
    maleDiagramm(p, doc.diagrammFarben, doc.diagrammeGeschwungen, d, ziel, sicht, grund);
}

void maleDiagramm(QPainter& p, const mmd::Farben& farben, bool geschwungen, const DiagrammBild& d, const QRectF& ziel,
                  const DiagrammSicht* sicht, qreal grund) {
    p.save();
    p.translate(ziel.topLeft());
    if (sicht) {
        DiagrammSicht s = *sicht;
        const qreal m = diagrammBegrenzen(d, ziel.size(), grund, s);
        p.translate(ziel.width() / 2, ziel.height() / 2);
        p.scale(m, m);
        p.translate(-s.mitte);
    } else {
        p.scale(ziel.width() / std::ceil(d.diagramm.groesse.width()),
                ziel.height() / std::ceil(d.diagramm.groesse.height()));
    }
    mmd::male(p, d.diagramm, d.schrift, farben, geschwungen);
    p.restore();
}

qreal diagrammBegrenzen(const DiagrammBild& d, QSizeF kasten, qreal grund, DiagrammSicht& s) {
    const qreal gw = std::ceil(d.diagramm.groesse.width()), gh = std::ceil(d.diagramm.groesse.height());
    if (kasten.isEmpty() || gw <= 0 || gh <= 0 || grund <= 0) return 1;
    const qreal ganz = std::min(kasten.width() / gw, kasten.height() / gh);
    std::vector<qreal> breiten;
    breiten.reserve(d.diagramm.knoten.size());
    for (const mmd::Knoten& k : d.diagramm.knoten) breiten.push_back(k.rect.width());
    qreal mittel = gw;
    if (!breiten.empty()) {
        std::nth_element(breiten.begin(), breiten.begin() + breiten.size() / 2, breiten.end());
        mittel = breiten[breiten.size() / 2];
    }
    //  Ein Viertel Abstand je Knoten: drei Knoten samt Kanten fuellen dann die Breite; die Grenze liegt beim Doppelten.
    const qreal nah = kasten.width() / (3 * 1.25 * std::max<qreal>(1, mittel));
    const qreal lo = std::min(grund, ganz), hi = 2 * std::max({grund, nah, qreal(1)});
    s.zoom = std::clamp(s.zoom, lo / grund, hi / grund);
    const qreal m = grund * s.zoom;
    const auto achse = [](qreal mitte, qreal sicht, qreal g) {
        if (sicht >= g) return g / 2;
        return std::clamp(mitte < 0 ? sicht / 2 : mitte, sicht / 2, g - sicht / 2);
    };
    s.mitte = {achse(s.mitte.x(), kasten.width() * s.anteil / m, gw), achse(s.mitte.y(), kasten.height() / m, gh)};
    return m;
}

bool diagrammUeberstehend(const DiagrammBild& d, QSizeF kasten, qreal grund, const DiagrammSicht& s) {
    DiagrammSicht k = s;
    const qreal m = diagrammBegrenzen(d, kasten, grund, k);
    return std::ceil(d.diagramm.groesse.width()) * m > kasten.width() * s.anteil + 0.5
           || std::ceil(d.diagramm.groesse.height()) * m > kasten.height() + 0.5;
}

qreal diagrammHoehe(const DiagrammBild& d, qreal grund, qreal zoom) {
    const qreal basis = std::max<qreal>(1, std::round(std::ceil(d.diagramm.groesse.height()) * grund));
    return std::clamp(std::round(basis * zoom), basis, std::max(basis, kMaxDiagrammHoehe));
}

RenderedDocument* buildDocument(const Document& doc, const RenderStyle& style, const std::atomic<bool>* abort) {
    auto* d = new RenderedDocument;
    d->setUndoRedoEnabled(false);
    Builder(d, doc, style, abort).run();
    //  Ein einzelnes H1 ist der Titel, kein Abschnitt: im Verzeichnis rueckte es sonst alles andere ein.
    QList<Ueberschrift>& h = d->headings;
    const auto istH1 = [](const Ueberschrift& u) { return u.level == 1; };
    if (std::count_if(h.cbegin(), h.cend(), istH1) == 1) {
        d->title = std::find_if(h.cbegin(), h.cend(), istH1)->text;
        h.removeIf(istH1);
    }
    return d;
}

// Dieselbe Regel wie die TextEdit: das erste starke Zeichen des Dokuments, ohne eines die Eingaberichtung.
Qt::LayoutDirection inhaltsRichtung(const QTextDocument& doc, Qt::LayoutDirection ohneRichtung) {
    for (QTextBlock b = doc.begin(); b.isValid(); b = b.next()) {
        for (const QChar c : b.text()) {
            const QChar::Direction r = c.direction();
            if (r == QChar::DirL) return Qt::LeftToRight;
            if (r == QChar::DirR || r == QChar::DirAL || r == QChar::DirAN) return Qt::RightToLeft;
        }
    }
    return ohneRichtung;
}

DiagrammMass diagrammMass(const RenderedDocument& doc, const DiagrammBild& d, qreal breite, qreal hoehe, qreal zoom) {
    const QTextBlockFormat bf = d.block.blockFormat();
    const qreal frei = breite - bf.leftMargin() - bf.rightMargin() - bf.indent() * doc.indentWidth();
    const qreal gw = std::ceil(d.diagramm.groesse.width()), gh = std::ceil(d.diagramm.groesse.height());
    DiagrammMass m;
    m.breite = std::max<qreal>(1, std::min(gw, std::floor(frei)));
    if (hoehe > 0 && gh * m.breite / gw > hoehe) m.breite = std::max<qreal>(1, std::floor(gw * hoehe / gh));
    //  Lange LR-Ketten schrumpften sonst zu unlesbaren Streifen; der Kasten zeigt dann einen Ausschnitt.
    m.grund = hoehe > 0 ? m.breite / gw : std::max(m.breite / gw, kMinDiagramm);
    //  Ganze Pixel: Bild und Zeile gleich hoch, die Ansicht kopiert es dann ohne Skalieren.
    m.hoehe = hoehe > 0 ? std::max<qreal>(1, std::round(gh * m.grund)) : diagrammHoehe(d, m.grund, zoom);
    return m;
}

void diagrammeEinpassen(RenderedDocument& doc, qreal breite, qreal hoehe, const QHash<int, qreal>* zoom, int nur) {
    for (int i = nur < 0 ? 0 : nur; i < (nur < 0 ? doc.diagramme.size() : std::min<int>(nur + 1, doc.diagramme.size()));
         ++i) {
        const DiagrammBild& d = doc.diagramme[i];
        const DiagrammMass m = diagrammMass(doc, d, breite, hoehe, zoom ? zoom->value(i, 1) : 1);
        QTextCursor c(d.block);
        c.setPosition(d.block.position() + 1, QTextCursor::KeepAnchor);
        QTextImageFormat f = c.charFormat().toImageFormat();
        if (!f.isValid()
            || (f.width() == m.breite && f.height() == m.hoehe && f.property(kDiagrammGrund).toReal() == m.grund))
            continue;
        f.setWidth(m.breite);
        f.setHeight(m.hoehe);
        f.setProperty(kDiagrammGrund, m.grund);
        c.setCharFormat(f);
    }
}

void layoutDocument(QTextDocument& doc, const LayoutVorgabe& vorgabe, const std::atomic<bool>* abort) {
    if (vorgabe.width <= 0) return;
    if (auto* rd = dynamic_cast<RenderedDocument*>(&doc)) diagrammeEinpassen(*rd, vorgabe.width, 0, &vorgabe.diagrammZoom);
    QTextOption opt = vorgabe.option;
    opt.setTextDirection(inhaltsRichtung(doc, vorgabe.ohneRichtung));
    doc.setDefaultTextOption(opt);
    doc.setTextWidth(vorgabe.width);
    layoutAbschliessen(doc, abort);
}

void layoutAbschliessen(QTextDocument& doc, const std::atomic<bool>* abort) {
    QAbstractTextDocumentLayout* lay = doc.documentLayout();
    //  In Stuecken statt `documentSize` auf einmal: Qt legt nur bis zum gefragten Block aus, so bleibt ein Abbruch moeglich.
    constexpr int kBloeckeJeSchritt = 256;
    int n = 0;
    for (QTextBlock b = doc.begin(); b.isValid(); b = b.next()) {
        if (++n % kBloeckeJeSchritt != 0) continue;
        if (abort && abort->load(std::memory_order_relaxed)) return;
        lay->blockBoundingRect(b);
    }
    lay->documentSize();
    //  Jede Zeile haelt die zuletzt benutzte Schrift. Die des Arbeitsfadens haengt an dessen FreeType-Bibliothek und stirbt
    //  mit ihm: das naechste Formen im GUI-Faden stuerzte ab. `setFont` leert nur diesen Griff, das Layout bleibt.
    for (QTextBlock b = doc.begin(); b.isValid(); b = b.next()) {
        QTextLayout* tl = b.layout();
        tl->setFont(tl->font());
    }
}

//  Qt sucht Rueckfallschriften je Faden neu (bis 35 ms je Zeichen): im Arbeitsfaden sammeln, im GUI-Faden vorwaermen.
QList<std::pair<QFont, QString>> rueckfallZeichen(const QTextDocument& doc) {
    struct Schrift {
        QFont font;
        QRawFont roh;
        QHash<char32_t, bool> fehlt;
        QString zeichen;
    };
    std::vector<Schrift> schriften;
    const QFont grund = doc.defaultFont();
    const auto eintrag = [&](const QFont& f) -> Schrift& {
        for (Schrift& s : schriften)
            if (s.font == f) return s;
        schriften.push_back({f, QRawFont::fromFont(f), {}, {}});
        return schriften.back();
    };
    for (QTextBlock b = doc.begin(); b.isValid(); b = b.next()) {
        const QString t = b.text();
        const auto* p = reinterpret_cast<const char16_t*>(t.constData());
        if (std::all_of(p, p + t.size(), [](char16_t c) { return c < 0x80; })) continue;
        const QList<QTextLayout::FormatRange> formate = b.layout() ? b.layout()->formats() : QList<QTextLayout::FormatRange>();
        const int start = b.position();
        for (auto it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment fr = it.fragment();
            const QFont basis = fr.charFormat().font().resolve(grund);
            const qsizetype ab = fr.position() - start, ende = ab + fr.length();
            for (qsizetype i = ab; i < ende && i < t.size(); ++i) {
                char32_t c = t.at(i).unicode();
                const qsizetype von = i;
                if (QChar::isHighSurrogate(c) && i + 1 < t.size() && t.at(i + 1).isLowSurrogate())
                    c = QChar::surrogateToUcs4(char16_t(c), t.at(++i).unicode());
                if (c < 0x80) continue;
                QFont f = basis;
                for (const QTextLayout::FormatRange& r : formate)
                    if (von >= r.start && von < r.start + r.length) f = r.format.font().resolve(basis);
                Schrift& s = eintrag(f);
                auto fehlt = s.fehlt.constFind(c);
                if (fehlt != s.fehlt.cend()) continue;
                const bool ohne = !s.roh.supportsCharacter(c);
                s.fehlt.insert(c, ohne);
                if (ohne) s.zeichen += QString::fromUcs4(&c, 1);
            }
        }
    }
    QList<std::pair<QFont, QString>> aus;
    for (Schrift& s : schriften)
        if (!s.zeichen.isEmpty()) aus.append({s.font, std::move(s.zeichen)});
    return aus;
}

bool rueckfallWaermen(QList<std::pair<QFont, QString>>& vorrat, int ms) {
    QElapsedTimer uhr;
    uhr.start();
    while (!vorrat.isEmpty() && uhr.elapsed() < ms) {
        auto& [schrift, zeichen] = vorrat.first();
        const qsizetype n = zeichen.size() > 1 && zeichen.at(0).isHighSurrogate() ? 2 : 1;
        QTextLayout l(zeichen.left(n), schrift);
        l.beginLayout();
        l.createLine();
        l.endLayout();
        zeichen.remove(0, n);
        if (zeichen.isEmpty()) vorrat.removeFirst();
    }
    return !vorrat.isEmpty();
}

int sourceLineAt(const RenderedDocument& doc, int position) {
    const auto& z = doc.sourceLines;
    auto it = std::upper_bound(z.cbegin(), z.cend(), position,
                               [](int p, const QPair<int, int>& e) { return p < e.first; });
    return it == z.cbegin() ? (z.isEmpty() ? -1 : z.first().second) : std::prev(it)->second;
}

QRectF kaestchenLage(const QTextBlock& b, const QTextLayout* tl, QPointF pos) {
    const QFontMetricsF fm(b.charFormat().font().resolve(b.document()->defaultFont()));
    const qreal seite = std::round(fm.ascent() * 0.8);
    const QTextLine erste = tl->lineAt(0);
    const qreal abstand = fm.horizontalAdvance(QLatin1Char(' '));
    const qreal x = b.textDirection() == Qt::RightToLeft ? erste.x() + erste.width() + abstand
                                                        : erste.x() - abstand - seite;
    const qreal y = erste.y() + erste.ascent() - fm.capHeight() / 2 - seite / 2;
    return QRectF(std::round(pos.x() + x), std::round(pos.y() + y), seite, seite);
}

void maleKaestchen(QPainter& p, const QRectF& r, bool erledigt, const QColor& rand, const QColor& akzent,
                   const QColor& grund) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const qreal seite = r.width();
    const qreal rund = seite * 0.2;
    if (erledigt) {
        p.setPen(Qt::NoPen);
        p.setBrush(akzent);
        p.drawRoundedRect(r, rund, rund);
        p.setPen(QPen(grund, seite * 0.14, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        const QPointF o = r.topLeft();
        p.drawPolyline(QPolygonF{o + QPointF(seite * 0.25, seite * 0.52), o + QPointF(seite * 0.43, seite * 0.7),
                                 o + QPointF(seite * 0.76, seite * 0.32)});
    } else {
        p.setPen(QPen(rand, 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(r.adjusted(0.75, 0.75, -0.75, -0.75), rund, rund);
    }
    p.restore();
}

int positionOfSourceLine(const RenderedDocument& doc, int line) {
    const auto& z = doc.sourceLines;
    if (z.isEmpty()) return -1;
    auto it = std::upper_bound(z.cbegin(), z.cend(), line,
                               [](int l, const QPair<int, int>& e) { return l < e.second; });
    return it == z.cbegin() ? z.first().first : std::prev(it)->first;
}

QRectF codeBoxRect(const RenderedDocument& doc, const CodeBox& box) {
    QAbstractTextDocumentLayout* lay = doc.documentLayout();
    const QRectF oben = lay->blockBoundingRect(box.first);
    const QRectF unten = lay->blockBoundingRect(box.last);
    const qreal top = oben.top() - box.padding - kCodeHeader;
    //  Die linke Kante des Blocks kennt den eigenen Rand nicht, seine Breite schon.
    const qreal links = oben.left() + box.first.blockFormat().leftMargin() - box.padding;
    return QRectF(links, top, oben.width() + 2 * box.padding, unten.bottom() + box.padding - top);
}

namespace {
// Was die Vorschau wie Qt umbrechen kann: ausgelegt, schlichte Zeilenhoehe, umbrechbar, ohne Bild.
bool kopierbar(const QTextBlock& b, bool zelle) {
    const QTextLayout* alt = b.isVisible() ? b.layout() : nullptr;
    if (!alt || alt->lineCount() == 0) return false;
    const QTextBlockFormat bf = b.blockFormat();
    if (bf.lineHeightType() != QTextBlockFormat::SingleHeight || bf.nonBreakableLines()) return false;
    const QTextOption::WrapMode umbruch = alt->textOption().wrapMode();
    if (umbruch == QTextOption::NoWrap || umbruch == QTextOption::ManualWrap) return false;
    if (!zelle && qobject_cast<QTextTable*>(b.document()->frameAt(b.position()))) return false;
    return !b.text().contains(QChar::ObjectReplacementCharacter);
}
}  // namespace

std::unique_ptr<QTextLayout> vorschauLayout(const QTextBlock& b, bool zelle) {
    if (!kopierbar(b, zelle)) return nullptr;
    const QTextLayout* alt = b.layout();
    QString text = b.text();
    //  Je Stueck die Schrift aus dem Zeichenformat und die Farbe aus dem Farbbereich darueber, ohne Ueberlappung: Qts
    //  Textknoten las sich ueberlagernde Bereiche als Grundfarbe. Verweise und Toenungen der Zeichenformate zeichnete
    //  das Blocklayout nicht, die Kopie also auch nicht.
    const QList<QTextLayout::FormatRange> farben = alt->formats();
    QList<QTextLayout::FormatRange> f;
    qsizetype k = 0;
    for (auto it = b.begin(); !it.atEnd(); ++it) {
        const QTextFragment frag = it.fragment();
        const QTextCharFormat cf = frag.charFormat();
        const int start = frag.position() - b.position();
        QTextCharFormat form;
        form.setFont(cf.font(), QTextCharFormat::FontPropertiesSpecifiedOnly);
        //  Grossschrift aus dem Format uebergeht ein freies QTextLayout; je Zeichen, damit die Laenge bleibt.
        if (cf.fontCapitalization() == QFont::AllUppercase)
            for (int i = start; i < start + frag.length() && i < text.size(); ++i) text[i] = text[i].toUpper();
        if (cf.hasProperty(QTextFormat::TextVerticalAlignment)) form.setVerticalAlignment(cf.verticalAlignment());
        while (k < farben.size() && farben[k].start + farben[k].length <= start) ++k;
        if (k < farben.size() && farben[k].start <= start) form.merge(farben[k].format);
        f.append({start, frag.length(), form});
    }
    auto tl = std::make_unique<QTextLayout>(text, b.document()->defaultFont());
    tl->setFormats(f);
    tl->setTextOption(alt->textOption());
    tl->setCacheEnabled(true);
    return tl;
}

qreal vorschauBrechen(QTextLayout& tl, const QTextBlock& b, qreal dw) {
    const QTextLayout* alt = b.layout();
    const QTextLine erste = alt->lineAt(0);
    const QTextLine folge = alt->lineCount() > 1 ? alt->lineAt(1) : erste;
    qreal y = erste.y();
    //  Schon gebrochen: clearLayout behaelt die geformten Glyphen, beginLayout formte alles neu (8x teurer, Zeilen gleich).
    const bool neu = tl.lineCount() == 0;
    if (neu) tl.beginLayout();
    else tl.clearLayout();
    for (int i = 0;; ++i) {
        QTextLine z = tl.createLine();
        if (!z.isValid()) break;
        const QTextLine& vorbild = i == 0 ? erste : folge;
        z.setLeadingIncluded(erste.leadingIncluded());
        z.setLineWidth(qMax<qreal>(1, vorbild.width() + dw));
        z.setPosition(QPointF(vorbild.x(), y));
        y += z.height();
    }
    if (neu) tl.endLayout();
    return tl.boundingRect().height();
}

namespace {
// Wie weit die Tinte des letzten sichtbaren Zeichens ueber seinen Vorschub ragt: Qt rechnet das zur Zeile, ein "/"
// oder "▸" am Ende passte sonst rechnerisch und brach doch um.
qreal ueberhang(const QTextLine& z, const QString& t) {
    const int ende = z.textStart() + z.textLength();
    int p = ende;
    while (p > z.textStart() && t[p - 1].isSpace()) --p;
    if (p == z.textStart()) return 0;
    --p;
    if (p > z.textStart() && t[p].isLowSurrogate()) --p;
    qreal h = 0;
    for (const QGlyphRun& lauf : z.glyphRuns(p, ende - p)) {
        const QList<quint32> g = lauf.glyphIndexes();
        const QList<QPointF> vor = lauf.rawFont().advancesForGlyphIndexes(g);
        for (qsizetype k = 0; k < g.size() && k < vor.size(); ++k)
            h = qMax(h, lauf.rawFont().boundingRect(g[k]).right() - vor[k].x());
    }
    return h;
}
}  // namespace

//  Bereich [lo, hi) von `dw`, in dem `tl` dieselben Zeilen behielte: Qt formt bei jedem Umbruch neu, nur Auslassen spart.
//  Gieriger Umbruch: eine Zeile bleibt, solange ihr Inhalt passt und das erste Wort der naechsten nicht dazupasst.
//  Qt bricht auch hinter jedem Leerraum, wo der Zeilen-Grenzfinder keine Stelle sieht ("the .bak"): das Wort endet
//  am ersten Leerraum. Ein Pixel Luft fuer Qts Festkomma; nur links ausgerichtet und ohne Rechts-nach-links-Text,
//  sonst haengt die Lage der Zeichen selbst an der Breite. Gegen frisch gebrochene Layouts geprueft (`tst_markdown`).
//  `grenzen` haengt nur am Text: der Aufrufer bewahrt ihn mit `tl` auf, gebaut erst ab der zweiten Zeile.
std::pair<qreal, qreal> vorschauSpanne(const QTextLayout& tl, const QTextBlock& b, qreal dw,
                                       std::optional<QTextBoundaryFinder>& grenzen) {
    const qreal danach = std::nextafter(dw, std::numeric_limits<qreal>::infinity());
    const std::pair<qreal, qreal> nurHier{dw, danach};
    const QTextLayout* alt = b.layout();
    if (!alt || alt->lineCount() == 0 || tl.lineCount() == 0) return nurHier;
    const QTextOption o = tl.textOption();
    if (o.flags() & QTextOption::IncludeTrailingSpaces || o.textDirection() == Qt::RightToLeft
        || o.alignment() & (Qt::AlignRight | Qt::AlignHCenter | Qt::AlignJustify))
        return nurHier;
    const QString t = tl.text();
    for (const QChar c : t) {
        if (c.unicode() < 0x0590 && c != QChar::SoftHyphen) continue;
        const QChar::Direction d = c.direction();
        if (d == QChar::DirR || d == QChar::DirAL || d == QChar::DirRLE || d == QChar::DirRLO || d == QChar::DirRLI
            || c == QChar::SoftHyphen)
            return nurHier;
    }
    constexpr qreal kLuft = 1;
    const qreal breite0 = alt->lineAt(0).width();
    const qreal breite1 = alt->lineCount() > 1 ? alt->lineAt(1).width() : breite0;
    qreal lo = -std::numeric_limits<qreal>::infinity();
    qreal hi = std::numeric_limits<qreal>::infinity();
    for (int i = 0; i < tl.lineCount(); ++i) {
        const QTextLine z = tl.lineAt(i);
        const qreal basis = i == 0 ? breite0 : breite1;
        const qreal n = z.naturalTextWidth();
        const qreal ue = ueberhang(z, t);
        lo = qMax(lo, n + ue + kLuft - basis);
        if (i + 1 == tl.lineCount()) break;
        const QTextLine folge = tl.lineAt(i + 1);
        const int s = folge.textStart();
        if (!grenzen) grenzen.emplace(QTextBoundaryFinder::Line, t);
        grenzen->setPosition(s);
        if (!grenzen->isAtBoundary() && !(s > 0 && t[s - 1].isSpace())) return nurHier;
        const int zeilenEnde = s + folge.textLength();
        int e = int(grenzen->toNextBoundary());
        if (e < 0 || e > zeilenEnde) e = zeilenEnde;
        for (int k = s; k < e; ++k)
            if (t[k].isSpace()) {
                e = k;
                break;
            }
        hi = qMin(hi, n - ue + folge.cursorToX(e) - folge.cursorToX(s) - kLuft - basis);
    }
    //  Bei `dw` selbst stimmt der Umbruch immer; der wahre Bereich ist zusammenhaengend und enthaelt beides.
    return {qMin(lo, dw), qMax(hi, danach)};
}

namespace {
// Qts Festkomma: abgeschnitten, nicht gerundet; aufrunden auf ganze Pixel wie `QFixed::ceil`. Raender und Abstaende
// eines Rahmens rundet Qt auf ganze Pixel, die der Zellen nicht.
int fest(qreal v) { return int(v * 64); }
int ganz(int v) { return (v + 63) & ~63; }
int rund(qreal v) { return (fest(v) + 32) & ~63; }
int rahmenAbzug(const QTextFrameFormat& ff) {
    return rund(ff.leftMargin()) + rund(ff.rightMargin()) + 2 * (rund(ff.border()) + rund(ff.padding()));
}
}  // namespace

std::optional<TabellenSpalten> tabellenSpalten(const QTextTable* t) {
    const int rows = t->rows();
    const int cols = t->columns();
    const QTextTableFormat tf = t->format();
    if (rows == 0 || cols == 0 || tf.width().type() != QTextLength::VariableLength) return std::nullopt;
    for (const QTextLength& l : tf.columnWidthConstraints())
        if (l.type() != QTextLength::VariableLength) return std::nullopt;
    //  Zellformate setzt der Aufbau je Tabelle fuer alle Zellen gleich (nur die Kopfdaten-Karte, mittig): die erste
    //  steht fuer alle. Je Zelle gefragt, kostete das bei grossen Tabellen ein spuerbares erstes Bild.
    const QTextTableCellFormat zf = t->cellAt(0, 0).format().toTableCellFormat();
    if (zf.hasProperty(QTextFormat::TableCellLeftPadding) || zf.hasProperty(QTextFormat::TableCellRightPadding)
        || zf.hasProperty(QTextFormat::TableCellTopPadding) || zf.hasProperty(QTextFormat::TableCellBottomPadding)
        || (zf.verticalAlignment() != QTextCharFormat::AlignNormal && zf.verticalAlignment() != QTextCharFormat::AlignTop))
        return std::nullopt;
    const QAbstractTextDocumentLayout* lay = t->document()->documentLayout();
    TabellenSpalten s;
    s.innen = 2 * fest(tf.cellPadding());
    s.minB.fill(64, cols);
    s.maxB.fill(-1, cols);
    //  Die Zellen der Reihe nach als Bloecke; ohne verbundene Zellen und mit je einem Block sind es genau rows * cols.
    const QTextBlock ende = t->lastCursorPosition().block();
    QTextBlock b = t->firstCursorPosition().block();
    for (int i = 0;; ++i, b = b.next()) {
        if (!b.isValid() || i >= rows * cols || !kopierbar(b, true)) return std::nullopt;
        const int c = i % cols;
        //  Qt legt jede Zelle erst ohne Grenze aus; kleinste und natuerliche Breite bleiben am Blocklayout stehen
        //  und gleichen einer eigenen Auslegung ohne Grenze (`tst_markdown`), ohne neu zu formen.
        const QTextLayout* tl = b.layout();
        s.minB[c] = ganz(qMax(s.minB[c], fest(tl->minimumWidth()) + s.innen));
        const int natur = fest(tl->maximumWidth());
        if (natur > 0) {
            const int w = s.maxB[c] < 0 ? natur + s.innen : qMax(s.maxB[c], natur + s.innen);
            s.maxB[c] = ganz(qMax(s.minB[c], w));
        }
        if (i < cols) {
            s.links << lay->blockBoundingRect(b).left();
            s.inhalt << tl->lineAt(0).width();
            if (c > 0 && s.links[c] <= s.links[c - 1]) return std::nullopt;
        }
        if (b == ende) {
            if (i + 1 != rows * cols) return std::nullopt;
            break;
        }
    }
    //  Der Rand der Tabelle zaehlt zweimal: als Rahmen und je Zelle.
    s.abzug = rahmenAbzug(tf) + cols * 2 * rund(tf.border()) + (cols + 1) * fest(tf.cellSpacing());
    for (const QTextFrame* f = t->parentFrame(); f; f = f->parentFrame()) s.abzug += rahmenAbzug(f->frameFormat());
    //  Nur wenn die Rechnung das ausgelegte Dokument trifft; sonst bleibt die Tabelle starr wie zuvor.
    if (spaltenInhalt(s, t->document()->textWidth()) != s.inhalt) return std::nullopt;
    return s;
}

QList<qreal> spaltenInhalt(const TabellenSpalten& s, qreal textBreite) {
    QList<int> w = s.minB;
    int rest = fest(textBreite) - s.abzug;
    for (const int v : s.minB) rest -= v;
    if (rest > 0) {
        QList<int> mit;
        for (int c = 0; c < s.maxB.size(); ++c)
            if (s.maxB[c] >= 0) mit << c;
        //  Reihum gleiche Teile bis zur natuerlichen Breite; die Ganzzahlteilung laesst wie bei Qt einen Rest liegen.
        for (int vorher = rest; rest > 0; vorher = rest) {
            for (qsizetype k = 0; k < mit.size(); ++k) {
                const int c = mit[k];
                const int d = qMin(s.maxB[c] - w[c], rest / int(mit.size() - k));
                w[c] += d;
                rest -= d;
            }
            if (rest == vorher) break;
        }
    }
    //  Auf ganze Pixel; jede Spalte gleicht nur den Rundungsfehler der vorigen aus, nicht die Summe davor.
    QList<qreal> o;
    o.reserve(w.size());
    int fehler = 0;
    for (const int v : w) {
        const int r = (v + fehler + 32) & ~63;
        fehler = v - r;
        o << (r - s.innen) / 64.0;
    }
    return o;
}

//  Nur oeffentliche Lagen: eine Zelle ist ihr erster Block plus Innenabstand, die Zeile darunter beginnt eine Linie
//  tiefer (Zellabstand -1). Spalten aus beiden Kanten jeder Zelle: so stimmt es auch, wenn Qt die Spalten spiegelt.
TableGrid tableGrid(const RenderedDocument& doc, QTextTable* table) {
    TableGrid g;
    g.slim = !doc.fullTables;
    const int rows = table->rows();
    const int cols = table->columns();
    if (rows == 0 || cols == 0) return g;
    QAbstractTextDocumentLayout* lay = doc.documentLayout();
    const qreal pad = table->format().cellPadding();
    auto feld = [&](int r, int c, bool letzter) {
        const QTextTableCell z = table->cellAt(r, c);
        return lay->blockBoundingRect((letzter ? z.lastCursorPosition() : z.firstCursorPosition()).block());
    };
    g.rows.reserve(rows + 1);
    for (int r = 0; r < rows; ++r) g.rows.append(feld(r, 0, false).top() - pad - kTableLine);
    qreal unten = feld(rows - 1, 0, true).bottom();
    for (int c = 1; c < cols; ++c) unten = qMax(unten, feld(rows - 1, c, true).bottom());
    g.rows.append(unten + pad);
    QList<qreal> links, inhalt;
    for (int c = 0; c < cols; ++c) {
        const QRectF z = feld(0, c, false);
        links << z.left();
        inhalt << z.width();
    }
    g.cols = gridCols(links, inhalt, pad);
    return g;
}

QList<qreal> gridCols(const QList<qreal>& links, const QList<qreal>& inhalt, qreal pad) {
    QList<qreal> o;
    o.reserve(2 * links.size());
    for (qsizetype c = 0; c < links.size(); ++c) o << links[c] - pad - kTableLine << links[c] + inhalt[c] + pad;
    std::sort(o.begin(), o.end());
    o.erase(std::unique(o.begin(), o.end(), [](qreal a, qreal b) { return b - a < 0.01; }), o.end());
    return o;
}

void gridLines(const QList<TableGrid>& grids, qreal von, qreal bis, QList<QRectF>& out, QList<QRectF>* kopf) {
    const auto anfang = std::partition_point(grids.cbegin(), grids.cend(), [&](const TableGrid& g) {
        return !g.rows.isEmpty() && g.rows.last() + kTableLine <= von;
    });
    for (auto it = anfang; it != grids.cend(); ++it) {
        const TableGrid& g = *it;
        if (g.rows.size() < 2 || g.cols.size() < 2) continue;
        if (g.rows.first() >= bis) break;
        const qreal links = g.cols.first();
        const qreal breite = g.cols.last() + kTableLine - links;
        const auto r0 = std::lower_bound(g.rows.cbegin(), g.rows.cend(), von - kTableLine);
        const auto r1 = std::lower_bound(r0, g.rows.cend(), bis);
        const auto unterKopf = g.rows.cbegin() + 1;
        for (auto r = r0; r != r1; ++r) {
            if (g.slim && r < unterKopf) continue;   // schlank ohne Linie ueber dem Kopf
            (g.slim && r == unterKopf && kopf ? *kopf : out).append(QRectF(links, *r, breite, kTableLine));
        }
        if (!g.slim && kopf && g.rows[1] > von && g.rows[0] < bis) {
            const qreal oben = g.rows[0] + kTableLine;
            kopf->append(QRectF(links + kTableLine, oben, breite - 2 * kTableLine, g.rows[1] - oben));
        }
        if (g.slim) continue;
        //  Senkrechte nur ueber den beruehrten Teil: eine lange Tabelle reicht weit ueber das Fenster hinaus.
        const qreal oben = qMax(g.rows.first(), von);
        const qreal ende = qMin(g.rows.last() + kTableLine, bis);
        for (const qreal x : g.cols) out.append(QRectF(x, oben, kTableLine, ende - oben));
    }
}

QString codeBoxText(const CodeBox& box) {
    QString out;
    for (QTextBlock b = box.first; b.isValid(); b = b.next()) {
        out += b.text();
        if (b == box.last) break;
        out += QLatin1Char('\n');
    }
    out.replace(QChar::LineSeparator, QLatin1Char('\n'));
    return out;
}

}  // namespace mg::editor::md
