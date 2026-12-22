#include "ThemePanel.h"

#include "ReconfigureEffects.h"
#include "SharedTheme.h"

#include <QColorDialog>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTextStream>

#include <utility>

WallpaperPreview::WallpaperPreview(QWidget *parent)
    : QLabel(parent)
{
    setMinimumSize(300, 160);
    setFixedHeight(160);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAlignment(Qt::AlignCenter);
    setCursor(Qt::PointingHandCursor);
    setStyleSheet(QStringLiteral("QLabel { background: transparent; border: none; color: palette(mid); }"));
    setText(tr("No Wallpaper Selected"));
}

void WallpaperPreview::setWallpaper(const QString &path)
{
    if (path == m_path) {
        return;
    }
    m_path = path;
    if (path.isEmpty()) {
        m_full = QPixmap();
        m_rounded = QPixmap();
        setText(tr("No Wallpaper Selected"));
        update();
        return;
    }
    auto it = m_cache.constFind(path);
    if (it != m_cache.constEnd()) {
        m_full = it.value();
    } else if (QFile::exists(path)) {
        const QPixmap p(path);
        if (!p.isNull()) {
            m_cache.insert(path, p);
            m_full = p;
        } else {
            m_full = QPixmap();
        }
    } else {
        m_full = QPixmap();
    }
    if (m_full.isNull()) {
        m_rounded = QPixmap();
        setText(tr("No Wallpaper Selected"));
        update();
        return;
    }
    m_cache.clear(); // one decoded wallpaper is enough to keep in memory
    m_cache.insert(path, m_full);
    rescale();
    update();
}

void WallpaperPreview::rescale()
{
    if (m_full.isNull()) {
        m_rounded = QPixmap();
        return;
    }
    const QPixmap scaled = m_full.scaled(size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QPixmap rounded(scaled.size());
    rounded.fill(Qt::transparent);
    QPainterPath clip;
    clip.addRoundedRect(QRectF(0, 0, scaled.width(), scaled.height()), 8, 8);
    QPainter p(&rounded);
    p.setRenderHint(QPainter::Antialiasing);
    p.setClipPath(clip);
    p.drawPixmap(0, 0, scaled);
    p.end();
    m_rounded = rounded;
}

void WallpaperPreview::paintEvent(QPaintEvent *e)
{
    if (m_rounded.isNull()) {
        QLabel::paintEvent(e);
        return;
    }
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.drawPixmap((width() - m_rounded.width()) / 2, (height() - m_rounded.height()) / 2, m_rounded);
    p.end();
}

void WallpaperPreview::resizeEvent(QResizeEvent *e)
{
    QLabel::resizeEvent(e);
    if (!m_full.isNull()) {
        rescale();
    }
}

void WallpaperPreview::mouseReleaseEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton && m_clicked) {
        m_clicked();
    }
    QLabel::mouseReleaseEvent(e);
}

namespace
{
const char *kStandardModes[] = {"MORNING", "NOON", "AFTERNOON", "EVENING", "NIGHT"};
const int kStandardCount = 5;

// The keys in blsw stay upper case (MORNING_TINT); the combo shows them title-cased like sttm
// did ("Noon", "Midnight_Blue"). The key is kept in the item's user data.
QString modeLabel(const QString &mode)
{
    QStringList parts = mode.toLower().split(QLatin1Char('_'));
    for (QString &p : parts) {
        if (!p.isEmpty()) {
            p[0] = p[0].toUpper();
        }
    }
    return parts.join(QLatin1Char('_'));
}

QString unquote(const QString &v)
{
    if (v.size() >= 2 && v.startsWith(QLatin1Char('"')) && v.endsWith(QLatin1Char('"'))) {
        QString s = v.mid(1, v.size() - 2);
        s.replace(QStringLiteral("\\\""), QStringLiteral("\""));
        s.replace(QStringLiteral("\\$"), QStringLiteral("$"));
        s.replace(QStringLiteral("\\`"), QStringLiteral("`"));
        s.replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
        return s;
    }
    return v;
}

QString escape(const QString &s)
{
    QString v = s;
    v.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    v.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    v.replace(QLatin1Char('$'), QStringLiteral("\\$"));
    v.replace(QLatin1Char('`'), QStringLiteral("\\`"));
    return v;
}

} // namespace

ThemePanel::ThemePanel(QObject *parent)
    : QObject(parent)
{
    m_widget = new QWidget;
    auto *top = new QVBoxLayout(m_widget);
    top->setContentsMargins(0, 0, 0, 0);

    auto *modes = new QGroupBox(tr("Mode"), m_widget);
    auto *modeLayout = new QHBoxLayout(modes);
    m_modeCombo = new QComboBox(modes);
    modeLayout->addWidget(m_modeCombo, 1);
    auto *add = new QPushButton(tr("Add…"), modes);
    auto *remove = new QPushButton(tr("Remove"), modes);
    m_autoButton = new QPushButton(tr("Auto"), modes);
    m_autoButton->setCheckable(true);
    m_setupAuto = new QPushButton(tr("Set up schedule…"), modes);
    modeLayout->addWidget(add);
    modeLayout->addWidget(remove);
    modeLayout->addWidget(m_autoButton);
    modeLayout->addWidget(m_setupAuto);
    top->addWidget(modes);

    auto *appearance = new QGroupBox(tr("Appearance"), m_widget);
    auto *form = new QFormLayout(appearance);
    m_preview = new WallpaperPreview(appearance);
    form->addRow(m_preview);
    const char *labels[FieldCount] = {"Glass tint", "Outline (active)", "Outline (inactive)", "Shadow (active)",
                                      "Shadow (inactive)", "Wallpaper", "Fastfetch logo", "Fastfetch colour",
                                      "OpenRGB profile", "Keyboard colour"};
    for (int i = 0; i < FieldCount; ++i) {
        m_fields[i] = new QLineEdit(appearance);
        form->addRow(tr(labels[i]), m_fields[i]);
    }
    auto *appearanceButtons = new QHBoxLayout;
    auto *browse = new QPushButton(tr("Browse wallpaper…"), appearance);
    auto *generate = new QPushButton(tr("Generate from wallpaper"), appearance);
    auto *accent = new QPushButton(tr("Pick accent colour…"), appearance);
    appearanceButtons->addWidget(browse);
    appearanceButtons->addWidget(generate);
    appearanceButtons->addWidget(accent);
    form->addRow(QString(), appearanceButtons);
    top->addWidget(appearance);

    auto *schedule = new QGroupBox(tr("Schedule"), m_widget);
    auto *hours = new QHBoxLayout(schedule);
    const char *hourNames[kStandardCount] = {"Morning", "Noon", "Afternoon", "Evening", "Night"};
    for (int i = 0; i < kStandardCount; ++i) {
        m_hours[i] = new QSpinBox(schedule);
        m_hours[i]->setRange(0, 23);
        m_hours[i]->setPrefix(QStringLiteral("%1: ").arg(tr(hourNames[i])));
        hours->addWidget(m_hours[i]);
    }
    top->addWidget(schedule);

    auto *applyRow = new QHBoxLayout;
    auto *apply = new QPushButton(tr("Apply theme"), m_widget);
    apply->setDefault(true);
    applyRow->addWidget(apply);
    applyRow->addStretch(1);
    top->addLayout(applyRow);
    top->addStretch(1);

    auto fieldChanged = [this] { m_dirty = true; };
    for (QLineEdit *e : m_fields) {
        connect(e, &QLineEdit::textEdited, this, fieldChanged);
    }
    for (QSpinBox *s : m_hours) {
        connect(s, &QSpinBox::valueChanged, this, fieldChanged);
    }
    connect(m_modeCombo, &QComboBox::currentIndexChanged, this, [this] { refreshFields(); });
    connect(add, &QPushButton::clicked, this, &ThemePanel::addCustomMode);
    connect(remove, &QPushButton::clicked, this, &ThemePanel::removeCustomMode);
    connect(m_autoButton, &QPushButton::clicked, this, &ThemePanel::toggleAuto);
    connect(m_setupAuto, &QPushButton::clicked, this, &ThemePanel::setupAuto);
    connect(apply, &QPushButton::clicked, this, &ThemePanel::apply);
    auto chooseWallpaper = [this] {
        const QString path = QFileDialog::getOpenFileName(m_widget, tr("Choose wallpaper"), m_fields[Wallpaper]->text());
        if (!path.isEmpty()) {
            m_fields[Wallpaper]->setText(path);
            m_dirty = true;
        }
    };
    connect(browse, &QPushButton::clicked, this, chooseWallpaper);
    m_preview->setClicked(chooseWallpaper);
    connect(m_fields[Wallpaper], &QLineEdit::textChanged, this, [this](const QString &path) { m_preview->setWallpaper(path); });
    connect(generate, &QPushButton::clicked, this, &ThemePanel::generateFromWallpaper);
    connect(accent, &QPushButton::clicked, this, &ThemePanel::pickAccent);

    m_process = new QProcess(this);
    connect(m_process, &QProcess::finished, this, &ThemePanel::onApplyFinished);
}

QString ThemePanel::scriptPath() const
{
    const QString conf = QDir::homePath() + QStringLiteral("/.config/sttm/sttm.conf");
    QFile f(conf);
    if (f.open(QIODevice::ReadOnly)) {
        const QString text = QString::fromUtf8(f.readAll());
        static const QRegularExpression re(QStringLiteral("^SCRIPT_PATH=(.*)$"), QRegularExpression::MultilineOption);
        const QRegularExpressionMatch m = re.match(text);
        if (m.hasMatch() && QFile::exists(unquote(m.captured(1)))) {
            return unquote(m.captured(1));
        }
    }
    const QString found = QStandardPaths::findExecutable(QStringLiteral("blsw"));
    return found.isEmpty() ? QDir::homePath() + QStringLiteral("/.local/bin/blsw") : found;
}

void ThemePanel::readScript()
{
    m_script = scriptPath();
    m_vars.clear();
    QFile f(m_script);
    if (!f.open(QIODevice::ReadOnly)) {
        return;
    }
    m_scriptText = QString::fromUtf8(f.readAll());
    static const QRegularExpression re(QStringLiteral("^([A-Z0-9_]+)=(.*)$"), QRegularExpression::MultilineOption);
    QHash<QString, QString> raw;
    auto it = re.globalMatch(m_scriptText);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        raw.insert(m.captured(1), unquote(m.captured(2)));
    }

    // Scheduled modes in the order the clock visits them, then custom modes alphabetically.
    QSet<QString> found;
    for (auto i = raw.constBegin(); i != raw.constEnd(); ++i) {
        if (i.key().endsWith(QStringLiteral("_TINT"))) {
            found.insert(i.key().left(i.key().size() - 5));
        }
    }
    m_modes.clear();
    m_customModes.clear();
    for (int k = 0; k < kStandardCount; ++k) {
        const QString mode = QLatin1String(kStandardModes[k]);
        if (found.remove(mode)) {
            m_modes << mode;
        }
    }
    for (const QString &mode : found) {
        m_customModes << mode;
    }
    m_customModes.sort();
    m_modes += m_customModes;

    // Only the mode keys belong to the theme editor. Everything else in blsw (BLSW_STATE_DIR,
    // MODE="$_MODE", FF_CONFIG, ...) must stay untouched: it is shell code, not a theme value.
    // Writing those back quoted/escaped as before corrupted the script and stopped mode switching.
    m_vars.clear();
    for (const QString &mode : std::as_const(m_modes)) {
        for (int f = 0; f < FieldCount; ++f) {
            const QString key = modeKey(mode, static_cast<Field>(f));
            if (raw.contains(key)) {
                m_vars.insert(key, raw.value(key));
            }
        }
    }
    for (int k = 0; k < kStandardCount; ++k) {
        const QString hourKey = QStringLiteral("%1_HOUR").arg(QLatin1String(kStandardModes[k]));
        if (raw.contains(hourKey)) {
            m_vars.insert(hourKey, raw.value(hourKey));
        }
    }
}

QString ThemePanel::modeKey(const QString &mode, Field f) const
{
    static const char *names[FieldCount] = {"TINT", "OUTLINE_COLOR_ACTIVE", "OUTLINE_COLOR_INACTIVE", "SHADOW_COLOR",
                                            "SHADOW_COLOR_INACTIVE", "WALLPAPER", "FF_LOGO", "FF_LOGO_COLOR", "RGB", "KB_COLOR"};
    return mode + QStringLiteral("_") + QString::fromLatin1(names[f]);
}

QString ThemePanel::value(const QString &mode, Field f) const
{
    return m_vars.value(modeKey(mode, f));
}

void ThemePanel::setValue(const QString &mode, Field f, const QString &v)
{
    m_vars.insert(modeKey(mode, f), v);
}

void ThemePanel::refreshFields()
{
    const QString mode = m_modeCombo->currentData().toString();
    if (mode.isEmpty()) {
        return;
    }
    for (int i = 0; i < FieldCount; ++i) {
        m_fields[i]->blockSignals(true);
        m_fields[i]->setText(value(mode, static_cast<Field>(i)));
        m_fields[i]->blockSignals(false);
    }
    m_preview->setWallpaper(m_fields[Wallpaper]->text());
    for (int i = 0; i < kStandardCount; ++i) {
        m_hours[i]->blockSignals(true);
        m_hours[i]->setValue(m_vars.value(QStringLiteral("%1_HOUR").arg(QLatin1String(kStandardModes[i]))).toInt());
        m_hours[i]->blockSignals(false);
    }
}

void ThemePanel::load()
{
    m_dirty = false;
    readScript();
    const QString previous = m_modeCombo->currentData().toString();
    m_modeCombo->blockSignals(true);
    m_modeCombo->clear();
    for (const QString &mode : std::as_const(m_modes)) {
        m_modeCombo->addItem(modeLabel(mode), mode);
    }

    // Preselect the mode blsw is currently running. With time-based auto mode the schedule
    // holds "auto", so work out the hour from blsw's own thresholds instead.
    const QString schedule = QDir::homePath() + QStringLiteral("/.blur-schedule");
    QString active;
    bool autoMode = true;
    QFile f(schedule);
    if (f.open(QIODevice::ReadOnly)) {
        const QString text = QString::fromUtf8(f.readAll());
        static const QRegularExpression modeRe(QStringLiteral("^_MODE=(.*)$"), QRegularExpression::MultilineOption);
        const QRegularExpressionMatch m = modeRe.match(text);
        if (m.hasMatch()) {
            active = m.captured(1).trimmed().toUpper();
            autoMode = active == QStringLiteral("AUTO");
        }
    }
    if (autoMode) {
        const int hour = QDateTime::currentDateTime().time().hour();
        for (int i = kStandardCount - 1; i >= 0; --i) {
            const QString mode = QLatin1String(kStandardModes[i]);
            if (hour >= m_vars.value(mode + QStringLiteral("_HOUR")).toInt()) {
                active = mode;
                break;
            }
        }
        if (active.isEmpty()) {
            active = QLatin1String(kStandardModes[kStandardCount - 1]); // before morning is night
        }
    }
    const QString selected = m_modeCombo->findData(active) >= 0 ? active : (m_modeCombo->findData(previous) >= 0 ? previous : QString());
    if (!selected.isEmpty()) {
        m_modeCombo->setCurrentIndex(m_modeCombo->findData(selected));
    }
    m_modeCombo->blockSignals(false);
    refreshFields();

    m_autoButton->blockSignals(true);
    m_autoButton->setChecked(autoMode);
    m_autoButton->blockSignals(false);
}

void ThemePanel::writeScript()
{
    if (m_script.isEmpty()) {
        return;
    }
    static const QRegularExpression lineRe(QStringLiteral("^([A-Z0-9_]+)=(.*)$"));
    QStringList out;
    const QStringList lines = m_scriptText.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QRegularExpressionMatch m = lineRe.match(line);
        if (m.hasMatch() && m_vars.contains(m.captured(1))) {
            out << QStringLiteral("%1=\"%2\"").arg(m.captured(1), escape(m_vars.value(m.captured(1))));
        } else {
            out << line;
        }
    }
    QFile f(m_script);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QTextStream(&f) << out.join(QLatin1Char('\n'));
    }
}

void ThemePanel::save()
{
    if (m_script.isEmpty()) {
        readScript();
    }
    const QString mode = m_modeCombo->currentData().toString();
    if (mode.isEmpty()) {
        return;
    }
    for (int i = 0; i < FieldCount; ++i) {
        setValue(mode, static_cast<Field>(i), m_fields[i]->text());
    }
    for (int i = 0; i < kStandardCount; ++i) {
        m_vars.insert(QStringLiteral("%1_HOUR").arg(QLatin1String(kStandardModes[i])), QString::number(m_hours[i]->value()));
    }
    writeScript();
    m_dirty = false;
}

void ThemePanel::generateFromWallpaper()
{
    const QString path = m_fields[Wallpaper]->text();
    if (path.isEmpty()) {
        QMessageBox::information(m_widget, tr("Theme"), tr("Choose a wallpaper first."));
        return;
    }
    const QString script = QStandardPaths::locate(QStandardPaths::GenericDataLocation, QStringLiteral("kiri/theme-palette.py"));
    if (script.isEmpty()) {
        QMessageBox::warning(m_widget, tr("Theme"), tr("Kiri's wallpaper colour helper is missing (kiri/theme-palette.py)."));
        return;
    }
    QProcess p;
    p.start(QStringLiteral("python3"), {script, path});
    if (!p.waitForFinished(5000)) {
        QMessageBox::warning(m_widget, tr("Theme"), tr("Could not read colours from the wallpaper."));
        return;
    }
    const QString hex = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
    const QColor accent(hex);
    if (!accent.isValid()) {
        QMessageBox::warning(m_widget, tr("Theme"), tr("Could not read colours from the wallpaper."));
        return;
    }
    const SharedTheme::Colors c = SharedTheme::derive(accent.rgb());
    m_fields[Tint]->setText(QStringLiteral("#%1").arg(c.tint, 8, 16, QLatin1Char('0')));
    m_fields[OutlineActive]->setText(SharedTheme::rgbList(c.outlineActive));
    m_fields[OutlineInactive]->setText(SharedTheme::rgbList(c.outlineInactive));
    m_fields[ShadowActive]->setText(SharedTheme::rgbList(c.shadowActive));
    m_fields[ShadowInactive]->setText(SharedTheme::rgbList(c.shadowInactive));
    m_dirty = true;
}

void ThemePanel::pickAccent()
{
    const QColor c = QColorDialog::getColor(QColor(m_fields[Tint]->text()), m_widget, tr("Accent colour"));
    if (!c.isValid()) {
        return;
    }
    const SharedTheme::Colors derived = SharedTheme::derive(c.rgb());
    m_fields[Tint]->setText(QStringLiteral("#%1").arg(derived.tint, 8, 16, QLatin1Char('0')));
    m_fields[OutlineActive]->setText(SharedTheme::rgbList(derived.outlineActive));
    m_fields[OutlineInactive]->setText(SharedTheme::rgbList(derived.outlineInactive));
    m_fields[ShadowActive]->setText(SharedTheme::rgbList(derived.shadowActive));
    m_fields[ShadowInactive]->setText(SharedTheme::rgbList(derived.shadowInactive));
    m_dirty = true;
}

void ThemePanel::addCustomMode()
{
    bool ok = false;
    const QString name = QInputDialog::getText(m_widget, tr("New mode"), tr("Mode name:"), QLineEdit::Normal, QString(), &ok)
                             .trimmed()
                             .toUpper()
                             .replace(QLatin1Char(' '), QLatin1Char('_'));
    if (!ok || name.isEmpty() || m_modes.contains(name)) {
        return;
    }
    static const char *keys[FieldCount] = {"TINT", "OUTLINE_COLOR_ACTIVE", "OUTLINE_COLOR_INACTIVE", "SHADOW_COLOR",
                                           "SHADOW_COLOR_INACTIVE", "WALLPAPER", "FF_LOGO", "FF_LOGO_COLOR", "RGB", "KB_COLOR"};
    QString block;
    for (int i = 0; i < FieldCount; ++i) {
        block += QStringLiteral("%1_%2=\"\"\n").arg(name, QLatin1String(keys[i]));
    }
    const QString marker = QStringLiteral("#get time");
    const int at = m_scriptText.indexOf(marker);
    m_scriptText.insert(at < 0 ? 0 : at, block);
    m_modes << name;
    m_customModes << name;
    m_modes.sort();
    m_customModes.sort();
    writeScript();
    load();
    const int index = m_modeCombo->findData(name);
    if (index >= 0) {
        m_modeCombo->setCurrentIndex(index);
    }
}

void ThemePanel::removeCustomMode()
{
    const QString mode = m_modeCombo->currentData().toString();
    if (!m_customModes.contains(mode)) {
        QMessageBox::information(m_widget, tr("Theme"), tr("Only custom modes can be removed."));
        return;
    }
    QStringList out;
    for (const QString &line : m_scriptText.split(QLatin1Char('\n'))) {
        bool drop = false;
        for (int i = 0; i < FieldCount; ++i) {
            if (line.startsWith(modeKey(mode, static_cast<Field>(i)) + QLatin1Char('='))) {
                drop = true;
            }
        }
        if (!drop) {
            out << line;
        }
    }
    m_scriptText = out.join(QLatin1Char('\n'));
    m_modes.removeAll(mode);
    m_customModes.removeAll(mode);
    for (auto i = m_vars.begin(); i != m_vars.end();) {
        if (i.key().startsWith(mode + QLatin1Char('_'))) {
            i = m_vars.erase(i);
        } else {
            ++i;
        }
    }
    writeScript();
    load();
}

void ThemePanel::toggleAuto()
{
    if (m_process->state() != QProcess::NotRunning) {
        return;
    }
    save();
    m_process->start(scriptPath(), {QStringLiteral("auto")});
}

void ThemePanel::apply()
{
    if (m_process->state() != QProcess::NotRunning) {
        return;
    }
    save();
    m_process->start(scriptPath(), {m_modeCombo->currentData().toString().toLower()});
}

// sttm's _setup_auto_timer(), folded in: install the hourly systemd user timer (or a cron
// entry when there is no user bus) that runs blsw auto, so modes keep following the clock
// without sttm being open.
void ThemePanel::setupAuto()
{
    if (QMessageBox::question(m_widget, tr("Theme"), tr("Install an hourly schedule that switches modes automatically?"),
                              QMessageBox::Yes | QMessageBox::No)
        != QMessageBox::Yes) {
        return;
    }
    save();
    const QString script = scriptPath();
    const QString escaped = script;
    QString env;
    for (const char *var : {"DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY"}) {
        const QByteArray v = qgetenv(var);
        if (!v.isEmpty()) {
            env += QStringLiteral("Environment=%1=%2\n").arg(QLatin1String(var), QString::fromLocal8Bit(v));
        }
    }
    auto run = [](const QString &cmd, const QStringList &args, const QString &input = QString()) {
        QProcess p;
        p.start(cmd, args);
        if (!input.isEmpty()) {
            p.waitForStarted();
            p.write(input.toUtf8());
            p.closeWriteChannel();
        }
        p.waitForFinished(5000);
        return p.exitCode() == 0;
    };

    const bool systemd = !qgetenv("XDG_RUNTIME_DIR").isEmpty() && run(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("status")});
    if (systemd) {
        const QString dir = QDir::homePath() + QStringLiteral("/.config/systemd/user");
        QDir().mkpath(dir);
        const QString service = QStringLiteral("[Unit]\nDescription=BlurSwitch Auto Mode\nAfter=graphical-session.target\n\n[Service]\nType=oneshot\nExecStart=\"%1\" auto\n%2[Install]\nWantedBy=default.target")
                                    .arg(escaped, env);
        const QString timer = QStringLiteral("[Unit]\nDescription=BlurSwitch Auto Mode Timer\n\n[Timer]\nOnCalendar=hourly\nPersistent=true\n\n[Install]\nWantedBy=timers.target");
        const bool openrgb = QFile::exists(dir + QStringLiteral("/openrgb.service"));
        QString login = QStringLiteral("[Unit]\nDescription=BlurSwitch Auto Mode (Login)\nAfter=graphical-session.target")
                        + (openrgb ? QStringLiteral(" openrgb.service\nRequires=openrgb.service") : QString())
                        + QStringLiteral("\n\n[Service]\nType=oneshot\nEnvironmentFile=%h/.blur-schedule\nExecStart=%1 ${_MODE}\n%2[Install]\nWantedBy=graphical-session.target")
                              .arg(escaped, env);
        auto writeUnit = [&dir](const QString &name, const QString &body) {
            QFile f(dir + QLatin1Char('/') + name);
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                QTextStream(&f) << body;
            }
        };
        writeUnit(QStringLiteral("blurswitch-auto.service"), service);
        writeUnit(QStringLiteral("blurswitch-auto.timer"), timer);
        writeUnit(QStringLiteral("blurswitch-auto-login.service"), login);
        run(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("daemon-reload")});
        run(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("enable"), QStringLiteral("blurswitch-auto.timer")});
        run(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("start"), QStringLiteral("blurswitch-auto.timer")});
        run(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("enable"), QStringLiteral("blurswitch-auto-login.service")});

        QProcess linger;
        linger.start(QStringLiteral("loginctl"), {QStringLiteral("show-user"), QString::fromLocal8Bit(qgetenv("USER")), QStringLiteral("--property=Linger")});
        linger.waitForFinished(3000);
        if (!QString::fromUtf8(linger.readAllStandardOutput()).contains(QStringLiteral("Linger=yes"))) {
            if (QMessageBox::question(m_widget, tr("Theme"), tr("Auto mode needs lingering to keep the timer running after logout. Enable it?"),
                                      QMessageBox::Yes | QMessageBox::No)
                == QMessageBox::Yes) {
                run(QStringLiteral("loginctl"), {QStringLiteral("enable-linger")});
            }
        }
        QMessageBox::information(m_widget, tr("Theme"), tr("Hourly auto mode installed."));
    } else if (!QStandardPaths::findExecutable(QStringLiteral("crontab")).isEmpty()) {
        QProcess list;
        list.start(QStringLiteral("crontab"), {QStringLiteral("-l")});
        list.waitForFinished(3000);
        QString cron = QString::fromUtf8(list.readAllStandardOutput());
        if (!cron.contains(QStringLiteral("blsw"))) {
            if (!cron.isEmpty() && !cron.endsWith(QLatin1Char('\n'))) {
                cron += QLatin1Char('\n');
            }
            cron += QStringLiteral("0 * * * * \"%1\" auto\n").arg(script);
            QProcess set;
            set.start(QStringLiteral("crontab"), {QStringLiteral("-")});
            set.waitForStarted();
            set.write(cron.toUtf8());
            set.closeWriteChannel();
            set.waitForFinished(3000);
        }
        QMessageBox::information(m_widget, tr("Theme"), tr("Hourly auto mode installed via cron."));
    } else {
        QMessageBox::warning(m_widget, tr("Theme"), tr("No systemd user session or crontab found; auto mode was not installed."));
    }
}

void ThemePanel::onApplyFinished(int exitCode, QProcess::ExitStatus status)
{
    Q_UNUSED(exitCode);
    Q_UNUSED(status);
    // blsw has written [Effect-blurplus]/[Round-Corners] and reloaded the external effects;
    // tell Kiri's own effects to pick up the same palette now rather than at next login.
    ReconfigureEffects::send();
}
