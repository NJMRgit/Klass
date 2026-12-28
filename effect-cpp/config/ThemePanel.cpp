#include "ThemePanel.h"

#include "EffectPanels.h"
#include "ReconfigureEffects.h"
#include "SharedTheme.h"
#include "SettingsSearch.h"
#include "ThemeStorage.h"

#include <algorithm>
#include <cmath>

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QColorDialog>
#include <QCryptographicHash>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QImageReader>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QMutex>
#include <QMouseEvent>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QRunnable>
#include <QSaveFile>
#include <QScrollArea>
#include <QSet>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStyle>
#include <QTabWidget>
#include <QTextStream>
#include <QThreadPool>
#include <QTimeEdit>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QUrlQuery>

#include <KColorScheme>
#include <KConfigGroup>
#include <KSharedConfig>

#include <memory>
#include <tuple>
#include <utility>

namespace
{
constexpr double kPi = 3.14159265358979323846;
const char *kStandardModes[] = {"MORNING", "NOON", "AFTERNOON", "EVENING", "NIGHT"};
const int kStandardCount = 5;

// The keys in klass stay upper case (MORNING_TINT); the UI shows them title-cased as the theme script does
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

// The theme script stores wallpaper paths as shell values ("$HOME/..." in tools/klass), while
// Qt file APIs and the preview helpers need a real path. Expand only a leading ~ or $HOME so a
// path saved from the settings page is written back as an absolute path (escape() would turn
// "$HOME" into a literal \$HOME otherwise).
QString expandUserPath(const QString &path)
{
    if (path == QLatin1String("~") || path.startsWith(QLatin1String("~/"))) {
        return QDir::homePath() + path.mid(1);
    }
    if (path == QLatin1String("$HOME") || path.startsWith(QLatin1String("$HOME/"))) {
        return QDir::homePath() + path.mid(5);
    }
    if (path == QLatin1String("${HOME}") || path.startsWith(QLatin1String("${HOME}/"))) {
        return QDir::homePath() + path.mid(7);
    }
    return path;
}

// Mode names become both script variable prefixes and (in tools/klass) shell identifiers: allow only the parser's
// exact shape so no other shell metacharacter can ever be written.
bool validScriptKey(const QString &key)
{
    static const QRegularExpression re(QStringLiteral("^[A-Z][A-Z0-9_]*$"));
    return key.size() <= 128 && re.match(key).hasMatch();
}

bool writeTextFileAtomic(const QString &path, const QByteArray &data, bool keepMode, QString *error)
{
    const QFileInfo info(path);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) {
            *error = file.errorString();
        }
        return false;
    }
    const QFileDevice::Permissions permissions = (keepMode && info.exists())
        ? info.permissions()
        : (QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadGroup | QFileDevice::ReadOther);
    file.setPermissions(permissions);
    if (file.write(data) != data.size()) {
        if (error) {
            *error = file.errorString();
        }
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        if (error) {
            *error = file.errorString();
        }
        return false;
    }
    return true;
}

QString colorHex(const QColor &c)
{
    return QStringLiteral("#%1%2%3%4")
        .arg(c.alpha(), 2, 16, QLatin1Char('0'))
        .arg(c.red(), 2, 16, QLatin1Char('0'))
        .arg(c.green(), 2, 16, QLatin1Char('0'))
        .arg(c.blue(), 2, 16, QLatin1Char('0'));
}

QColor parseTint(const QString &text)
{
    const QString s = text.trimmed();
    if (s.startsWith(QLatin1Char('#')) && s.size() == 9) {
        // the theme script stores the tint as #AARRGGBB (alpha first).
        bool ok = false;
        const uint v = s.mid(1).toUInt(&ok, 16);
        if (ok) {
            return QColor((v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff, (v >> 24) & 0xff);
        }
    }
    const QColor c(s);
    return c.isValid() ? c : QColor(0, 0, 0, 0x50);
}

QColor parseRgbText(const QString &text)
{
    const QStringList parts = text.split(QLatin1Char(','), Qt::KeepEmptyParts);
    if (parts.size() >= 3) {
        bool ok1 = false, ok2 = false, ok3 = false;
        const int r = std::clamp(parts[0].trimmed().toInt(&ok1), 0, 255);
        const int g = std::clamp(parts[1].trimmed().toInt(&ok2), 0, 255);
        const int b = std::clamp(parts[2].trimmed().toInt(&ok3), 0, 255);
        if (ok1 && ok2 && ok3) {
            return QColor(r, g, b);
        }
    }
    const QColor c = parseTint(text);
    return c.isValid() ? QColor(c.red(), c.green(), c.blue()) : QColor(128, 128, 128);
}

QColor mixRgb(const QColor &from, const QColor &to, double amount)
{
    amount = std::clamp(amount, 0.0, 1.0);
    const auto channel = [amount](int a, int b) {
        return std::clamp(int(std::lround(a * (1.0 - amount) + b * amount)), 0, 255);
    };
    return QColor(channel(from.red(), to.red()), channel(from.green(), to.green()), channel(from.blue(), to.blue()));
}

// Keep the opaque mode preview in step with tools/theme-colorscheme.py: 0 is the dark
// Window background (18% theme over the Klass base), 100 the light pastel (47% theme
// into white), and the slider interpolates between them.
QColor opaqueWindowColor(const QColor &activeTheme, int lightness)
{
    const double t = std::clamp(lightness, 0, 100) / 100.0;
    if (t <= 0.0) {
        return mixRgb(QColor(35, 35, 35), activeTheme, 0.18);
    }
    if (t >= 1.0) {
        return mixRgb(QColor(255, 255, 255), activeTheme, 0.47);
    }
    return mixRgb(mixRgb(QColor(35, 35, 35), activeTheme, 0.18),
                  mixRgb(QColor(255, 255, 255), activeTheme, 0.47), t);
}

QPixmap colorSwatch(const QColor &color)
{
    constexpr int size = 18;
    QPixmap pix(size, size);
    pix.fill(Qt::transparent);
    QPainter painter(&pix);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(QColor(0, 0, 0, 110), 1.0));
    painter.setBrush(QColor(color.red(), color.green(), color.blue()));
    painter.drawRoundedRect(QRectF(0.5, 0.5, size - 1.0, size - 1.0), 2.0, 2.0);
    painter.end();
    return pix;
}

void blurImage(QImage &image, int radius)
{
    if (image.isNull() || radius <= 0) {
        return;
    }
    if (image.format() != QImage::Format_ARGB32) {
        image = image.convertToFormat(QImage::Format_ARGB32);
    }
    const int w = image.width();
    const int h = image.height();
    if (w <= 0 || h <= 0) {
        return;
    }
    QImage tmp(w, h, image.format());
    const int span = 2 * radius + 1;
    const auto pass = [&](const QImage &src, QImage &dst, bool horizontal) {
        const int outer = horizontal ? h : w;
        const int inner = horizontal ? w : h;
        for (int o = 0; o < outer; ++o) {
            const auto at = [&](int i) -> QRgb {
                i = std::clamp(i, 0, inner - 1);
                return horizontal ? reinterpret_cast<const QRgb *>(src.constScanLine(o))[i]
                                  : reinterpret_cast<const QRgb *>(src.constScanLine(i))[o];
            };
            long long sr = 0, sg = 0, sb = 0, sa = 0;
            for (int i = -radius; i <= radius; ++i) {
                const QRgb c = at(i);
                sr += qRed(c);
                sg += qGreen(c);
                sb += qBlue(c);
                sa += qAlpha(c);
            }
            for (int i = 0; i < inner; ++i) {
                const QRgb out = qRgba(int(sr / span), int(sg / span), int(sb / span), int(sa / span));
                if (horizontal) {
                    reinterpret_cast<QRgb *>(dst.scanLine(o))[i] = out;
                } else {
                    reinterpret_cast<QRgb *>(dst.scanLine(i))[o] = out;
                }
                const QRgb leave = at(i - radius);
                const QRgb enter = at(i + radius + 1);
                sr += qRed(enter) - qRed(leave);
                sg += qGreen(enter) - qGreen(leave);
                sb += qBlue(enter) - qBlue(leave);
                sa += qAlpha(enter) - qAlpha(leave);
            }
        }
    };
    pass(image, tmp, true);
    pass(tmp, image, false);
}

void adjustImageForGlass(QImage &image, double brightness, double contrast, double saturation, int noiseStrength)
{
    if (image.isNull()) {
        return;
    }
    if (image.format() != QImage::Format_ARGB32) {
        image = image.convertToFormat(QImage::Format_ARGB32);
    }
    const int w = image.width();
    const int h = image.height();
    const double noiseAmount = std::max(0, noiseStrength) * 0.01;
    for (int y = 0; y < h; ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const QRgb c = line[x];
            double r = qRed(c) / 255.0;
            double g = qGreen(c) / 255.0;
            double b = qBlue(c) / 255.0;
            const double lum = 0.2126 * r + 0.7152 * g + 0.0722 * b;
            r = lum + (r - lum) * saturation;
            g = lum + (g - lum) * saturation;
            b = lum + (b - lum) * saturation;
            r = (r - 0.5) * contrast + 0.5;
            g = (g - 0.5) * contrast + 0.5;
            b = (b - 0.5) * contrast + 0.5;
            r *= brightness;
            g *= brightness;
            b *= brightness;
            if (noiseAmount > 0.0) {
                const quint32 hash = quint32(x * 73856093) ^ quint32(y * 19349663);
                const double n = (double(hash & 0xffu) / 255.0 - 0.5) * 2.0 * noiseAmount;
                r += n;
                g += n;
                b += n;
            }
            line[x] = qRgba(int(std::clamp(r, 0.0, 1.0) * 255.0), int(std::clamp(g, 0.0, 1.0) * 255.0),
                            int(std::clamp(b, 0.0, 1.0) * 255.0), qAlpha(c));
        }
    }
}

bool parseBoolValue(const QString &text, bool fallback)
{
    const QString s = text.trimmed().toLower();
    if (s.isEmpty()) {
        return fallback;
    }
    return !(s == QLatin1String("false") || s == QLatin1String("0") || s == QLatin1String("off") || s == QLatin1String("no"));
}

double parseDoubleValue(const QString &text, double fallback)
{
    bool ok = false;
    const double v = text.trimmed().toDouble(&ok);
    return ok ? v : fallback;
}

int parseIntValue(const QString &text, int fallback)
{
    bool ok = false;
    const int v = text.trimmed().toInt(&ok);
    if (ok) {
        return v;
    }
    return int(std::lround(parseDoubleValue(text, fallback)));
}

// LIGHT_THEME is a 0..100 dark-to-light amount. Older scripts stored a boolean;
// keep reading those (false/off -> 0, true/on -> 100) when a mode is first loaded.
int parseLightThemeValue(const QString &text, int fallback = 0)
{
    const QString s = text.trimmed().toLower();
    if (s.isEmpty()) {
        return fallback;
    }
    if (s == QLatin1String("true") || s == QLatin1String("yes") || s == QLatin1String("on")) {
        return 100;
    }
    if (s == QLatin1String("false") || s == QLatin1String("no") || s == QLatin1String("off")) {
        return 0;
    }
    bool ok = false;
    const double v = s.toDouble(&ok);
    if (!ok) {
        return fallback;
    }
    return std::clamp(int(std::lround(v)), 0, 100);
}

double mapTime(double t, double r1, double r2, double a1, double a2)
{
    if (std::abs(r2 - r1) < 1e-6) {
        return a1;
    }
    return a1 + (t - r1) * (a2 - a1) / (r2 - r1);
}

QString configHome()
{
    const QString xdg = qEnvironmentVariable("XDG_CONFIG_HOME");
    return xdg.isEmpty() ? QDir::homePath() + QStringLiteral("/.config") : xdg;
}

QString stateHome()
{
    const QString xdg = qEnvironmentVariable("XDG_STATE_HOME");
    return xdg.isEmpty() ? QDir::homePath() + QStringLiteral("/.local/state") : xdg;
}

QString klassSchedulePath()
{
    return stateHome() + QStringLiteral("/klass/schedule");
}

QString legacySchedulePath()
{
    return QDir::homePath() + QStringLiteral("/.klass-schedule");
}

QString activeScheduleFile()
{
    const QString current = klassSchedulePath();
    if (QFileInfo::exists(current)) {
        return current;
    }
    const QString legacy = legacySchedulePath();
    return QFileInfo::exists(legacy) ? legacy : current;
}

QString readKlassSchedule()
{
    for (const QString &path : {klassSchedulePath(), legacySchedulePath()}) {
        const QFileInfo info(path);
        if (!info.isFile()) {
            continue;
        }
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            return QString::fromUtf8(file.readAll());
        }
    }
    return {};
}

QColor colorWithAlpha(const QColor &base, int alpha)
{
    QColor c = base;
    c.setAlpha(alpha);
    return c;
}

constexpr int kModePreviewWidth = 280;
constexpr int kModePreviewHeight = 145;

// Decode a wallpaper at the size a preview needs instead of loading the full 4K
// image for every mode card. The decoded thumbnail is cached on disk so opening
// the settings page again (or showing another preview of the same wallpaper)
// does not decode it again.
QString wallpaperCacheFile(const QString &path, const QSize &target)
{
    const QFileInfo info(path);
    const QString key = QStringLiteral("%1|%2|%3|%4x%5")
                            .arg(path)
                            .arg(info.size())
                            .arg(info.lastModified().toMSecsSinceEpoch())
                            .arg(target.width())
                            .arg(target.height());
    const QString cacheRoot = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/klass/previews");
    return cacheRoot + QLatin1Char('/')
        + QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex()) + QStringLiteral(".png");
}

QImage loadWallpaperImage(const QString &path, const QSize &target)
{
    if (path.isEmpty() || !QFile::exists(path)) {
        return QImage();
    }
    const QString cacheFile = wallpaperCacheFile(path, target);
    static QMutex cacheMutex;
    {
        QMutexLocker lock(&cacheMutex);
        QImage cached(cacheFile);
        if (!cached.isNull()) {
            return cached;
        }
    }
    QImageReader reader(path);
    reader.setAutoTransform(true);
    const QSize original = reader.size();
    if (original.isValid() && target.isValid()) {
        reader.setScaledSize(original.scaled(target, Qt::KeepAspectRatioByExpanding));
    }
    QImage image = reader.read();
    if (!image.isNull()) {
        QMutexLocker lock(&cacheMutex);
        QDir().mkpath(QFileInfo(cacheFile).absolutePath());
        image.save(cacheFile, "PNG");
    }
    return image;
}

// Scale and mask a wallpaper off the GUI thread; QPixmap conversion happens back on the GUI thread.
QImage renderRoundedWallpaper(const QImage &source, const QSize &logicalTarget, qreal dpr)
{
    if (source.isNull() || logicalTarget.isEmpty() || dpr <= 0.0) {
        return QImage();
    }
    const int physicalWidth = std::max(1, int(std::ceil(logicalTarget.width() * dpr)));
    const int physicalHeight = std::max(1, int(std::ceil(logicalTarget.height() * dpr)));
    const QImage scaled = source.scaled(QSize(physicalWidth, physicalHeight), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    QImage rounded(physicalWidth, physicalHeight, QImage::Format_ARGB32_Premultiplied);
    rounded.fill(Qt::transparent);
    QPainterPath clip;
    const qreal radius = 10.0 * dpr;
    clip.addRoundedRect(QRectF(0, 0, physicalWidth, physicalHeight), radius, radius);
    QPainter painter(&rounded);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.setClipPath(clip);
    painter.drawImage((physicalWidth - scaled.width()) / 2, (physicalHeight - scaled.height()) / 2, scaled);
    painter.end();
    return rounded;
}

const QIcon &undoIcon()
{
    static const QIcon icon = QIcon::fromTheme(QStringLiteral("edit-undo"));
    return icon;
}

QIcon makePencilIcon()
{
    QIcon icon = QIcon::fromTheme(QStringLiteral("edit"));
    if (icon.isNull()) {
        icon = QIcon::fromTheme(QStringLiteral("document-edit"));
    }
    if (!icon.isNull()) {
        return icon;
    }
    QPixmap pix(32, 32);
    pix.fill(Qt::transparent);
    QPainter painter(&pix);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(60, 60, 60));
    QPainterPath pencil;
    pencil.moveTo(5, 27);
    pencil.lineTo(9, 17);
    pencil.lineTo(23, 3);
    pencil.lineTo(29, 9);
    pencil.lineTo(15, 23);
    pencil.closeSubpath();
    painter.drawPath(pencil);
    painter.end();
    return QIcon(pix);
}

QIcon darkenedIcon(const QIcon &icon)
{
    if (icon.isNull()) {
        return icon;
    }
    const QPixmap pix = icon.pixmap(64, 64);
    QImage image = pix.toImage().convertToFormat(QImage::Format_ARGB32);
    QPainter painter(&image);
    painter.setCompositionMode(QPainter::CompositionMode_SourceAtop);
    painter.fillRect(image.rect(), QColor(0, 0, 0, 150));
    painter.end();
    return QIcon(QPixmap::fromImage(image));
}

bool samePreviewOptions(const ThemePreviewOptions &a, const ThemePreviewOptions &b)
{
    return a.blurStrength == b.blurStrength && a.noiseStrength == b.noiseStrength
        && a.brightness == b.brightness && a.contrast == b.contrast && a.saturation == b.saturation
        && a.cornerRadius == b.cornerRadius && a.outlineThickness == b.outlineThickness
        && a.secondOutlineThickness == b.secondOutlineThickness
        && a.outerOutlineThickness == b.outerOutlineThickness
        && a.outlineColor == b.outlineColor && a.secondOutlineColor == b.secondOutlineColor
        && a.outerOutlineColor == b.outerOutlineColor
        && a.hasPanelOutlineColors == b.hasPanelOutlineColors;
}

bool samePreviewContext(const ThemePreviewContext &a, const ThemePreviewContext &b)
{
    return a.name == b.name && a.wallpaper == b.wallpaper && a.tint == b.tint
        && a.opaqueWindow == b.opaqueWindow && a.outlineActive == b.outlineActive
        && a.outlineInactive == b.outlineInactive && a.shadow == b.shadow
        && a.glassOn == b.glassOn && a.outlineOn == b.outlineOn && a.shadowOn == b.shadowOn
        && samePreviewOptions(a.options, b.options);
}

QString previewDoubleText(double value)
{
    return QString::number(value, 'g', 17);
}

} // namespace

QString klassSettingsOpenMarkerPath()
{
    QString dir = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (dir.isEmpty() || !QDir(dir).exists()) {
        dir = QDir::homePath() + QStringLiteral("/.cache");
    }
    QDir().mkpath(dir);
    return dir + QStringLiteral("/klass-settings-open-%1").arg(QCoreApplication::applicationPid());
}


// The translucent tile at the end of the mode grid that adds a new mode.
class AddModeTile : public QPushButton
{
public:
    explicit AddModeTile(QWidget *parent = nullptr)
        : QPushButton(parent)
    {
        setObjectName(QStringLiteral("button_ThemeAddMode"));
        setCursor(Qt::PointingHandCursor);
        setFlat(true);
        setFocusPolicy(Qt::NoFocus);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    }

    QSize sizeHint() const override { return QSize(kModePreviewWidth, kModePreviewHeight); }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        Q_UNUSED(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF box(0.5, 0.5, width() - 1.0, height() - 1.0);
        QPainterPath path;
        path.addRoundedRect(box, 9, 9);
        const bool active = isDown() || isChecked();
        painter.fillPath(path, QColor(128, 128, 128, active ? 125 : 80));
        painter.setPen(QPen(QColor(128, 128, 128, active ? 200 : 150), 1.5));
        painter.drawPath(path);
        const QPointF centre = box.center();
        const qreal arm = 16.0;
        QColor plus = palette().color(QPalette::WindowText);
        plus.setAlpha(active ? 230 : 190);
        painter.setPen(QPen(plus, 3.0, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(centre.x() - arm, centre.y()), QPointF(centre.x() + arm, centre.y()));
        painter.drawLine(QPointF(centre.x(), centre.y() - arm), QPointF(centre.x(), centre.y() + arm));
    }
};

WallpaperPreview::WallpaperPreview(QWidget *parent)
    : QLabel(parent)
{
    setMinimumSize(140, 160);
    setMaximumHeight(320);
    QSizePolicy policy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
    setAlignment(Qt::AlignCenter);
    setCursor(Qt::PointingHandCursor);
    setStyleSheet(QStringLiteral("QLabel { background: transparent; border: none; color: palette(mid); }"));
    setText(tr("No Wallpaper Selected"));
    m_rescaleTimer = new QTimer(this);
    m_rescaleTimer->setSingleShot(true);
    m_rescaleTimer->setInterval(30);
    connect(m_rescaleTimer, &QTimer::timeout, this, [this] {
        if (!m_full.isNull()) {
            requestRescale();
        }
    });
}

void WallpaperPreview::setWallpaper(const QString &rawPath)
{
    const QString path = expandUserPath(rawPath);
    if (path == m_path) {
        return;
    }
    m_path = path;
    ++m_request;
    ++m_rescaleRequest;
    m_rescalePending = false;
    if (m_rescaleTimer) {
        m_rescaleTimer->stop();
    }
    m_rounded = QPixmap();
    m_roundedSize = QSize();
    m_roundedDpr = 0.0;
    if (path.isEmpty()) {
        m_full = QImage();
        m_cache.clear();
        setText(tr("No Wallpaper Selected"));
        update();
        return;
    }
    auto it = m_cache.constFind(path);
    if (it != m_cache.constEnd() && !it.value().isNull()) {
        m_full = it.value();
        requestRescale();
        update();
        return;
    }
    if (!QFile::exists(path)) {
        m_full = QImage();
        m_cache.clear();
        setText(tr("No Wallpaper Selected"));
        update();
        return;
    }
    // Decode and cache-write the wallpaper off the GUI thread. The worker holds its own copy
    // of the path/request id; a newer selection or destruction drops its result on the floor.
    m_full = QImage();
    m_cache.clear(); // one decoded wallpaper is enough to keep in memory
    setText(QString());
    update();
    const quint64 request = m_request;
    const QPointer<WallpaperPreview> guard(this);
    QThreadPool::globalInstance()->start(QRunnable::create([guard, path, request] {
        const QImage image = loadWallpaperImage(path, QSize(900, 520));
        QCoreApplication *app = QCoreApplication::instance();
        if (!app) {
            return;
        }
        QMetaObject::invokeMethod(
            app,
            [guard, path, image, request] {
                WallpaperPreview *preview = guard.data();
                if (!preview || preview->m_path != path || preview->m_request != request) {
                    return;
                }
                if (image.isNull()) {
                    preview->m_full = QImage();
                    preview->m_rounded = QPixmap();
                    preview->m_roundedSize = QSize();
                    preview->m_roundedDpr = 0.0;
                    preview->setText(tr("No Wallpaper Selected"));
                    preview->update();
                    return;
                }
                preview->m_full = image;
                preview->m_cache.clear();
                preview->m_cache.insert(path, image);
                preview->requestRescale();
                preview->update();
            },
            Qt::QueuedConnection);
    }));
}

void WallpaperPreview::requestRescale()
{
    if (m_full.isNull()) {
        m_rounded = QPixmap();
        m_roundedSize = QSize();
        m_roundedDpr = 0.0;
        return;
    }
    const QSize target = size();
    const qreal dpr = devicePixelRatioF();
    if (target.isEmpty() || dpr <= 0.0) {
        m_rounded = QPixmap();
        m_roundedSize = QSize();
        m_roundedDpr = 0.0;
        return;
    }
    if (!m_rounded.isNull() && m_roundedSize == target && qAbs(m_roundedDpr - dpr) < 0.01) {
        return;
    }
    if (m_rescalePending && m_rescalePendingTarget == target && qAbs(m_rescalePendingDpr - dpr) < 0.01) {
        return;
    }
    m_rescalePending = true;
    m_rescalePendingTarget = target;
    m_rescalePendingDpr = dpr;
    const quint64 request = ++m_rescaleRequest;
    const QImage source = m_full;
    const QPointer<WallpaperPreview> guard(this);
    QThreadPool::globalInstance()->start(QRunnable::create([guard, source, target, dpr, request] {
        const QImage image = renderRoundedWallpaper(source, target, dpr);
        QCoreApplication *app = QCoreApplication::instance();
        if (!app) {
            return;
        }
        QMetaObject::invokeMethod(
            app,
            [guard, image, target, dpr, request] {
                WallpaperPreview *preview = guard.data();
                if (!preview || preview->m_rescaleRequest != request) {
                    return;
                }
                preview->m_rescalePending = false;
                if (preview->size() != target || qAbs(preview->devicePixelRatioF() - dpr) >= 0.01) {
                    // The widget resized while this render was in flight; let the debounce timer start another.
                    if (preview->m_rescaleTimer && !preview->m_rescaleTimer->isActive() && !preview->m_full.isNull()) {
                        preview->m_rescaleTimer->start();
                    }
                    return;
                }
                if (image.isNull()) {
                    preview->m_rounded = QPixmap();
                    preview->m_roundedSize = QSize();
                    preview->m_roundedDpr = 0.0;
                    preview->update();
                    return;
                }
                QPixmap pixmap = QPixmap::fromImage(image);
                pixmap.setDevicePixelRatio(dpr);
                preview->m_rounded = pixmap;
                preview->m_roundedSize = target;
                preview->m_roundedDpr = dpr;
                preview->update();
            },
            Qt::QueuedConnection);
    }));
}

void WallpaperPreview::paintEvent(QPaintEvent *e)
{
    if (m_rounded.isNull()) {
        if (!m_full.isNull() && m_rescaleTimer && !m_rescaleTimer->isActive()) {
            m_rescaleTimer->start();
        }
        QLabel::paintEvent(e);
        return;
    }
    if (m_roundedSize != size() || qAbs(m_roundedDpr - devicePixelRatioF()) >= 0.01) {
        // Show the previous rounded thumbnail stretched while a resize is in flight; the
        // debounced rescale replaces it with a crisp rendering when sizing settles.
        if (m_rescaleTimer && !m_rescaleTimer->isActive() && !m_full.isNull()) {
            m_rescaleTimer->start();
        }
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawPixmap(rect(), m_rounded);
        p.end();
        return;
    }
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.drawPixmap(0, 0, m_rounded);
    p.end();
}

void WallpaperPreview::resizeEvent(QResizeEvent *e)
{
    QLabel::resizeEvent(e);
    if (m_full.isNull()) {
        return;
    }
    if (m_roundedSize == size() && qAbs(m_roundedDpr - devicePixelRatioF()) < 0.01) {
        return;
    }
    // Coalesce live resize events instead of running SmoothTransformation on every step.
    if (m_rescaleTimer) {
        m_rescaleTimer->start();
    } else {
        requestRescale();
    }
}

void WallpaperPreview::mouseReleaseEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton && m_clicked) {
        m_clicked();
    }
    QLabel::mouseReleaseEvent(e);
}

ThemeModePreview::ThemeModePreview(QWidget *parent)
    : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMinimumSize(140, 96);
    setMaximumHeight(145);
    setCursor(Qt::PointingHandCursor);
    setToolTip(tr("Click to edit this mode"));
}

void ThemeModePreview::invalidateCache()
{
    m_cachePixmap = QPixmap();
    m_cacheSize = QSize();
    m_cacheDpr = 0.0;
}

void ThemeModePreview::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    invalidateCache();
    if (!m_wallpaper.isNull()) {
        m_scaled = QPixmap();
    }
}

void ThemeModePreview::setMode(const QString &name, const QString &wallpaper, const QColor &tint,
                               const QColor &opaqueWindow, bool glassOn,
                               const QColor &outlineActive, const QColor &outlineInactive, bool outlineOn,
                               const QColor &shadow, bool shadowOn, const ThemePreviewOptions &options)
{
    const QString resolvedWallpaper = expandUserPath(wallpaper);
    if (m_name == name && m_wallpaperPath == resolvedWallpaper && m_tint == tint && m_opaqueWindow == opaqueWindow
        && m_glassOn == glassOn && m_outlineActive == outlineActive && m_outlineInactive == outlineInactive
        && m_outlineOn == outlineOn && m_shadow == shadow && m_shadowOn == shadowOn
        && samePreviewOptions(m_options, options)) {
        return;
    }
    m_name = name;
    if (resolvedWallpaper != m_wallpaperPath) {
        m_wallpaperPath = resolvedWallpaper;
        ++m_wallpaperRequest;
        m_wallpaper = QPixmap();
        m_scaled = QPixmap();
        m_wallpaperPending = false;
        const QSize previewSize(kModePreviewWidth, kModePreviewHeight);
        if (!resolvedWallpaper.isEmpty() && QFile::exists(resolvedWallpaper)) {
            const QString cacheFile = wallpaperCacheFile(resolvedWallpaper, previewSize);
            if (QFileInfo::exists(cacheFile)) {
                const QImage cached(cacheFile);
                if (!cached.isNull()) {
                    m_wallpaper = QPixmap::fromImage(cached);
                }
            }
            if (m_wallpaper.isNull()) {
                m_wallpaperPending = true;
                const quint64 request = m_wallpaperRequest;
                const QPointer<ThemeModePreview> guard(this);
                QThreadPool::globalInstance()->start(QRunnable::create([guard, resolvedWallpaper, previewSize, request] {
                    const QImage image = loadWallpaperImage(resolvedWallpaper, previewSize);
                    QCoreApplication *app = QCoreApplication::instance();
                    if (!app) {
                        return;
                    }
                    QMetaObject::invokeMethod(
                        app,
                        [guard, resolvedWallpaper, image, request] {
                            ThemeModePreview *preview = guard.data();
                            if (!preview) {
                                return;
                            }
                            if (preview->m_wallpaperPath != resolvedWallpaper || preview->m_wallpaperRequest != request) {
                                return;
                            }
                            preview->m_wallpaperPending = false;
                            if (!image.isNull()) {
                                preview->m_wallpaper = QPixmap::fromImage(image);
                                preview->m_scaled = QPixmap();
                            }
                            preview->invalidateCache();
                            preview->update();
                        },
                        Qt::QueuedConnection);
                }));
            }
        }
    }
    m_tint = tint;
    m_opaqueWindow = opaqueWindow;
    m_glassOn = glassOn;
    m_outlineActive = outlineActive;
    m_outlineInactive = outlineInactive;
    m_outlineOn = outlineOn;
    m_shadow = shadow;
    m_shadowOn = shadowOn;
    m_options = options;
    invalidateCache();
    update();
}

void ThemeModePreview::setSelected(bool selected)
{
    if (m_selected == selected) {
        return;
    }
    m_selected = selected;
    setProperty("selected", selected);
    update();
}

void ThemeModePreview::setEditMode(bool edit)
{
    if (m_editMode == edit) {
        return;
    }
    m_editMode = edit;
    setProperty("editMode", edit);
    setToolTip(edit && !m_selected ? tr("Click the red cross to remove this mode") : tr("Click to edit this mode"));
    update();
}

void ThemeModePreview::ensureCache()
{
    const qreal dpr = devicePixelRatioF();
    const QFont currentFont = font();
    if (!m_cachePixmap.isNull() && m_cacheSize == size() && qAbs(m_cacheDpr - dpr) < 0.001
        && m_cacheFont == currentFont) {
        return;
    }
    const int w = width();
    const int h = height();
    m_cacheSize = size();
    m_cacheDpr = dpr;
    m_cacheFont = currentFont;
    m_cachePixmap = QPixmap();
    if (w <= 0 || h <= 0 || dpr <= 0.0) {
        return;
    }

    // Render at physical resolution and paint in logical coordinates so cached cards stay
    // crisp on HiDPI screens.
    const int physicalWidth = std::max(1, int(std::ceil(w * dpr)));
    const int physicalHeight = std::max(1, int(std::ceil(h * dpr)));
    QImage canvas(physicalWidth, physicalHeight, QImage::Format_ARGB32_Premultiplied);
    canvas.setDevicePixelRatio(dpr);
    canvas.fill(Qt::transparent);
    {
        QPainter p(&canvas);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);

        const QRectF card(0.5, 0.5, w - 1.0, h - 1.0);
        QPainterPath clip;
        clip.addRoundedRect(card, 9, 9);
        p.setClipPath(clip);

        // Draw the wallpaper or fallback gradient straight onto the cached canvas; no separate
        // full-card wallpaper layer is needed when Glass is off.
        if (!m_wallpaper.isNull()) {
            if (m_scaled.size() != size() || m_scaled.isNull()) {
                m_scaled = m_wallpaper.scaled(size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
            }
            const QRect src((m_scaled.width() - w) / 2, (m_scaled.height() - h) / 2, w, h);
            p.drawPixmap(QRect(0, 0, w, h), m_scaled, src);
        } else {
            QLinearGradient grad(card.topLeft(), card.bottomRight());
            const QColor base = m_glassOn ? m_tint : m_opaqueWindow;
            grad.setColorAt(0, base.lighter(115));
            grad.setColorAt(1, base.darker(145));
            p.fillRect(QRectF(0, 0, w, h), grad);
        }

        const QRectF window(w * 0.20, h * 0.31, w * 0.60, h * 0.49);
        QImage glassBackdrop;
        QRect glassPixelRect;
        if (m_glassOn) {
            const QRect glassRect = window.toAlignedRect().intersected(rect());
            if (!glassRect.isEmpty()) {
                const int left = int(std::floor(glassRect.x() * dpr));
                const int top = int(std::floor(glassRect.y() * dpr));
                const int right = int(std::ceil((glassRect.x() + glassRect.width()) * dpr));
                const int bottom = int(std::ceil((glassRect.y() + glassRect.height()) * dpr));
                glassPixelRect = QRect(QPoint(left, top), QPoint(right - 1, bottom - 1))
                                     .intersected(QRect(QPoint(0, 0), canvas.size()));
            }
            if (!glassPixelRect.isEmpty()) {
                glassBackdrop = canvas.copy(glassPixelRect);
                const double blurScale = std::clamp(m_options.blurStrength / 6.0, 0.15, 3.5);
                const int blurRadius = std::max(1, int(std::lround((glassPixelRect.height() / 10.0) * blurScale)));
                blurImage(glassBackdrop, blurRadius);
                adjustImageForGlass(glassBackdrop, m_options.brightness, m_options.contrast, m_options.saturation,
                                    m_options.noiseStrength);
                glassBackdrop.setDevicePixelRatio(dpr);
            }
        }

        // Keep the card readable while still showing the wallpaper.
        p.fillRect(card, QColor(0, 0, 0, 28));

        // Mode name in the top-left corner.
        QFont f = currentFont;
        f.setBold(true);
        p.setFont(f);
        const QRectF nameBox(8, 7, std::min<double>(w - 16, p.fontMetrics().horizontalAdvance(m_name) + 16), p.fontMetrics().height() + 5);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 110));
        p.drawRoundedRect(nameBox, 5, 5);
        p.setPen(Qt::white);
        p.drawText(nameBox, Qt::AlignCenter, m_name);

        const qreal radius = std::clamp(m_options.cornerRadius * 0.45, 0.0, std::min(window.width(), window.height()) / 2.0);

        if (m_shadowOn) {
            QColor shadow = m_shadow;
            shadow.setAlpha(std::max(shadow.alpha(), 110));
            for (int i = 5; i >= 1; --i) {
                p.setPen(Qt::NoPen);
                p.setBrush(colorWithAlpha(shadow, std::max(8, 38 - i * 6)));
                p.drawRoundedRect(window.translated(0, 2.0 + i * 0.8).adjusted(-i * 0.7, -i * 0.5, i * 0.7, i * 0.5), radius + i, radius + i);
            }
        }

        QPainterPath windowPath;
        windowPath.addRoundedRect(window, radius, radius);
        if (m_glassOn) {
            // Blur the actual wallpaper behind the window, then tint it like Glass does.
            if (!glassBackdrop.isNull()) {
                p.save();
                p.setClipPath(windowPath);
                p.drawImage(QPointF(glassPixelRect.x() / dpr, glassPixelRect.y() / dpr), glassBackdrop);
                QColor tint = m_tint;
                if (tint.alpha() == 0) {
                    tint.setAlpha(0x50);
                }
                p.fillPath(windowPath, tint);
                p.restore();
            } else {
                p.fillPath(windowPath, m_tint);
            }

            // A soft highlight and rim keep it reading as translucent glass.
            p.save();
            p.setClipPath(windowPath);
            QLinearGradient highlight(window.topLeft(), window.bottomRight());
            highlight.setColorAt(0, QColor(255, 255, 255, 46));
            highlight.setColorAt(0.45, QColor(255, 255, 255, 8));
            highlight.setColorAt(1, QColor(0, 0, 0, 40));
            p.fillRect(window.adjusted(1, 1, -1, -1), highlight);
            p.restore();
        } else {
            // Opaque modes are solid and match the tinted klass-opaque window colour, not a
            // translucent grey placeholder (which also let the wallpaper bleed through).
            p.fillPath(windowPath, m_opaqueWindow);
        }

        if (m_outlineOn) {
            QColor primary = m_outlineActive;
            QColor second = m_outlineInactive;
            QColor outer = m_outlineActive;
            if (m_options.hasPanelOutlineColors) {
                primary = m_options.outlineColor;
                second = m_options.secondOutlineColor;
                outer = m_options.outerOutlineColor;
            } else {
                second.setAlpha(std::max(second.alpha(), 210));
            }
            primary.setAlpha(std::min(255, m_options.hasPanelOutlineColors ? primary.alpha() : 255));
            const double primaryT = std::clamp(m_options.outlineThickness, 0.0, 12.0);
            const double secondT = std::clamp(m_options.secondOutlineThickness, 0.0, 12.0);
            const double outerT = std::clamp(m_options.outerOutlineThickness, 0.0, 12.0);
            double inset = 0.0;
            auto drawOutline = [&](double thickness, const QColor &color) {
                if (thickness <= 0.0 || color.alpha() == 0) {
                    return;
                }
                const double t = std::min(thickness, std::min(window.width(), window.height()) / 3.0);
                const double in = inset + t / 2.0;
                if (in * 2.0 >= std::min(window.width(), window.height())) {
                    return;
                }
                p.setBrush(Qt::NoBrush);
                p.setPen(QPen(color, t));
                p.drawRoundedRect(window.adjusted(in, in, -in, -in), std::max(0.0, radius - in), std::max(0.0, radius - in));
                inset += t;
            };
            drawOutline(primaryT, primary);
            drawOutline(secondT, second);
            drawOutline(outerT, outer);
        }

        // Small title bar lines inside the window, kept readable on both dark and light surfaces.
        const bool darkSurface = m_glassOn || m_opaqueWindow.lightness() < 140;
        const QColor strongLine = darkSurface ? QColor(255, 255, 255, m_glassOn ? 120 : 90) : QColor(28, 30, 34, 150);
        const QColor softLine = darkSurface ? QColor(255, 255, 255, 55) : QColor(28, 30, 34, 95);
        p.setPen(QPen(strongLine, 2.0, Qt::SolidLine, Qt::RoundCap));
        const qreal x1 = window.left() + 12;
        p.drawLine(QPointF(x1, window.top() + 13), QPointF(window.right() - 18, window.top() + 13));
        p.setPen(QPen(softLine, 2.0, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(x1, window.top() + 26), QPointF(window.right() - 34, window.top() + 26));
        p.drawLine(QPointF(x1, window.top() + 36), QPointF(window.right() - 46, window.top() + 36));
        p.end();
    }
    m_cachePixmap = QPixmap::fromImage(canvas);
    m_cachePixmap.setDevicePixelRatio(dpr);
}

void ThemeModePreview::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    ensureCache();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    if (!m_cachePixmap.isNull()) {
        p.drawPixmap(0, 0, m_cachePixmap);
    }

    const QRectF card(0.5, 0.5, width() - 1.0, height() - 1.0);
    if (m_selected) {
        const QRectF selection = card.adjusted(2.0, 2.0, -2.0, -2.0);
        p.setBrush(Qt::NoBrush);
        // Soft dark halo first, then the crisp white selection line.
        p.setPen(QPen(QColor(0, 0, 0, 55), 7.0));
        p.drawRoundedRect(selection, 8, 8);
        p.setPen(QPen(QColor(0, 0, 0, 150), 4.5));
        p.drawRoundedRect(selection, 8, 8);
        p.setPen(QPen(Qt::white, 2.5));
        p.drawRoundedRect(selection, 8, 8);

        // White check badge with a subtle dark outline.
        const QPointF center(width() - 15.0, 15.0);
        p.setPen(QPen(QColor(0, 0, 0, 130), 2.0));
        p.setBrush(Qt::white);
        p.drawEllipse(center, 9.0, 9.0);
        QPainterPath check;
        check.moveTo(center.x() - 4.0, center.y() + 0.3);
        check.lineTo(center.x() - 1.2, center.y() + 3.0);
        check.lineTo(center.x() + 4.2, center.y() - 2.8);
        p.setPen(QPen(QColor(25, 25, 25), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(check);
    } else {
        p.setPen(QPen(palette().color(QPalette::Mid), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(card, 9, 9);
        if (m_editMode) {
            // Edit mode: a red cross on every mode that is not currently active.
            const QPointF centre(width() - 15.0, 15.0);
            p.setPen(QPen(QColor(0, 0, 0, 130), 2.0));
            p.setBrush(QColor(218, 48, 48));
            p.drawEllipse(centre, 10.0, 10.0);
            p.setPen(QPen(Qt::white, 2.4, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(centre.x() - 4.2, centre.y() - 4.2), QPointF(centre.x() + 4.2, centre.y() + 4.2));
            p.drawLine(QPointF(centre.x() - 4.2, centre.y() + 4.2), QPointF(centre.x() + 4.2, centre.y() - 4.2));
        }
    }
    p.end();
}

void ThemeModePreview::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_pressed = true;
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void ThemeModePreview::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        const bool pressed = m_pressed;
        m_pressed = false;
        if (pressed && rect().contains(event->position().toPoint())) {
            if (m_editMode && !m_selected) {
                const QPointF pos = event->position();
                const double dx = pos.x() - (width() - 15.0);
                const double dy = pos.y() - 15.0;
                if (std::hypot(dx, dy) <= 14.0) {
                    Q_EMIT removeRequested();
                    event->accept();
                    return;
                }
            }
            Q_EMIT clicked();
        }
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void ThemeModePreview::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_pressed = false;
        Q_EMIT doubleClicked();
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

ThemePanel::ThemePanel(QObject *parent)
    : QObject(parent)
{
    m_widget = new QWidget;
    auto *top = new QVBoxLayout(m_widget);
    top->setContentsMargins(0, 0, 0, 0);
    QStyle *style = m_widget->style();
    const int marginL = style->pixelMetric(QStyle::PM_LayoutLeftMargin, nullptr, m_widget);
    const int marginT = style->pixelMetric(QStyle::PM_LayoutTopMargin, nullptr, m_widget);
    const int marginR = style->pixelMetric(QStyle::PM_LayoutRightMargin, nullptr, m_widget);

    auto *search = new QLineEdit(m_widget);
    search->setObjectName(QStringLiteral("edit_ThemeSearch"));
    search->setPlaceholderText(tr("Search settings by name, description or key"));
    search->setClearButtonEnabled(true);
    auto *searchRow = new QHBoxLayout;
    searchRow->setContentsMargins(marginL, marginT, marginR, 0);
    searchRow->addWidget(search);
    top->addLayout(searchRow);

    // ---- Mode page -------------------------------------------------------------------------
    auto *modes = new QGroupBox(tr("Mode"), m_widget);
    auto *modeBox = new QVBoxLayout(modes);
    auto *modeLayout = new QHBoxLayout;
    // The current mode is chosen from the previews; this combo only holds the selection state.
    m_modeCombo = new QComboBox(modes);
    m_modeCombo->setObjectName(QStringLiteral("combo_ThemeMode"));
    m_modeCombo->hide();
    m_autoButton = new QPushButton(tr("Auto"), modes);
    m_autoButton->setObjectName(QStringLiteral("button_ThemeAuto"));
    m_autoButton->setCheckable(true);
    m_autoButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_editButton = new QPushButton(modes);
    m_editButton->setObjectName(QStringLiteral("button_ThemeEditMode"));
    m_editButton->setCheckable(true);
    m_editButton->setFixedSize(30, 28);
    m_editButton->setIconSize(QSize(16, 16));
    m_editButton->setToolTip(tr("Edit modes"));
    m_editButton->setAccessibleName(tr("Edit modes"));
    m_editIcon = makePencilIcon();
    m_editIconDark = darkenedIcon(m_editIcon);
    m_editButton->setIcon(m_editIcon);
    m_setupAuto = new QPushButton(tr("Set up schedule…"), modes);
    m_setupAuto->setObjectName(QStringLiteral("button_ThemeSetupAuto"));
    modeLayout->addStretch(1);
    modeLayout->addWidget(m_autoButton);
    modeLayout->addWidget(m_editButton);
    modeLayout->addWidget(m_setupAuto);
    modeLayout->addStretch(1);
    modeBox->addLayout(modeLayout);

    m_modesHost = new QWidget(modes);
    m_modesGrid = new QGridLayout(m_modesHost);
    m_modesGrid->setContentsMargins(0, 6, 0, 0);
    m_modesGrid->setHorizontalSpacing(8);
    m_modesGrid->setVerticalSpacing(8);
    m_modesHost->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    modeBox->addWidget(m_modesHost, 0, Qt::AlignHCenter);

    // ---- Appearance page -------------------------------------------------------------------
    auto *appearance = new QGroupBox(tr("Appearance"), m_widget);
    appearance->setObjectName(QStringLiteral("group_ThemeAppearance"));
    auto *appearanceBox = new QVBoxLayout(appearance);

    auto *appearanceModeRow = new QHBoxLayout;
    auto *appearanceModeLabel = new QLabel(tr("Mode"), appearance);
    m_appearanceModeCombo = new QComboBox(appearance);
    m_appearanceModeCombo->setObjectName(QStringLiteral("combo_ThemeAppearanceMode"));
    m_appearanceModeButtons = new QWidget(appearance);
    m_appearanceModeButtons->setObjectName(QStringLiteral("themeModeButtons"));
    m_modeButtonsLayout = new QHBoxLayout(m_appearanceModeButtons);
    m_modeButtonsLayout->setContentsMargins(0, 0, 0, 0);
    m_modeButtonsLayout->setSpacing(6);
    m_appearanceModeButtons->setVisible(false);
    appearanceModeRow->addWidget(appearanceModeLabel);
    appearanceModeRow->addWidget(m_appearanceModeCombo, 1);
    appearanceModeRow->addWidget(m_appearanceModeButtons, 1);
    appearanceBox->addLayout(appearanceModeRow);

    const char *labels[FieldCount] = {"Glass tint", "Outline (active)", "Outline (inactive)", "Shadow (active)",
                                      "Shadow (inactive)", "Wallpaper", "Fastfetch logo", "Fastfetch colour",
                                      "OpenRGB profile"};
    for (int i = 0; i < FieldCount; ++i) {
        m_fields[i] = new QLineEdit(appearance);
        m_fields[i]->setVisible(false);
    }

    m_preview = new WallpaperPreview(appearance);
    m_preview->setObjectName(QStringLiteral("themeWallpaperPreview"));
    m_appearanceModePreview = new ThemeModePreview(appearance);
    m_appearanceModePreview->setObjectName(QStringLiteral("themeAppearanceModePreview"));
    m_appearanceModePreview->setSelected(true);

    m_advancedTabs = new QTabWidget(appearance);
    m_advancedTabs->setObjectName(QStringLiteral("themeAdvancedTabs"));
    m_advancedTabs->tabBar()->setUsesScrollButtons(false);
    m_advancedTabs->tabBar()->setElideMode(Qt::ElideRight);
    appearanceBox->addWidget(m_advancedTabs);

    const auto makePreviewSlot = [](QWidget *page) {
        auto *slot = new QWidget(page);
        slot->setObjectName(QStringLiteral("themePreviewSlot"));
        slot->setMinimumWidth(140);
        slot->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        auto *layout = new QVBoxLayout(slot);
        layout->setContentsMargins(8, 8, 8, 8);
        layout->setSpacing(8);
        return slot;
    };

    // General tab: wallpaper and colour controls on the left, live preview on the right.
    auto *generalTab = new QWidget(m_advancedTabs);
    generalTab->setObjectName(QStringLiteral("themeGeneralTab"));
    auto *generalRow = new QHBoxLayout(generalTab);
    generalRow->setContentsMargins(10, 10, 22, 10);
    generalRow->setSpacing(12);
    auto *generalLeft = new QWidget(generalTab);
    auto *generalLeftLayout = new QVBoxLayout(generalLeft);
    generalLeftLayout->setContentsMargins(0, 0, 0, 0);
    generalLeftLayout->setSpacing(8);

    auto *browse = new QPushButton(tr("Select wallpaper"), generalLeft);
    browse->setObjectName(QStringLiteral("button_ThemeSelectWallpaper"));
    browse->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    generalLeftLayout->addWidget(browse);

    auto *generateRow = new QHBoxLayout;
    auto *generate = new QPushButton(tr("Generate"), generalLeft);
    generate->setObjectName(QStringLiteral("button_ThemeGenerate"));
    m_generateButton = generate;
    auto *accent = new QPushButton(generalLeft);
    accent->setObjectName(QStringLiteral("button_ThemeAccent"));
    m_accentButton = accent;
    QIcon pickerIcon = QIcon::fromTheme(QStringLiteral("color-picker"));
    if (pickerIcon.isNull()) {
        pickerIcon = QIcon::fromTheme(QStringLiteral("preferences-desktop-color"));
    }
    accent->setIcon(pickerIcon);
    if (pickerIcon.isNull()) {
        accent->setText(QStringLiteral("…"));
    }
    accent->setIconSize(QSize(18, 18));
    accent->setFixedSize(30, 28);
    accent->setFlat(true);
    accent->setToolTip(tr("Pick accent colour…"));
    accent->setAccessibleName(tr("Pick accent colour…"));
    generateRow->addWidget(generate, 1);
    generateRow->addWidget(accent);
    generalLeftLayout->addLayout(generateRow);

    auto *methodRow = new QHBoxLayout;
    methodRow->addWidget(new QLabel(tr("Colour method"), generalLeft));
    m_generateMethod = new QComboBox(generalLeft);
    m_generateMethod->setObjectName(QStringLiteral("combo_ThemeGenerateMethod"));
    m_generateMethod->setToolTip(tr("Method used when generating colours from the wallpaper"));
    m_generateMethod->addItem(tr("Dominant"), QStringLiteral("dominant"));
    m_generateMethod->addItem(tr("Average"), QStringLiteral("average"));
    m_generateMethod->addItem(tr("Vibrant"), QStringLiteral("vibrant"));
    m_generateMethod->addItem(tr("Muted"), QStringLiteral("muted"));
    m_generateMethod->addItem(tr("Matugen"), QStringLiteral("matugen"));
    methodRow->addWidget(m_generateMethod, 1);
    generalLeftLayout->addLayout(methodRow);

    // Matugen has its own generation options, shown below the method dropdown when it is selected.
    m_matugenOptions = new QWidget(generalLeft);
    m_matugenOptions->setObjectName(QStringLiteral("themeMatugenOptions"));
    auto *matugenForm = new QFormLayout(m_matugenOptions);
    matugenForm->setContentsMargins(0, 0, 0, 0);
    matugenForm->setHorizontalSpacing(8);
    matugenForm->setVerticalSpacing(6);
    m_matugenMode = new QComboBox(m_matugenOptions);
    m_matugenMode->setObjectName(QStringLiteral("combo_ThemeMatugenMode"));
    m_matugenMode->addItem(tr("Dark"), QStringLiteral("dark"));
    m_matugenMode->addItem(tr("Light"), QStringLiteral("light"));
    m_matugenMode->addItem(tr("Smart"), QStringLiteral("smart"));
    m_matugenScheme = new QComboBox(m_matugenOptions);
    m_matugenScheme->setObjectName(QStringLiteral("combo_ThemeMatugenScheme"));
    m_matugenScheme->addItem(tr("Tonal Spot"), QStringLiteral("scheme-tonal-spot"));
    m_matugenScheme->addItem(tr("Content"), QStringLiteral("scheme-content"));
    m_matugenScheme->addItem(tr("Expressive"), QStringLiteral("scheme-expressive"));
    m_matugenScheme->addItem(tr("Fidelity"), QStringLiteral("scheme-fidelity"));
    m_matugenScheme->addItem(tr("Fruit Salad"), QStringLiteral("scheme-fruit-salad"));
    m_matugenScheme->addItem(tr("Monochrome"), QStringLiteral("scheme-monochrome"));
    m_matugenScheme->addItem(tr("Neutral"), QStringLiteral("scheme-neutral"));
    m_matugenScheme->addItem(tr("Rainbow"), QStringLiteral("scheme-rainbow"));
    m_matugenScheme->addItem(tr("Vibrant"), QStringLiteral("scheme-vibrant"));
    m_matugenScheme->addItem(tr("Smart"), QStringLiteral("scheme-smart"));
    m_matugenSource = new QComboBox(m_matugenOptions);
    m_matugenSource->setObjectName(QStringLiteral("combo_ThemeMatugenSource"));
    m_matugenSource->addItem(tr("Dominant"), QStringLiteral("index:0"));
    m_matugenSource->addItem(tr("Saturation"), QStringLiteral("prefer:saturation"));
    m_matugenSource->addItem(tr("Lightness"), QStringLiteral("prefer:lightness"));
    m_matugenSource->addItem(tr("Darkness"), QStringLiteral("prefer:darkness"));
    m_matugenSource->addItem(tr("Less saturation"), QStringLiteral("prefer:less-saturation"));
    m_matugenSource->addItem(tr("Value"), QStringLiteral("prefer:value"));
    m_matugenContrast = new QDoubleSpinBox(m_matugenOptions);
    m_matugenContrast->setObjectName(QStringLiteral("spin_ThemeMatugenContrast"));
    m_matugenContrast->setRange(-1.0, 1.0);
    m_matugenContrast->setSingleStep(0.1);
    m_matugenContrast->setDecimals(2);
    m_matugenContrast->setValue(0.0);
    matugenForm->addRow(tr("Matugen mode"), m_matugenMode);
    matugenForm->addRow(tr("Matugen scheme"), m_matugenScheme);
    matugenForm->addRow(tr("Matugen source"), m_matugenSource);
    matugenForm->addRow(tr("Matugen contrast"), m_matugenContrast);
    m_matugenOptions->setVisible(m_generateMethod->currentData().toString() == QLatin1String("matugen"));
    generalLeftLayout->addWidget(m_matugenOptions);
    connect(m_generateMethod, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (m_matugenOptions && m_generateMethod) {
            m_matugenOptions->setVisible(m_generateMethod->currentData().toString() == QLatin1String("matugen"));
        }
    });

    m_glassToggle = new QCheckBox(tr("Glass"), generalLeft);
    m_lightTheme = new QSlider(Qt::Horizontal, generalLeft);
    m_lightTheme->setObjectName(QStringLiteral("slider_ThemeLight"));
    m_lightTheme->setRange(0, 100);
    m_lightTheme->setSingleStep(5);
    m_lightTheme->setPageStep(10);
    m_lightTheme->setValue(0);
    m_lightTheme->setToolTip(tr("Generate a light opaque colour scheme and app theme when Glass is off"));
    m_lightTheme->setAccessibleName(tr("Light theme"));
    m_outlineToggle = new QCheckBox(tr("Outlines"), generalLeft);
    m_shadowToggle = new QCheckBox(tr("Shadows"), generalLeft);
    m_advanced = new QCheckBox(tr("Advanced"), generalLeft);
    m_glassToggle->setObjectName(QStringLiteral("check_ThemeGlass"));
    m_outlineToggle->setObjectName(QStringLiteral("check_ThemeOutline"));
    m_shadowToggle->setObjectName(QStringLiteral("check_ThemeShadow"));
    m_advanced->setObjectName(QStringLiteral("check_ThemeAdvanced"));
    m_glassToggle->setChecked(true);
    m_outlineToggle->setChecked(true);
    m_shadowToggle->setChecked(true);
    m_glassToggle->setToolTip(tr("Apply this mode's Glass tint and enable the Glass effect"));
    m_outlineToggle->setToolTip(tr("Apply this mode's outline colours and enable the Outlines effect"));
    m_shadowToggle->setToolTip(tr("Apply this mode's shadow colours and settings to Klass's window shadows"));
    m_advanced->setToolTip(tr("Show all options for the Glass, Outlines and Shadows effects"));

    auto *colourForm = new QFormLayout;
    colourForm->setContentsMargins(0, 4, 0, 0);
    colourForm->setHorizontalSpacing(8);
    colourForm->setVerticalSpacing(6);
    const auto addColourRow = [&](Field field, const char *label) {
        auto *pick = new QPushButton(generalLeft);
        pick->setToolTip(tr("Pick a colour"));
        pick->setAccessibleName(tr("Pick a colour"));
        pick->setFixedSize(30, 24);
        pick->setIconSize(QSize(18, 18));
        pick->setFlat(true);
        colourForm->addRow(tr(label), pick);
        m_colorButtons.insert(m_fields[field], pick);
    };
    // Each effect switch sits on its own row directly above the colours it controls; Advanced comes last.
    // The light opaque theme option belongs to Glass-off, so it sits beside the Glass switch and is
    // only enabled while Glass is unchecked.
    auto *glassRow = new QWidget(generalLeft);
    auto *glassRowLayout = new QHBoxLayout(glassRow);
    glassRowLayout->setContentsMargins(0, 0, 0, 0);
    glassRowLayout->setSpacing(8);
    glassRowLayout->addWidget(m_glassToggle);
    glassRowLayout->addStretch(1);
    colourForm->addRow(glassRow);
    auto *lightRow = new QWidget(generalLeft);
    auto *lightRowLayout = new QHBoxLayout(lightRow);
    lightRowLayout->setContentsMargins(0, 0, 0, 0);
    lightRowLayout->setSpacing(6);
    lightRowLayout->addWidget(new QLabel(tr("Dark"), lightRow));
    lightRowLayout->addWidget(m_lightTheme, 1);
    lightRowLayout->addWidget(new QLabel(tr("Light"), lightRow));
    colourForm->addRow(tr("Light theme"), lightRow);
    addColourRow(Tint, labels[Tint]);
    colourForm->addRow(m_outlineToggle);
    addColourRow(OutlineActive, labels[OutlineActive]);
    addColourRow(OutlineInactive, labels[OutlineInactive]);
    colourForm->addRow(m_shadowToggle);
    addColourRow(ShadowActive, labels[ShadowActive]);
    addColourRow(ShadowInactive, labels[ShadowInactive]);
    colourForm->addRow(m_advanced);
    generalLeftLayout->addLayout(colourForm);
    generalLeftLayout->addStretch(1);
    generalLeft->setFixedWidth(230);
    generalRow->addWidget(generalLeft, 0);
    QWidget *generalPreviewSlot = makePreviewSlot(generalTab);
    generalRow->addWidget(generalPreviewSlot, 1);
    m_previewSlots.append(generalPreviewSlot);
    m_advancedTabs->addTab(generalTab, tr("General"));

    // Misc tab: Fastfetch and OpenRGB options.
    auto *miscTab = new QWidget(m_advancedTabs);
    miscTab->setObjectName(QStringLiteral("themeMiscTab"));
    auto *miscRow = new QHBoxLayout(miscTab);
    miscRow->setContentsMargins(8, 8, 8, 8);
    miscRow->setSpacing(12);
    auto *miscLeft = new QWidget(miscTab);
    auto *miscLayout = new QVBoxLayout(miscLeft);
    miscLayout->setContentsMargins(0, 0, 0, 0);
    auto *miscForm = new QFormLayout;
    miscForm->setContentsMargins(0, 0, 0, 0);
    for (Field field : {FfLogo, FfLogoColor, Rgb}) {
        m_fields[field]->setVisible(true);
    }
    miscForm->addRow(tr("Fastfetch logo"), m_fields[FfLogo]);
    miscForm->addRow(tr("Fastfetch colour"), m_fields[FfLogoColor]);
    miscForm->addRow(tr("OpenRGB profile"), m_fields[Rgb]);
    miscLayout->addLayout(miscForm);
    miscLayout->addStretch(1);
    miscLeft->setMaximumWidth(360);
    // No previews on the Misc page for now; the right side is kept free for a future Fastfetch preview.
    miscRow->addWidget(miscLeft, 0);
    miscRow->addStretch(1);
    m_previewSlots.append(nullptr);
    m_advancedTabs->addTab(miscTab, tr("Misc"));

    // Glass tab: every Glass effect option, with a compact effect preview above it.
    auto *glassTab = new QWidget(m_advancedTabs);
    auto *glassColumn = new QVBoxLayout(glassTab);
    glassColumn->setContentsMargins(0, 0, 0, 0);
    glassColumn->setSpacing(8);
    auto *glassPreviewRow = new QHBoxLayout;
    glassPreviewRow->addStretch(1);
    QWidget *glassPreviewSlot = makePreviewSlot(glassTab);
    glassPreviewSlot->setFixedWidth(480);
    glassPreviewSlot->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    glassPreviewSlot->layout()->setContentsMargins(0, 0, 0, 0);
    glassPreviewRow->addWidget(glassPreviewSlot);
    glassPreviewRow->addStretch(1);
    glassColumn->addLayout(glassPreviewRow);
    auto *glassLeft = new QWidget(glassTab);
    auto *glassLayout = new QVBoxLayout(glassLeft);
    glassLayout->setContentsMargins(0, 0, 0, 0);
    // The mode-override panels and their reset controls are only built when their Advanced
    // subtab is actually opened (see ensureAdvancedPanelForTab).
    m_advancedGlassLayout = glassLayout;
    auto *glassScroll = new QScrollArea(glassTab);
    glassScroll->setObjectName(QStringLiteral("themeGlassScroll"));
    glassScroll->setFrameShape(QFrame::NoFrame);
    glassScroll->setWidgetResizable(true);
    glassScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    glassScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    glassScroll->setWidget(glassLeft);
    glassColumn->addWidget(glassScroll, 1);
    m_previewSlots.append(glassPreviewSlot);
    m_advancedTabs->addTab(glassTab, tr("Glass"));

    // Outlines tab: every Outlines / Rounded Corners effect option, with a compact effect preview above it.
    auto *outlineTab = new QWidget(m_advancedTabs);
    auto *outlineColumn = new QVBoxLayout(outlineTab);
    outlineColumn->setContentsMargins(0, 0, 0, 0);
    outlineColumn->setSpacing(8);
    auto *outlinePreviewRow = new QHBoxLayout;
    outlinePreviewRow->addStretch(1);
    QWidget *outlinePreviewSlot = makePreviewSlot(outlineTab);
    outlinePreviewSlot->setFixedWidth(480);
    outlinePreviewSlot->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    outlinePreviewSlot->layout()->setContentsMargins(0, 0, 0, 0);
    outlinePreviewRow->addWidget(outlinePreviewSlot);
    outlinePreviewRow->addStretch(1);
    outlineColumn->addLayout(outlinePreviewRow);
    auto *outlineLeft = new QWidget(outlineTab);
    auto *outlineLayout = new QVBoxLayout(outlineLeft);
    outlineLayout->setContentsMargins(0, 0, 0, 0);
    m_advancedRoundedLayout = outlineLayout;
    auto *outlineScroll = new QScrollArea(outlineTab);
    outlineScroll->setObjectName(QStringLiteral("themeOutlineScroll"));
    outlineScroll->setFrameShape(QFrame::NoFrame);
    outlineScroll->setWidgetResizable(true);
    outlineScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    outlineScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    outlineScroll->setWidget(outlineLeft);
    outlineColumn->addWidget(outlineScroll, 1);
    m_previewSlots.append(outlinePreviewSlot);
    m_advancedTabs->addTab(outlineTab, tr("Outlines"));

    // Shadows tab: global Klass shadow options (per-mode values live in General).
    auto *shadowTab = new QWidget(m_advancedTabs);
    auto *shadowColumn = new QVBoxLayout(shadowTab);
    shadowColumn->setContentsMargins(0, 0, 0, 0);
    shadowColumn->setSpacing(8);
    auto *shadowPreviewRow = new QHBoxLayout;
    shadowPreviewRow->addStretch(1);
    QWidget *shadowPreviewSlot = makePreviewSlot(shadowTab);
    shadowPreviewSlot->setFixedWidth(480);
    shadowPreviewSlot->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    shadowPreviewSlot->layout()->setContentsMargins(0, 0, 0, 0);
    shadowPreviewRow->addWidget(shadowPreviewSlot);
    shadowPreviewRow->addStretch(1);
    shadowColumn->addLayout(shadowPreviewRow);
    auto *shadowLeft = new QWidget(shadowTab);
    auto *shadowLayout = new QVBoxLayout(shadowLeft);
    shadowLayout->setContentsMargins(8, 8, 8, 8);
    auto *shadowHelp = new QLabel(tr("Shadow geometry and global options are applied to Klass's window shadows. Per-mode shadow colours are in the General tab."), shadowLeft);
    shadowHelp->setWordWrap(true);
    shadowLayout->addWidget(shadowHelp);
    auto *shadowGeometryForm = new QFormLayout;
    m_shadowSoftness = new QSpinBox(shadowLeft);
    m_shadowSoftness->setRange(0, 999);
    m_shadowSoftness->setSuffix(QStringLiteral(" px"));
    m_shadowSpread = new QSpinBox(shadowLeft);
    m_shadowSpread->setRange(-999, 999);
    m_shadowSpread->setSuffix(QStringLiteral(" px"));
    m_shadowOffsetX = new QSpinBox(shadowLeft);
    m_shadowOffsetX->setRange(-999, 999);
    m_shadowOffsetX->setSuffix(QStringLiteral(" px"));
    m_shadowOffsetY = new QSpinBox(shadowLeft);
    m_shadowOffsetY->setRange(-999, 999);
    m_shadowOffsetY->setSuffix(QStringLiteral(" px"));
    const auto addShadowResetSpin = [&](const QString &label, QSpinBox *spin, int defaultValue) {
        auto *container = new QWidget(shadowLeft);
        auto *row = new QHBoxLayout(container);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(4);
        row->addWidget(spin, 1);
        auto *button = new QToolButton(container);
        button->setIcon(undoIcon());
        button->setToolTip(tr("Reset to the default"));
        button->setAccessibleName(tr("Reset to the default"));
        button->setAutoRaise(true);
        button->setFocusPolicy(Qt::TabFocus);
        button->setFixedSize(22, 22);
        button->hide();
        row->addWidget(button);
        shadowGeometryForm->addRow(label, container);
        spin->setProperty("klassDefault", defaultValue);
        m_shadowResetButtons.insert(spin, button);
        connect(button, &QToolButton::clicked, this, [this, spin] {
            if (!m_loadingFields) {
                spin->setValue(spin->property("klassDefault").toInt());
            }
        });
    };
    addShadowResetSpin(tr("Softness"), m_shadowSoftness, 30);
    addShadowResetSpin(tr("Spread"), m_shadowSpread, 5);
    addShadowResetSpin(tr("Offset X"), m_shadowOffsetX, 0);
    addShadowResetSpin(tr("Offset Y"), m_shadowOffsetY, 5);
    shadowLayout->addLayout(shadowGeometryForm);
    const auto addShadowResetCheck = [&](QCheckBox *check) {
        auto *container = new QWidget(shadowLeft);
        auto *row = new QHBoxLayout(container);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(4);
        row->addWidget(check);
        auto *button = new QToolButton(container);
        button->setIcon(undoIcon());
        button->setToolTip(tr("Reset to the default"));
        button->setAccessibleName(tr("Reset to the default"));
        button->setAutoRaise(true);
        button->setFocusPolicy(Qt::TabFocus);
        button->setFixedSize(22, 22);
        button->hide();
        row->addWidget(button);
        row->addStretch(1);
        shadowLayout->addWidget(container);
        m_shadowResetButtons.insert(check, button);
        connect(button, &QToolButton::clicked, this, [this, check] {
            if (!m_loadingFields) {
                check->setChecked(false);
            }
        });
    };
    m_shadowDrawBehind = new QCheckBox(tr("Draw shadows behind windows"), shadowLeft);
    m_shadowDrawBehind->setObjectName(QStringLiteral("check_ThemeShadowDrawBehind"));
    m_shadowUnderTiled = new QCheckBox(tr("Show shadows under tiled windows"), shadowLeft);
    m_shadowUnderTiled->setObjectName(QStringLiteral("check_ThemeShadowUnderTiled"));
    addShadowResetCheck(m_shadowDrawBehind);
    addShadowResetCheck(m_shadowUnderTiled);
    shadowLayout->addStretch(1);
    auto *shadowScroll = new QScrollArea(shadowTab);
    shadowScroll->setObjectName(QStringLiteral("themeShadowScroll"));
    shadowScroll->setFrameShape(QFrame::NoFrame);
    shadowScroll->setWidgetResizable(true);
    shadowScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    shadowScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    shadowScroll->setWidget(shadowLeft);
    shadowColumn->addWidget(shadowScroll, 1);
    m_previewSlots.append(shadowPreviewSlot);
    m_advancedTabs->addTab(shadowTab, tr("Shadows"));
    connect(m_shadowDrawBehind, &QCheckBox::toggled, this, [this](bool) {
        if (!m_loadingFields) {
            m_shadowGlobalsDirty = true;
            markDirty();
        }
    });
    connect(m_shadowUnderTiled, &QCheckBox::toggled, this, [this](bool) {
        if (!m_loadingFields) {
            m_shadowGlobalsDirty = true;
            markDirty();
        }
    });

    for (int i = 2; i < m_advancedTabs->count(); ++i) {
        m_advancedTabs->setTabVisible(i, false);
    }
    m_advancedTabs->setCurrentIndex(0);

    // ---- Schedule page ---------------------------------------------------------------------
    auto *schedule = new QGroupBox(tr("Schedule"), m_widget);
    schedule->setObjectName(QStringLiteral("group_ThemeSchedule"));
    auto *scheduleBox = new QVBoxLayout(schedule);
    auto *scheduleInfo = new QLabel(tr("Modes switch at the configured times. Sunrise, sunset and noon anchors follow the sun for the location below; other scheduled modes keep their relative place between them."), schedule);
    scheduleInfo->setWordWrap(true);
    scheduleBox->addWidget(scheduleInfo);

    auto *locationForm = new QFormLayout;
    m_latitude = new QDoubleSpinBox(schedule);
    m_latitude->setRange(-90.0, 90.0);
    m_latitude->setDecimals(2);
    m_latitude->setSuffix(QStringLiteral("°"));
    m_longitude = new QDoubleSpinBox(schedule);
    m_longitude->setRange(-180.0, 180.0);
    m_longitude->setDecimals(2);
    m_longitude->setSuffix(QStringLiteral("°"));
    auto *locationSearchRow = new QWidget(schedule);
    auto *locationSearchLayout = new QHBoxLayout(locationSearchRow);
    locationSearchLayout->setContentsMargins(0, 0, 0, 0);
    m_locationSearch = new QLineEdit(locationSearchRow);
    m_locationSearch->setObjectName(QStringLiteral("edit_ThemeLocationSearch"));
    m_locationSearch->setPlaceholderText(tr("Search for a city or place…"));
    m_locationSearch->setClearButtonEnabled(true);
    m_locationSearchButton = new QPushButton(tr("Search"), locationSearchRow);
    m_locationSearchButton->setObjectName(QStringLiteral("button_ThemeLocationSearch"));
    locationSearchLayout->addWidget(m_locationSearch, 1);
    locationSearchLayout->addWidget(m_locationSearchButton);
    locationForm->addRow(tr("Search location"), locationSearchRow);
    m_locationResults = new QComboBox(schedule);
    m_locationResults->setObjectName(QStringLiteral("combo_ThemeLocationResults"));
    m_locationResults->setVisible(false);
    locationForm->addRow(QString(), m_locationResults);
    m_locationStatus = new QLabel(schedule);
    m_locationStatus->setObjectName(QStringLiteral("label_ThemeLocationStatus"));
    m_locationStatus->setWordWrap(true);
    m_locationStatus->setVisible(false);
    locationForm->addRow(QString(), m_locationStatus);
    locationForm->addRow(tr("Latitude"), m_latitude);
    locationForm->addRow(tr("Longitude"), m_longitude);
    m_sunTimes = new QLabel(schedule);
    m_sunTimes->setWordWrap(false);
    m_sunTimes->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_sunTimes->setMinimumHeight(m_sunTimes->fontMetrics().lineSpacing() + 6);
    m_sunTimes->setTextInteractionFlags(Qt::TextSelectableByMouse);
    locationForm->addRow(tr("Sun times"), m_sunTimes);
    scheduleBox->addLayout(locationForm);

    m_scheduleRows = new QWidget(schedule);
    m_scheduleRows->setObjectName(QStringLiteral("scheduleRows"));
    m_scheduleLayout = new QVBoxLayout(m_scheduleRows);
    m_scheduleLayout->setContentsMargins(0, 4, 0, 4);
    m_scheduleLayout->setSpacing(4);
    scheduleBox->addWidget(m_scheduleRows);
    auto *addTime = new QPushButton(tr("Add time"), schedule);
    addTime->setObjectName(QStringLiteral("button_ThemeAddTime"));
    auto *addTimeRow = new QHBoxLayout;
    addTimeRow->addWidget(addTime);
    addTimeRow->addStretch(1);
    scheduleBox->addLayout(addTimeRow);

    // ---- Sidebar and pages ----------------------------------------------------------------
    auto *sections = new QListWidget(m_widget);
    sections->setObjectName(QStringLiteral("sidebar_Theme"));
    sections->setFrameShape(QFrame::NoFrame);
    sections->viewport()->setBackgroundRole(QPalette::Window);
    sections->setSelectionMode(QAbstractItemView::SingleSelection);
    sections->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *pages = new QStackedWidget(m_widget);
    pages->setObjectName(QStringLiteral("stack_Theme"));
    const auto addPage = [&](QGroupBox *group, const QString &title) {
        auto *pageScroll = new QScrollArea(pages);
        pageScroll->setObjectName(QStringLiteral("scroll_Theme_") + QString::number(sections->count()));
        pageScroll->setFrameShape(QFrame::NoFrame);
        pageScroll->setWidgetResizable(true);
        pageScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        auto *content = new QWidget(pageScroll);
        auto *contentLayout = new QVBoxLayout(content);
        contentLayout->setContentsMargins(0, 0, 8, 0);
        group->setParent(content);
        contentLayout->addWidget(group);
        contentLayout->addStretch(1);
        pageScroll->setWidget(content);
        pages->addWidget(pageScroll);
        sections->addItem(title);
    };
    addPage(modes, tr("Mode"));
    addPage(appearance, tr("Appearance"));
    addPage(schedule, tr("Schedule"));
    int widest = 0;
    for (int i = 0; i < sections->count(); ++i) {
        widest = std::max(widest, sections->fontMetrics().horizontalAdvance(sections->item(i)->text()));
    }
    sections->setFixedWidth(std::clamp(widest + 34, 130, 280));
    sections->setCurrentRow(0);
    pages->setCurrentIndex(0);
    auto *body = new QHBoxLayout;
    body->setContentsMargins(marginL, 6, marginR, 0);
    body->setSpacing(6);
    body->addWidget(sections);
    body->addWidget(pages, 1);
    top->addLayout(body, 1);

    new SettingsSearch(m_widget, sections, pages, search, this);

    // ---- Signals --------------------------------------------------------------------------
    auto edited = [this] {
        if (m_loadingFields) {
            return;
        }
        storeCurrentFields();
        markDirty();
        updatePreview();
        refreshShadowResetButtons();
    };
    for (QLineEdit *e : m_fields) {
        connect(e, &QLineEdit::textEdited, this, edited);
    }
    for (auto it = m_colorButtons.constBegin(); it != m_colorButtons.constEnd(); ++it) {
        QLineEdit *edit = it.key();
        QPushButton *button = it.value();
        const bool tint = edit == m_fields[Tint];
        const auto refreshIcon = [this, edit, button] {
            const QColor c = edit == m_fields[Tint] ? parseTint(edit->text()) : parseRgbText(edit->text());
            button->setIcon(QIcon(colorSwatch(c)));
            button->setText(QString());
        };
        connect(edit, &QLineEdit::textChanged, button, refreshIcon);
        connect(button, &QPushButton::clicked, this, [this, edit, tint] { pickColorFor(edit, tint); });
        refreshIcon();
    }
    connect(m_lightTheme, &QSlider::valueChanged, this, [this, edited](int) {
        if (!m_loadingFields) {
            edited();
        }
    });
    connect(m_glassToggle, &QCheckBox::toggled, this, [this, edited](bool checked) {
        if (!m_loadingFields) {
            edited();
            if (m_advancedGlass) {
                m_advancedGlass->setEnabledState(checked);
            }
            emit glassStateChanged(checked);
        }
        updateFieldEnabled();
    });
    connect(m_outlineToggle, &QCheckBox::toggled, this, [this, edited](bool) {
        if (!m_loadingFields) {
            edited();
        }
        updateFieldEnabled();
    });
    connect(m_shadowToggle, &QCheckBox::toggled, this, [this, edited](bool checked) {
        if (!m_loadingFields) {
            const QString mode = m_modeCombo ? m_modeCombo->currentData().toString() : QString();
            if (checked) {
                m_explicitShadowEnabledMode = mode;
            } else if (m_explicitShadowEnabledMode == mode) {
                m_explicitShadowEnabledMode.clear();
            }
            edited();
        }
        updateFieldEnabled();
    });
    auto placePreview = [this](int index) {
        if (!m_appearanceModePreview || !m_preview || index < 0 || index >= m_previewSlots.size()) {
            return;
        }
        for (QWidget *widget : {static_cast<QWidget *>(m_preview), static_cast<QWidget *>(m_appearanceModePreview)}) {
            if (QWidget *oldParent = widget->parentWidget()) {
                if (auto *oldLayout = qobject_cast<QVBoxLayout *>(oldParent->layout())) {
                    oldLayout->removeWidget(widget);
                }
            }
        }
        m_preview->hide();
        m_appearanceModePreview->hide();
        QWidget *slot = m_previewSlots.at(index);
        if (!slot) {
            return;
        }
        auto *layout = qobject_cast<QVBoxLayout *>(slot->layout());
        if (index == 0) {
            // General: both the large wallpaper preview and the separate effect preview.
            m_preview->setParent(slot);
            m_appearanceModePreview->setParent(slot);
            if (layout) {
                layout->insertWidget(0, m_preview, 0);
                layout->insertWidget(1, m_appearanceModePreview, 0);
            }
            m_preview->show();
            m_appearanceModePreview->show();
        } else {
            // Effect tabs: only the Glass/Outlines/Shadows effect preview.
            m_appearanceModePreview->setParent(slot);
            if (layout) {
                layout->insertWidget(0, m_appearanceModePreview, 0);
            }
            m_appearanceModePreview->show();
        }
    };
    connect(m_advancedTabs, &QTabWidget::currentChanged, this, [this, placePreview](int index) {
        ensureAdvancedPanelForTab(index);
        placePreview(index);
    });
    placePreview(0);
    connect(m_advanced, &QCheckBox::toggled, this, [this, placePreview](bool checked) {
        for (int i = 2; i < m_advancedTabs->count(); ++i) {
            m_advancedTabs->setTabVisible(i, checked);
        }
        if (!checked && m_advancedTabs->currentIndex() >= 2) {
            m_advancedTabs->setCurrentIndex(0);
        }
        placePreview(m_advancedTabs->currentIndex());
        if (!m_loadingFields && m_modeCombo) {
            const QString mode = m_modeCombo->currentData().toString();
            if (!mode.isEmpty()) {
                ThemeStorage::setModeAdvanced(mode, checked);
                if (checked) {
                    const bool previousLoading = m_loadingFields;
                    m_loadingFields = true;
                    if (m_advancedGlass) {
                        m_advancedGlass->loadForMode(mode);
                        m_advancedGlass->setEnabledState(parseBoolValue(extraValue(mode, QStringLiteral("GLASS_ENABLED")), true));
                        m_advancedGlass->clearDirty();
                    }
                    if (m_advancedRounded) {
                        m_advancedRounded->loadForMode(mode);
                        m_advancedRounded->setEnabledState(parseBoolValue(extraValue(mode, QStringLiteral("OUTLINE_ENABLED")), true));
                        m_advancedRounded->clearDirty();
                    }
                    m_loadingFields = previousLoading;
                }
                markDirty();
                updateModePreviews();
            }
        }
    });
    for (QSpinBox *s : {m_shadowSoftness, m_shadowSpread, m_shadowOffsetX, m_shadowOffsetY}) {
        connect(s, QOverload<int>::of(&QSpinBox::valueChanged), this, edited);
    }
    connect(m_modeCombo, &QComboBox::currentIndexChanged, this, [this] {
        refreshFields();
    });
    connect(m_appearanceModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (m_loadingFields || index < 0) {
            return;
        }
        const int target = m_modeCombo->findData(m_appearanceModeCombo->itemData(index));
        if (target >= 0 && target != m_modeCombo->currentIndex()) {
            m_modeCombo->setCurrentIndex(target);
        }
    });
    connect(m_editButton, &QPushButton::toggled, this, [this](bool enabled) { setEditMode(enabled); });
    connect(m_autoButton, &QPushButton::clicked, this, &ThemePanel::toggleAuto);
    connect(m_setupAuto, &QPushButton::clicked, this, &ThemePanel::setupAuto);
    connect(sections, &QListWidget::currentRowChanged, this, [this](int) { setEditMode(false); });
    m_widget->installEventFilter(this);
    auto chooseWallpaper = [this] {
        const QString path = QFileDialog::getOpenFileName(m_widget, tr("Choose wallpaper"), expandUserPath(m_fields[Wallpaper]->text()));
        if (!path.isEmpty()) {
            m_fields[Wallpaper]->setText(path);
            storeCurrentFields();
            markDirty();
            updatePreview();
        }
    };
    connect(browse, &QPushButton::clicked, this, chooseWallpaper);
    m_preview->setClicked(chooseWallpaper);
    connect(generate, &QPushButton::clicked, this, &ThemePanel::generateFromWallpaper);
    connect(accent, &QPushButton::clicked, this, &ThemePanel::pickAccent);

    auto applyLocationResult = [this](int index) {
        if (index < 0 || !m_locationResults) {
            return;
        }
        const double lat = m_locationResults->itemData(index, Qt::UserRole).toDouble();
        const double lon = m_locationResults->itemData(index, Qt::UserRole + 1).toDouble();
        m_latitude->setValue(std::clamp(lat, -90.0, 90.0));
        m_longitude->setValue(std::clamp(lon, -180.0, 180.0));
        markDirty();
        refreshEffectiveTimes();
        m_locationStatus->setText(tr("Location set: %1").arg(m_locationResults->itemText(index)));
        m_locationStatus->setVisible(true);
    };
    connect(m_locationSearchButton, &QPushButton::clicked, this, &ThemePanel::searchLocation);
    connect(m_locationSearch, &QLineEdit::returnPressed, this, &ThemePanel::searchLocation);
    connect(m_locationResults, QOverload<int>::of(&QComboBox::currentIndexChanged), this, applyLocationResult);
    connect(m_latitude, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this] {
        if (!m_loadingFields) {
            markDirty();
            refreshEffectiveTimes();
        }
    });
    connect(m_longitude, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this] {
        if (!m_loadingFields) {
            markDirty();
            refreshEffectiveTimes();
        }
    });
    connect(addTime, &QPushButton::clicked, this, [this] {
        ScheduleEntry entry;
        entry.mode = m_modes.isEmpty() ? QStringLiteral("MORNING") : m_modes.first();
        for (const QString &mode : std::as_const(m_modes)) {
            bool used = false;
            for (const ScheduleEntry &e : std::as_const(m_schedule)) {
                if (e.mode == mode) {
                    used = true;
                    break;
                }
            }
            if (!used) {
                entry.mode = mode;
                break;
            }
        }
        entry.anchor = QStringLiteral("time");
        entry.time = QTime(12, 0);
        m_schedule.append(entry);
        markDirty();
        rebuildScheduleRows();
        refreshEffectiveTimes();
    });

    m_process = new QProcess(this);
    connect(m_process, &QProcess::finished, this, &ThemePanel::onApplyFinished);
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            const QString errorText = m_process ? m_process->errorString() : QString();
            m_appliedMode.clear();
            qWarning() << "theme script failed to start:" << errorText;
            if (m_widget) {
                QMessageBox::warning(m_widget, tr("Theme"), tr("Could not run the theme script: %1").arg(errorText));
            }
        }
    });
    m_network = new QNetworkAccessManager(this);
    m_activeModeWatcher = new QFileSystemWatcher(this);
    connect(m_activeModeWatcher, &QFileSystemWatcher::fileChanged, this, [this](const QString &path) {
        if (path != activeModePath() && path != legacySchedulePath()) {
            return;
        }
        watchActiveModeFile();
        syncSelectionToActiveMode();
        // a writer may still be between truncating and filling the file
        QTimer::singleShot(30, this, &ThemePanel::syncSelectionToActiveMode);
    });
    connect(m_activeModeWatcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString &) {
        watchActiveModeFile();
        if (QFileInfo::exists(activeModePath()) || QFileInfo::exists(legacySchedulePath())) {
            syncSelectionToActiveMode();
            QTimer::singleShot(30, this, &ThemePanel::syncSelectionToActiveMode);
        }
    });
    watchActiveModeFile();
    updateAutoButton();
}

ThemePanel::~ThemePanel()
{
    // Do not let worker processes keep running after the page/process goes away.
    for (QProcess *process : {m_generateProcess, m_scheduleCheckProcess, m_process}) {
        if (process) {
            process->disconnect();
            if (process->state() != QProcess::NotRunning) {
                process->kill();
                process->waitForFinished(1000);
            }
        }
    }
    for (QProcess *process : std::as_const(m_asyncProcesses)) {
        if (process) {
            process->disconnect();
            if (process->state() != QProcess::NotRunning) {
                process->kill();
                process->waitForFinished(1000);
            }
        }
    }
    m_asyncProcesses.clear();
}

QString ThemePanel::scriptPath() const
{
    const QString local = QDir::homePath() + QStringLiteral("/.local/bin/klass");
    const QFileInfo localInfo(local);
    if (localInfo.isFile() && localInfo.isExecutable()) {
        return local;
    }
    const QString found = QStandardPaths::findExecutable(QStringLiteral("klass"));
    return found.isEmpty() ? local : found;
}

QString ThemePanel::scheduleConfigPath() const
{
    return configHome() + QStringLiteral("/klass-theme-schedule.json");
}

QString ThemePanel::helperPath() const
{
    const QString data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    const QString installed = data + QStringLiteral("/klass/klass-theme-auto");
    const QFileInfo installedInfo(installed);
    if (installedInfo.isFile() && installedInfo.isExecutable()) {
        return installed;
    }
    const QString home = QDir::homePath() + QStringLiteral("/.local/share/klass/klass-theme-auto");
    const QFileInfo homeInfo(home);
    if (homeInfo.isFile() && homeInfo.isExecutable()) {
        return home;
    }
    return QStandardPaths::findExecutable(QStringLiteral("klass-theme-auto"));
}

void ThemePanel::readScript()
{
    m_script = scriptPath();
    m_vars.clear();
    m_scriptText.clear();
    QFile f(m_script);
    if (!f.open(QIODevice::ReadOnly)) {
        m_modes.clear();
        m_customModes.clear();
        return;
    }
    m_scriptText = QString::fromUtf8(f.readAll());
    static const QRegularExpression re(QStringLiteral("^([A-Z][A-Z0-9_]{0,127})=(.*)$"), QRegularExpression::MultilineOption);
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

    // Only the mode keys belong to the theme editor. Everything else in klass (BLUR state, shell
    // code, ...) stays untouched.
    m_vars.clear();
    static const char *extras[] = {"SHADOW_SOFTNESS", "SHADOW_SPREAD", "SHADOW_OFFSET_X", "SHADOW_OFFSET_Y",
                                   "GLASS_ENABLED", "OUTLINE_ENABLED", "SHADOW_ENABLED", "LIGHT_THEME"};
    for (const QString &mode : std::as_const(m_modes)) {
        for (int f = 0; f < FieldCount; ++f) {
            const QString key = modeKey(mode, static_cast<Field>(f));
            if (raw.contains(key)) {
                const QString value = (static_cast<Field>(f) == Wallpaper) ? expandUserPath(raw.value(key)) : raw.value(key);
                m_vars.insert(key, value);
            }
        }
        for (const char *extra : extras) {
            const QString key = extraKey(mode, QLatin1String(extra));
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
                                            "SHADOW_COLOR_INACTIVE", "WALLPAPER", "FF_LOGO", "FF_LOGO_COLOR", "RGB"};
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

QString ThemePanel::extraKey(const QString &mode, const QString &name) const
{
    return mode + QLatin1Char('_') + name;
}

QString ThemePanel::extraValue(const QString &mode, const QString &name, const QString &fallback) const
{
    const QString key = extraKey(mode, name);
    return m_vars.contains(key) ? m_vars.value(key) : fallback;
}

void ThemePanel::setExtraValue(const QString &mode, const QString &name, const QString &v)
{
    m_vars.insert(extraKey(mode, name), v);
}

void ThemePanel::storeCurrentFields()
{
    if (m_loadingFields) {
        return;
    }
    const QString mode = m_modeCombo ? m_modeCombo->currentData().toString() : QString();
    if (mode.isEmpty()) {
        return;
    }
    for (int i = 0; i < FieldCount; ++i) {
        if (m_fields[i]) {
            const Field field = static_cast<Field>(i);
            const QString text = m_fields[i]->text();
            setValue(mode, field, field == Wallpaper ? expandUserPath(text) : text);
        }
    }
    if (m_glassToggle) {
        setExtraValue(mode, QStringLiteral("GLASS_ENABLED"), m_glassToggle->isChecked() ? QStringLiteral("true") : QStringLiteral("false"));
    }
    if (m_outlineToggle) {
        setExtraValue(mode, QStringLiteral("OUTLINE_ENABLED"), m_outlineToggle->isChecked() ? QStringLiteral("true") : QStringLiteral("false"));
    }
    if (m_shadowToggle) {
        setExtraValue(mode, QStringLiteral("SHADOW_ENABLED"), m_shadowToggle->isChecked() ? QStringLiteral("true") : QStringLiteral("false"));
    }
    if (m_lightTheme) {
        setExtraValue(mode, QStringLiteral("LIGHT_THEME"), QString::number(m_lightTheme->value()));
    }
    if (m_shadowSoftness) {
        setExtraValue(mode, QStringLiteral("SHADOW_SOFTNESS"), QString::number(m_shadowSoftness->value()));
        setExtraValue(mode, QStringLiteral("SHADOW_SPREAD"), QString::number(m_shadowSpread->value()));
        setExtraValue(mode, QStringLiteral("SHADOW_OFFSET_X"), QString::number(m_shadowOffsetX->value()));
        setExtraValue(mode, QStringLiteral("SHADOW_OFFSET_Y"), QString::number(m_shadowOffsetY->value()));
    }
}

void ThemePanel::refreshFields()
{
    const QString mode = m_modeCombo->currentData().toString();
    if (mode.isEmpty()) {
        return;
    }
    m_loadingFields = true;
    for (int i = 0; i < FieldCount; ++i) {
        m_fields[i]->blockSignals(true);
        m_fields[i]->setText(value(mode, static_cast<Field>(i)));
        m_fields[i]->blockSignals(false);
    }
    for (auto it = m_colorButtons.constBegin(); it != m_colorButtons.constEnd(); ++it) {
        QLineEdit *edit = it.key();
        QPushButton *button = it.value();
        const QColor c = edit == m_fields[Tint] ? parseTint(edit->text()) : parseRgbText(edit->text());
        button->setIcon(QIcon(colorSwatch(c)));
        button->setText(QString());
    }
    m_glassToggle->setChecked(parseBoolValue(extraValue(mode, QStringLiteral("GLASS_ENABLED")), true));
    m_outlineToggle->setChecked(parseBoolValue(extraValue(mode, QStringLiteral("OUTLINE_ENABLED")), true));
    m_shadowToggle->setChecked(parseBoolValue(extraValue(mode, QStringLiteral("SHADOW_ENABLED")), true));
    if (m_lightTheme) {
        m_lightTheme->setValue(parseLightThemeValue(extraValue(mode, QStringLiteral("LIGHT_THEME")), 0));
    }
    m_shadowSoftness->setValue(parseIntValue(extraValue(mode, QStringLiteral("SHADOW_SOFTNESS")), 30));
    m_shadowSpread->setValue(parseIntValue(extraValue(mode, QStringLiteral("SHADOW_SPREAD")), 5));
    m_shadowOffsetX->setValue(parseIntValue(extraValue(mode, QStringLiteral("SHADOW_OFFSET_X")), 0));
    m_shadowOffsetY->setValue(parseIntValue(extraValue(mode, QStringLiteral("SHADOW_OFFSET_Y")), 5));
    if (m_appearanceModeCombo) {
        m_appearanceModeCombo->blockSignals(true);
        m_appearanceModeCombo->setCurrentIndex(m_modeCombo->currentIndex());
        m_appearanceModeCombo->blockSignals(false);
    }
    for (auto it = m_modeButtons.constBegin(); it != m_modeButtons.constEnd(); ++it) {
        it.value()->blockSignals(true);
        it.value()->setChecked(it.key() == mode);
        it.value()->blockSignals(false);
    }
    syncAdvancedPanelsForMode(mode);
    m_loadingFields = false;
    updateFieldEnabled();
    updatePreview();
    refreshShadowResetButtons();
}

void ThemePanel::refreshShadowResetButtons()
{
    for (auto it = m_shadowResetButtons.constBegin(); it != m_shadowResetButtons.constEnd(); ++it) {
        QWidget *widget = it.key();
        QToolButton *button = it.value();
        if (!widget || !button) {
            continue;
        }
        bool modified = false;
        if (auto *spin = qobject_cast<QSpinBox *>(widget)) {
            modified = spin->value() != spin->property("klassDefault").toInt();
        } else if (auto *check = qobject_cast<QCheckBox *>(widget)) {
            modified = check->isChecked();
        }
        button->setVisible(modified);
        button->setEnabled(modified);
    }
}

void ThemePanel::syncAdvancedPanelsForMode(const QString &mode)
{
    const bool advanced = ThemeStorage::modeAdvanced(mode);
    if (m_advanced) {
        const QSignalBlocker blocker(m_advanced);
        m_advanced->setChecked(advanced);
    }
    if (m_advancedTabs) {
        for (int i = 2; i < m_advancedTabs->count(); ++i) {
            m_advancedTabs->setTabVisible(i, advanced);
        }
        if (!advanced && m_advancedTabs->currentIndex() >= 2) {
            m_advancedTabs->setCurrentIndex(0);
        }
    }
    if (m_advancedGlass) {
        if (advanced) {
            m_advancedGlass->loadForMode(mode);
        }
        m_advancedGlass->setEnabledState(parseBoolValue(extraValue(mode, QStringLiteral("GLASS_ENABLED")), true));
        m_lastAdvancedGlassEnabled = m_advancedGlass->isEnabled();
        m_advancedGlass->clearDirty();
    }
    if (m_advancedRounded) {
        const bool outlineEnabled = parseBoolValue(extraValue(mode, QStringLiteral("OUTLINE_ENABLED")), true);
        if (advanced) {
            m_advancedRounded->loadForMode(mode);
        }
        m_advancedRounded->setEnabledState(outlineEnabled);
        m_lastAdvancedRoundedEnabled = m_advancedRounded->isEnabled();
        m_advancedRounded->clearDirty();
    }
}

void ThemePanel::ensureAdvancedGlassForMode(const QString &mode)
{
    if (m_advancedGlass || !m_advancedGlassLayout) {
        return;
    }
    const bool previousLoading = m_loadingFields;
    m_loadingFields = true;
    m_advancedGlass = new GlassSettingsPanel(this, QStringLiteral("themeGlassSidebar"), true);
    m_advancedGlassLayout->addWidget(m_advancedGlass->widget());
    connect(m_advancedGlass, &GlassSettingsPanel::modified, this, [this] {
        if (!m_loadingFields) {
            markDirty();
            updateModePreviews();
        }
    });
    m_advancedGlass->loadForMode(mode);
    m_advancedGlass->setEnabledState(parseBoolValue(extraValue(mode, QStringLiteral("GLASS_ENABLED")), true));
    m_lastAdvancedGlassEnabled = m_advancedGlass->isEnabled();
    m_advancedGlass->clearDirty();
    m_loadingFields = previousLoading;
}

void ThemePanel::ensureAdvancedRoundedForMode(const QString &mode)
{
    if (m_advancedRounded || !m_advancedRoundedLayout) {
        return;
    }
    const bool previousLoading = m_loadingFields;
    m_loadingFields = true;
    m_advancedRounded = new RoundedCornersSettingsPanel(this, QStringLiteral("themeRoundedSidebar"), true);
    m_advancedRoundedLayout->addWidget(m_advancedRounded->widget());
    connect(m_advancedRounded, &RoundedCornersSettingsPanel::modified, this, [this] {
        if (!m_loadingFields) {
            markDirty();
            updateModePreviews();
        }
    });
    m_advancedRounded->loadForMode(mode);
    m_advancedRounded->setEnabledState(parseBoolValue(extraValue(mode, QStringLiteral("OUTLINE_ENABLED")), true));
    m_lastAdvancedRoundedEnabled = m_advancedRounded->isEnabled();
    m_advancedRounded->clearDirty();
    m_loadingFields = previousLoading;
}

void ThemePanel::ensureAdvancedPanelForTab(int index)
{
    if (!m_modeCombo || !m_advancedTabs || index < 2 || !m_advancedTabs->isTabVisible(index)) {
        return;
    }
    const QString mode = m_modeCombo->currentData().toString();
    if (mode.isEmpty() || !ThemeStorage::modeAdvanced(mode)) {
        return;
    }
    if (index == 2) {
        ensureAdvancedGlassForMode(mode);
    } else if (index == 3) {
        ensureAdvancedRoundedForMode(mode);
    }
}

void ThemePanel::updateFieldEnabled()
{
    const bool glass = !m_glassToggle || m_glassToggle->isChecked();
    const bool outline = !m_outlineToggle || m_outlineToggle->isChecked();
    const bool shadow = !m_shadowToggle || m_shadowToggle->isChecked();
    if (m_lightTheme) {
        m_lightTheme->setEnabled(!glass);
    }
    if (m_fields[Tint]) {
        m_fields[Tint]->setEnabled(glass);
        if (m_colorButtons.contains(m_fields[Tint])) {
            m_colorButtons.value(m_fields[Tint])->setEnabled(glass);
        }
    }
    for (Field f : {OutlineActive, OutlineInactive}) {
        if (m_fields[f]) {
            m_fields[f]->setEnabled(outline);
            if (m_colorButtons.contains(m_fields[f])) {
                m_colorButtons.value(m_fields[f])->setEnabled(outline);
            }
        }
    }
    for (Field f : {ShadowActive, ShadowInactive}) {
        if (m_fields[f]) {
            m_fields[f]->setEnabled(shadow);
            if (m_colorButtons.contains(m_fields[f])) {
                m_colorButtons.value(m_fields[f])->setEnabled(shadow);
            }
        }
    }
    for (QSpinBox *s : {m_shadowSoftness, m_shadowSpread, m_shadowOffsetX, m_shadowOffsetY}) {
        if (s) {
            s->setEnabled(shadow);
        }
    }
}

void ThemePanel::updatePreview()
{
    if (m_preview && m_fields[Wallpaper]) {
        m_preview->setWallpaper(m_fields[Wallpaper]->text());
    }
    updateModePreviews();
}

void ThemePanel::rebuildAppearanceModeButtons()
{
    if (!m_modeButtonsLayout || !m_appearanceModeButtons || !m_appearanceModeCombo) {
        return;
    }
    while (QLayoutItem *item = m_modeButtonsLayout->takeAt(0)) {
        if (QWidget *widget = item->widget()) {
            widget->deleteLater();
        }
        delete item;
    }
    m_modeButtons.clear();
    if (m_modeButtonGroup) {
        m_modeButtonGroup->deleteLater();
        m_modeButtonGroup = nullptr;
    }
    const QFontMetrics fm = m_appearanceModeButtons->fontMetrics();
    QHash<QString, int> widths;
    int totalWidth = 0;
    for (const QString &mode : std::as_const(m_modes)) {
        const int width = std::max(62, fm.horizontalAdvance(modeLabel(mode)) + 22);
        widths.insert(mode, width);
        totalWidth += width;
    }
    if (!m_modes.isEmpty()) {
        totalWidth += (m_modes.size() - 1) * m_modeButtonsLayout->spacing();
    }
    // A compact row works for the five standard modes; longer or custom themes fall back to the dropdown.
    const bool useButtons = m_modes.size() <= 5 && totalWidth <= 520;
    m_appearanceModeButtons->setVisible(useButtons);
    m_appearanceModeCombo->setVisible(!useButtons);
    if (!useButtons) {
        return;
    }
    m_modeButtonGroup = new QButtonGroup(this);
    m_modeButtonGroup->setExclusive(true);
    m_lastAppearanceButtonStyleSignature.clear();
    for (const QString &mode : std::as_const(m_modes)) {
        auto *button = new QPushButton(modeLabel(mode), m_appearanceModeButtons);
        button->setCheckable(true);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedSize(widths.value(mode, 70), 28);
        button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        button->setProperty("mode", mode);
        m_modeButtonGroup->addButton(button);
        connect(button, &QPushButton::clicked, this, [this, mode] {
            const int target = m_modeCombo->findData(mode);
            if (target >= 0 && target != m_modeCombo->currentIndex()) {
                m_modeCombo->setCurrentIndex(target);
            }
        });
        m_modeButtons.insert(mode, button);
        m_modeButtonsLayout->addWidget(button, 0);
    }
    m_modeButtonsLayout->addStretch(1);
    const QString currentMode = m_modeCombo ? m_modeCombo->currentData().toString() : QString();
    for (auto it = m_modeButtons.constBegin(); it != m_modeButtons.constEnd(); ++it) {
        it.value()->setChecked(it.key() == currentMode);
    }
    updateAppearanceModeButtonStyles();
}

void ThemePanel::updateAppearanceModeButtonStyles()
{
    QString signature;
    for (const QString &mode : std::as_const(m_modes)) {
        if (!m_modeButtons.contains(mode)) {
            continue;
        }
        signature += mode;
        signature += QChar(0x1f);
        signature += value(mode, Tint);
        signature += QChar(0x1f);
        signature += value(mode, OutlineActive);
        signature += QChar(0x1e);
    }
    if (signature == m_lastAppearanceButtonStyleSignature && !m_modeButtons.isEmpty()) {
        return;
    }
    m_lastAppearanceButtonStyleSignature = signature;
    for (auto it = m_modeButtons.constBegin(); it != m_modeButtons.constEnd(); ++it) {
        const QString &mode = it.key();
        QPushButton *button = it.value();
        if (!button) {
            continue;
        }
        const QColor tint = parseTint(value(mode, Tint));
        const QColor outline = parseRgbText(value(mode, OutlineActive));
        const int alpha = std::clamp(tint.alpha() + 70, 120, 225);
        const int hoverAlpha = std::clamp(alpha + 35, 160, 250);
        const QColor textColour = tint.lightnessF() > 0.62 ? QColor(15, 15, 15) : QColor(255, 255, 255);
        const QColor brightOutline = outline.lighter(125);
        button->setStyleSheet(QStringLiteral(
            "QPushButton { background-color: rgba(%1,%2,%3,%4); border: 2px solid rgb(%5,%6,%7);"
            " border-radius: 6px; padding: 2px 6px; color: %8; }"
            "QPushButton:hover { background-color: rgba(%1,%2,%3,%9); border-color: rgb(%10,%11,%12); }"
            "QPushButton:checked { background-color: rgba(%1,%2,%3,%4); border: 3px solid rgb(%10,%11,%12);"
            " font-weight: 600; }")
                              .arg(tint.red()).arg(tint.green()).arg(tint.blue()).arg(alpha)
                              .arg(outline.red()).arg(outline.green()).arg(outline.blue())
                              .arg(textColour.name()).arg(hoverAlpha)
                              .arg(brightOutline.red()).arg(brightOutline.green()).arg(brightOutline.blue()));
    }
}

void ThemePanel::rebuildModePreviews()
{
    if (!m_modesGrid) {
        return;
    }
    while (QLayoutItem *item = m_modesGrid->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->deleteLater();
        }
        delete item;
    }
    m_modePreviews.clear();
    const int columns = 2;
    int col = 0;
    int row = 0;
    for (const QString &mode : std::as_const(m_modes)) {
        auto *preview = new ThemeModePreview(m_modesHost);
        preview->setProperty("mode", mode);
        preview->setFixedSize(kModePreviewWidth, kModePreviewHeight);
        connect(preview, &ThemeModePreview::clicked, this, [this, mode] {
            const int index = m_modeCombo->findData(mode);
            if (index >= 0) {
                m_modeCombo->setCurrentIndex(index);
            }
        });
        connect(preview, &ThemeModePreview::doubleClicked, this, [this, mode] {
            const int index = m_modeCombo->findData(mode);
            if (index >= 0) {
                m_modeCombo->setCurrentIndex(index);
            }
            apply();
        });
        connect(preview, &ThemeModePreview::removeRequested, this, [this, mode] { removeMode(mode); });
        m_modePreviews.insert(mode, preview);
        m_modesGrid->addWidget(preview, row, col, Qt::AlignCenter);
        if (++col >= columns) {
            col = 0;
            ++row;
        }
    }
    auto *addTile = new AddModeTile(m_modesHost);
    addTile->setFixedSize(kModePreviewWidth, kModePreviewHeight);
    addTile->setToolTip(tr("Add a new mode"));
    addTile->setAccessibleName(tr("Add a new mode"));
    connect(addTile, &QPushButton::clicked, this, &ThemePanel::addCustomMode);
    m_modesGrid->addWidget(addTile, row, col, Qt::AlignCenter);
    m_modesHost->setFixedWidth(columns * kModePreviewWidth + (columns - 1) * m_modesGrid->horizontalSpacing());
    for (ThemeModePreview *preview : std::as_const(m_modePreviews)) {
        if (preview) {
            preview->setEditMode(m_editMode);
        }
    }
    m_lastModePreviewSignature.clear();
    updateModePreviews();
}

void ThemePanel::updateModePreviews()
{
    const QString currentMode = m_modeCombo ? m_modeCombo->currentData().toString() : QString();
    QStringList previewModes = m_modePreviews.keys();
    if (!currentMode.isEmpty() && !previewModes.contains(currentMode)) {
        previewModes.append(currentMode);
    }
    previewModes.sort();
    const QHash<QString, ThemeStorage::PreviewValues> storageValues = ThemeStorage::previewValuesForModes(previewModes);

    const auto appendValue = [](QString &signature, const QString &value) {
        signature += value;
        signature += QChar(0x1f);
    };
    const auto appendColor = [&appendValue](QString &signature, const QColor &color) {
        appendValue(signature, color.isValid() ? color.name(QColor::HexArgb) : QStringLiteral("invalid"));
    };
    QString signature;
    appendValue(signature, currentMode);
    appendValue(signature, m_widget ? QString::number(m_widget->palette().cacheKey()) : QString());
    const bool glassDirty = m_advancedGlass && m_advancedGlass->isDirty();
    const bool roundedDirty = m_advancedRounded && m_advancedRounded->isDirty();
    appendValue(signature, glassDirty ? QStringLiteral("G1") : QStringLiteral("G0"));
    if (glassDirty) {
        appendValue(signature, QString::number(m_advancedGlass->previewBlurStrength()));
        appendValue(signature, QString::number(m_advancedGlass->previewNoiseStrength()));
        appendValue(signature, previewDoubleText(m_advancedGlass->previewBrightness()));
        appendValue(signature, previewDoubleText(m_advancedGlass->previewContrast()));
        appendValue(signature, previewDoubleText(m_advancedGlass->previewSaturation()));
    }
    appendValue(signature, roundedDirty ? QStringLiteral("R1") : QStringLiteral("R0"));
    if (roundedDirty) {
        appendValue(signature, previewDoubleText(m_advancedRounded->previewCornerRadius()));
        appendValue(signature, previewDoubleText(m_advancedRounded->previewOutlineThickness()));
        appendValue(signature, previewDoubleText(m_advancedRounded->previewSecondOutlineThickness()));
        appendValue(signature, previewDoubleText(m_advancedRounded->previewOuterOutlineThickness()));
        appendColor(signature, m_advancedRounded->previewOutlineColor());
        appendColor(signature, m_advancedRounded->previewSecondOutlineColor());
        appendColor(signature, m_advancedRounded->previewOuterOutlineColor());
    }
    for (const QString &mode : std::as_const(previewModes)) {
        appendValue(signature, mode);
        const auto vit = storageValues.constFind(mode);
        if (vit != storageValues.constEnd()) {
            const ThemeStorage::PreviewValues &v = vit.value();
            appendValue(signature, QString::number(v.blurStrength));
            appendValue(signature, QString::number(v.noiseStrength));
            appendValue(signature, previewDoubleText(v.brightness));
            appendValue(signature, previewDoubleText(v.contrast));
            appendValue(signature, previewDoubleText(v.saturation));
            appendValue(signature, previewDoubleText(v.cornerRadius));
            appendValue(signature, previewDoubleText(v.outlineThickness));
            appendValue(signature, previewDoubleText(v.secondOutlineThickness));
            appendValue(signature, previewDoubleText(v.outerOutlineThickness));
            appendColor(signature, v.outlineColor);
            appendColor(signature, v.secondOutlineColor);
            appendColor(signature, v.outerOutlineColor);
            appendValue(signature, v.outlineUsePalette ? QStringLiteral("1") : QStringLiteral("0"));
            appendValue(signature, v.secondUsePalette ? QStringLiteral("1") : QStringLiteral("0"));
            appendValue(signature, v.outerUsePalette ? QStringLiteral("1") : QStringLiteral("0"));
            appendValue(signature, QString::number(v.outlinePalette));
            appendValue(signature, QString::number(v.secondPalette));
            appendValue(signature, QString::number(v.outerPalette));
            appendValue(signature, QString::number(v.outlineAlpha));
            appendValue(signature, QString::number(v.secondAlpha));
            appendValue(signature, QString::number(v.outerAlpha));
        }
        appendValue(signature, value(mode, Tint));
        appendValue(signature, value(mode, OutlineActive));
        appendValue(signature, value(mode, OutlineInactive));
        appendValue(signature, value(mode, ShadowActive));
        appendValue(signature, value(mode, Wallpaper));
        appendValue(signature, extraValue(mode, QStringLiteral("GLASS_ENABLED")));
        appendValue(signature, extraValue(mode, QStringLiteral("OUTLINE_ENABLED")));
        appendValue(signature, extraValue(mode, QStringLiteral("SHADOW_ENABLED")));
        appendValue(signature, extraValue(mode, QStringLiteral("LIGHT_THEME")));
    }
    if (signature == m_lastModePreviewSignature) {
        return;
    }

    const auto optionsForMode = [this, &currentMode, &storageValues](const QString &mode) {
        const auto vit = storageValues.constFind(mode);
        const ThemeStorage::PreviewValues values = vit != storageValues.constEnd()
            ? vit.value()
            : ThemeStorage::previewValues(mode);
        ThemePreviewOptions options;
        options.blurStrength = values.blurStrength;
        options.noiseStrength = values.noiseStrength;
        options.brightness = values.brightness;
        options.contrast = values.contrast;
        options.saturation = values.saturation;
        options.cornerRadius = values.cornerRadius;
        options.outlineThickness = values.outlineThickness;
        options.secondOutlineThickness = values.secondOutlineThickness;
        options.outerOutlineThickness = values.outerOutlineThickness;
        const auto paletteColour = [this](bool usePalette, int paletteIndex, const QColor &fallback, int alpha) {
            QColor colour = usePalette && paletteIndex >= 0 && paletteIndex < QPalette::NColorRoles
                ? m_widget->palette().color(QPalette::Active, static_cast<QPalette::ColorRole>(paletteIndex))
                : fallback;
            colour.setAlpha(std::clamp(alpha, 0, 255));
            return colour;
        };
        QColor primary = paletteColour(values.outlineUsePalette, values.outlinePalette, values.outlineColor, values.outlineAlpha);
        QColor secondary = paletteColour(values.secondUsePalette, values.secondPalette, values.secondOutlineColor, values.secondAlpha);
        QColor outer = paletteColour(values.outerUsePalette, values.outerPalette, values.outerOutlineColor, values.outerAlpha);
        // The General tab's per-mode theme colours remain the mode's own colour overrides.
        if (!value(mode, OutlineActive).trimmed().isEmpty()) {
            primary = parseRgbText(value(mode, OutlineActive));
            primary.setAlpha(values.outlineAlpha);
        }
        if (!value(mode, OutlineInactive).trimmed().isEmpty()) {
            secondary = parseRgbText(value(mode, OutlineInactive));
            secondary.setAlpha(values.secondAlpha);
        }
        options.outlineColor = primary;
        options.secondOutlineColor = secondary;
        options.outerOutlineColor = outer;
        options.hasPanelOutlineColors = true;
        if (mode == currentMode && m_advancedGlass && m_advancedGlass->isDirty()) {
            options.blurStrength = m_advancedGlass->previewBlurStrength();
            options.noiseStrength = m_advancedGlass->previewNoiseStrength();
            options.brightness = m_advancedGlass->previewBrightness();
            options.contrast = m_advancedGlass->previewContrast();
            options.saturation = m_advancedGlass->previewSaturation();
        }
        if (mode == currentMode && m_advancedRounded && m_advancedRounded->isDirty()) {
            options.cornerRadius = m_advancedRounded->previewCornerRadius();
            options.outlineThickness = m_advancedRounded->previewOutlineThickness();
            options.secondOutlineThickness = m_advancedRounded->previewSecondOutlineThickness();
            options.outerOutlineThickness = m_advancedRounded->previewOuterOutlineThickness();
            options.outlineColor = m_advancedRounded->previewOutlineColor();
            options.secondOutlineColor = m_advancedRounded->previewSecondOutlineColor();
            options.outerOutlineColor = m_advancedRounded->previewOuterOutlineColor();
            options.hasPanelOutlineColors = true;
        }
        return options;
    };
    // Each preview follows its own mode's Glass/Outlines switches. The effect panels' enabled
    // state belongs to the mode that is currently applied, so gating every preview on it
    // turned all cards grey as soon as one mode disabled Glass.
    const auto opaqueWindowForMode = [this](const QString &mode) {
        QString activeText = value(mode, OutlineActive).trimmed();
        if (activeText.isEmpty()) {
            activeText = value(mode, ShadowActive).trimmed();
        }
        if (activeText.isEmpty()) {
            activeText = value(mode, Tint).trimmed();
        }
        const QColor activeTheme = activeText.isEmpty() ? QColor(76, 91, 91) : parseRgbText(activeText);
        const int themeLightness = parseLightThemeValue(extraValue(mode, QStringLiteral("LIGHT_THEME")), 0);
        return opaqueWindowColor(activeTheme, themeLightness);
    };
    ThemePreviewOptions currentOptions;
    bool haveCurrentOptions = false;
    for (auto it = m_modePreviews.constBegin(); it != m_modePreviews.constEnd(); ++it) {
        const QString &mode = it.key();
        ThemeModePreview *preview = it.value();
        if (!preview) {
            continue;
        }
        const QColor tintCol = parseTint(value(mode, Tint));
        const QColor opaqueWindow = opaqueWindowForMode(mode);
        const QColor outlineActive = parseRgbText(value(mode, OutlineActive));
        const QColor outlineInactive = parseRgbText(value(mode, OutlineInactive));
        const QColor shadowCol = parseRgbText(value(mode, ShadowActive));
        const bool glassOn = parseBoolValue(extraValue(mode, QStringLiteral("GLASS_ENABLED")), true);
        const bool outlineOn = parseBoolValue(extraValue(mode, QStringLiteral("OUTLINE_ENABLED")), true);
        const bool shadowOn = parseBoolValue(extraValue(mode, QStringLiteral("SHADOW_ENABLED")), true);
        ThemePreviewOptions options = optionsForMode(mode);
        if (mode == currentMode) {
            currentOptions = options;
            haveCurrentOptions = true;
        }
        preview->setMode(modeLabel(mode), value(mode, Wallpaper), tintCol, opaqueWindow, glassOn,
                         outlineActive, outlineInactive, outlineOn, shadowCol, shadowOn, options);
        preview->setSelected(mode == currentMode);
    }
    bool contextChanged = false;
    if (!currentMode.isEmpty()) {
        const QColor tintCol = parseTint(value(currentMode, Tint));
        const QColor opaqueWindow = opaqueWindowForMode(currentMode);
        const QColor outlineActive = parseRgbText(value(currentMode, OutlineActive));
        const QColor outlineInactive = parseRgbText(value(currentMode, OutlineInactive));
        const QColor shadowCol = parseRgbText(value(currentMode, ShadowActive));
        const bool glassOn = parseBoolValue(extraValue(currentMode, QStringLiteral("GLASS_ENABLED")), true);
        const bool outlineOn = parseBoolValue(extraValue(currentMode, QStringLiteral("OUTLINE_ENABLED")), true);
        const bool shadowOn = parseBoolValue(extraValue(currentMode, QStringLiteral("SHADOW_ENABLED")), true);
        ThemePreviewContext context;
        context.name = modeLabel(currentMode);
        context.wallpaper = value(currentMode, Wallpaper);
        context.tint = tintCol;
        context.opaqueWindow = opaqueWindow;
        context.outlineActive = outlineActive;
        context.outlineInactive = outlineInactive;
        context.shadow = shadowCol;
        context.glassOn = glassOn;
        context.outlineOn = outlineOn;
        context.shadowOn = shadowOn;
        context.options = haveCurrentOptions ? currentOptions : optionsForMode(currentMode);
        contextChanged = !m_previewContextValid || !samePreviewContext(m_currentPreviewContext, context);
        if (contextChanged) {
            m_currentPreviewContext = context;
            m_previewContextValid = true;
        }
        if (m_appearanceModePreview) {
            if (contextChanged) {
                m_appearanceModePreview->setMode(context.name, context.wallpaper, context.tint, context.opaqueWindow,
                                                 context.glassOn, context.outlineActive, context.outlineInactive,
                                                 context.outlineOn, context.shadow, context.shadowOn, context.options);
            }
            m_appearanceModePreview->setSelected(true);
        }
    }
    updateAppearanceModeButtonStyles();
    m_lastModePreviewSignature = signature;
    if (contextChanged) {
        Q_EMIT previewUpdated();
    }
}

void ThemePanel::markDirty()
{
    m_dirty = true;
    emit modified();
}

void ThemePanel::setGlassEnabledFromAppearance(bool enabled)
{
    if (m_loadingFields) {
        return;
    }
    if (!m_loaded) {
        load();
    }
    if (m_glassToggle) {
        const QSignalBlocker block(m_glassToggle);
        m_glassToggle->setChecked(enabled);
    }
    if (m_advancedGlass) {
        m_advancedGlass->setEnabledState(enabled);
    }
    storeCurrentFields();
    markDirty();
    updateFieldEnabled();
    updatePreview();
}

// Appearance's "Draw window shadows" is the global switch; keep every mode in step so a
// later theme switch cannot turn shadows back on against the user's choice.
void ThemePanel::setShadowEnabledFromAppearance(bool enabled)
{
    if (m_loadingFields) {
        return;
    }
    if (!m_loaded) {
        load();
    }
    for (const QString &mode : std::as_const(m_modes)) {
        setExtraValue(mode, QStringLiteral("SHADOW_ENABLED"), enabled ? QStringLiteral("true") : QStringLiteral("false"));
    }
    if (m_shadowToggle) {
        const QSignalBlocker block(m_shadowToggle);
        m_shadowToggle->setChecked(enabled);
    }
    const QString mode = m_modeCombo ? m_modeCombo->currentData().toString() : QString();
    if (enabled) {
        m_explicitShadowEnabledMode = mode;
    } else if (m_explicitShadowEnabledMode == mode) {
        m_explicitShadowEnabledMode.clear();
    }
    markDirty();
    updateFieldEnabled();
    updatePreview();
}

void ThemePanel::load()
{
    m_dirty = false;
    m_explicitShadowEnabledMode.clear();
    m_loadingFields = true;
    readScript();
    const QString previous = m_modeCombo->currentData().toString();
    m_modeCombo->blockSignals(true);
    m_modeCombo->clear();
    m_appearanceModeCombo->blockSignals(true);
    m_appearanceModeCombo->clear();
    for (const QString &mode : std::as_const(m_modes)) {
        m_modeCombo->addItem(modeLabel(mode), mode);
        m_appearanceModeCombo->addItem(modeLabel(mode), mode);
    }
    rebuildAppearanceModeButtons();

    // Preselect the mode klass is currently running.
    QString active;
    {
        const QString text = readKlassSchedule();
        static const QRegularExpression modeRe(QStringLiteral("^_MODE=(.*)$"), QRegularExpression::MultilineOption);
        const QRegularExpressionMatch m = modeRe.match(text);
        if (m.hasMatch()) {
            active = m.captured(1).trimmed().toUpper();
            if (active == QLatin1String("AUTO")) {
                active.clear();
            }
        }
    }
    if (active.isEmpty() || m_modeCombo->findData(active) < 0) {
        int activeIndex = -1;
        // The schedule is loaded below; if it resolves a mode, use it, otherwise use Klass's hours.
        const QString scheduleConfig = scheduleConfigPath();
        if (QFile::exists(scheduleConfig)) {
            // resolvedSchedule uses the schedule widgets/spin boxes; defer the fallback to the
            // standard hour variables here so load() has no ordering dependency.
        }
        const int hour = QDateTime::currentDateTime().time().hour();
        for (int i = kStandardCount - 1; i >= 0; --i) {
            const QString mode = QLatin1String(kStandardModes[i]);
            const QString hourText = m_vars.value(mode + QStringLiteral("_HOUR"));
            if (!hourText.isEmpty() && hour >= hourText.toInt()) {
                activeIndex = i;
                break;
            }
        }
        if (activeIndex < 0) {
            active = QString::fromLatin1(kStandardModes[kStandardCount - 1]);
        } else {
            active = QString::fromLatin1(kStandardModes[activeIndex]);
        }
    }
    const QString selected = m_modeCombo->findData(active) >= 0 ? active : (m_modeCombo->findData(previous) >= 0 ? previous : QString());
    if (!selected.isEmpty()) {
        const int selectedIndex = m_modeCombo->findData(selected);
        m_modeCombo->setCurrentIndex(selectedIndex);
        m_appearanceModeCombo->setCurrentIndex(selectedIndex);
    }
    m_modeCombo->blockSignals(false);
    m_appearanceModeCombo->blockSignals(false);
    m_loadingFields = false;

    rebuildModePreviews();
    loadSchedule();
    migrateScheduleService();
    m_autoButton->blockSignals(true);
    m_autoButton->setChecked(m_autoOn);
    m_autoButton->blockSignals(false);
    updateAutoButton();
    updateScheduleControls();

    m_loadingFields = true;
    {
        auto config = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
        KConfigGroup scriptGroup(config, QStringLiteral("Script-klass"));
        if (m_shadowDrawBehind) {
            const bool checked = scriptGroup.readEntry(QStringLiteral("shadowDrawBehindWindow"), false);
            m_shadowDrawBehind->blockSignals(true);
            m_shadowDrawBehind->setChecked(checked);
            m_shadowDrawBehind->blockSignals(false);
        }
        if (m_shadowUnderTiled) {
            const bool checked = scriptGroup.readEntry(QStringLiteral("shadowUnderTiled"), false);
            m_shadowUnderTiled->blockSignals(true);
            m_shadowUnderTiled->setChecked(checked);
            m_shadowUnderTiled->blockSignals(false);
        }
        m_shadowGlobalsDirty = false;
    }
    m_loadingFields = false;

    refreshFields();
    watchActiveModeFile();
    m_loaded = true;
}

void ThemePanel::writeScript()
{
    if (m_script.isEmpty()) {
        return;
    }
    // Keep the executable part of klass current if it was updated outside the settings
    // window (e.g. by an installer while the page stayed open). Only the mode variables
    // above "#get time" are edited here; everything from the marker onward is code.
    QString scriptText = m_scriptText;
    {
        QFile live(m_script);
        if (live.open(QIODevice::ReadOnly)) {
            const QString onDisk = QString::fromUtf8(live.readAll());
            const QString marker = QStringLiteral("#get time");
            const int liveAt = onDisk.indexOf(marker);
            const int cachedAt = scriptText.indexOf(marker);
            if (liveAt >= 0 && cachedAt >= 0) {
                scriptText = scriptText.left(cachedAt) + onDisk.mid(liveAt);
            }
        }
    }
    static const QRegularExpression lineRe(QStringLiteral("^([A-Z][A-Z0-9_]{0,127})=(.*)$"));
    QStringList out;
    QSet<QString> written;
    const QStringList lines = scriptText.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QRegularExpressionMatch m = lineRe.match(line);
        if (m.hasMatch() && m_vars.contains(m.captured(1))) {
            const QString key = m.captured(1);
            if (!validScriptKey(key)) {
                qWarning() << "theme script: skipping invalid variable name" << key;
                continue;
            }
            out << QStringLiteral("%1=\"%2\"").arg(key, escape(m_vars.value(key)));
            written.insert(key);
        } else {
            out << line;
        }
    }
    // Extra shadow/toggle keys introduced by this version do not exist in older scripts.
    QStringList missing;
    for (auto it = m_vars.constBegin(); it != m_vars.constEnd(); ++it) {
        if (!written.contains(it.key())) {
            if (!validScriptKey(it.key())) {
                qWarning() << "theme script: skipping invalid variable name" << it.key();
                continue;
            }
            missing << QStringLiteral("%1=\"%2\"").arg(it.key(), escape(it.value()));
        }
    }
    if (!missing.isEmpty()) {
        missing.sort();
        const QString marker = QStringLiteral("#get time");
        int at = out.indexOf(marker);
        if (at < 0) {
            at = out.size();
        }
        for (int i = 0; i < missing.size(); ++i) {
            out.insert(at + i, missing.at(i));
        }
    }
    const QString writtenText = out.join(QLatin1Char('\n'));
    QString error;
    if (writeTextFileAtomic(m_script, writtenText.toUtf8(), true, &error)) {
        m_scriptText = writtenText;
    } else {
        qWarning() << "could not write theme script" << m_script << error;
        if (m_widget) {
            QMessageBox::warning(m_widget, tr("Theme"), tr("Could not save the theme script: %1").arg(error));
        }
    }
}

void ThemePanel::save()
{
    if (!m_loaded) {
        load();
    }
    if (m_script.isEmpty()) {
        readScript();
    }
    if (m_advancedGlass && m_advancedGlass->isDirty() && m_glassToggle) {
        m_glassToggle->blockSignals(true);
        m_glassToggle->setChecked(m_advancedGlass->isEnabled());
        m_glassToggle->blockSignals(false);
        updateFieldEnabled();
        emit glassStateChanged(m_glassToggle->isChecked());
    }
    if (m_advancedRounded && m_advancedRounded->isDirty() && m_outlineToggle) {
        m_outlineToggle->blockSignals(true);
        m_outlineToggle->setChecked(m_advancedRounded->isEnabled());
        m_outlineToggle->blockSignals(false);
        updateFieldEnabled();
    }
    storeCurrentFields();
    const QString mode = m_modeCombo->currentData().toString();
    if (mode.isEmpty()) {
        return;
    }
    // Persist the schedule and keep Klass's legacy hour variables in sync for time entries.
    for (ScheduleEntry &entry : m_schedule) {
        if (entry.modeBox) {
            entry.mode = entry.modeBox->currentData().toString().toUpper();
        }
        if (entry.anchorBox) {
            entry.anchor = entry.anchorBox->currentData().toString();
        }
        if (entry.timeEdit) {
            entry.time = entry.timeEdit->time();
        }
        if (entry.anchor == QLatin1String("time")) {
            for (int k = 0; k < kStandardCount; ++k) {
                if (entry.mode == QLatin1String(kStandardModes[k])) {
                    m_vars.insert(entry.mode + QStringLiteral("_HOUR"), QString::number(entry.time.hour()));
                }
            }
        }
    }
    writeScript();
    saveSchedule();
    const bool advanced = ThemeStorage::modeAdvanced(mode);
    if (m_advancedGlass) {
        if (advanced && m_advancedGlass->isDirty()) {
            m_advancedGlass->saveForMode(mode);
        }
        m_lastAdvancedGlassEnabled = m_advancedGlass->isEnabled();
        m_advancedGlass->clearDirty();
    }
    if (m_advancedRounded) {
        if (advanced && m_advancedRounded->isDirty()) {
            m_advancedRounded->saveForMode(mode);
        }
        m_lastAdvancedRoundedEnabled = m_advancedRounded->isEnabled();
        m_advancedRounded->clearDirty();
    }
    m_dirty = false;
}

void ThemePanel::defaults()
{
    if (!m_loaded) {
        load();
    }
    if ((!m_advancedGlass || !m_advancedRounded) && m_modeCombo) {
        const QString mode = m_modeCombo->currentData().toString();
        if (!mode.isEmpty()) {
            ensureAdvancedGlassForMode(mode);
            ensureAdvancedRoundedForMode(mode);
        }
    }
    if (m_advancedGlass) {
        m_advancedGlass->defaults();
    }
    if (m_advancedRounded) {
        m_advancedRounded->defaults();
    }
    if (m_shadowDrawBehind) {
        m_shadowDrawBehind->blockSignals(true);
        m_shadowDrawBehind->setChecked(false);
        m_shadowDrawBehind->blockSignals(false);
    }
    if (m_shadowUnderTiled) {
        m_shadowUnderTiled->blockSignals(true);
        m_shadowUnderTiled->setChecked(false);
        m_shadowUnderTiled->blockSignals(false);
    }
    m_shadowGlobalsDirty = true;
    markDirty();
}

void ThemePanel::writeGlobalShadowOptions()
{
    if (m_shadowGlobalsDirty == false || (!m_shadowDrawBehind && !m_shadowUnderTiled)) {
        return;
    }
    auto config = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    KConfigGroup scriptGroup(config, QStringLiteral("Script-klass"));
    if (m_shadowDrawBehind) {
        scriptGroup.writeEntry(QStringLiteral("shadowDrawBehindWindow"), m_shadowDrawBehind->isChecked(), KConfigBase::Notify);
    }
    if (m_shadowUnderTiled) {
        scriptGroup.writeEntry(QStringLiteral("shadowUnderTiled"), m_shadowUnderTiled->isChecked(), KConfigBase::Notify);
    }
    config->sync();
    m_shadowGlobalsDirty = false;
}

void ThemePanel::writeEffectiveEffects(bool selectedMode)
{
    QString mode;
    if (selectedMode && m_modeCombo) {
        mode = m_modeCombo->currentData().toString();
    } else {
        static const QRegularExpression modeRe(QStringLiteral("^_MODE=(.*)$"), QRegularExpression::MultilineOption);
        const QRegularExpressionMatch m = modeRe.match(readKlassSchedule());
        if (m.hasMatch()) {
            mode = m.captured(1).trimmed().toUpper();
        }
        if ((mode.isEmpty() || !m_modes.contains(mode)) && m_modeCombo) {
            mode = m_modeCombo->currentData().toString();
        }
    }
    if (mode.isEmpty()) {
        return;
    }
    ThemeStorage::applyEffectiveEffects(mode, ThemeStorage::modeAdvanced(mode));
    applyModeCoreColorsToKwin(mode);
}

void ThemePanel::applyModeCoreColorsToKwin(const QString &mode)
{
    if (mode.isEmpty() || m_vars.isEmpty()) {
        return;
    }
    auto config = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    KConfigGroup glass(config, QStringLiteral("Effect-blurplus"));
    KConfigGroup rounded(config, QStringLiteral("Round-Corners"));
    bool changed = false;
    auto writeString = [&](KConfigGroup &group, const char *key, const QString &value) {
        if (!value.trimmed().isEmpty()) {
            group.writeEntry(QLatin1String(key), value, KConfigBase::Notify);
            changed = true;
        }
    };
    writeString(glass, "TintColor", value(mode, Tint));
    const QString outlineActive = value(mode, OutlineActive);
    const QString outlineInactive = value(mode, OutlineInactive);
    writeString(rounded, "OutlineColor", outlineActive);
    writeString(rounded, "SecondOutlineColor", outlineActive);
    writeString(rounded, "InactiveOutlineColor", outlineInactive);
    writeString(rounded, "InactiveSecondOutlineColor", outlineInactive);
    writeString(rounded, "ShadowColor", value(mode, ShadowActive));
    writeString(rounded, "InactiveShadowColor", value(mode, ShadowInactive));
    if (changed) {
        config->sync();
    }
}

void ThemePanel::applyGeneratedColors(const QColor &accent)
{
    const SharedTheme::Colors c = SharedTheme::derive(accent.rgb());
    m_loadingFields = true;
    m_fields[Tint]->setText(QStringLiteral("#%1").arg(c.tint, 8, 16, QLatin1Char('0')));
    m_fields[OutlineActive]->setText(SharedTheme::rgbList(c.outlineActive));
    m_fields[OutlineInactive]->setText(SharedTheme::rgbList(c.outlineInactive));
    m_fields[ShadowActive]->setText(SharedTheme::rgbList(c.shadowActive));
    m_fields[ShadowInactive]->setText(SharedTheme::rgbList(c.shadowInactive));
    m_loadingFields = false;
    storeCurrentFields();
    markDirty();
    updatePreview();
}

void ThemePanel::setGenerateBusy(bool busy)
{
    if (m_accentButton) {
        m_accentButton->setEnabled(!busy);
    }
    if (!m_generateButton) {
        return;
    }
    m_generateButton->setEnabled(!busy);
    if (busy) {
        if (!m_generateButton->property("klassIdleText").isValid()) {
            m_generateButton->setProperty("klassIdleText", m_generateButton->text());
        }
        m_generateButton->setText(QStringLiteral("…"));
    } else {
        const QVariant idle = m_generateButton->property("klassIdleText");
        m_generateButton->setText(idle.isValid() ? idle.toString() : tr("Generate"));
        m_generateButton->setProperty("klassIdleText", QVariant());
    }
}

void ThemePanel::runGenerationProcess(const QString &program, const QStringList &args, int timeoutMs,
                                      std::function<void(bool completed, int exitCode, QProcess::ExitStatus status, const QByteArray &output)> callback)
{
    if (m_generateProcess) {
        m_generateProcess->disconnect(this);
        if (m_generateProcess->state() != QProcess::NotRunning) {
            m_generateProcess->kill();
        }
        m_generateProcess->deleteLater();
        m_generateProcess = nullptr;
    }
    auto *process = new QProcess(this);
    m_generateProcess = process;
    process->setProperty("klassHandled", false);
    process->setProperty("klassTimedOut", false);
    QTimer::singleShot(timeoutMs, process, [process] {
        if (process->state() != QProcess::NotRunning) {
            process->setProperty("klassTimedOut", true);
            process->kill();
        }
    });
    const auto finish = [this, process, callback](bool completed) {
        if (process->property("klassHandled").toBool()) {
            return;
        }
        process->setProperty("klassHandled", true);
        if (m_generateProcess == process) {
            m_generateProcess = nullptr;
        }
        const bool timedOut = process->property("klassTimedOut").toBool();
        const int exitCode = process->exitCode();
        const QProcess::ExitStatus status = process->exitStatus();
        const QByteArray output = process->readAllStandardOutput();
        process->deleteLater();
        callback(completed && !timedOut, exitCode, status, output);
    };
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [finish](int, QProcess::ExitStatus) { finish(true); });
    connect(process, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            finish(false);
        }
    });
    process->start(program, args);
}

void ThemePanel::generateFromWallpaper()
{
    if (m_generateProcess && m_generateProcess->state() != QProcess::NotRunning) {
        return;
    }
    const QString rawPath = m_fields[Wallpaper]->text();
    const QString path = expandUserPath(rawPath);
    if (path.isEmpty()) {
        QMessageBox::information(m_widget, tr("Theme"), tr("Choose a wallpaper first."));
        return;
    }
    const QString method = m_generateMethod ? m_generateMethod->currentData().toString() : QStringLiteral("dominant");
    const QString selectedMode = m_modeCombo ? m_modeCombo->currentData().toString() : QString();
    const QPointer<ThemePanel> guard(this);
    const auto finishWithAccent = [guard, selectedMode, rawPath](const QColor &accent) {
        ThemePanel *self = guard.data();
        if (!self) {
            return;
        }
        const bool staleMode = self->m_modeCombo && self->m_modeCombo->currentData().toString() != selectedMode;
        const bool staleWallpaper = !self->m_fields[Wallpaper] || self->m_fields[Wallpaper]->text() != rawPath;
        self->setGenerateBusy(false);
        if (staleMode || staleWallpaper) {
            return;
        }
        if (!accent.isValid()) {
            QMessageBox::warning(self->m_widget, ThemePanel::tr("Theme"), ThemePanel::tr("Could not read colours from the wallpaper."));
            return;
        }
        self->applyGeneratedColors(accent);
    };
    if (method == QLatin1String("matugen")) {
        const QString matugen = QStandardPaths::findExecutable(QStringLiteral("matugen"));
        if (matugen.isEmpty()) {
            QMessageBox::warning(m_widget, tr("Theme"), tr("Matugen is not installed."));
            return;
        }
        const QString matugenMode = m_matugenMode ? m_matugenMode->currentData().toString() : QStringLiteral("dark");
        const QString matugenScheme = m_matugenScheme ? m_matugenScheme->currentData().toString() : QStringLiteral("scheme-tonal-spot");
        const QString matugenSource = m_matugenSource ? m_matugenSource->currentData().toString() : QStringLiteral("index:0");
        const double matugenContrast = m_matugenContrast ? m_matugenContrast->value() : 0.0;
        const auto buildMatugenArgs = [path, matugenMode, matugenScheme, matugenContrast](const QString &source) {
            QStringList args = {QStringLiteral("image"), path, QStringLiteral("--json"), QStringLiteral("hex"),
                                QStringLiteral("--dry-run"), QStringLiteral("--mode"), matugenMode,
                                QStringLiteral("--type"), matugenScheme};
            if (source.startsWith(QLatin1String("prefer:"))) {
                args << QStringLiteral("--prefer") << source.mid(7);
            } else {
                args << QStringLiteral("--source-color-index")
                     << (source.startsWith(QLatin1String("index:")) ? source.mid(6) : QStringLiteral("0"));
            }
            if (!qFuzzyIsNull(matugenContrast)) {
                args << QStringLiteral("--contrast") << QString::number(matugenContrast, 'f', 2);
            }
            return args;
        };
        const auto parseMatugenOutput = [matugenMode](const QString &output) {
            QColor accent;
            const int jsonStart = output.indexOf(QLatin1Char('{'));
            const int jsonEnd = output.lastIndexOf(QLatin1Char('}'));
            if (jsonStart >= 0 && jsonEnd > jsonStart) {
                const QJsonDocument doc = QJsonDocument::fromJson(output.mid(jsonStart, jsonEnd - jsonStart + 1).toUtf8());
                const QJsonObject root = doc.object();
                const QJsonObject colors = root.value(QStringLiteral("colors")).toObject();
                const auto colourValue = [](const QJsonValue &value) {
                    if (value.isString()) {
                        return QColor(value.toString());
                    }
                    if (value.isObject()) {
                        return QColor(value.toObject().value(QStringLiteral("color")).toString());
                    }
                    return QColor();
                };
                const auto readMatugenColour = [&](const QJsonObject &object) {
                    QStringList variants;
                    if (matugenMode == QLatin1String("light")) {
                        variants << QStringLiteral("light");
                    } else if (matugenMode == QLatin1String("dark")) {
                        variants << QStringLiteral("dark");
                    } else {
                        variants << QStringLiteral("default");
                    }
                    variants << QStringLiteral("default") << QStringLiteral("dark") << QStringLiteral("light");
                    // matugen 4.x: colors.<name>.<variant>.color
                    for (const char *key : {"source_color", "primary", "tertiary"}) {
                        const QJsonValue entryValue = object.value(QLatin1String(key));
                        if (!entryValue.isObject()) {
                            continue;
                        }
                        const QJsonObject entry = entryValue.toObject();
                        for (const QString &variant : std::as_const(variants)) {
                            const QColor candidate = colourValue(entry.value(variant));
                            if (candidate.isValid()) {
                                return candidate;
                            }
                        }
                    }
                    // older matugen: colors.<variant>.<name>
                    for (const QString &variant : std::as_const(variants)) {
                        const QJsonObject scheme = object.value(variant).toObject();
                        for (const char *key : {"source_color", "primary", "tertiary"}) {
                            const QColor candidate = colourValue(scheme.value(QLatin1String(key)));
                            if (candidate.isValid()) {
                                return candidate;
                            }
                        }
                    }
                    return QColor();
                };
                accent = readMatugenColour(colors);
            }
            return accent;
        };
        const quint64 request = ++m_generateRequest;
        setGenerateBusy(true);
        auto attempt = std::make_shared<std::function<void(const QString &, bool)>>();
        const auto releaseAttempt = [attempt] {
            // Break the outer-lambda/process-callback shared_ptr cycle once nothing else needs it.
            QTimer::singleShot(0, [attempt]() mutable { *attempt = nullptr; });
        };
        *attempt = [guard, request, matugen, buildMatugenArgs, attempt, finishWithAccent, parseMatugenOutput, releaseAttempt](const QString &source, bool retry) {
            ThemePanel *self = guard.data();
            if (!self || self->m_generateRequest != request) {
                return;
            }
            self->runGenerationProcess(
                matugen, buildMatugenArgs(source), 10000,
                [guard, request, retry, attempt, finishWithAccent, parseMatugenOutput, releaseAttempt](bool completed, int exitCode, QProcess::ExitStatus status, const QByteArray &output) {
                    ThemePanel *self = guard.data();
                    if (!self || self->m_generateRequest != request) {
                        return;
                    }
                    const QString text = QString::fromUtf8(output);
                    const bool ok = completed && status == QProcess::NormalExit && exitCode == 0;
                    if (ok && !text.isEmpty()) {
                        releaseAttempt();
                        finishWithAccent(parseMatugenOutput(text));
                        return;
                    }
                    if (retry) {
                        (*attempt)(QStringLiteral("index:0"), false);
                        return;
                    }
                    releaseAttempt();
                    finishWithAccent(QColor());
                });
        };
        (*attempt)(matugenSource, true);
        return;
    }
    const QString script = QStandardPaths::locate(QStandardPaths::GenericDataLocation, QStringLiteral("klass/theme-palette.py"));
    if (script.isEmpty()) {
        QMessageBox::warning(m_widget, tr("Theme"), tr("Klass's wallpaper colour helper is missing (klass/theme-palette.py)."));
        return;
    }
    const quint64 request = ++m_generateRequest;
    setGenerateBusy(true);
    runGenerationProcess(QStringLiteral("python3"), {script, path, method}, 5000,
                         [guard, request, finishWithAccent](bool completed, int exitCode, QProcess::ExitStatus status, const QByteArray &output) {
                             Q_UNUSED(exitCode)
                             Q_UNUSED(status)
                             ThemePanel *self = guard.data();
                             if (!self || self->m_generateRequest != request) {
                                 return;
                             }
                             if (!completed) {
                                 finishWithAccent(QColor());
                                 return;
                             }
                             const QString hex = QString::fromUtf8(output).trimmed();
                             finishWithAccent(QColor(hex));
                         });
}

void ThemePanel::pickAccent()
{
    const QColor c = QColorDialog::getColor(parseTint(m_fields[Tint]->text()), m_widget, tr("Accent colour"));
    if (!c.isValid()) {
        return;
    }
    applyGeneratedColors(c);
}

void ThemePanel::pickColorFor(QLineEdit *target, bool tint)
{
    if (!target) {
        return;
    }
    QColor initial = tint ? parseTint(target->text()) : parseRgbText(target->text());
    const QColor chosen = QColorDialog::getColor(initial, m_widget, tr("Pick a colour"),
                                                 tint ? QColorDialog::ShowAlphaChannel : QColorDialog::ColorDialogOptions());
    if (!chosen.isValid()) {
        return;
    }
    if (tint) {
        target->setText(colorHex(chosen));
    } else {
        target->setText(QStringLiteral("%1,%2,%3").arg(chosen.red()).arg(chosen.green()).arg(chosen.blue()));
    }
    storeCurrentFields();
    markDirty();
    updatePreview();
}

void ThemePanel::addCustomMode()
{
    bool ok = false;
    const QString name = QInputDialog::getText(m_widget, tr("New mode"), tr("Mode name:"), QLineEdit::Normal, QString(), &ok)
                             .trimmed()
                             .toUpper()
                             .replace(QLatin1Char(' '), QLatin1Char('_'));
    if (!ok || name.isEmpty()) {
        return;
    }
    bool collides = m_modes.contains(name) || name == QLatin1String("AUTO") || name == QLatin1String("SMART");
    for (auto it = m_vars.constBegin(); !collides && it != m_vars.constEnd(); ++it) {
        if (it.key().startsWith(name + QLatin1Char('_'))) {
            collides = true;
        }
    }
    // every generated key appends at most "_OUTLINE_COLOR_INACTIVE" (23 chars) to the mode name and must fit the parser's 128-char key limit
    if (name.size() > 100 || !validScriptKey(name) || collides) {
        QMessageBox::warning(m_widget, tr("Theme"),
                             tr("A mode name must start with a capital letter and contain only capital letters, digits or underscores, "
                                "and must not collide with an existing mode. \"%1\" was not added.").arg(name));
        return;
    }
    storeCurrentFields();
    static const char *keys[FieldCount] = {"TINT", "OUTLINE_COLOR_ACTIVE", "OUTLINE_COLOR_INACTIVE", "SHADOW_COLOR",
                                           "SHADOW_COLOR_INACTIVE", "WALLPAPER", "FF_LOGO", "FF_LOGO_COLOR", "RGB"};
    QString block;
    for (int i = 0; i < FieldCount; ++i) {
        block += QStringLiteral("%1_%2=\"\"\n").arg(name, QLatin1String(keys[i]));
    }
    block += QStringLiteral("%1_GLASS_ENABLED=\"true\"\n%1_OUTLINE_ENABLED=\"true\"\n%1_SHADOW_ENABLED=\"true\"\n"
                            "%1_LIGHT_THEME=\"0\"\n"
                            "%1_SHADOW_SOFTNESS=\"30\"\n%1_SHADOW_SPREAD=\"5\"\n%1_SHADOW_OFFSET_X=\"0\"\n%1_SHADOW_OFFSET_Y=\"5\"\n")
                 .arg(name);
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

void ThemePanel::setEditMode(bool enabled)
{
    if (m_editMode == enabled) {
        return;
    }
    m_editMode = enabled;
    if (m_editButton) {
        const QSignalBlocker block(m_editButton);
        m_editButton->setChecked(enabled);
        m_editButton->setIcon(enabled ? m_editIconDark : m_editIcon);
    }
    for (ThemeModePreview *preview : std::as_const(m_modePreviews)) {
        if (preview) {
            preview->setEditMode(enabled);
        }
    }
}

bool ThemePanel::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_widget && event->type() == QEvent::Hide) {
        setEditMode(false);
    }
    return QObject::eventFilter(watched, event);
}

void ThemePanel::removeMode(const QString &mode)
{
    if (mode.isEmpty() || !m_modes.contains(mode)) {
        return;
    }
    if (m_modeCombo && mode == m_modeCombo->currentData().toString()) {
        return;
    }
    QStringList out;
    for (const QString &line : m_scriptText.split(QLatin1Char('\n'))) {
        if (!line.startsWith(mode + QLatin1Char('_'))) {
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
    for (int i = m_schedule.size() - 1; i >= 0; --i) {
        if (m_schedule.at(i).mode == mode) {
            m_schedule.removeAt(i);
        }
    }
    writeScript();
    saveSchedule();
    ThemeStorage::removeMode(mode);
    load();
}

void ThemePanel::toggleAuto()
{
    if (m_process->state() != QProcess::NotRunning) {
        return;
    }
    save();
    const bool next = !m_autoOn;
    setAutoActive(next);
    updateAutoButton();
}

bool ThemePanel::manualThemeWarningDisabled() const
{
    if (m_widget) {
        if (auto *box = m_widget->window()->findChild<QCheckBox *>(QStringLiteral("kcfg_themeDisableScheduleWarning"))) {
            return box->isChecked();
        }
    }
    auto config = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    if (!config) {
        return false;
    }
    config->reparseConfiguration();
    KConfigGroup script(config, QStringLiteral("Script-klass"));
    return script.readEntry(QStringLiteral("themeDisableScheduleWarning"), false);
}

void ThemePanel::apply()
{
    m_applyStartedMs = QDateTime::currentMSecsSinceEpoch();
    if (m_process->state() != QProcess::NotRunning) {
        // Apply is asynchronous; remember the latest request instead of dropping clicks.
        m_applyQueued = true;
        return;
    }
    const QString selectedMode = m_modeCombo ? m_modeCombo->currentData().toString().toUpper() : QString();
    static bool manualThemeWarningShown = false; // informational only: once per settings process launch
    if (m_autoOn && !manualThemeWarningShown && !selectedMode.isEmpty() && !manualThemeWarningDisabled()) {
        int activeIndex = -1;
        resolvedSchedule(&activeIndex);
        const QString scheduledMode = (activeIndex >= 0 && activeIndex < m_schedule.size())
            ? m_schedule.at(activeIndex).mode.toUpper()
            : QString();
        if (!scheduledMode.isEmpty() && selectedMode != scheduledMode) {
            manualThemeWarningShown = true;
            QMessageBox::warning(
                m_widget, tr("Theme"),
                tr("The theme schedule is on. This manual theme change will only last until the settings are closed.\n\n"
                   "To disable this warning, enable \"Disable manual theme warning\" in Advanced > Theme."));
        }
    }
    if (m_autoOn) {
        QFile marker(klassSettingsOpenMarkerPath());
        if (marker.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            marker.write(QByteArray::number(QCoreApplication::applicationPid()));
        }
    }
    save();
    writeGlobalShadowOptions();
    m_appliedMode = m_modeCombo->currentData().toString();
    const QString script = scriptPath();
    const QFileInfo scriptInfo(script);
    if (script.isEmpty() || !scriptInfo.isFile() || !scriptInfo.isExecutable()) {
        QMessageBox::warning(m_widget, tr("Theme"), tr("The current theme script could not be found or is not executable."));
        return;
    }
    // Write the mode's effect switches and shadow settings now, not only after the script
    // finishes, so disabling Glass unloads the effect even while the script is still running
    // (or if it fails).
    if (!m_appliedMode.isEmpty()) {
        ThemeStorage::applyEffectiveEffects(m_appliedMode, ThemeStorage::modeAdvanced(m_appliedMode));
        applyKlassShadowForMode(m_appliedMode);
    }
    m_process->start(script, {m_appliedMode.toLower()});
}

void ThemePanel::queryScheduleInstalled(std::function<void(bool)> callback)
{
    if (m_scheduleCheckProcess) {
        m_scheduleCheckProcess->disconnect(this);
        if (m_scheduleCheckProcess->state() != QProcess::NotRunning) {
            m_scheduleCheckProcess->kill();
        }
        m_scheduleCheckProcess->deleteLater();
        m_scheduleCheckProcess = nullptr;
    }
    const QString dir = QDir::homePath() + QStringLiteral("/.config/systemd/user");
    if (QFile::exists(dir + QStringLiteral("/blurswitch-auto.timer")) || QFile::exists(dir + QStringLiteral("/blurswitch-auto.service"))) {
        callback(true);
        return;
    }
    if (QStandardPaths::findExecutable(QStringLiteral("crontab")).isEmpty()) {
        callback(false);
        return;
    }
    auto *process = new QProcess(this);
    m_scheduleCheckProcess = process;
    process->setProperty("klassHandled", false);
    process->setProperty("klassTimedOut", false);
    QTimer::singleShot(1500, process, [process] {
        if (process->state() != QProcess::NotRunning) {
            process->setProperty("klassTimedOut", true);
            process->kill();
        }
    });
    const auto finish = [this, process, callback](bool completed) {
        if (process->property("klassHandled").toBool()) {
            return;
        }
        process->setProperty("klassHandled", true);
        if (m_scheduleCheckProcess == process) {
            m_scheduleCheckProcess = nullptr;
        }
        const bool timedOut = process->property("klassTimedOut").toBool();
        const QString cron = QString::fromUtf8(process->readAllStandardOutput());
        process->deleteLater();
        const bool installed = completed && !timedOut
            && (cron.contains(QStringLiteral("klass")) || cron.contains(QStringLiteral("klass-theme-auto")));
        callback(installed);
    };
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [finish](int, QProcess::ExitStatus) { finish(true); });
    connect(process, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            finish(false);
        }
    });
    process->start(QStringLiteral("crontab"), {QStringLiteral("-l")});
}

void ThemePanel::startBackgroundProcess(const QString &program, const QStringList &args, int timeoutMs)
{
    auto *process = new QProcess(this);
    process->setProperty("klassCleanup", false);
    QTimer::singleShot(timeoutMs, process, [process] {
        if (process->state() != QProcess::NotRunning) {
            process->kill();
        }
    });
    const auto cleanup = [process] {
        if (process->property("klassCleanup").toBool()) {
            return;
        }
        process->setProperty("klassCleanup", true);
        process->deleteLater();
    };
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), process,
            [cleanup](int, QProcess::ExitStatus) { cleanup(); });
    connect(process, &QProcess::errorOccurred, process, [cleanup](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            cleanup();
        }
    });
    process->start(program, args);
}

bool ThemePanel::autoActive() const
{
    return m_autoOn;
}

void ThemePanel::runCommandAsync(const QString &program, const QStringList &args, int timeoutMs,
                                 std::function<void(bool ok, const QByteArray &output)> callback)
{
    auto *process = new QProcess(this);
    m_asyncProcesses.insert(process);
    process->setProperty("klassHandled", false);
    process->setProperty("klassTimedOut", false);
    QTimer::singleShot(timeoutMs, process, [process] {
        if (process->state() != QProcess::NotRunning) {
            process->setProperty("klassTimedOut", true);
            process->kill();
        }
    });
    const auto finish = [this, process, callback](bool completed) {
        if (process->property("klassHandled").toBool()) {
            return;
        }
        process->setProperty("klassHandled", true);
        const bool timedOut = process->property("klassTimedOut").toBool();
        const int exitCode = process->exitCode();
        const QByteArray output = process->readAllStandardOutput();
        m_asyncProcesses.remove(process);
        process->deleteLater();
        callback(completed && !timedOut && exitCode == 0, output);
    };
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [finish](int, QProcess::ExitStatus) { finish(true); });
    connect(process, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            finish(false);
        }
    });
    process->start(program, args);
}

bool ThemePanel::setAutoActive(bool on)
{
    m_autoExplicit = true;
    m_autoOn = on;
    saveSchedule(false);
    const quint64 request = ++m_autoActionSerial;
    const QPointer<ThemePanel> guard(this);
    if (m_autoButton) {
        m_autoButton->setEnabled(false);
    }
    const auto restoreButton = [guard, request] {
        ThemePanel *self = guard.data();
        if (!self || self->m_autoActionSerial != request) {
            return;
        }
        if (self->m_autoButton) {
            self->m_autoButton->setEnabled(true);
        }
        self->updateAutoButton();
    };
    const auto startHelper = [guard, request, restoreButton] {
        ThemePanel *self = guard.data();
        if (!self || self->m_autoActionSerial != request) {
            return;
        }
        restoreButton();
        const QString helper = self->helperPath();
        if (!helper.isEmpty()) {
            QProcess::startDetached(helper, {QStringLiteral("--force")});
        } else {
            const QString script = self->scriptPath();
            if (QFile::exists(script)) {
                QProcess::startDetached(script, {QStringLiteral("auto")});
            }
        }
    };
    const auto afterStatus = [this, guard, request, on, restoreButton, startHelper](bool hasSystemdUser) {
        ThemePanel *self = guard.data();
        if (!self || self->m_autoActionSerial != request) {
            return;
        }
        const QString dir = QDir::homePath() + QStringLiteral("/.config/systemd/user");
        if (hasSystemdUser && QFile::exists(dir + QStringLiteral("/blurswitch-auto.timer"))) {
            const QStringList args = on
                ? QStringList{QStringLiteral("--user"), QStringLiteral("enable"), QStringLiteral("--now"), QStringLiteral("blurswitch-auto.timer")}
                : QStringList{QStringLiteral("--user"), QStringLiteral("stop"), QStringLiteral("blurswitch-auto.timer")};
            self->runCommandAsync(QStringLiteral("systemctl"), args, 3000,
                                  [guard, request, on, restoreButton, startHelper](bool, const QByteArray &) {
                                      ThemePanel *s = guard.data();
                                      if (!s || s->m_autoActionSerial != request) {
                                          return;
                                      }
                                      if (on) {
                                          startHelper();
                                      } else {
                                          restoreButton();
                                      }
                                  });
        } else if (on) {
            startHelper();
        } else {
            restoreButton();
        }
    };
    if (qgetenv("XDG_RUNTIME_DIR").isEmpty()) {
        afterStatus(false);
    } else {
        runCommandAsync(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("status"), QStringLiteral("--quiet")}, 3000,
                        [afterStatus](bool ok, const QByteArray &) { afterStatus(ok); });
    }
    return true;
}

void ThemePanel::updateAutoButton()
{
    if (!m_autoButton) {
        return;
    }
    const QString offText = tr("Schedule Off");
    const QString onText = tr("Schedule On");
    const QFontMetrics fm = m_autoButton->fontMetrics();
    const int margin = m_autoButton->style()->pixelMetric(QStyle::PM_ButtonMargin, nullptr, m_autoButton);
    const int width = std::max(fm.horizontalAdvance(offText), fm.horizontalAdvance(onText)) + 2 * margin + 14;
    m_autoButton->setFixedWidth(std::max(width, 200));
    m_autoButton->blockSignals(true);
    m_autoButton->setChecked(m_autoOn);
    m_autoButton->setText(m_autoOn ? onText : offText);
    m_autoButton->blockSignals(false);
    m_autoButton->setToolTip(m_autoOn ? tr("Automatic mode is on") : tr("Automatic mode is off"));
    m_autoButton->setAccessibleName(m_autoOn ? onText : offText);
}

QString ThemePanel::activeModePath() const
{
    return klassSchedulePath();
}

void ThemePanel::watchActiveModeFile()
{
    if (!m_activeModeWatcher) {
        return;
    }
    for (const QString &path : {activeModePath(), legacySchedulePath()}) {
        if (QFileInfo::exists(path) && !m_activeModeWatcher->files().contains(path)) {
            m_activeModeWatcher->addPath(path);
        }
    }
    // Watch the nearest existing directory of the state file so its creation (first mode switch)
    // is noticed even when ~/.local/state/klass does not exist yet.
    QString dir = QFileInfo(activeModePath()).absolutePath();
    while (!QDir().exists(dir)) {
        const QString parent = QFileInfo(dir).absolutePath();
        if (parent == dir || parent == QDir::homePath()) {
            dir.clear();
            break;
        }
        dir = parent;
    }
    if (!dir.isEmpty() && !m_activeModeWatcher->directories().contains(dir)) {
        m_activeModeWatcher->addPath(dir);
    }
}

void ThemePanel::syncSelectionToActiveMode()
{
    if (!m_modeCombo || m_loadingFields) {
        return;
    }
    // Ignore the stale schedule file while an apply is running/queued, or a
    // delayed watcher callback from before the click can bounce the selection
    // back to the previous mode until the script writes the new mode.
    if (m_process && m_process->state() != QProcess::NotRunning) {
        return;
    }
    if (m_applyQueued) {
        return;
    }
    const QFileInfo activeInfo(activeScheduleFile());
    if (m_applyStartedMs > 0 && activeInfo.exists()
        && activeInfo.lastModified().toMSecsSinceEpoch() <= m_applyStartedMs) {
        return;
    }
    const QString text = readKlassSchedule();
    if (text.isEmpty()) {
        watchActiveModeFile();
        return;
    }
    static const QRegularExpression modeRe(QStringLiteral("^_MODE=(.*)$"), QRegularExpression::MultilineOption);
    const QRegularExpressionMatch m = modeRe.match(text);
    if (!m.hasMatch()) {
        return;
    }
    const QString active = m.captured(1).trimmed().toUpper();
    if (active == QLatin1String("AUTO")) {
        return;
    }
    const int index = m_modeCombo->findData(active);
    if (index >= 0 && index != m_modeCombo->currentIndex()) {
        m_modeCombo->setCurrentIndex(index);
    }
}

void ThemePanel::updateScheduleControls()
{
    if (m_setupAuto && m_scheduleInstalledKnown >= 0) {
        m_setupAuto->setVisible(m_scheduleInstalledKnown == 0);
    }
    updateAutoButton();
    const quint64 request = ++m_scheduleCheckSerial;
    queryScheduleInstalled([this, request](bool installed) {
        if (request != m_scheduleCheckSerial) {
            return;
        }
        m_scheduleInstalledKnown = installed ? 1 : 0;
        if (m_setupAuto) {
            m_setupAuto->setVisible(!installed);
        }
        if (!m_autoExplicit) {
            m_autoOn = installed;
            updateAutoButton();
        }
    });
}

void ThemePanel::migrateScheduleService()
{
    const QString helper = helperPath();
    if (helper.isEmpty()) {
        return;
    }
    const QString dir = QDir::homePath() + QStringLiteral("/.config/systemd/user");
    auto rewrite = [&](const QString &name, bool &changed) {
        const QString path = dir + QLatin1Char('/') + name;
        QFile f(path);
        if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
            return;
        }
        QString text = QString::fromUtf8(f.readAll());
        f.close();
        const QString original = text;
        if (name == QLatin1String("blurswitch-auto.service")) {
            text.replace(QRegularExpression(QStringLiteral("^ExecStart=.*$"), QRegularExpression::MultilineOption),
                         QStringLiteral("ExecStart=\"%1\"").arg(helper));
        } else if (name == QLatin1String("blurswitch-auto-login.service")) {
            text.replace(QRegularExpression(QStringLiteral("^ExecStart=.*$"), QRegularExpression::MultilineOption),
                         QStringLiteral("ExecStart=\"%1\" --force").arg(helper));
        } else if (name == QLatin1String("blurswitch-auto.timer")) {
            text.replace(QRegularExpression(QStringLiteral("^OnCalendar=.*$"), QRegularExpression::MultilineOption),
                         QStringLiteral("OnCalendar=*:*:00"));
        }
        if (name == QLatin1String("blurswitch-auto.service")
            || name == QLatin1String("blurswitch-auto-login.service")) {
            // The scheduler waits for theme integration so the oneshot cgroup does not kill
            // the backgrounded helper; GUI processes also inherit INVOCATION_ID, so this
            // explicit marker is what distinguishes the scheduler run.
            if (!text.contains(QStringLiteral("KLASS_WAIT_FOR_INTEGRATE"))) {
                const QString withMarker = QString(text).replace(
                    QRegularExpression(QStringLiteral("^Type=oneshot\\s*$"), QRegularExpression::MultilineOption),
                    QStringLiteral("Type=oneshot\nEnvironment=KLASS_WAIT_FOR_INTEGRATE=1"));
                if (withMarker != text) {
                    text = withMarker;
                } else {
                    text.replace(QRegularExpression(QStringLiteral("^ExecStart="), QRegularExpression::MultilineOption),
                                 QStringLiteral("Environment=KLASS_WAIT_FOR_INTEGRATE=1\nExecStart="));
                }
            }
        }
        if (text != original) {
            QString error;
            if (writeTextFileAtomic(path, text.toUtf8(), true, &error)) {
                changed = true;
            } else {
                qWarning() << "could not update schedule unit" << path << error;
            }
        }
    };
    bool changed = false;
    rewrite(QStringLiteral("blurswitch-auto.service"), changed);
    rewrite(QStringLiteral("blurswitch-auto-login.service"), changed);
    rewrite(QStringLiteral("blurswitch-auto.timer"), changed);
    if (changed && !qgetenv("XDG_RUNTIME_DIR").isEmpty()) {
        startBackgroundProcess(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("daemon-reload")}, 3000);
    }
}

// The theme schedule installer: install the frequent systemd user timer (or a cron
// entry when there is no user bus) that runs the schedule helper, so modes keep following the
// clock without Klass settings being open.
void ThemePanel::setupAuto()
{
    if (QMessageBox::question(m_widget, tr("Theme"), tr("Install a schedule that switches modes automatically?"),
                              QMessageBox::Yes | QMessageBox::No)
        != QMessageBox::Yes) {
        return;
    }
    save();
    const QString helper = helperPath();
    const QString script = scriptPath();
    const QString command = helper.isEmpty() ? script : helper;
    const QString args = helper.isEmpty() ? QStringLiteral(" auto") : QString();
    QString env = QStringLiteral("Environment=KLASS_WAIT_FOR_INTEGRATE=1\n");
    for (const char *var : {"DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY"}) {
        const QByteArray v = qgetenv(var);
        if (!v.isEmpty()) {
            env += QStringLiteral("Environment=%1=%2\n").arg(QLatin1String(var), QString::fromLocal8Bit(v));
        }
    }
    auto run = [](const QString &cmd, const QStringList &args, const QString &input = QString()) {
        QProcess p;
        p.start(cmd, args);
        if (!p.waitForStarted(3000)) {
            p.kill();
            return false;
        }
        if (!input.isEmpty()) {
            p.write(input.toUtf8());
            p.closeWriteChannel();
        }
        if (!p.waitForFinished(5000)) {
            p.kill();
            p.waitForFinished(1000);
            return false;
        }
        return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
    };

    const bool systemd = !qgetenv("XDG_RUNTIME_DIR").isEmpty() && run(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("status")});
    if (systemd) {
        const QString dir = QDir::homePath() + QStringLiteral("/.config/systemd/user");
        if (!QDir().mkpath(dir)) {
            QMessageBox::warning(m_widget, tr("Theme"), tr("Could not create the systemd user directory %1.").arg(dir));
            return;
        }
        const QString service = QStringLiteral("[Unit]\nDescription=Klass Theme Schedule\nAfter=graphical-session.target\n\n[Service]\nType=oneshot\nExecStart=\"%1\"%2\n%3[Install]\nWantedBy=default.target")
                                    .arg(command, args, env);
        const QString timer = QStringLiteral("[Unit]\nDescription=Klass Theme Schedule Timer\n\n[Timer]\nOnCalendar=*:*:00\nPersistent=true\n\n[Install]\nWantedBy=timers.target");
        const bool openrgb = QFile::exists(dir + QStringLiteral("/openrgb.service"));
        QString login = QStringLiteral("[Unit]\nDescription=Klass Theme Schedule (Login)\nAfter=graphical-session.target")
                        + (openrgb ? QStringLiteral(" openrgb.service\nRequires=openrgb.service") : QString())
                        + QStringLiteral("\n\n[Service]\nType=oneshot\nExecStart=\"%1\"%2\n%3[Install]\nWantedBy=graphical-session.target")
                              .arg(command, helper.isEmpty() ? QStringLiteral(" auto") : QStringLiteral(" --force"), env);
        QStringList failures;
        auto writeUnit = [&dir, &failures](const QString &name, const QString &body) {
            QString error;
            if (!writeTextFileAtomic(dir + QLatin1Char('/') + name, body.toUtf8(), true, &error)) {
                failures << QStringLiteral("%1: %2").arg(name, error);
            }
        };
        writeUnit(QStringLiteral("blurswitch-auto.service"), service);
        writeUnit(QStringLiteral("blurswitch-auto.timer"), timer);
        writeUnit(QStringLiteral("blurswitch-auto-login.service"), login);
        if (!failures.isEmpty()) {
            QMessageBox::warning(m_widget, tr("Theme"), tr("Could not write the schedule units:\n%1").arg(failures.join(QLatin1Char('\n'))));
            return;
        }
        if (!run(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("daemon-reload")})) {
            failures << QStringLiteral("systemctl --user daemon-reload");
        }
        if (!run(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("enable"), QStringLiteral("--now"), QStringLiteral("blurswitch-auto.timer")})) {
            failures << QStringLiteral("systemctl --user enable --now blurswitch-auto.timer");
        }
        if (!run(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("enable"), QStringLiteral("blurswitch-auto-login.service")})) {
            failures << QStringLiteral("systemctl --user enable blurswitch-auto-login.service");
        }

        QProcess linger;
        linger.start(QStringLiteral("loginctl"), {QStringLiteral("show-user"), QString::fromLocal8Bit(qgetenv("USER")), QStringLiteral("--property=Linger")});
        const bool lingerStarted = linger.waitForStarted(3000);
        const bool lingerFinished = lingerStarted && linger.waitForFinished(3000);
        if (!lingerFinished) {
            linger.kill();
            linger.waitForFinished(1000);
            failures << QStringLiteral("loginctl show-user");
        } else if (linger.exitStatus() != QProcess::NormalExit || linger.exitCode() != 0) {
            failures << QStringLiteral("loginctl show-user (exit %1)").arg(linger.exitCode());
        } else if (!QString::fromUtf8(linger.readAllStandardOutput()).contains(QStringLiteral("Linger=yes"))) {
            if (QMessageBox::question(m_widget, tr("Theme"), tr("Auto mode needs lingering to keep the timer running after logout. Enable it?"),
                                      QMessageBox::Yes | QMessageBox::No)
                == QMessageBox::Yes) {
                if (!run(QStringLiteral("loginctl"), {QStringLiteral("enable-linger")})) {
                    failures << QStringLiteral("loginctl enable-linger");
                }
            }
        }
        m_autoExplicit = true;
        m_scheduleInstalledKnown = 1;
        m_autoOn = true;
        saveSchedule();
        updateScheduleControls();
        if (!failures.isEmpty()) {
            QMessageBox::warning(m_widget, tr("Theme"), tr("Theme schedule was written, but some steps failed:\n%1").arg(failures.join(QLatin1Char('\n'))));
        } else {
            QMessageBox::information(m_widget, tr("Theme"), tr("Theme schedule installed."));
        }
    } else if (!QStandardPaths::findExecutable(QStringLiteral("crontab")).isEmpty()) {
        QProcess list;
        list.start(QStringLiteral("crontab"), {QStringLiteral("-l")});
        const bool listStarted = list.waitForStarted(3000);
        const bool listFinished = listStarted && list.waitForFinished(3000);
        if (!listFinished) {
            list.kill();
            list.waitForFinished(1000);
            QMessageBox::warning(m_widget, tr("Theme"), tr("Could not read the existing crontab."));
            return;
        }
        QString cron = QString::fromUtf8(list.readAllStandardOutput());
        const bool listNormal = list.exitStatus() == QProcess::NormalExit;
        // `crontab -l` exits 1 when the user has no crontab yet (empty output): that is normal, not an error.
        const bool listOk = listNormal && (list.exitCode() == 0 || (list.exitCode() == 1 && cron.trimmed().isEmpty()));
        if (!listOk) {
            QMessageBox::warning(m_widget, tr("Theme"), tr("Could not read the existing crontab (exit %1).").arg(list.exitCode()));
            return;
        }
        QStringList failures;
        if (!cron.contains(QStringLiteral("klass")) && !cron.contains(QStringLiteral("klass-theme-auto"))) {
            if (!cron.isEmpty() && !cron.endsWith(QLatin1Char('\n'))) {
                cron += QLatin1Char('\n');
            }
            cron += QStringLiteral("* * * * * \"%1\"%2\n").arg(command, args);
            QProcess set;
            set.start(QStringLiteral("crontab"), {QStringLiteral("-")});
            if (!set.waitForStarted(3000)) {
                failures << QStringLiteral("crontab: process did not start");
            } else {
                set.write(cron.toUtf8());
                set.closeWriteChannel();
                if (!set.waitForFinished(3000)) {
                    set.kill();
                    set.waitForFinished(1000);
                    failures << QStringLiteral("crontab: timed out");
                } else if (set.exitStatus() != QProcess::NormalExit || set.exitCode() != 0) {
                    failures << QStringLiteral("crontab: exit %1").arg(set.exitCode());
                }
            }
        }
        if (!failures.isEmpty()) {
            QMessageBox::warning(m_widget, tr("Theme"), tr("Could not install the cron schedule:\n%1").arg(failures.join(QLatin1Char('\n'))));
            return;
        }
        m_autoExplicit = true;
        m_scheduleInstalledKnown = 1;
        m_autoOn = true;
        saveSchedule();
        updateScheduleControls();
        QMessageBox::information(m_widget, tr("Theme"), tr("Theme schedule installed via cron."));
    } else {
        QMessageBox::warning(m_widget, tr("Theme"), tr("No systemd user session or crontab found; the schedule was not installed."));
    }
}

void ThemePanel::onApplyFinished(int exitCode, QProcess::ExitStatus status)
{
    if (status == QProcess::NormalExit && exitCode == 0) {
        if (!m_appliedMode.isEmpty()) {
            applyKlassShadowForMode(m_appliedMode);
        }
        // klass may have regenerated klass-opaque and applied it under the same scheme
        // name. Reload kdeglobals and update this process's palette so the settings window
        // switches colour live instead of keeping the previous mode's surfaces.
        auto colorConfig = KSharedConfig::openConfig(QStringLiteral("kdeglobals"));
        if (colorConfig) {
            colorConfig->reparseConfiguration();
            const QPalette palette = KColorScheme::createApplicationPalette(colorConfig);
            QApplication::setPalette(palette);
            if (m_widget) {
                m_widget->update();
            }
        }
    }
    if (m_explicitShadowEnabledMode == m_appliedMode) {
        m_explicitShadowEnabledMode.clear();
    }
    m_appliedMode.clear();
    // Klass has written [Effect-blurplus]/[Round-Corners] and reloaded the external effects;
    // tell Klass's own effects to pick up the same palette now rather than at next login.
    ReconfigureEffects::send();
    if (m_applyQueued) {
        m_applyQueued = false;
        // Start immediately rather than through a queued timer: the old script's
        // schedule write may still deliver a watcher event, and the new
        // process must already be running (or the selection already recorded)
        // before that stale callback can be dispatched.
        apply();
    }
}

void ThemePanel::applyKlassShadowForMode(const QString &mode)
{
    if (mode.isEmpty()) {
        return;
    }
    auto config = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    KConfigGroup script(config, QStringLiteral("Script-klass"));
    const QString enabledText = m_vars.value(extraKey(mode, QStringLiteral("SHADOW_ENABLED")));
    const QColor shadowActive = parseRgbText(value(mode, ShadowActive));
    const QColor shadowInactive = parseRgbText(value(mode, ShadowInactive));
    const bool hasShadow = !value(mode, ShadowActive).trimmed().isEmpty() || !value(mode, ShadowInactive).trimmed().isEmpty()
        || !enabledText.isEmpty() || !m_vars.value(extraKey(mode, QStringLiteral("SHADOW_SOFTNESS"))).isEmpty();
    if (hasShadow) {
        const bool enabled = parseBoolValue(enabledText, true);
        if (!enabledText.isEmpty() || !m_vars.value(extraKey(mode, QStringLiteral("SHADOW_SOFTNESS"))).isEmpty()) {
            bool enabledToWrite = enabled;
            if (enabled && script.hasKey(QStringLiteral("shadowEnabled"))
                && !script.readEntry(QStringLiteral("shadowEnabled"), true)) {
                // The global Appearance switch (or the mode we are leaving) has shadows
                // off. A mode's default "true" must not briefly turn them back on during
                // a theme switch; only an explicit enable or leaving a shadow-off mode
                // may re-enable them.
                QString previousMode;
                static const QRegularExpression modeRe(QStringLiteral("^_MODE=(.*)$"), QRegularExpression::MultilineOption);
                const QRegularExpressionMatch m = modeRe.match(readKlassSchedule());
                if (m.hasMatch()) {
                    previousMode = m.captured(1).trimmed().toUpper();
                }
                const bool previousModeDisabled = !previousMode.isEmpty() && previousMode != mode.toUpper()
                    && !parseBoolValue(m_vars.value(extraKey(previousMode, QStringLiteral("SHADOW_ENABLED"))), true);
                const bool explicitlyEnabled = !m_explicitShadowEnabledMode.isEmpty()
                    && m_explicitShadowEnabledMode.compare(mode, Qt::CaseInsensitive) == 0;
                if (!previousModeDisabled && !explicitlyEnabled) {
                    enabledToWrite = false;
                }
            }
            script.writeEntry(QStringLiteral("shadowEnabled"), enabledToWrite, KConfigBase::Notify);
        }
        if (enabled) {
            auto writeColor = [&](const QString &key, const QColor &base, int fallbackAlpha) {
                if (value(mode, key == QLatin1String("shadowColor") ? ShadowActive : ShadowInactive).trimmed().isEmpty()) {
                    return;
                }
                int alpha = fallbackAlpha;
                const QString existing = script.readEntry(key, QString());
                if (existing.size() == 9 && existing.startsWith(QLatin1Char('#'))) {
                    bool ok = false;
                    const uint v = existing.mid(1).toUInt(&ok, 16);
                    if (ok) {
                        alpha = v & 0xff;
                    }
                }
                QColor c = base;
                c.setAlpha(alpha);
                script.writeEntry(key, QStringLiteral("#%1%2%3%4")
                                           .arg(c.red(), 2, 16, QLatin1Char('0'))
                                           .arg(c.green(), 2, 16, QLatin1Char('0'))
                                           .arg(c.blue(), 2, 16, QLatin1Char('0'))
                                           .arg(c.alpha(), 2, 16, QLatin1Char('0')),
                                  KConfigBase::Notify);
            };
            writeColor(QStringLiteral("shadowColor"), shadowActive, 0x77);
            writeColor(QStringLiteral("shadowInactiveColor"), shadowInactive, 0x50);
            for (const auto &[src, dst] : {std::pair<const char *, const char *>{"SHADOW_SOFTNESS", "shadowSoftness"},
                                           std::pair<const char *, const char *>{"SHADOW_SPREAD", "shadowSpread"},
                                           std::pair<const char *, const char *>{"SHADOW_OFFSET_X", "shadowOffsetX"},
                                           std::pair<const char *, const char *>{"SHADOW_OFFSET_Y", "shadowOffsetY"}}) {
                const QString v = m_vars.value(extraKey(mode, QLatin1String(src)));
                if (!v.trimmed().isEmpty()) {
                    script.writeEntry(QLatin1String(dst), parseIntValue(v, 0), KConfigBase::Notify);
                }
            }
        }
    }

    KConfigGroup plugins(config, QStringLiteral("Plugins"));
    const QString glass = m_vars.value(extraKey(mode, QStringLiteral("GLASS_ENABLED")));
    const QString outline = m_vars.value(extraKey(mode, QStringLiteral("OUTLINE_ENABLED")));
    if (!glass.trimmed().isEmpty()) {
        plugins.writeEntry(QStringLiteral("glassfixEnabled"), parseBoolValue(glass, true), KConfigBase::Notify);
    }
    if (!outline.trimmed().isEmpty()) {
        plugins.writeEntry(QStringLiteral("kwin4_effect_shapecornersEnabled"), parseBoolValue(outline, true), KConfigBase::Notify);
    }
    config->sync();

    const bool glassEnabled = plugins.readEntry(QStringLiteral("glassfixEnabled"), false);
    const bool roundedEnabled = plugins.readEntry(QStringLiteral("kwin4_effect_shapecornersEnabled"), true);
    emit glassStateChanged(glassEnabled);
    // The theme script reloads active effects itself after writing the mode's colours.
    // Only unload effects that are now off; reloading them here as well would flash the
    // previous colours and momentarily expose the native window shadows.
    ReconfigureEffects::syncExternalDisableOnly(glassEnabled, roundedEnabled);
}

void ThemePanel::searchLocation()
{
    if (!m_network || !m_locationSearch || !m_locationSearchButton) {
        return;
    }
    const QString query = m_locationSearch->text().trimmed();
    if (query.isEmpty()) {
        return;
    }
    if (m_locationReply) {
        m_locationReply->abort();
        m_locationReply->deleteLater();
        m_locationReply = nullptr;
    }
    QUrl url(QStringLiteral("https://nominatim.openstreetmap.org/search"));
    QUrlQuery params;
    params.addQueryItem(QStringLiteral("format"), QStringLiteral("json"));
    params.addQueryItem(QStringLiteral("limit"), QStringLiteral("5"));
    params.addQueryItem(QStringLiteral("q"), query);
    params.addQueryItem(QStringLiteral("accept-language"), QLocale::system().name());
    url.setQuery(params);
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Klass/1.6"));
    request.setTransferTimeout(10000);
    m_locationReply = m_network->get(request);
    m_locationSearchButton->setEnabled(false);
    m_locationStatus->setText(tr("Searching…"));
    m_locationStatus->setVisible(true);
    QNetworkReply *reply = m_locationReply;
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (m_locationReply == reply) {
            m_locationReply = nullptr;
        }
        reply->deleteLater();
        m_locationSearchButton->setEnabled(true);
        if (reply->error() != QNetworkReply::NoError) {
            m_locationResults->setVisible(false);
            m_locationStatus->setText(tr("Location search failed: %1").arg(reply->errorString()));
            m_locationStatus->setVisible(true);
            return;
        }
        const QJsonDocument document = QJsonDocument::fromJson(reply->readAll());
        const QJsonArray results = document.array();
        m_locationResults->blockSignals(true);
        m_locationResults->clear();
        for (const QJsonValue &value : results) {
            const QJsonObject object = value.toObject();
            const QString name = object.value(QStringLiteral("display_name")).toString();
            bool okLat = false, okLon = false;
            const double lat = object.value(QStringLiteral("lat")).toString().toDouble(&okLat);
            const double lon = object.value(QStringLiteral("lon")).toString().toDouble(&okLon);
            if (name.isEmpty() || !okLat || !okLon) {
                continue;
            }
            const int index = m_locationResults->count();
            m_locationResults->addItem(name);
            m_locationResults->setItemData(index, lat, Qt::UserRole);
            m_locationResults->setItemData(index, lon, Qt::UserRole + 1);
        }
        m_locationResults->blockSignals(false);
        if (m_locationResults->count() > 0) {
            m_locationResults->setVisible(true);
            const double lat = m_locationResults->itemData(0, Qt::UserRole).toDouble();
            const double lon = m_locationResults->itemData(0, Qt::UserRole + 1).toDouble();
            m_latitude->setValue(std::clamp(lat, -90.0, 90.0));
            m_longitude->setValue(std::clamp(lon, -180.0, 180.0));
            markDirty();
            refreshEffectiveTimes();
            m_locationResults->setCurrentIndex(0);
            m_locationStatus->setText(tr("Location set: %1").arg(m_locationResults->itemText(0)));
            m_locationStatus->setVisible(true);
        } else {
            m_locationResults->setVisible(false);
            m_locationStatus->setText(tr("No locations found"));
            m_locationStatus->setVisible(true);
        }
    });
}

void ThemePanel::loadSchedule()
{
    m_loadingFields = true;
    QJsonObject root;
    QFile f(scheduleConfigPath());
    if (f.open(QIODevice::ReadOnly)) {
        root = QJsonDocument::fromJson(f.readAll()).object();
    }
    double lat = root.value(QStringLiteral("latitude")).toDouble(0.0);
    double lon = root.value(QStringLiteral("longitude")).toDouble(0.0);
    m_latitude->blockSignals(true);
    m_longitude->blockSignals(true);
    m_latitude->setValue(std::clamp(lat, -90.0, 90.0));
    m_longitude->setValue(std::clamp(lon, -180.0, 180.0));
    m_latitude->blockSignals(false);
    m_longitude->blockSignals(false);

    m_schedule.clear();
    const QJsonArray entries = root.value(QStringLiteral("entries")).toArray();
    for (const QJsonValue &v : entries) {
        const QJsonObject obj = v.toObject();
        ScheduleEntry entry;
        entry.mode = obj.value(QStringLiteral("mode")).toString().toUpper();
        if (entry.mode.isEmpty()) {
            continue;
        }
        entry.anchor = obj.value(QStringLiteral("anchor")).toString(QStringLiteral("time"));
        if (entry.anchor != QLatin1String("time") && entry.anchor != QLatin1String("sunrise")
            && entry.anchor != QLatin1String("sunset") && entry.anchor != QLatin1String("noon")) {
            entry.anchor = QStringLiteral("time");
        }
        entry.time = QTime::fromString(obj.value(QStringLiteral("time")).toString(QStringLiteral("12:00")), QStringLiteral("HH:mm"));
        if (!entry.time.isValid()) {
            entry.time = QTime(12, 0);
        }
        m_schedule.append(entry);
    }
    if (m_schedule.isEmpty()) {
        for (int k = 0; k < kStandardCount; ++k) {
            const QString mode = QLatin1String(kStandardModes[k]);
            if (!m_modes.contains(mode)) {
                continue;
            }
            ScheduleEntry entry;
            entry.mode = mode;
            entry.anchor = QStringLiteral("time");
            int hour = m_vars.value(mode + QStringLiteral("_HOUR"), QString::number(k == 0 ? 6 : k == 1 ? 12 : k == 2 ? 14 : k == 3 ? 17 : 21)).toInt();
            entry.time = QTime(std::clamp(hour, 0, 23), 0);
            m_schedule.append(entry);
        }
    }
    m_autoExplicit = root.contains(QStringLiteral("auto"));
    if (m_autoExplicit) {
        m_autoOn = root.value(QStringLiteral("auto")).toBool(false);
    } else {
        // The real schedule check (crontab) runs asynchronously in updateScheduleControls();
        // reuse what we already know until it answers.
        m_autoOn = m_scheduleInstalledKnown == 1;
    }
    m_loadingFields = false;
    rebuildScheduleRows();
    refreshEffectiveTimes();
}

void ThemePanel::saveSchedule(bool rewrite)
{
    Q_UNUSED(rewrite);
    QJsonObject root;
    root.insert(QStringLiteral("script"), scriptPath());
    root.insert(QStringLiteral("latitude"), m_latitude ? m_latitude->value() : 0.0);
    root.insert(QStringLiteral("longitude"), m_longitude ? m_longitude->value() : 0.0);
    const QString path = scheduleConfigPath();
    if (m_autoExplicit || m_scheduleInstalledKnown >= 0) {
        root.insert(QStringLiteral("auto"), m_autoOn);
    } else {
        // The async schedule check has not answered yet: preserve what the file said instead
        // of writing a guessed value.
        QFile existing(path);
        if (existing.open(QIODevice::ReadOnly)) {
            const QJsonObject old = QJsonDocument::fromJson(existing.readAll()).object();
            if (old.contains(QStringLiteral("auto"))) {
                root.insert(QStringLiteral("auto"), old.value(QStringLiteral("auto")));
            }
        }
    }
    QJsonArray entries;
    for (const ScheduleEntry &entry : m_schedule) {
        QJsonObject obj;
        obj.insert(QStringLiteral("mode"), entry.mode.toUpper());
        obj.insert(QStringLiteral("anchor"), entry.anchor.isEmpty() ? QStringLiteral("time") : entry.anchor);
        obj.insert(QStringLiteral("time"), entry.time.toString(QStringLiteral("HH:mm")));
        entries.append(obj);
    }
    root.insert(QStringLiteral("entries"), entries);
    QDir().mkpath(QFileInfo(path).absolutePath());
    const QJsonDocument doc(root);
    if (!doc.isObject()) {
        qWarning() << "could not serialize theme schedule";
        return;
    }
    QString error;
    if (!writeTextFileAtomic(path, doc.toJson(QJsonDocument::Indented), true, &error)) {
        qWarning() << "could not write theme schedule" << path << error;
        if (m_widget) {
            QMessageBox::warning(m_widget, tr("Theme"), tr("Could not save the theme schedule: %1").arg(error));
        }
    }
}

void ThemePanel::rebuildScheduleRows()
{
    if (!m_scheduleLayout || !m_scheduleRows) {
        return;
    }
    while (QLayoutItem *item = m_scheduleLayout->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->deleteLater();
        }
        delete item;
    }
    m_loadingFields = true;
    for (int i = 0; i < m_schedule.size(); ++i) {
        ScheduleEntry &entry = m_schedule[i];
        auto *row = new QWidget(m_scheduleRows);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(6);
        auto *modeBox = new QComboBox(row);
        for (const QString &mode : std::as_const(m_modes)) {
            modeBox->addItem(modeLabel(mode), mode);
        }
        if (modeBox->findData(entry.mode) < 0) {
            modeBox->addItem(modeLabel(entry.mode), entry.mode);
        }
        modeBox->setCurrentIndex(std::max(0, modeBox->findData(entry.mode)));
        auto *anchorBox = new QComboBox(row);
        anchorBox->addItem(tr("At time"), QStringLiteral("time"));
        anchorBox->addItem(tr("Sunrise"), QStringLiteral("sunrise"));
        anchorBox->addItem(tr("Sunset"), QStringLiteral("sunset"));
        anchorBox->addItem(tr("Solar noon"), QStringLiteral("noon"));
        anchorBox->setCurrentIndex(std::max(0, anchorBox->findData(entry.anchor)));
        auto *timeEdit = new QTimeEdit(row);
        timeEdit->setDisplayFormat(QStringLiteral("HH:mm"));
        timeEdit->setTime(entry.time);
        timeEdit->setEnabled(entry.anchor == QLatin1String("time"));
        auto *effective = new QLabel(row);
        effective->setMinimumWidth(110);
        auto *remove = new QToolButton(row);
        remove->setText(QStringLiteral("×"));
        remove->setToolTip(tr("Remove time"));
        remove->setAccessibleName(tr("Remove time"));
        layout->addWidget(modeBox, 1);
        layout->addWidget(anchorBox);
        layout->addWidget(timeEdit);
        layout->addWidget(effective);
        layout->addWidget(remove);
        m_scheduleLayout->addWidget(row);
        entry.row = row;
        entry.modeBox = modeBox;
        entry.anchorBox = anchorBox;
        entry.timeEdit = timeEdit;
        entry.effective = effective;
        entry.remove = remove;

        connect(modeBox, &QComboBox::currentIndexChanged, this, [this, i](int) {
            if (m_loadingFields || i >= m_schedule.size()) {
                return;
            }
            m_schedule[i].mode = m_schedule[i].modeBox->currentData().toString().toUpper();
            markDirty();
            refreshEffectiveTimes();
        });
        connect(anchorBox, &QComboBox::currentIndexChanged, this, [this, i](int) {
            if (m_loadingFields || i >= m_schedule.size()) {
                return;
            }
            m_schedule[i].anchor = m_schedule[i].anchorBox->currentData().toString();
            if (m_schedule[i].timeEdit) {
                m_schedule[i].timeEdit->setEnabled(m_schedule[i].anchor == QLatin1String("time"));
            }
            markDirty();
            refreshEffectiveTimes();
        });
        connect(timeEdit, &QTimeEdit::timeChanged, this, [this, i](const QTime &time) {
            if (m_loadingFields || i >= m_schedule.size()) {
                return;
            }
            m_schedule[i].time = time;
            markDirty();
            refreshEffectiveTimes();
        });
        connect(remove, &QToolButton::clicked, this, [this, i] {
            if (i < 0 || i >= m_schedule.size()) {
                return;
            }
            m_schedule.removeAt(i);
            markDirty();
            rebuildScheduleRows();
            refreshEffectiveTimes();
        });
    }
    m_loadingFields = false;
}

void ThemePanel::computeSolar(double &sunrise, double &noon, double &sunset) const
{
    const double lat = m_latitude ? m_latitude->value() : 0.0;
    const double lon = m_longitude ? m_longitude->value() : 0.0;
    const QDateTime now = QDateTime::currentDateTime();
    const int n = now.date().dayOfYear();
    const double gamma = 2.0 * kPi / 365.0 * (n - 1);
    const double eqtime = 229.18 * (0.000075 + 0.001868 * std::cos(gamma) - 0.032077 * std::sin(gamma)
                                    - 0.014615 * std::cos(2 * gamma) - 0.040849 * std::sin(2 * gamma));
    const double decl = 0.006918 - 0.399912 * std::cos(gamma) + 0.070257 * std::sin(gamma)
        - 0.006758 * std::cos(2 * gamma) + 0.000907 * std::sin(2 * gamma)
        - 0.002697 * std::cos(3 * gamma) + 0.00148 * std::sin(3 * gamma);
    const double tzMin = now.offsetFromUtc() / 60.0;
    noon = 720.0 - 4.0 * lon - eqtime + tzMin;
    const double latR = lat * kPi / 180.0;
    const double cosHa = (std::cos(90.833 * kPi / 180.0) - std::sin(latR) * std::sin(decl))
        / std::max(1e-6, std::cos(latR) * std::cos(decl));
    if (cosHa >= 1.0 || cosHa <= -1.0) {
        sunrise = 360.0;
        sunset = 1080.0;
    } else {
        const double ha = std::acos(cosHa) * 180.0 / kPi;
        sunrise = noon - 4.0 * ha;
        sunset = noon + 4.0 * ha;
    }
    const double day = 1440.0;
    sunrise = std::fmod(std::fmod(sunrise, day) + day, day);
    noon = std::fmod(std::fmod(noon, day) + day, day);
    sunset = std::fmod(std::fmod(sunset, day) + day, day);
}

QVector<double> ThemePanel::resolvedSchedule(int *active) const
{
    double sunrise = 360.0, noon = 720.0, sunset = 1080.0;
    computeSolar(sunrise, noon, sunset);
    bool hasSunrise = false, hasSunset = false, hasNoon = false;
    for (const ScheduleEntry &e : m_schedule) {
        if (e.anchor == QLatin1String("sunrise")) {
            hasSunrise = true;
        } else if (e.anchor == QLatin1String("sunset")) {
            hasSunset = true;
        } else if (e.anchor == QLatin1String("noon")) {
            hasNoon = true;
        }
    }
    QVector<double> result;
    result.reserve(m_schedule.size());
    const double refSr = 360.0;
    const double refNoon = 720.0;
    const double refSs = 1080.0;
    for (const ScheduleEntry &entry : m_schedule) {
        const double t = entry.time.hour() * 60.0 + entry.time.minute();
        double eff = t;
        const QString &anchor = entry.anchor;
        if (anchor == QLatin1String("sunrise")) {
            eff = sunrise;
        } else if (anchor == QLatin1String("sunset")) {
            eff = sunset;
        } else if (anchor == QLatin1String("noon")) {
            eff = noon;
        } else if (hasSunrise && hasSunset) {
            if (t < refSr) {
                eff = mapTime(t + 1440.0, refSs, refSr + 1440.0, sunset - 1440.0, sunrise);
            } else if (t < refNoon) {
                eff = mapTime(t, refSr, refNoon, sunrise, noon);
            } else if (t < refSs) {
                eff = mapTime(t, refNoon, refSs, noon, sunset);
            } else {
                eff = mapTime(t, refSs, refSr + 1440.0, sunset, sunrise + 1440.0);
            }
            eff = std::fmod(std::fmod(eff, 1440.0) + 1440.0, 1440.0);
        } else if (hasSunrise) {
            eff = std::fmod(t + (sunrise - refSr) + 1440.0 * 4, 1440.0);
        } else if (hasSunset) {
            eff = std::fmod(t + (sunset - refSs) + 1440.0 * 4, 1440.0);
        } else if (hasNoon) {
            eff = std::fmod(t + (noon - refNoon) + 1440.0 * 4, 1440.0);
        }
        result.append(eff);
    }
    if (active) {
        *active = -1;
        if (!result.isEmpty()) {
            const QTime now = QTime::currentTime();
            const double nowMin = now.hour() * 60.0 + now.minute();
            double bestPast = -1.0;
            double latest = -1.0;
            int latestIndex = 0;
            for (int i = 0; i < result.size(); ++i) {
                const double v = result.at(i);
                if (v <= nowMin && v > bestPast) {
                    bestPast = v;
                    *active = i;
                }
                if (v > latest) {
                    latest = v;
                    latestIndex = i;
                }
            }
            if (*active < 0) {
                *active = latestIndex;
            }
        }
    }
    return result;
}

void ThemePanel::refreshEffectiveTimes()
{
    if (!m_sunTimes) {
        return;
    }
    double sunrise = 360.0, noon = 720.0, sunset = 1080.0;
    computeSolar(sunrise, noon, sunset);
    const QString sunText = tr("Sunrise %1 · Solar noon %2 · Sunset %3")
                                .arg(minutesText(sunrise), minutesText(noon), minutesText(sunset));
    m_sunTimes->setText(sunText);
    m_sunTimes->setToolTip(sunText);
    m_sunTimes->setMinimumHeight(m_sunTimes->fontMetrics().lineSpacing() + 6);
    const QVector<double> times = resolvedSchedule();
    for (int i = 0; i < m_schedule.size() && i < times.size(); ++i) {
        if (m_schedule[i].effective) {
            m_schedule[i].effective->setText(tr("Effective: %1").arg(minutesText(times.at(i))));
        }
    }
}

QString ThemePanel::minutesText(double minutes)
{
    int value = int(std::lround(minutes)) % (24 * 60);
    if (value < 0) {
        value += 24 * 60;
    }
    return QStringLiteral("%1:%2").arg(value / 60, 2, 10, QLatin1Char('0')).arg(value % 60, 2, 10, QLatin1Char('0'));
}

QColor ThemePanel::tintColor(const QString &text)
{
    return parseTint(text);
}

QColor ThemePanel::rgbColor(const QString &text)
{
    return parseRgbText(text);
}
