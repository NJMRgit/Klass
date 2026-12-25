/*
    The Theme tab in Klass's settings page: the theme mode editor folded into Klass's own config UI.

    Klass's theme script keeps every mode's values as KEY="value" lines inside klass and edited that script as its
    database. Keeping that format means existing theme-script installs, custom modes, the systemd timer
    and the klass CLI keep working - Klass just becomes the place you edit them, and Apply runs
    klass so the wallpaper, OpenRGB and fastfetch side effects stay exactly the same.

    License: GPL-3.0-or-later.
*/
#pragma once

#include <QColor>
#include <QFont>
#include <QHash>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QPixmap>
#include <QProcess>
#include <QPushButton>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTime>
#include <QVector>
#include <QWidget>

#include <algorithm>
#include <functional>

class GlassSettingsPanel;
class RoundedCornersSettingsPanel;
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QEvent;
class QFileSystemWatcher;
class QFormLayout;
class QGridLayout;
class QHBoxLayout;
class QLineEdit;
class QNetworkAccessManager;
class QNetworkReply;
class QSlider;
class QSpinBox;
class QStackedWidget;
class QTabWidget;
class QTimeEdit;
class QToolButton;
class QTimer;
class QVBoxLayout;

// A rounded, aspect-correct thumbnail of a theme's wallpaper. Clicking it opens the file picker.
class WallpaperPreview : public QLabel
{
    Q_OBJECT

public:
    explicit WallpaperPreview(QWidget *parent = nullptr);

    QSize sizeHint() const override { return QSize(320, 180); }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override
    {
        // Keep the preview at the wallpaper's usual 16:9 shape so it is not cropped down to a thin band.
        return std::clamp(width * 9 / 16, 160, 320);
    }

    void setWallpaper(const QString &path);
    void setClicked(std::function<void()> clicked) { m_clicked = std::move(clicked); }

protected:
    void paintEvent(QPaintEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;

private:
    void requestRescale();

    QString m_path;
    QImage m_full;
    QPixmap m_rounded;
    QHash<QString, QImage> m_cache;
    QSize m_roundedSize;
    qreal m_roundedDpr = 0.0;
    QSize m_rescalePendingTarget;
    qreal m_rescalePendingDpr = 0.0;
    bool m_rescalePending = false;
    quint64 m_request = 0;
    quint64 m_rescaleRequest = 0;
    QTimer *m_rescaleTimer = nullptr;
    std::function<void()> m_clicked;
};

// Rendering options taken from the full Glass/Outlines panels for the live mode preview.
struct ThemePreviewOptions
{
    int blurStrength = 6;
    int noiseStrength = 0;
    double brightness = 1.0;
    double contrast = 1.0;
    double saturation = 1.0;

    double cornerRadius = 20.0;
    double outlineThickness = 1.0;
    double secondOutlineThickness = 0.0;
    double outerOutlineThickness = 0.0;
    QColor outlineColor;
    QColor secondOutlineColor;
    QColor outerOutlineColor;
    bool hasPanelOutlineColors = false;
};

struct ThemePreviewContext
{
    QString name;
    QString wallpaper;
    QColor tint;
    QColor opaqueWindow;
    QColor outlineActive;
    QColor outlineInactive;
    QColor shadow;
    bool glassOn = false;
    bool outlineOn = true;
    bool shadowOn = true;
    ThemePreviewOptions options;
};

// A small preview card for one mode: its wallpaper with a window showing the Glass tint and outline colours.
class ThemeModePreview : public QWidget
{
    Q_OBJECT

public:
    explicit ThemeModePreview(QWidget *parent = nullptr);
    void setMode(const QString &name, const QString &wallpaper, const QColor &tint, const QColor &opaqueWindow, bool glassOn,
                 const QColor &outlineActive, const QColor &outlineInactive, bool outlineOn,
                 const QColor &shadow, bool shadowOn, const ThemePreviewOptions &options = ThemePreviewOptions());
    void setSelected(bool selected);
    void setEditMode(bool edit);
    bool isSelected() const { return m_selected; }
    QSize sizeHint() const override { return QSize(230, 145); }
    QSize minimumSizeHint() const override { return QSize(170, 110); }

Q_SIGNALS:
    void clicked();
    void doubleClicked();
    void removeRequested();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
    void invalidateCache();
    void ensureCache();

    QString m_name;
    QString m_wallpaperPath;
    QPixmap m_wallpaper;
    QPixmap m_scaled;
    QPixmap m_cachePixmap;
    QSize m_cacheSize;
    QFont m_cacheFont;
    qreal m_cacheDpr = 0.0;
    quint64 m_wallpaperRequest = 0;
    bool m_wallpaperPending = false;
    QColor m_tint;
    QColor m_opaqueWindow;
    QColor m_outlineActive;
    QColor m_outlineInactive;
    QColor m_shadow;
    bool m_glassOn = false;
    bool m_outlineOn = false;
    bool m_shadowOn = false;
    bool m_selected = false;
    bool m_editMode = false;
    bool m_pressed = false;
    ThemePreviewOptions m_options;
};

// A runtime marker file that tells klass-theme-auto to hold the scheduled mode while
// the settings window has a manual override in effect.
QString klassSettingsOpenMarkerPath();

class ThemePanel : public QObject
{
    Q_OBJECT

public:
    explicit ThemePanel(QObject *parent = nullptr);
    ~ThemePanel() override;

    QWidget *widget() const { return m_widget; }
    bool isLoaded() const { return m_loaded; }
    bool isDirty() const { return m_dirty; }
    void load();
    void save();
    void apply();
    void setGlassEnabledFromAppearance(bool enabled);
    void setShadowEnabledFromAppearance(bool enabled);
    void defaults();
    void writeGlobalShadowOptions();
    void writeEffectiveEffects(bool selectedMode);
    ThemePreviewContext currentPreviewContext() const { return m_currentPreviewContext; }

signals:
    void modified();
    void glassStateChanged(bool enabled);
    void previewUpdated();

private:
    enum Field { Tint, OutlineActive, OutlineInactive, ShadowActive, ShadowInactive, Wallpaper, FfLogo, FfLogoColor, Rgb, FieldCount };

    struct ScheduleEntry
    {
        QString mode;
        QString anchor; // time, sunrise, sunset, noon
        QTime time;
        QWidget *row = nullptr;
        QComboBox *modeBox = nullptr;
        QComboBox *anchorBox = nullptr;
        QTimeEdit *timeEdit = nullptr;
        QLabel *effective = nullptr;
        QToolButton *remove = nullptr;
    };

    QString modeKey(const QString &mode, Field f) const;
    QString value(const QString &mode, Field f) const;
    void setValue(const QString &mode, Field f, const QString &v);
    QString extraKey(const QString &mode, const QString &name) const;
    QString extraValue(const QString &mode, const QString &name, const QString &fallback = QString()) const;
    void setExtraValue(const QString &mode, const QString &name, const QString &v);

    void storeCurrentFields();
    void refreshFields();
    void updateFieldEnabled();
    void updatePreview();
    void updateModePreviews();
    void rebuildModePreviews();
    void rebuildAppearanceModeButtons();
    void updateAppearanceModeButtonStyles();
    void markDirty();

    void generateFromWallpaper();
    void pickAccent();
    void applyGeneratedColors(const QColor &accent);
    void pickColorFor(QLineEdit *target, bool tint);
    void addCustomMode();
    void removeMode(const QString &mode);
    void setEditMode(bool enabled);
    void toggleAuto();
    void setupAuto();
    void updateAutoButton();
    void updateScheduleControls();
    void watchActiveModeFile();
    void syncSelectionToActiveMode();
    QString activeModePath() const;
    bool autoActive() const;
    bool setAutoActive(bool on);
    void migrateScheduleService();
    QString helperPath() const;

    void loadSchedule();
    void searchLocation();
    void saveSchedule(bool rewrite = true);
    void rebuildScheduleRows();
    void refreshEffectiveTimes();
    QVector<double> resolvedSchedule(int *active = nullptr) const;
    void computeSolar(double &sunrise, double &noon, double &sunset) const;

    void applyKlassShadowForMode(const QString &mode);
    void applyModeCoreColorsToKwin(const QString &mode);
    void syncAdvancedPanelsForMode(const QString &mode);
    void ensureAdvancedGlassForMode(const QString &mode);
    void ensureAdvancedRoundedForMode(const QString &mode);
    void ensureAdvancedPanelForTab(int index);
    void queryScheduleInstalled(std::function<void(bool)> callback);
    void startBackgroundProcess(const QString &program, const QStringList &args, int timeoutMs);
    void runCommandAsync(const QString &program, const QStringList &args, int timeoutMs,
                         std::function<void(bool ok, const QByteArray &output)> callback);
    void runGenerationProcess(const QString &program, const QStringList &args, int timeoutMs,
                              std::function<void(bool completed, int exitCode, QProcess::ExitStatus status, const QByteArray &output)> callback);
    void setGenerateBusy(bool busy);
    bool manualThemeWarningDisabled() const;
    void refreshShadowResetButtons();
    void onApplyFinished(int exitCode, QProcess::ExitStatus status);
    QString scriptPath() const;
    QString scheduleConfigPath() const;
    void readScript();
    void writeScript();
    bool eventFilter(QObject *watched, QEvent *event) override;
    static QColor tintColor(const QString &text);
    static QColor rgbColor(const QString &text);
    static QString minutesText(double minutes);

    QWidget *m_widget = nullptr;
    WallpaperPreview *m_preview = nullptr;
    ThemeModePreview *m_appearanceModePreview = nullptr;
    QVector<QWidget *> m_previewSlots;
    QComboBox *m_modeCombo = nullptr;
    QComboBox *m_appearanceModeCombo = nullptr;
    QWidget *m_appearanceModeButtons = nullptr;
    QHBoxLayout *m_modeButtonsLayout = nullptr;
    QButtonGroup *m_modeButtonGroup = nullptr;
    QHash<QString, QPushButton *> m_modeButtons;
    QGridLayout *m_modesGrid = nullptr;
    QWidget *m_modesHost = nullptr;
    QHash<QString, ThemeModePreview *> m_modePreviews;
    QPushButton *m_editButton = nullptr;
    QIcon m_editIcon;
    QIcon m_editIconDark;
    bool m_editMode = false;
    QSlider *m_lightTheme = nullptr;
    QCheckBox *m_glassToggle = nullptr;
    QCheckBox *m_outlineToggle = nullptr;
    QCheckBox *m_shadowToggle = nullptr;
    QCheckBox *m_advanced = nullptr;
    QTabWidget *m_advancedTabs = nullptr;
    QVBoxLayout *m_advancedGlassLayout = nullptr;
    QVBoxLayout *m_advancedRoundedLayout = nullptr;
    QComboBox *m_generateMethod = nullptr;
    QPushButton *m_generateButton = nullptr;
    QPushButton *m_accentButton = nullptr;
    QWidget *m_matugenOptions = nullptr;
    QComboBox *m_matugenMode = nullptr;
    QComboBox *m_matugenScheme = nullptr;
    QComboBox *m_matugenSource = nullptr;
    QDoubleSpinBox *m_matugenContrast = nullptr;
    QHash<QLineEdit *, QPushButton *> m_colorButtons;
    QSpinBox *m_shadowSoftness = nullptr;
    QSpinBox *m_shadowSpread = nullptr;
    QSpinBox *m_shadowOffsetX = nullptr;
    QSpinBox *m_shadowOffsetY = nullptr;
    QCheckBox *m_shadowDrawBehind = nullptr;
    QCheckBox *m_shadowUnderTiled = nullptr;
    GlassSettingsPanel *m_advancedGlass = nullptr;
    RoundedCornersSettingsPanel *m_advancedRounded = nullptr;
    bool m_lastAdvancedGlassEnabled = false;
    bool m_lastAdvancedRoundedEnabled = true;
    bool m_shadowGlobalsDirty = false;
    QString m_explicitShadowEnabledMode;
    QHash<QWidget *, QToolButton *> m_shadowResetButtons;

    QDoubleSpinBox *m_latitude = nullptr;
    QDoubleSpinBox *m_longitude = nullptr;
    QLineEdit *m_locationSearch = nullptr;
    QComboBox *m_locationResults = nullptr;
    QLabel *m_locationStatus = nullptr;
    QPushButton *m_locationSearchButton = nullptr;
    QNetworkAccessManager *m_network = nullptr;
    QNetworkReply *m_locationReply = nullptr;
    QLabel *m_sunTimes = nullptr;
    QWidget *m_scheduleRows = nullptr;
    QVBoxLayout *m_scheduleLayout = nullptr;
    QVector<ScheduleEntry> m_schedule;

    QHash<QString, QString> m_vars; // KEY -> unquoted value, read from klass
    QString m_script;
    QString m_scriptText;
    QStringList m_modes;
    QStringList m_customModes;
    QLineEdit *m_fields[FieldCount] = {};
    QPushButton *m_autoButton = nullptr;
    QPushButton *m_setupAuto = nullptr;
    QProcess *m_process = nullptr;
    QProcess *m_scheduleCheckProcess = nullptr;
    QProcess *m_generateProcess = nullptr;
    QSet<QProcess *> m_asyncProcesses;
    quint64 m_scheduleCheckSerial = 0;
    quint64 m_autoActionSerial = 0;
    quint64 m_generateRequest = 0;
    int m_scheduleInstalledKnown = -1;
    bool m_autoExplicit = false;
    bool m_applyQueued = false;
    qint64 m_applyStartedMs = 0;
    QFileSystemWatcher *m_activeModeWatcher = nullptr;
    QString m_appliedMode;
    bool m_loaded = false;
    bool m_dirty = false;
    bool m_loadingFields = false;
    bool m_autoOn = false;
    ThemePreviewContext m_currentPreviewContext;
    bool m_previewContextValid = false;
    QString m_lastModePreviewSignature;
    QString m_lastAppearanceButtonStyleSignature;
};
