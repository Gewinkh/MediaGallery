#pragma once
#include "core/ISettings.h"
#include <QObject>
#include <QSettings>

class AppSettings : public QObject, public ISettings {
    Q_OBJECT

    // Nur zur Anzeige in SettingsGeneralTab.qml; beides gilt ab Start, eine neue Wahl erst beim nächsten.
    Q_PROPERTY(QString rhiBackend READ rhiBackend CONSTANT)
    Q_PROPERTY(QString rhiFallbackFrom READ rhiFallbackFrom CONSTANT)

public:
    static AppSettings& instance();

    // Gewünschtes Backend aus `rhi/backend`, nach einem Rückfall die gesenkte Stufe; ohne Eintrag OpenGL.
    QString rhiBackend() const;
    // Backend, das ausgefallen ist und den Rückfall ausgelöst hat; leer ohne Rückfall oder nach einer neuen Wahl.
    QString rhiFallbackFrom() const;

    QSize  windowSize() const override;
    void   setWindowSize(const QSize& s) override;
    QPoint windowPos() const override;
    void   setWindowPos(const QPoint& p) override;
    bool   windowMaximized() const override;
    void   setWindowMaximized(bool m) override;

    QString lastFolder() const override;
    void    setLastFolder(const QString& path) override;

    Language language() const override;
    void     setLanguage(Language l) override;

    VideoPlayback videoPlayback() const override;
    void          setVideoPlayback(VideoPlayback v) override;

    PageTransition pageTransition() const override;
    void           setPageTransition(PageTransition t) override;

    ExtractSelectStyle extractSelectStyle() const override;
    void               setExtractSelectStyle(ExtractSelectStyle s) override;
    ExtractLayout      extractLayout() const override;
    void               setExtractLayout(ExtractLayout l) override;
    bool           audioAccentApple() const override;
    void           setAudioAccentApple(bool v) override;

    int  editorProfile() const override;
    void setEditorProfile(int p) override;
    QString editorCustomPalette() const override;
    void    setEditorCustomPalette(const QString& json) override;
    bool editorLineNumbers() const override;
    void setEditorLineNumbers(bool v) override;
    bool editorHighlightCurrentLine() const override;
    void setEditorHighlightCurrentLine(bool v) override;
    bool editorSoftWrap() const override;
    void setEditorSoftWrap(bool v) override;
    bool editorMinimap() const override;
    void setEditorMinimap(bool v) override;
    bool editorFolding() const override;
    void setEditorFolding(bool v) override;
    bool editorIndentGuides() const override;
    void setEditorIndentGuides(bool v) override;
    bool editorShowProblems() const override;
    void setEditorShowProblems(bool v) override;
    bool editorMatchBrackets() const override;
    void setEditorMatchBrackets(bool v) override;
    int  editorTabWidth() const override;
    void setEditorTabWidth(int zeichen) override;
    bool editorTabSpaces() const override;
    void setEditorTabSpaces(bool v) override;
    bool textPreviewContent() const override;
    void setTextPreviewContent(bool v) override;
    bool pdfPreviewContent() const override;
    void setPdfPreviewContent(bool v) override;
    bool imagePreviewContent() const override;
    void setImagePreviewContent(bool v) override;

    bool monoPlay() const override;
    void setMonoPlay(bool v) override;
    bool autoPlay() const override;
    void setAutoPlay(bool v) override;
    bool showHiddenFiles() const override;
    void setShowHiddenFiles(bool v) override;
    bool fileDropMove() const override;
    void setFileDropMove(bool v) override;
    bool showAllFiles() const override;
    void setShowAllFiles(bool v) override;
    bool tableOpensTxt() const override;
    void setTableOpensTxt(bool v) override;
    bool tableDateMonthFirst() const override;
    void setTableDateMonthFirst(bool v) override;
    bool tableGroupDigits() const override;
    void setTableGroupDigits(bool v) override;
    bool textPdfNative() const override;
    void setTextPdfNative(bool v) override;
    bool pdfLandscape() const override;
    void setPdfLandscape(bool v) override;
    bool tableGridLines() const override;
    void setTableGridLines(bool v) override;
    bool galleryListLayout() const override;
    void setGalleryListLayout(bool v) override;
    QStringList collapsedSettingsGroups() const override;
    void        setCollapsedSettingsGroups(const QStringList& keys) override;
    int  galleryListRowHeight() const override;
    void setGalleryListRowHeight(int px) override;
    bool deleteTagsInSubfolders() const override;
    void setDeleteTagsInSubfolders(bool v) override;
    QColor textPdfColor() const override;
    void   setTextPdfColor(const QColor& c) override;

    bool spellCheckEnabled() const override;
    void setSpellCheckEnabled(bool v) override;
    QString spellLanguage() const override;
    void    setSpellLanguage(const QString& lang) override;

    int  videoSeekStep() const override;
    void setVideoSeekStep(int seconds) override;

    QColor backgroundColor() const override;
    QColor accentColor() const override;

    TileArrangement tileArrangement() const override;
    void            setTileArrangement(TileArrangement a) override;
    int             manualAreaWidth()  const override;
    void            setManualAreaWidth(int w) override;

    int  tileWidth()  const override;
    int  tileHeight() const override;
    void setTileSize(int w, int h);   // atomic: saves both + emits tileSizeChanged once

    bool markdownTablesFull() const;  // gerendertes Markdown: volles Gitter statt schlanker Zeilenlinien
    void setMarkdownTablesFull(bool v);
    bool markdownDiagramsCurved() const;  // Diagramm-Kanten geschwungen statt rechtwinklig
    void setMarkdownDiagramsCurved(bool v);
    int  frameRate() const;  // Bildrate in Hz, 0 = die des Schirms
    void setFrameRate(int hz);
    double scrollSpeed() const;  // Faktor auf die Schrittweite von Rad und Touchpad, 1 = Vorgabe ("2x")
    void setScrollSpeed(double faktor);

    bool optionsVisible() const override;
    void setOptionsVisible(bool v) override;

    bool pdfEditPanelTop() const override;
    void setPdfEditPanelTop(bool v) override;
    bool pdfEditTextSticky() const override;
    void setPdfEditTextSticky(bool v) override;
    bool pdfExportLossless() const override;
    void setPdfExportLossless(bool v) override;
    bool pdfExportAsAnnotations() const override;
    void setPdfExportAsAnnotations(bool v) override;
    bool docxSaveDirect() const override;
    void setDocxSaveDirect(bool v) override;

    bool autoSaveEnabled() const override;
    void setAutoSaveEnabled(bool v) override;
    int  autoSaveIntervalSeconds() const override;
    void setAutoSaveIntervalSeconds(int s) override;

    DesignProfile designProfile() const override;
    void          setDesignProfile(DesignProfile p) override;
    ThemeColors   currentTheme() const override;
    ThemeColors   customTheme() const override;
    void          setCustomTheme(const ThemeColors& t) override;

    bool exportCustomTheme(const QString& filePath) const override;
    bool importCustomTheme(const QString& filePath) override;

    QStringList savedFolders() const override;
    void        setSavedFolders(const QStringList& paths) override;

    bool        audioEqEnabled() const override;
    void        setAudioEqEnabled(bool on) override;
    QList<double> audioEqBands() const override;
    void        setAudioEqBands(const QList<double>& db) override;
    double      audioEqPreamp() const override;
    void        setAudioEqPreamp(double db) override;
    QStringList audioEqPresets() const override;
    bool        audioEqAutoPreamp() const override;
    void        setAudioEqAutoPreamp(bool on) override;
    double      audioClipLevel() const override;
    void        setAudioClipLevel(double v) override;
    bool        audioDenoiseEnabled() const override;
    void        setAudioDenoiseEnabled(bool on) override;
    double      audioDenoiseLevel() const override;
    void        setAudioDenoiseLevel(double v) override;
    QStringList audioEqHiddenPresets() const override;
    void        setAudioEqHiddenPresets(const QStringList& names) override;
    QStringList audioEqPresetOrder() const override;
    void        setAudioEqPresetOrder(const QStringList& names) override;
    void        setAudioEqPresets(const QStringList& presets) override;
    bool        audioPlayerMode() const override;
    void        setAudioPlayerMode(bool on) override;
    int         audioPlayerModeMask() const override;
    void        setAudioPlayerModeMask(int mask) override;
    bool        audioListLayout() const override;
    void        setAudioListLayout(bool on) override;
    bool        audioShowVideos() const override;
    void        setAudioShowVideos(bool on) override;
    bool        audioRememberLast() const override;
    bool        audioRememberOrder() const override;
    void        setAudioRememberOrder(bool on) override;
    int         docxPdfPageNumberPos() const override;
    void        setDocxPdfPageNumberPos(int pos) override;
    int         docxPdfPageNumberStyle() const override;
    void        setDocxPdfPageNumberStyle(int style) override;
    bool        audioExtractInheritTags() const override;
    void        setAudioExtractInheritTags(bool on) override;
    bool        audioExtractToQueue() const override;
    void        setAudioExtractToQueue(bool on) override;
    void        setAudioRememberLast(bool on) override;
    QString     audioLastFile() const override;
    void        setAudioLastFile(const QString& path) override;
    qint64      audioLastPosition() const override;
    void        setAudioLastPosition(qint64 ms) override;
    double      audioVolume() const override;
    void        setAudioVolume(double v) override;
    bool        audioShuffle() const override;
    void        setAudioShuffle(bool on) override;
    int         audioRepeat() const override;
    void        setAudioRepeat(int mode) override;

    qreal   paneSplit() const override;
    void    setPaneSplit(qreal v) override;
    QString secondFolder() const override;
    void    setSecondFolder(const QString& path) override;

    QStringList bookmarkGroups() const override;
    void        setBookmarkGroups(const QStringList& groups) override;
    QStringList bookmarkGroupFolders() const override;
    void        setBookmarkGroupFolders(const QStringList& entries) override;

    static ThemeColors themeForProfile(DesignProfile p);

    void sync() override;

signals:
    void languageChanged(Language l);
    void colorSchemeChanged();
    void themeChanged();
    void tileSizeChanged();
    void tileArrangementChanged();
    void markdownTablesChanged();
    void markdownDiagramsChanged();
    void autoSaveSettingsChanged();

private:
    explicit AppSettings(QObject* parent = nullptr);
    bool eventFilter(QObject* o, QEvent* e) override;
    // `mutable`, weil `designProfile() const` einen alten gespeicherten Wert einmalig umrechnet und zurückschreibt.
    // Nach außen ändert das nichts - dieselbe Frage liefert danach dieselbe Antwort.
    mutable QSettings m_settings;
};
