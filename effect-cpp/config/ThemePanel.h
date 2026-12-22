/*
    The Theme tab in Kiri's settings page: sttm's mode editor folded into Kiri's own config UI.

    sttm kept every mode's values as KEY="value" lines inside blsw and edited that script as its
    database. Keeping that format means existing sttm installs, custom modes, the systemd timer
    and the blsw CLI keep working - Kiri just becomes the place you edit them, and Apply runs
    blsw so the wallpaper, OpenRGB, keyboard, fastfetch, pyroclear and Yakuake side effects stay
    exactly the same. No sttm window, no duplicated colour state.

    License: GPL-3.0-or-later.
*/
#pragma once

#include <QComboBox>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QPixmap>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QString>
#include <QStringList>
#include <QVBoxLayout>
#include <QWidget>

#include <functional>

// sttm's WallpaperPreview: a rounded, aspect-correct thumbnail of the selected wallpaper.
// Clicking it opens the file picker.
class WallpaperPreview : public QLabel
{
    Q_OBJECT

public:
    explicit WallpaperPreview(QWidget *parent = nullptr);

    void setWallpaper(const QString &path);
    void setClicked(std::function<void()> clicked) { m_clicked = std::move(clicked); }

protected:
    void paintEvent(QPaintEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;

private:
    void rescale();

    QString m_path;
    QPixmap m_full;
    QPixmap m_rounded;
    QHash<QString, QPixmap> m_cache;
    std::function<void()> m_clicked;
};

class ThemePanel : public QObject
{
    Q_OBJECT

public:
    explicit ThemePanel(QObject *parent = nullptr);

    QWidget *widget() const { return m_widget; }
    void load();
    void save();
    void apply();

private:
    enum Field { Tint, OutlineActive, OutlineInactive, ShadowActive, ShadowInactive, Wallpaper, FfLogo, FfLogoColor, Rgb, Keyboard, FieldCount };

    QString modeKey(const QString &mode, Field f) const;
    QString value(const QString &mode, Field f) const;
    void setValue(const QString &mode, Field f, const QString &v);
    void refreshFields();
    void generateFromWallpaper();
    void pickAccent();
    void pickColor(QLineEdit *target, bool withAlpha);
    void addCustomMode();
    void removeCustomMode();
    void toggleAuto();
    void setupAuto();
    void onApplyFinished(int exitCode, QProcess::ExitStatus status);
    QString scriptPath() const;
    void readScript();
    void writeScript();

    QWidget *m_widget = nullptr;
    WallpaperPreview *m_preview = nullptr;
    QComboBox *m_modeCombo = nullptr;
    QHash<QString, QString> m_vars; // KEY -> unquoted value, read from blsw
    QString m_script;
    QString m_scriptText;
    QStringList m_modes;
    QStringList m_customModes;
    QLineEdit *m_fields[FieldCount] = {};
    QSpinBox *m_hours[5] = {};
    QPushButton *m_autoButton = nullptr;
    QPushButton *m_setupAuto = nullptr;
    QProcess *m_process = nullptr;
    bool m_dirty = false;
};
