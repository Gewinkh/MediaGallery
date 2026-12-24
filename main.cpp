#include <QGuiApplication>
#include <QFileOpenEvent>
#include <functional>
#include <utility>
#include <QFont>
#include <QElapsedTimer>
#include <QFile>
#include <QAbstractItemModel>
#include <QQmlComponent>
#include <QQmlApplicationEngine>
#include <QLoggingCategory>
#include <QStyleHints>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QPalette>
#include <QQuickImageProvider>
#include <QQuickWindow>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QSGRendererInterface>
#include <QUrl>
#include <QTimer>
#include <QDebug>
#include <QDir>
#include <QIcon>

#include "core/RhiProber.h"
#include "core/MemoryUtils.h"
#include "core/FileBrowseModel.h"
#include "core/AppSettings.h"
#include "audio/AudioController.h"
#include "audio/AudioCoverProvider.h"
#include "app/QmlTypes.h"
#include "app/PaneController.h"
#include "app/PaneHost.h"
#include "tags/TagController.h"
#include "media/FolderService.h"
#include "tags/JsonStorage.h"
#include "tags/TagManager.h"
#include "app/AppController.h"
#include "app/FrameClock.h"
#include "app/DesktopEntry.h"
#include "app/StartTarget.h"
#include "tags/TagController.h"
#include "app/ViewerController.h"
#include "media/ThumbnailLoader.h"
#include "pdf/PdfThumbnailProvider.h"
#include "pdf/PdfTextController.h"
#include "pdf/PdfAudioController.h"
#include "pdf/edit/PdfEditController.h"
#include "pdf/extract/PdfExtractController.h"
#include "image/edit/ImageEditController.h"
#include "docx/DocxController.h"
#include "docx/edit/DocxEditController.h"
#include "docx/edit/DocxTextArea.h"
#include "app/TransliterationController.h"
#include "core/MediaLogs.h"
#include "editor/EditorController.h"
#include "editor/CodeHighlighter.h"
#include "editor/TextGutter.h"
#include "editor/TextDecorations.h"
#include "editor/TextFoldBar.h"
#include "editor/TextMinimap.h"
#include "media/MediaModel.h"
#include "media/MediaProxyModel.h"
#include "media/GalleryRowModel.h"
#ifdef MG_DEV_KEYLOG
#include "KeyLogger.h"
#endif

namespace {
QElapsedTimer  g_startClock;
bool           g_startLog = false;

// grobe Speichermessung
long startRssKb() {
    QFile f(QStringLiteral("/proc/self/status"));
    if (!f.open(QIODevice::ReadOnly)) return -1;
    for (const QByteArray& line : f.readAll().split('\n'))
        if (line.startsWith("VmRSS:"))
            return line.mid(6).trimmed().split(' ').first().toLong();
    return -1;
}

void startMark(const char* what) {
    if (!g_startLog) return;
    qInfo("[START] %-32s %6lld ms   RSS %7ld KB", what,
          static_cast<long long>(g_startClock.elapsed()), startRssKb());
}

//  macOS reicht "Oeffnen mit" und das Ablegen aufs Dock-Symbol als Ereignis an die Anwendung, nicht als
//  Startargument - beim Start wie bei laufendem Fenster. `event()` statt eines Filters: der saehe jedes Ereignis.
class MgApplication : public QGuiApplication {
public:
    using QGuiApplication::QGuiApplication;

    //  Was vor dem Ziel ankommt, wartet und wird beim Setzen nachgereicht.
    void setOeffnen(std::function<void(const QString&)> ziel) {
        m_oeffnen = std::move(ziel);
        for (const QString& p : std::exchange(m_wartend, {})) m_oeffnen(p);
    }

protected:
    bool event(QEvent* e) override {
        if (e->type() != QEvent::FileOpen) return QGuiApplication::event(e);
        const auto* o = static_cast<QFileOpenEvent*>(e);
        const QString p = o->file().isEmpty() ? o->url().toString() : o->file();
        if (m_oeffnen) m_oeffnen(p);
        else m_wartend.append(p);
        return true;
    }

private:
    std::function<void(const QString&)> m_oeffnen;
    QStringList m_wartend;
};

}  // namespace

int main(int argc, char* argv[]) {
    g_startClock.start();
    g_startLog = qEnvironmentVariableIsSet("MG_STARTLOG");
    startMark("main betreten");
    mg::festeHeapSchwellen();

    // Vor der QGuiApplication - danach ignoriert Qt die Backend-Wahl.
    RhiProber::applyStoredBackend();
    RhiProber::useElapsedAnimationClock();
    mg::media::limitHwProbe();

    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);

    //  Qts eigene Zeile zum Medien-Backend. Eine gesetzte QT_LOGGING_RULES
    //  gewinnt: `setFilterRules` steht ueber der Umgebung, und wer sie setzt,
    //  will mitlesen.
    if (qEnvironmentVariableIsEmpty("QT_LOGGING_RULES"))
        QLoggingCategory::setFilterRules(
            QStringLiteral("qt.multimedia.ffmpeg.info=false"));

    QQuickStyle::setStyle(QStringLiteral("style"));
    QQuickStyle::setFallbackStyle(QStringLiteral("Fusion"));

    // Eigener Dateidialog statt des nativen.
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);

    MgApplication app(argc, argv);
    startMark("QGuiApplication steht");

#ifdef MG_DEV_KEYLOG
    if (qEnvironmentVariableIsSet("MG_KEYLOG")) {
        app.installEventFilter(new KeyLogger(&app));
        qInfo("[KEY] Mitschnitt an - jeder Tastendruck wird protokolliert.");
    }
#endif
    app.setApplicationName("MediaGallery");
    app.setOrganizationName("MediaGallery");
    app.setApplicationVersion("1.0.0");
    //  Unter Wayland ordnet der Desktop Fenster und Icon ueber diesen Namen der `.desktop`-Datei zu.
    QGuiApplication::setDesktopFileName(QString::fromLatin1(mg::kAppId));
#ifdef MG_HAVE_LOGO
    app.setWindowIcon(QIcon::fromTheme(QString::fromLatin1(mg::kAppId), QIcon(QStringLiteral(":/logo/logo.png"))));
#endif

    // Erst nach der QGuiApplication - vorher gibt es keine styleHints. Der Wert
    // gilt nur dort, wo Qt selbst rollt: Menues und Auswahllisten; jede eigene
    // Flaeche nimmt `SmoothWheelArea`. Gemessen an einem Menue mit 400 Eintraegen
    // (11.600 px Inhalt, 688 px sichtbar): 6 Zeilen = 144 px je Rastung und 76
    // Rastungen bis ans Ende, 12 Zeilen = 288 px und 38.
    app.styleHints()->setWheelScrollLines(12);

    {
        QFont appFont = app.font();
        const QString primary = appFont.family();
        appFont.setFamilies({
            primary,
            QStringLiteral("Noto Sans"),
            QStringLiteral("Amiri"),
            QStringLiteral("Noto Naskh Arabic"),
            QStringLiteral("Noto Sans Arabic"),
            QStringLiteral("Noto Sans CJK JP"),
            QStringLiteral("Noto Sans CJK SC"),
            QStringLiteral("Noto Sans CJK KR"),
            QStringLiteral("Source Han Sans"),
            QStringLiteral("Microsoft YaHei"),
            QStringLiteral("Yu Gothic"),
            QStringLiteral("Meiryo"),
            QStringLiteral("Hiragino Sans"),
            QStringLiteral("Hiragino Kaku Gothic ProN"),
            QStringLiteral("sans-serif")
        });
        app.setFont(appFont);
    }

    AppSettings& settings = AppSettings::instance();

    // Ein Lader fuer alle Haelften.
    ThumbnailLoader thumbLoader;

    AppController       appController(settings);
    {
        const mg::StartTarget ziel = mg::parseStartTarget(app.arguments(), QDir::currentPath());
        appController.setStartTarget(ziel.folder, ziel.file);
    }
    appController.setThumbnailLoader(&thumbLoader);
    auto* pane0 = qobject_cast<PaneController*>(appController.addPane());
    app.setOeffnen([&appController](const QString& pfad) {
        if (g_startLog)
            qInfo("[START] %-32s %6lld ms   %s", "Oeffnen-Ereignis",
                  static_cast<long long>(g_startClock.elapsed()), qPrintable(pfad));
        appController.openExternal(pfad);
    });
    ViewerController    viewerController;
    PdfThumbnailProvider pdfThumbs;
    // Editor-Zustand liegt je Kachel in PdfSurface; hier nur die globale Einstellung.
    PdfEditController    pdfEdit(settings);
    PdfExtractController pdfExtract;
    // Editor-Zustand liegt je Kachel; hier nur das globale Speicherverhalten.
    DocxController       docx(settings);
    // Faerbung laeuft je Editor-Kachel; das Singleton haelt nur Profil und Palette.
    mg::editor::EditorController editor(settings);
    mg::editor::setActiveController(&editor);
    // Eine Wiedergabe fuer die ganze App.
    AudioController      audio(settings);
    TransliterationController translit;   // Live-Transliteration (Latein -> Arabisch/Kana)

    MediaModel&      mediaModel   = pane0->mediaModel();
    MediaProxyModel& galleryModel = pane0->galleryModel();

    // Kacheln ueber 512 px wuerden sonst aus der 512er-Cachedatei hochskaliert.
    // Ziel ist der AppController, nicht pane0: die erste Haelfte kann geschlossen werden.
    thumbLoader.setTargetDim(qMax(settings.tileWidth(), settings.tileHeight()));
    QObject::connect(&appController, &AppController::tileSizeChanged,
                     &appController, [&settings, &thumbLoader, &appController]() {
        if (thumbLoader.setTargetDim(qMax(settings.tileWidth(),
                                          settings.tileHeight())))
            appController.refreshThumbnails();
    });

    // Der Stil steckt in der Cache-Datei - eine Aenderung erzwingt Neuerzeugung.
    const auto textStilSetzen = [&settings, &editor, &thumbLoader, &appController]() {
        if (thumbLoader.setTextPreviewStyle(settings.textPreviewContent(),
                                            editor.palette()))
            appController.refreshThumbnails();
    };
    textStilSetzen();                       // Startwert, vor der ersten Kachel
    QObject::connect(&appController, &AppController::textPreviewContentChanged,
                     &appController, textStilSetzen);
    QObject::connect(&editor, &mg::editor::EditorController::paletteChanged,
                     &appController, textStilSetzen);

    // Standard-Controls zeichnen aus der QPalette, nicht aus dem QML-Theme.
    auto applyThemePalette = [&settings]() {
        const ThemeColors t = settings.currentTheme();
        const QColor bg     = t.background;
        const QColor card   = t.card;
        const QColor text   = t.textPrimary;
        const QColor muted  = t.textMuted;
        const QColor border = t.border;
        const QColor accent = t.accent;
        const QColor onAccent = accent.lightnessF() > 0.55 ? QColor(Qt::black) : QColor(Qt::white);

        QPalette p;
        p.setColor(QPalette::Window,          bg);
        p.setColor(QPalette::WindowText,      text);
        p.setColor(QPalette::Base,            card);
        p.setColor(QPalette::AlternateBase,   bg);
        p.setColor(QPalette::Text,            text);
        p.setColor(QPalette::Button,          card);
        p.setColor(QPalette::ButtonText,      text);
        p.setColor(QPalette::BrightText,      onAccent);
        p.setColor(QPalette::Highlight,       accent);
        p.setColor(QPalette::HighlightedText, onAccent);
        p.setColor(QPalette::ToolTipBase,     card);
        p.setColor(QPalette::ToolTipText,     text);
        p.setColor(QPalette::PlaceholderText, muted);
        p.setColor(QPalette::Link,            accent);
        p.setColor(QPalette::LinkVisited,     accent.darker(120));
        p.setColor(QPalette::Mid,             border);
        p.setColor(QPalette::Midlight,        border.lighter(120));
        p.setColor(QPalette::Light,           card.lighter(130));
        p.setColor(QPalette::Dark,            bg.darker(120));
        p.setColor(QPalette::Shadow,          bg.darker(160));
        p.setColor(QPalette::Accent,          accent);
        p.setColor(QPalette::Disabled, QPalette::WindowText, muted);
        p.setColor(QPalette::Disabled, QPalette::Text,       muted);
        p.setColor(QPalette::Disabled, QPalette::ButtonText, muted);
        QGuiApplication::setPalette(p);
    };
    applyThemePalette();
    QObject::connect(&appController, &AppController::themeChanged, &app, applyThemePalette);

    qmlRegisterSingletonInstance("MediaGallery", 1, 0, "App",       &appController);
    qmlRegisterSingletonInstance("MediaGallery", 1, 0, "Settings",  &settings);
    // Fassade fuer alles ausserhalb der Haelften; drinnen ueberdeckt der eigene TagController.
    static TagController tagsFacade(pane0->tagManager());
    appController.setTagsFacade(&tagsFacade);
    qmlRegisterSingletonInstance("MediaGallery", 1, 0, "Tags",      &tagsFacade);
    qmlRegisterSingletonInstance("MediaGallery", 1, 0, "Viewer",    &viewerController);
    qmlRegisterSingletonInstance("MediaGallery", 1, 0, "PdfThumbs", &pdfThumbs);
    qmlRegisterSingletonInstance("MediaGallery", 1, 0, "PdfEdit",   &pdfEdit);
    qmlRegisterSingletonInstance("MediaGallery", 1, 0, "PdfExtract", &pdfExtract);
    qmlRegisterSingletonInstance("MediaGallery", 1, 0, "Docx",      &docx);
    qmlRegisterSingletonInstance("MediaGallery", 1, 0, "Editor",    &editor);

    // Dieselbe Liste nutzen die Testprogramme.
    mg::registerQmlTypes();
    qmlRegisterSingletonInstance("MediaGallery", 1, 0, "Audio",     &audio);
    qmlRegisterSingletonInstance("MediaGallery", 1, 0, "Translit",  &translit);

    startMark("Controller/Modelle stehen");

    FrameClock::instance().prepare();
    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral(":/qml"));
    engine.rootContext()->setContextProperty("galleryModel", &galleryModel);
    engine.rootContext()->setContextProperty("mediaModel",   &mediaModel);

    // image://pdfthumb/<docId>/<page>
    engine.addImageProvider(QStringLiteral("pdfthumb"), pdfThumbs.createImageProvider());

    // image://audiocover/<pfad>?rev=<n>
    engine.addImageProvider(QStringLiteral("audiocover"), new AudioCoverProvider);

    if (g_startLog) {
        QQmlComponent probe(&engine);
        probe.setData("import QtQuick\nimport QtQuick.Controls\nItem {}",
                      QUrl(QStringLiteral("qrc:/startprobe.qml")));
        delete probe.create();
        startMark("Engine + QtQuick bereit");
    }

    engine.load(QUrl(QStringLiteral("qrc:/qml/ApplicationShell.qml")));
    startMark("QML geladen (Shell steht)");
    if (engine.rootObjects().isEmpty())
        return -1;

    if (auto* w = qobject_cast<QQuickWindow*>(engine.rootObjects().first())) {
        FrameClock::instance().setWanted(settings.frameRate());
        FrameClock::instance().attach(w);
#if defined(Q_OS_LINUX)
        // Render-Faden mit aktuellem Kontext: welcher Treiber zeichnet wirklich? Grundlage der Mesa-Weiche beim naechsten Start.
        QObject::connect(w, &QQuickWindow::sceneGraphInitialized, w, [w] {
            QOpenGLContext* k = QOpenGLContext::currentContext();
            if (!k || w->rendererInterface()->graphicsApi() != QSGRendererInterface::OpenGL)
                return;
            const auto text = [k](GLenum name) {
                return QString::fromLatin1(reinterpret_cast<const char*>(k->functions()->glGetString(name)));
            };
            QMetaObject::invokeMethod(qApp, [version = text(GL_VERSION), renderer = text(GL_RENDERER)] {
                RhiProber::noteRenderer(version, renderer);
            }, Qt::QueuedConnection);
        }, Qt::DirectConnection);
#endif
        // Nach dem ersten Bild liegt der Abfall des Starts frei (~2,5 MB anon).
        auto* t = new QMetaObject::Connection;
        *t = QObject::connect(w, &QQuickWindow::frameSwapped, &app, [t] {
            QObject::disconnect(*t);
            delete t;
            mg::trimHeap();
        });
    }

    if (g_startLog) {
        if (auto* w = qobject_cast<QQuickWindow*>(engine.rootObjects().first())) {
            auto* c = new QMetaObject::Connection;
            *c = QObject::connect(w, &QQuickWindow::frameSwapped, &app, [c] {
                startMark("erster Rahmen gezeichnet");
                QObject::disconnect(*c);
                delete c;
            });
        }
        auto* cm = new QMetaObject::Connection;
        *cm = QObject::connect(&mediaModel, &QAbstractItemModel::rowsInserted, &app,
                               [cm](const QModelIndex&, int, int) {
            startMark("erste Kachel im Modell");
            QObject::disconnect(*cm);
            delete cm;
        });
        QObject::connect(&app, &QGuiApplication::aboutToQuit, &app, [] {
            startMark("Beenden beginnt (aboutToQuit)");
        });
    }

    // Ohne Slot beendet Qt bei einem Scene-Graph-Fehler hart; hier stattdessen ein
    // sichereres Backend fuer den naechsten Start merken.
    if (auto* rootWin = qobject_cast<QQuickWindow*>(engine.rootObjects().first())) {
        // Das erste ausgelieferte Bild beweist das Backend; ein Beenden oder Absturz danach ist kein Backend-Defekt.
        QObject::connect(rootWin, &QQuickWindow::frameSwapped, &app, [] { RhiProber::markCleanShutdown(); },
                         static_cast<Qt::ConnectionType>(Qt::QueuedConnection | Qt::SingleShotConnection));
        QObject::connect(rootWin, &QQuickWindow::sceneGraphError, &app,
                         [](QQuickWindow::SceneGraphError, const QString& message) {
                             qWarning().noquote()
                                 << "MediaGallery: Scene-Graph-Fehler:" << message
                                 << "- der nächste Start nutzt ein sichereres Render-Backend.";
                             RhiProber::noteRuntimeFailure();
                         });
    }

    if (const int autoQuit = qEnvironmentVariableIntValue("MG_AUTOQUIT"); autoQuit > 0)
        QTimer::singleShot(autoQuit, &app, [] {
            startMark("Beenden angefordert");
            QGuiApplication::quit();
        });

    QObject::connect(&app, &QGuiApplication::aboutToQuit,
                     &app, [] { RhiProber::markCleanShutdown(); });

    const int ret = app.exec();
    startMark("Ereignisschleife verlassen");

    // Fallback für Exit-Pfade ohne aboutToQuit.
    RhiProber::markCleanShutdown();
    startMark("main verlassen (Abbau folgt)");
    return ret;
}
