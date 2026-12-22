/*
    Klass's Appearance tab embeds the settings of the two effects Klass builds and controls itself:
    Glass (blur/refraction/tint) and Rounded Corners (corners/outlines, with Klass's urgent outline
    extension and without its shadow, which Klass decorations draws). Their own KDE settings pages
    are not installed; these panels write the same kwinrc groups and Klass owns the on/off switches.
    License: GPL-3.0-or-later.
*/
#pragma once

#include <QColor>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QVector>
#include <QWidget>

#include "ui_blur_config.h"
#include "ui_KCM.h"

#include "KlassGlassConfig.h"
#include "KlassRoundedConfig.h"
#include "ThemePanel.h"

class QCheckBox;
class KColorButton;
class QSpinBox;
class KConfigDialogManager;
class QGroupBox;
class QToolButton;
class SettingsSearch;

class GlassSettingsPanel : public QObject
{
    Q_OBJECT

public:
    explicit GlassSettingsPanel(QObject *parent = nullptr, const QString &sidebarName = QStringLiteral("glassSidebar"),
                                bool modeOverrides = false);
    QWidget *widget() const { return m_widget; }
    bool isEnabled() const;
    bool isDirty() const { return m_dirty; }
    void clearDirty() { m_dirty = false; }
    void setEnabledState(bool enabled);
    SettingsSearch *filter() const { return m_filter; }
    int previewBlurStrength() const;
    int previewNoiseStrength() const;
    double previewBrightness() const;
    double previewContrast() const;
    double previewSaturation() const;
    void load();
    void loadForMode(const QString &mode);
    void save();
    void saveForMode(const QString &mode);
    void defaults();
    void setPreviewContext(const ThemePreviewContext &context);

Q_SIGNALS:
    void modified();
    void enabledChanged(bool enabled);

private:
    struct ResetControl
    {
        QWidget *widget = nullptr;
        QToolButton *button = nullptr;
        QByteArray property;
        QString key;
    };
    void updateControls();
    void updateEnabledControls();
    void setupResetControls();
    void refreshResetControls();
    void resetControl(int index);
    void applyOverrides(const QJsonObject &overrides);
    QJsonObject collectOverrides() const;
    void refreshPreview();

    QWidget *m_widget = nullptr;
    QWidget *m_content = nullptr;
    QCheckBox *m_enabled = nullptr;
    Ui::BlurEffectConfig ui;
    KlassSettings::GlassConfig m_config;
    KlassSettings::GlassConfig m_defaultConfig;
    KConfigDialogManager *m_manager = nullptr;
    SettingsSearch *m_filter = nullptr;
    QVector<ResetControl> m_resetControls;
    ThemeModePreview *m_preview = nullptr;
    ThemePreviewContext m_previewContext;
    bool m_modeOverrides = false;
    bool m_dirty = false;
};

class RoundedCornersSettingsPanel : public QObject
{
    Q_OBJECT

public:
    explicit RoundedCornersSettingsPanel(QObject *parent = nullptr, const QString &sidebarName = QStringLiteral("roundedSidebar"),
                                         bool modeOverrides = false);
    QWidget *widget() const { return m_widget; }
    bool isEnabled() const;
    bool isDirty() const { return m_dirty; }
    void clearDirty() { m_dirty = false; }
    void setEnabledState(bool enabled);
    SettingsSearch *filter() const { return m_filter; }
    double previewCornerRadius() const;
    double previewOutlineThickness() const;
    double previewSecondOutlineThickness() const;
    double previewOuterOutlineThickness() const;
    QColor previewOutlineColor() const;
    QColor previewSecondOutlineColor() const;
    QColor previewOuterOutlineColor() const;
    void load();
    void loadForMode(const QString &mode);
    void save();
    void saveForMode(const QString &mode);
    void defaults();
    void setPreviewContext(const ThemePreviewContext &context);

Q_SIGNALS:
    void modified();

private Q_SLOTS:
    void updateColors();
    void updateWindows() const;
    void outlineGroupToggled(bool value) const;

private:
    struct ResetControl
    {
        QWidget *widget = nullptr;
        QToolButton *button = nullptr;
        QByteArray property;
        QString key;
        QString listKind;
    };
    void loadUi() const;
    void updateUrgentControls();
    void updateEnabledControls();
    void setupResetControls();
    void refreshResetControls();
    void resetControl(int index);
    void applyOverrides(const QJsonObject &overrides);
    QJsonObject collectOverrides() const;
    void refreshPreview();

    QWidget *m_widget = nullptr;
    QWidget *m_content = nullptr;
    QCheckBox *m_enabled = nullptr;
    Ui::Form ui;
    KlassSettings::RoundedConfig m_config;
    KlassSettings::RoundedConfig m_defaultConfig;
    KConfigDialogManager *m_manager = nullptr;
    QGroupBox *m_urgentGroup = nullptr;
    QCheckBox *m_urgentEnabled = nullptr;
    KColorButton *m_urgentColor = nullptr;
    QSpinBox *m_urgentAlpha = nullptr;
    QCheckBox *m_urgentGradient = nullptr;
    KColorButton *m_urgentColor2 = nullptr;
    QSpinBox *m_urgentAngle = nullptr;
    SettingsSearch *m_filter = nullptr;
    QVector<ResetControl> m_resetControls;
    ThemeModePreview *m_preview = nullptr;
    ThemePreviewContext m_previewContext;
    bool m_modeOverrides = false;
    bool m_dirty = false;
};
