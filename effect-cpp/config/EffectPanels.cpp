#include "EffectPanels.h"

#include "ReconfigureEffects.h"
#include "SettingsSearch.h"
#include "ThemeStorage.h"

#include <algorithm>

#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusReply>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFormLayout>
#include <QGroupBox>
#include <QBoxLayout>
#include <QButtonGroup>
#include <QIcon>
#include <QPixmap>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <KColorButton>
#include <KGradientSelector>
#include <KConfigDialogManager>
#include <KConfigBase>
#include <KConfigGroup>
#include <kconfig_version.h>
#include <KSharedConfig>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMetaProperty>
#include <QSizePolicy>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

namespace
{
KSharedConfig::Ptr kwinrc() { return KSharedConfig::openConfig(QStringLiteral("kwinrc")); }

void syncKwinrc(const KSharedConfig::Ptr &config)
{
#if KCONFIG_VERSION >= QT_VERSION_CHECK(6, 33, 0)
    config->syncNow();
#else
    config->sync();
#endif
}

bool effectEnabled(const QString &key, bool defaultValue)
{
    return kwinrc()->group(QStringLiteral("Plugins")).readEntry(key, defaultValue);
}

void writeEffectEnabled(const QString &key, bool enabled)
{
    auto config = kwinrc();
    config->group(QStringLiteral("Plugins")).writeEntry(key, enabled, KConfigBase::Notify);
    syncKwinrc(config);
}

// Replace an effect's own tab widget with a sidebar (section list on the left, pages on the right).
// The effects are second-level sub-tabs of Appearance; their sections are the sidebar.
void replaceTabsWithSidebar(QWidget *content, QTabWidget *tabs, const QString &objectName,
                            QListWidget **outSections = nullptr, QStackedWidget **outPages = nullptr)
{
    auto *root = qobject_cast<QBoxLayout *>(content->layout());
    if (!root || !tabs || root->indexOf(tabs) < 0) {
        return;
    }
    auto *sidebar = new QWidget(content);
    sidebar->setObjectName(objectName);
    auto *layout = new QHBoxLayout(sidebar);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    auto *sections = new QListWidget(sidebar);
    sections->setObjectName(objectName + QStringLiteral("Sections"));
    sections->setSelectionMode(QAbstractItemView::SingleSelection);
    sections->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    sections->setUniformItemSizes(true);
    auto *pages = new QStackedWidget(sidebar);
    pages->setObjectName(objectName + QStringLiteral("Pages"));
    while (tabs->count() > 0) {
        QWidget *page = tabs->widget(0);
        QString title = tabs->tabText(0);
        title.replace(QStringLiteral("&&"), QStringLiteral("&"));
        const QString tip = tabs->tabToolTip(0);
        tabs->removeTab(0);
        page->setParent(pages);
        pages->addWidget(page);
        auto *item = new QListWidgetItem(title, sections);
        if (!tip.isEmpty()) {
            item->setToolTip(tip);
        }
    }
    if (sections->count() > 0) {
        sections->setCurrentRow(0);
        pages->setCurrentIndex(0);
    }
    QObject::connect(sections, &QListWidget::currentRowChanged, pages, &QStackedWidget::setCurrentIndex);
    const int wanted = sections->count() > 0 ? sections->sizeHintForColumn(0) + 36 : 180;
    sections->setFixedWidth(std::clamp(wanted, 150, 260));
    layout->addWidget(sections);
    layout->addWidget(pages, 1);
    if (outSections) {
        *outSections = sections;
    }
    if (outPages) {
        *outPages = pages;
    }
    const int at = root->indexOf(tabs);
    root->insertWidget(at, sidebar, 1);
    root->removeWidget(tabs);
    tabs->setParent(nullptr);
    tabs->deleteLater();
}

// Show each outline's gradient controls (second color + angle) only while its "Gradient" box is ticked.
void wireGradientDisclosure(QAbstractButton *toggle, const QList<QWidget *> &widgets)
{
    const auto apply = [toggle, widgets] {
        for (QWidget *widget : widgets) {
            widget->setVisible(toggle->isChecked());
        }
    };
    QObject::connect(toggle, &QAbstractButton::toggled, toggle, apply);
    apply();
}

QByteArray widgetPropertyName(QWidget *widget)
{
    QByteArray name = widget->property("kcfg_property").toByteArray();
    if (!name.isEmpty()) {
        return name;
    }
    const auto *map = KConfigDialogManager::propertyMap();
    for (const QMetaObject *meta = widget->metaObject(); meta && name.isEmpty(); meta = meta->superClass()) {
        name = map->value(QString::fromLatin1(meta->className()));
    }
    if (name.isEmpty()) {
        const QMetaProperty user = widget->metaObject()->userProperty();
        if (user.isValid()) {
            name = user.name();
        }
    }
    if (name.isEmpty() && widget->metaObject()->indexOfProperty("value") >= 0) {
        name = "value";
    }
    return name;
}

QLayout *layoutContaining(QLayout *root, QWidget *widget)
{
    if (!root) {
        return nullptr;
    }
    if (root->indexOf(widget) >= 0) {
        return root;
    }
    for (int i = 0; i < root->count(); ++i) {
        if (QLayout *found = layoutContaining(root->itemAt(i)->layout(), widget)) {
            return found;
        }
    }
    return nullptr;
}

const QIcon &resetIcon()
{
    static const QIcon icon = QIcon::fromTheme(QStringLiteral("edit-undo"));
    return icon;
}

QToolButton *makeResetButton(QWidget *parent)
{
    auto *button = new QToolButton(parent);
    button->setIcon(resetIcon());
    button->setToolTip(QObject::tr("Reset to the Appearance default"));
    button->setAccessibleName(QObject::tr("Reset to the Appearance default"));
    button->setAutoRaise(true);
    button->setFocusPolicy(Qt::TabFocus);
    button->setFixedSize(22, 22);
    button->hide();
    return button;
}

QWidget *wrapWidget(QWidget *widget, QToolButton *button, bool horizontalStretch)
{
    QWidget *parent = widget->parentWidget();
    if (!parent) {
        button->setParent(parent);
        return nullptr;
    }
    QLayout *layout = layoutContaining(parent->layout(), widget);
    if (auto *form = qobject_cast<QFormLayout *>(layout)) {
        int row = -1;
        QFormLayout::ItemRole role = QFormLayout::SpanningRole;
        form->getWidgetPosition(widget, &row, &role);
        if (row >= 0) {
            const QFormLayout::TakeRowResult taken = form->takeRow(row);
            QWidget *labelWidget = taken.labelItem ? taken.labelItem->widget() : nullptr;
            QLayout *labelLayout = taken.labelItem ? taken.labelItem->layout() : nullptr;
            QWidget *fieldWidget = taken.fieldItem ? taken.fieldItem->widget() : nullptr;
            QLayout *fieldLayout = taken.fieldItem ? taken.fieldItem->layout() : nullptr;
            delete taken.labelItem;
            delete taken.fieldItem;
            auto *wrap = new QWidget(parent);
            auto *box = new QHBoxLayout(wrap);
            box->setContentsMargins(0, 0, 0, 0);
            box->setSpacing(4);
            box->addWidget(widget, 1);
            box->addWidget(button);
            const bool isLabel = widget == labelWidget;
            if (role == QFormLayout::SpanningRole) {
                form->insertRow(row, wrap);
            } else if (isLabel) {
                if (fieldLayout) {
                    form->insertRow(row, wrap, fieldLayout);
                } else {
                    form->insertRow(row, wrap, fieldWidget);
                }
            } else {
                if (labelLayout) {
                    form->insertRow(row, QString(), wrap);
                    form->setLayout(row, QFormLayout::LabelRole, labelLayout);
                } else {
                    form->insertRow(row, labelWidget, wrap);
                }
            }
            return wrap;
        }
    }
    if (auto *box = qobject_cast<QBoxLayout *>(layout)) {
        const int index = box->indexOf(widget);
        if (index >= 0) {
            const int stretch = box->stretch(index);
            const bool horizontal = box->direction() == QBoxLayout::LeftToRight || box->direction() == QBoxLayout::RightToLeft;
            box->removeWidget(widget);
            auto *wrap = new QWidget(parent);
            auto *row = new QHBoxLayout(wrap);
            row->setContentsMargins(0, 0, 0, 0);
            row->setSpacing(4);
            row->addWidget(widget, horizontal && horizontalStretch ? 1 : 0);
            row->addWidget(button);
            if (!horizontal && horizontalStretch) {
                row->addStretch(1);
            }
            box->insertWidget(index, wrap, stretch);
            return wrap;
        }
    }
    button->setParent(parent);
    return nullptr;
}
}

// ---- Glass -----------------------------------------------------------------------------------------------------------------

GlassSettingsPanel::GlassSettingsPanel(QObject *parent, const QString &sidebarName, bool modeOverrides)
    : QObject(parent)
    , m_config(modeOverrides ? ThemeStorage::scratchConfig() : ThemeStorage::defaultsConfig())
    , m_defaultConfig(ThemeStorage::defaultsConfig())
    , m_modeOverrides(modeOverrides)
{
    auto *page = new QWidget;
    m_widget = page;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);
    m_enabled = new QCheckBox(tr("Enable the Glass effect"), page);
    m_enabled->setObjectName(QStringLiteral("enableGlass"));
    m_enabled->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    layout->addWidget(m_enabled);
    if (!m_modeOverrides) {
        auto *previewRow = new QHBoxLayout;
        previewRow->addStretch(1);
        m_preview = new ThemeModePreview(page);
        m_preview->setFixedSize(320, 140);
        m_preview->hide();
        previewRow->addWidget(m_preview);
        previewRow->addStretch(1);
        layout->addLayout(previewRow);
    }
    m_content = new QWidget(page);
    m_content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    layout->addWidget(m_content, 1);
    ui.setupUi(m_content);
    // ui_blur_config.ui sets a vertical Maximum size policy on its form; the embedded page must fill the sub-tab.
    m_content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    QListWidget *sections = nullptr;
    QStackedWidget *pages = nullptr;
    replaceTabsWithSidebar(m_content, ui.tabWidget, sidebarName, &sections, &pages);
    m_manager = new KConfigDialogManager(m_content, &m_config);
    connect(m_manager, &KConfigDialogManager::widgetModified, this, &GlassSettingsPanel::modified);
    connect(m_manager, &KConfigDialogManager::settingsChanged, this, &GlassSettingsPanel::modified);
    connect(m_enabled, &QCheckBox::toggled, this, [this](bool enabled) {
        updateEnabledControls();
        Q_EMIT modified();
        Q_EMIT enabledChanged(enabled);
    });
    connect(ui.kcfg_UseDeclaredCornerRadius, &QCheckBox::toggled, this, [this] { updateControls(); });
    connect(ui.kcfg_DynamicCorners, &QCheckBox::toggled, this, [this] { updateControls(); });
    connect(ui.kcfg_UseWindowPaletteTint, &QCheckBox::toggled, this, [this] { updateControls(); });
    connect(ui.kcfg_PhysicallyBasedRefraction, &QCheckBox::toggled, this, [this] { updateControls(); });
    connect(ui.kcfg_BodyRefraction, &QCheckBox::toggled, this, [this] { updateControls(); });
    // These controls drive the live Theme preview too; make sure every change reaches modified().
    connect(ui.kcfg_BlurStrength, &QSlider::valueChanged, this, [this](int) { Q_EMIT modified(); });
    connect(ui.kcfg_NoiseStrength, &QSlider::valueChanged, this, [this](int) { Q_EMIT modified(); });
    connect(ui.kcfg_Brightness, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { Q_EMIT modified(); });
    connect(ui.kcfg_Contrast, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { Q_EMIT modified(); });
    connect(ui.kcfg_Saturation, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { Q_EMIT modified(); });
    updateControls();
    updateEnabledControls();

    const QString classHelp = tr("<p>Specify one window class per line.</p><p>Use <code>$blank</code> to match empty window classes.<br/>Use <code>$$</code> for literal dollar sign.</p>");
    ui.windowClassesContextualHelp->setContextualHelpText(classHelp);
    ui.windowClassesContextualHelp->setHeightHintWidget(ui.windowClassesBriefDescription);

    QFile about(QStringLiteral(":/effects/glassfix/kcm/about.html"));
    if (about.open(QIODevice::ReadOnly)) {
        QString html = QString::fromUtf8(about.readAll());
        html.replace(QStringLiteral("${title}"), tr("Glass"));
        html.replace(QStringLiteral("${version}"), QStringLiteral("1.6.3"));
        html.replace(QStringLiteral("${repo}"), QStringLiteral("https://github.com/4v3ngR/kwin-effects-glass"));
        ui.aboutText->setHtml(html);
    } else {
        ui.aboutText->setHtml(tr("<p>Glass blur, refraction and tint (patched Glass effect).</p>"));
    }

    connect(this, &GlassSettingsPanel::modified, this, [this] {
        m_dirty = true;
        if (m_modeOverrides) {
            refreshResetControls();
        } else {
            refreshPreview();
        }
    });
    if (m_modeOverrides) {
        setupResetControls();
    }
    m_filter = new SettingsSearch(page, sections, pages, nullptr, this);
}

void GlassSettingsPanel::updateControls()
{
    const bool useDeclaredCornerRadius = ui.kcfg_UseDeclaredCornerRadius->isChecked();
    const bool customCornerRadius = !useDeclaredCornerRadius;
    const bool dynamicCorners = customCornerRadius && ui.kcfg_DynamicCorners->isChecked();

    for (QWidget *w : {static_cast<QWidget *>(ui.labelTopCornerRadius), static_cast<QWidget *>(ui.kcfg_TopCornerRadius),
                       static_cast<QWidget *>(ui.labelBottomCornerRadius), static_cast<QWidget *>(ui.kcfg_BottomCornerRadius),
                       static_cast<QWidget *>(ui.labelMenuCornerRadius), static_cast<QWidget *>(ui.kcfg_MenuCornerRadius),
                       static_cast<QWidget *>(ui.labelDockCornerRadius), static_cast<QWidget *>(ui.kcfg_DockCornerRadius),
                       static_cast<QWidget *>(ui.kcfg_RoundCornersOfMaximizedWindows), static_cast<QWidget *>(ui.kcfg_DynamicCorners)}) {
        w->setEnabled(customCornerRadius);
    }
    for (QWidget *w : {static_cast<QWidget *>(ui.kcfg_DynamicCornersExcludeWindows), static_cast<QWidget *>(ui.kcfg_DynamicCornersExcludeDocks),
                       static_cast<QWidget *>(ui.kcfg_DynamicCornersExcludeTooltips), static_cast<QWidget *>(ui.kcfg_DynamicCornersExcludeMenus)}) {
        w->setEnabled(dynamicCorners);
    }
    ui.kcfg_TintColor->setEnabled(!ui.kcfg_UseWindowPaletteTint->isChecked());

    const bool physicallyBased = ui.kcfg_PhysicallyBasedRefraction->isChecked();
    const bool bodyRefraction = physicallyBased && ui.kcfg_BodyRefraction->isChecked();
    ui.kcfg_BodyRefraction->setEnabled(physicallyBased);
    for (QWidget *w : {static_cast<QWidget *>(ui.labelBodyRefractionReach), static_cast<QWidget *>(ui.kcfg_BodyRefractionReach),
                       static_cast<QWidget *>(ui.labelBodyRefractionReachSmall), static_cast<QWidget *>(ui.labelBodyRefractionReachWide),
                       static_cast<QWidget *>(ui.labelBodyRefractionStrength), static_cast<QWidget *>(ui.kcfg_BodyRefractionStrength),
                       static_cast<QWidget *>(ui.labelBodyRefractionStrengthSubtle), static_cast<QWidget *>(ui.labelBodyRefractionStrengthStrong)}) {
        w->setEnabled(bodyRefraction);
    }
}

bool GlassSettingsPanel::isEnabled() const
{
    return m_enabled && m_enabled->isChecked();
}

int GlassSettingsPanel::previewBlurStrength() const
{
    return ui.kcfg_BlurStrength->value();
}

int GlassSettingsPanel::previewNoiseStrength() const
{
    return ui.kcfg_NoiseStrength->value();
}

double GlassSettingsPanel::previewBrightness() const
{
    return ui.kcfg_Brightness->value();
}

double GlassSettingsPanel::previewContrast() const
{
    return ui.kcfg_Contrast->value();
}

double GlassSettingsPanel::previewSaturation() const
{
    return ui.kcfg_Saturation->value();
}

void GlassSettingsPanel::updateEnabledControls()
{
    if (m_content) {
        m_content->setEnabled(isEnabled());
    }
}

void GlassSettingsPanel::setEnabledState(bool enabled)
{
    if (!m_enabled || m_enabled->isChecked() == enabled) {
        return;
    }
    const QSignalBlocker blocker(m_enabled);
    m_enabled->setChecked(enabled);
    updateEnabledControls();
    refreshPreview();
}

void GlassSettingsPanel::load()
{
    ThemeStorage::ensureDefaults();
    auto config = ThemeStorage::defaultsConfig();
    config->reparseConfiguration();
    m_defaultConfig.load();
    m_config.load();
    m_manager->updateWidgets();
    const QSignalBlocker blocker(m_enabled);
    m_enabled->setChecked(effectEnabled(QStringLiteral("glassfixEnabled"), false));
    updateControls();
    updateEnabledControls();
    if (m_modeOverrides) {
        refreshResetControls();
    } else {
        refreshPreview();
    }
    m_dirty = false;
}

void GlassSettingsPanel::loadForMode(const QString &mode)
{
    ThemeStorage::ensureDefaults();
    auto config = ThemeStorage::defaultsConfig();
    config->reparseConfiguration();
    m_defaultConfig.load();
    for (KConfigSkeletonItem *item : m_config.items()) {
        if (KConfigSkeletonItem *def = m_defaultConfig.findItem(item->name())) {
            item->setProperty(def->property());
        }
    }
    applyOverrides(ThemeStorage::modeGroupOverrides(mode, QStringLiteral("Effect-blurplus")));
    m_manager->updateWidgets();
    updateControls();
    updateEnabledControls();
    refreshResetControls();
    m_dirty = false;
}

void GlassSettingsPanel::applyOverrides(const QJsonObject &overrides)
{
    for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it) {
        KConfigSkeletonItem *item = m_config.findItem(it.key());
        if (!item) {
            continue;
        }
        ThemeStorage::applyOverrideValue(item, it.value());
    }
}

QJsonObject GlassSettingsPanel::collectOverrides() const
{
    QJsonObject overrides;
    for (KConfigSkeletonItem *item : m_config.items()) {
        KConfigSkeletonItem *def = m_defaultConfig.findItem(item->name());
        if (!def) {
            continue;
        }
        const QVariant current = item->property();
        const QVariant defaultValue = def->property();
        if (!ThemeStorage::variantsEqual(current, defaultValue)) {
            overrides.insert(item->key(), ThemeStorage::variantToJson(current));
        }
    }
    return overrides;
}

void GlassSettingsPanel::save()
{
    m_manager->updateSettings();
    m_config.save();
    ThemeStorage::sync(ThemeStorage::defaultsConfig());
    writeEffectEnabled(QStringLiteral("glassfixEnabled"), isEnabled());
    m_dirty = false;
}

void GlassSettingsPanel::saveForMode(const QString &mode)
{
    m_manager->updateSettings();
    ThemeStorage::setModeGroupOverrides(mode, QStringLiteral("Effect-blurplus"), collectOverrides());
    m_dirty = false;
}

void GlassSettingsPanel::defaults()
{
    if (m_modeOverrides) {
        for (KConfigSkeletonItem *item : m_config.items()) {
            if (KConfigSkeletonItem *def = m_defaultConfig.findItem(item->name())) {
                item->setProperty(def->property());
            }
        }
    } else {
        m_config.setDefaults();
    }
    m_manager->updateWidgets();
    const QSignalBlocker blocker(m_enabled);
    m_enabled->setChecked(false);
    updateControls();
    updateEnabledControls();
    if (m_modeOverrides) {
        refreshResetControls();
    } else {
        refreshPreview();
    }
    m_dirty = true;
}

void GlassSettingsPanel::setPreviewContext(const ThemePreviewContext &context)
{
    m_previewContext = context;
    refreshPreview();
}

void GlassSettingsPanel::refreshPreview()
{
    if (!m_preview) {
        return;
    }
    if (m_previewContext.name.isEmpty()) {
        m_preview->hide();
        return;
    }
    ThemePreviewOptions options = m_previewContext.options;
    options.blurStrength = previewBlurStrength();
    options.noiseStrength = previewNoiseStrength();
    options.brightness = previewBrightness();
    options.contrast = previewContrast();
    options.saturation = previewSaturation();
    m_preview->setMode(m_previewContext.name, m_previewContext.wallpaper, m_previewContext.tint,
                       m_previewContext.opaqueWindow, isEnabled(),
                       m_previewContext.outlineActive, m_previewContext.outlineInactive, m_previewContext.outlineOn,
                       m_previewContext.shadow, m_previewContext.shadowOn, options);
    m_preview->show();
}

void GlassSettingsPanel::setupResetControls()
{
    for (QWidget *widget : m_content->findChildren<QWidget *>()) {
        const QString objectName = widget->objectName();
        if (!objectName.startsWith(QLatin1String("kcfg_"))) {
            continue;
        }
        const QString key = objectName.mid(5);
        if (!m_config.findItem(key)) {
            continue;
        }
        const QByteArray property = widgetPropertyName(widget);
        if (property.isEmpty()) {
            continue;
        }
        auto *button = makeResetButton(widget->parentWidget());
        wrapWidget(widget, button, true);
        const int index = m_resetControls.size();
        m_resetControls.append({widget, button, property, key});
        connect(button, &QToolButton::clicked, this, [this, index] { resetControl(index); });
    }
}

void GlassSettingsPanel::refreshResetControls()
{
    for (const ResetControl &control : std::as_const(m_resetControls)) {
        KConfigSkeletonItem *def = m_defaultConfig.findItem(control.key);
        if (!def || !control.widget || !control.button) {
            continue;
        }
        const QVariant value = control.widget->property(control.property.constData());
        const bool modified = !ThemeStorage::variantsEqual(value, def->property());
        control.button->setVisible(modified);
        control.button->setEnabled(modified);
    }
}

void GlassSettingsPanel::resetControl(int index)
{
    if (index < 0 || index >= m_resetControls.size()) {
        return;
    }
    ResetControl &control = m_resetControls[index];
    KConfigSkeletonItem *def = m_defaultConfig.findItem(control.key);
    if (!def || !control.widget) {
        return;
    }
    const QVariant value = def->property();
    control.widget->setProperty(control.property.constData(), value);
    updateControls();
    refreshResetControls();
    Q_EMIT modified();
}

// ---- Rounded Corners (ShapeCorners) ----------------------------------------------------------------------------------------

RoundedCornersSettingsPanel::RoundedCornersSettingsPanel(QObject *parent, const QString &sidebarName, bool modeOverrides)
    : QObject(parent)
    , m_config(modeOverrides ? ThemeStorage::scratchConfig() : ThemeStorage::defaultsConfig())
    , m_defaultConfig(ThemeStorage::defaultsConfig())
    , m_modeOverrides(modeOverrides)
{
    auto *page = new QWidget;
    m_widget = page;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);
    m_enabled = new QCheckBox(tr("Enable the Rounded Corners effect"), page);
    m_enabled->setObjectName(QStringLiteral("enableRoundedCorners"));
    m_enabled->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    layout->addWidget(m_enabled);
    if (!m_modeOverrides) {
        auto *previewRow = new QHBoxLayout;
        previewRow->addStretch(1);
        m_preview = new ThemeModePreview(page);
        m_preview->setFixedSize(320, 140);
        m_preview->hide();
        previewRow->addWidget(m_preview);
        previewRow->addStretch(1);
        layout->addLayout(previewRow);
    }
    m_content = new QWidget(page);
    m_content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    layout->addWidget(m_content, 1);
    ui.setupUi(m_content);
    m_content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    ui.currentWindowList->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    connect(m_enabled, &QCheckBox::toggled, this, [this](bool) {
        updateEnabledControls();
        Q_EMIT modified();
    });

    // Klass draws shadows itself; the ShapesCorners shadow controls are not part of this integration.
    if (const int shadows = ui.tabWidget->indexOf(ui.shadowsTab); shadows >= 0) {
        ui.tabWidget->removeTab(shadows);
    }
    QListWidget *sections = nullptr;
    QStackedWidget *pages = nullptr;
    replaceTabsWithSidebar(m_content, ui.tabWidget, sidebarName, &sections, &pages);
    // Outlines are the main controls of this page: put them above Roundness in the sidebar.
    if (sections && pages) {
        for (int i = 0; i < sections->count(); ++i) {
            if (sections->item(i)->text() == QLatin1String("Outlines")) {
                if (i != 0) {
                    QListWidgetItem *item = sections->takeItem(i);
                    sections->insertItem(0, item);
                    QWidget *page = pages->widget(i);
                    pages->removeWidget(page);
                    pages->insertWidget(0, page);
                }
                break;
            }
        }
        sections->setCurrentRow(0);
        pages->setCurrentIndex(0);
    }

    // Klass's urgent outline extension: applied to every outline while a window demands attention.
    m_urgentGroup = new QGroupBox(tr("Urgent window outline"), ui.outlineTab);
    auto *urgentForm = new QFormLayout(m_urgentGroup);
    m_urgentEnabled = new QCheckBox(tr("Use the urgent colour for windows that demand attention"), m_urgentGroup);
    m_urgentEnabled->setObjectName(QStringLiteral("kcfg_UrgentOutlineEnabled"));
    m_urgentColor = new KColorButton(m_urgentGroup);
    m_urgentColor->setObjectName(QStringLiteral("kcfg_UrgentOutlineColor"));
    m_urgentColor->setAlphaChannelEnabled(false);
    m_urgentAlpha = new QSpinBox(m_urgentGroup);
    m_urgentAlpha->setObjectName(QStringLiteral("kcfg_UrgentOutlineAlpha"));
    m_urgentAlpha->setRange(0, 255);
    m_urgentAlpha->setSuffix(QStringLiteral(" / 255"));
    m_urgentGradient = new QCheckBox(tr("Gradient"), m_urgentGroup);
    m_urgentGradient->setObjectName(QStringLiteral("kcfg_UrgentOutlineIsGradient"));
    m_urgentColor2 = new KColorButton(m_urgentGroup);
    m_urgentColor2->setObjectName(QStringLiteral("kcfg_UrgentOutlineColor2"));
    m_urgentColor2->setAlphaChannelEnabled(false);
    m_urgentAngle = new QSpinBox(m_urgentGroup);
    m_urgentAngle->setObjectName(QStringLiteral("kcfg_UrgentOutlineGradientAngle"));
    m_urgentAngle->setRange(0, 360);
    m_urgentAngle->setSuffix(QStringLiteral("°"));
    urgentForm->addRow(QString(), m_urgentEnabled);
    urgentForm->addRow(tr("Urgent colour"), m_urgentColor);
    urgentForm->addRow(tr("Urgent transparency"), m_urgentAlpha);
    urgentForm->addRow(QString(), m_urgentGradient);
    urgentForm->addRow(tr("Second colour"), m_urgentColor2);
    urgentForm->addRow(tr("Gradient angle"), m_urgentAngle);
    if (auto *box = qobject_cast<QBoxLayout *>(ui.outlineTab->layout())) {
        box->insertWidget(0, m_urgentGroup);
    } else if (ui.outlineTab->layout()) {
        ui.outlineTab->layout()->addWidget(m_urgentGroup);
    }
    connect(m_urgentEnabled, &QCheckBox::toggled, this, [this] { updateUrgentControls(); });
    connect(m_urgentGradient, &QCheckBox::toggled, this, [this] { updateUrgentControls(); });

    m_manager = new KConfigDialogManager(m_content, &m_config);
    connect(m_manager, &KConfigDialogManager::widgetModified, this, &RoundedCornersSettingsPanel::modified);
    connect(m_manager, &KConfigDialogManager::settingsChanged, this, &RoundedCornersSettingsPanel::modified);

    // Palette icons for the colour selectors.
    constexpr int iconSize = 16;
    QPixmap pix(iconSize, iconSize);
    for (int index = 0; index < ui.kcfg_ActiveOutlinePalette->count(); ++index) {
        const auto role = index >= 0 && index < QPalette::NColorRoles ? static_cast<QPalette::ColorRole>(index) : QPalette::WindowText;
        auto color = m_widget->palette().color(QPalette::Active, role);
        pix.fill(color);
        const QIcon icon(pix);
        ui.kcfg_ActiveOutlinePalette->setItemIcon(index, icon);
        ui.kcfg_ActiveSecondOutlinePalette->setItemIcon(index, icon);
        ui.kcfg_ActiveOuterOutlinePalette->setItemIcon(index, icon);

        color = m_widget->palette().color(QPalette::Inactive, role);
        pix.fill(color);
        const QIcon icon2(pix);
        ui.kcfg_InactiveOutlinePalette->setItemIcon(index, icon2);
        ui.kcfg_InactiveSecondOutlinePalette->setItemIcon(index, icon2);
        ui.kcfg_InactiveOuterOutlinePalette->setItemIcon(index, icon2);
    }

    connect(ui.kcfg_ActiveOutlinePalette, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &RoundedCornersSettingsPanel::updateColors);
    connect(ui.kcfg_InactiveOutlinePalette, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &RoundedCornersSettingsPanel::updateColors);
    connect(ui.kcfg_OutlineColor, &KColorButton::changed, this, &RoundedCornersSettingsPanel::updateColors);
    connect(ui.kcfg_InactiveOutlineColor, &KColorButton::changed, this, &RoundedCornersSettingsPanel::updateColors);
    connect(ui.kcfg_ActiveOutlineUsePalette, &QRadioButton::toggled, this, &RoundedCornersSettingsPanel::updateColors);
    connect(ui.kcfg_InactiveOutlineUsePalette, &QRadioButton::toggled, this, &RoundedCornersSettingsPanel::updateColors);

    connect(ui.kcfg_ActiveSecondOutlinePalette, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &RoundedCornersSettingsPanel::updateColors);
    connect(ui.kcfg_InactiveSecondOutlinePalette, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &RoundedCornersSettingsPanel::updateColors);
    connect(ui.kcfg_SecondOutlineColor, &KColorButton::changed, this, &RoundedCornersSettingsPanel::updateColors);
    connect(ui.kcfg_InactiveSecondOutlineColor, &KColorButton::changed, this, &RoundedCornersSettingsPanel::updateColors);
    connect(ui.kcfg_ActiveSecondOutlineUsePalette, &QRadioButton::toggled, this, &RoundedCornersSettingsPanel::updateColors);
    connect(ui.kcfg_InactiveSecondOutlineUsePalette, &QRadioButton::toggled, this, &RoundedCornersSettingsPanel::updateColors);

    connect(ui.kcfg_ActiveOuterOutlinePalette, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &RoundedCornersSettingsPanel::updateColors);
    connect(ui.kcfg_InactiveOuterOutlinePalette, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &RoundedCornersSettingsPanel::updateColors);
    connect(ui.kcfg_OuterOutlineColor, &KColorButton::changed, this, &RoundedCornersSettingsPanel::updateColors);
    connect(ui.kcfg_InactiveOuterOutlineColor, &KColorButton::changed, this, &RoundedCornersSettingsPanel::updateColors);
    connect(ui.kcfg_ActiveOuterOutlineUsePalette, &QRadioButton::toggled, this, &RoundedCornersSettingsPanel::updateColors);
    connect(ui.kcfg_InactiveOuterOutlineUsePalette, &QRadioButton::toggled, this, &RoundedCornersSettingsPanel::updateColors);

    connect(ui.kcfg_UseSquircleShape, &QCheckBox::toggled, this, [this](bool useSquircle) {
        ui.squirclenessLabel->setEnabled(useSquircle);
        ui.kcfg_Squircleness->setEnabled(useSquircle);
    });
    wireGradientDisclosure(ui.kcfg_OutlineIsGradient, {ui.label_OutlineColor2, ui.kcfg_OutlineColor2,
                                                       ui.label_OutlineAngle, ui.kcfg_OutlineGradientAngle});
    wireGradientDisclosure(ui.kcfg_InactiveOutlineIsGradient, {ui.label_InactiveOutlineColor2, ui.kcfg_InactiveOutlineColor2,
                                                              ui.label_InactiveOutlineAngle, ui.kcfg_InactiveOutlineGradientAngle});
    wireGradientDisclosure(ui.kcfg_SecondOutlineIsGradient, {ui.label_SecondOutlineColor2, ui.kcfg_SecondOutlineColor2,
                                                             ui.label_SecondOutlineAngle, ui.kcfg_SecondOutlineGradientAngle});
    wireGradientDisclosure(ui.kcfg_InactiveSecondOutlineIsGradient, {ui.label_InactiveSecondOutlineColor2, ui.kcfg_InactiveSecondOutlineColor2,
                                                                     ui.label_InactiveSecondOutlineAngle, ui.kcfg_InactiveSecondOutlineGradientAngle});
    wireGradientDisclosure(ui.kcfg_OuterOutlineIsGradient, {ui.label_OuterOutlineColor2, ui.kcfg_OuterOutlineColor2,
                                                             ui.label_OuterOutlineAngle, ui.kcfg_OuterOutlineGradientAngle});
    wireGradientDisclosure(ui.kcfg_InactiveOuterOutlineIsGradient, {ui.label_InactiveOuterOutlineColor2, ui.kcfg_InactiveOuterOutlineColor2,
                                                                    ui.label_InactiveOuterOutlineAngle, ui.kcfg_InactiveOuterOutlineGradientAngle});

    for (QDoubleSpinBox *box : {ui.kcfg_Size, ui.kcfg_InactiveCornerRadius, ui.kcfg_OutlineThickness, ui.kcfg_InactiveOutlineThickness,
                                ui.kcfg_SecondOutlineThickness, ui.kcfg_InactiveSecondOutlineThickness,
                                ui.kcfg_OuterOutlineThickness, ui.kcfg_InactiveOuterOutlineThickness}) {
        connect(box, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { Q_EMIT modified(); });
    }
    for (KColorButton *color : {ui.kcfg_OutlineColor, ui.kcfg_InactiveOutlineColor, ui.kcfg_SecondOutlineColor,
                                ui.kcfg_InactiveSecondOutlineColor, ui.kcfg_OuterOutlineColor, ui.kcfg_InactiveOuterOutlineColor}) {
        connect(color, &KColorButton::changed, this, [this] { Q_EMIT modified(); });
    }
    for (QRadioButton *radio : {ui.kcfg_ActiveOutlineUsePalette, ui.kcfg_InactiveOutlineUsePalette,
                                ui.kcfg_ActiveSecondOutlineUsePalette, ui.kcfg_InactiveSecondOutlineUsePalette,
                                ui.kcfg_ActiveOuterOutlineUsePalette, ui.kcfg_InactiveOuterOutlineUsePalette}) {
        connect(radio, &QRadioButton::toggled, this, [this] { Q_EMIT modified(); });
    }
    for (QComboBox *combo : {ui.kcfg_ActiveOutlinePalette, ui.kcfg_InactiveOutlinePalette,
                             ui.kcfg_ActiveSecondOutlinePalette, ui.kcfg_InactiveSecondOutlinePalette,
                             ui.kcfg_ActiveOuterOutlinePalette, ui.kcfg_InactiveOuterOutlinePalette}) {
        connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { Q_EMIT modified(); });
    }
    connect(ui.kcfg_ActiveOutlineAlpha, &KGradientSelector::sliderMoved, this, &RoundedCornersSettingsPanel::modified);
    connect(ui.kcfg_InactiveOutlineAlpha, &KGradientSelector::sliderMoved, this, &RoundedCornersSettingsPanel::modified);
    connect(ui.kcfg_ActiveSecondOutlineAlpha, &KGradientSelector::sliderMoved, this, &RoundedCornersSettingsPanel::modified);
    connect(ui.kcfg_InactiveSecondOutlineAlpha, &KGradientSelector::sliderMoved, this, &RoundedCornersSettingsPanel::modified);
    connect(ui.kcfg_ActiveOuterOutlineAlpha, &KGradientSelector::sliderMoved, this, &RoundedCornersSettingsPanel::modified);
    connect(ui.kcfg_InactiveOuterOutlineAlpha, &KGradientSelector::sliderMoved, this, &RoundedCornersSettingsPanel::modified);

    connect(ui.primaryOutline, &QGroupBox::toggled, this, &RoundedCornersSettingsPanel::outlineGroupToggled);
    connect(ui.secondaryOutline, &QGroupBox::toggled, this, &RoundedCornersSettingsPanel::outlineGroupToggled);
    connect(ui.outerOutline, &QGroupBox::toggled, this, &RoundedCornersSettingsPanel::outlineGroupToggled);

    connect(ui.refreshButton, &QPushButton::pressed, this, &RoundedCornersSettingsPanel::updateWindows);
    connect(ui.includeButton, &QPushButton::pressed, this, [this] {
        if (const auto *const item = ui.currentWindowList->currentItem(); item != nullptr && !item->text().isEmpty() &&
            ui.InclusionList->findItems(item->text(), Qt::MatchExactly).empty()) {
            ui.InclusionList->addItem(item->text());
            Q_EMIT modified();
        }
    });
    connect(ui.excludeButton, &QPushButton::pressed, this, [this] {
        if (const auto *const item = ui.currentWindowList->currentItem(); item != nullptr && !item->text().isEmpty() &&
            ui.ExclusionList->findItems(item->text(), Qt::MatchExactly).empty()) {
            ui.ExclusionList->addItem(item->text());
            Q_EMIT modified();
        }
    });
    connect(ui.deleteIncludeButton, &QPushButton::pressed, this, [this] {
        const int row = ui.InclusionList->currentRow();
        if (row >= 0) {
            delete ui.InclusionList->takeItem(row);
            Q_EMIT modified();
        }
    });
    connect(ui.deleteExcludeButton, &QPushButton::pressed, this, [this] {
        const int row = ui.ExclusionList->currentRow();
        if (row >= 0) {
            delete ui.ExclusionList->takeItem(row);
            Q_EMIT modified();
        }
    });
    connect(ui.AnimationCheckbox, &QRadioButton::toggled, this, [this](const bool checked) {
        ui.kcfg_AnimationDuration->setEnabled(checked);
        if (checked) {
            ui.kcfg_AnimationDuration->setValue(m_config.defaultAnimationDurationValue());
        } else {
            ui.kcfg_AnimationDuration->setValue(0);
        }
        Q_EMIT modified();
    });
    updateColors();
    updateUrgentControls();
    updateEnabledControls();
    updateWindows();

    connect(this, &RoundedCornersSettingsPanel::modified, this, [this] {
        m_dirty = true;
        if (m_modeOverrides) {
            refreshResetControls();
        } else {
            refreshPreview();
        }
    });
    if (m_modeOverrides) {
        setupResetControls();
    }
    m_filter = new SettingsSearch(page, sections, pages, nullptr, this);
}

void RoundedCornersSettingsPanel::updateUrgentControls()
{
    if (!m_urgentGroup) {
        return;
    }
    const bool enabled = m_urgentEnabled->isChecked();
    for (QWidget *w : {static_cast<QWidget *>(m_urgentColor), static_cast<QWidget *>(m_urgentAlpha),
                       static_cast<QWidget *>(m_urgentGradient)}) {
        w->setEnabled(enabled);
    }
    const bool gradient = enabled && m_urgentGradient->isChecked();
    m_urgentColor2->setVisible(gradient);
    m_urgentAngle->setVisible(gradient);
}

bool RoundedCornersSettingsPanel::isEnabled() const
{
    return m_enabled && m_enabled->isChecked();
}

double RoundedCornersSettingsPanel::previewCornerRadius() const
{
    return ui.kcfg_Size->value();
}

double RoundedCornersSettingsPanel::previewOutlineThickness() const
{
    return ui.kcfg_OutlineThickness->value();
}

double RoundedCornersSettingsPanel::previewSecondOutlineThickness() const
{
    return ui.kcfg_SecondOutlineThickness->value();
}

double RoundedCornersSettingsPanel::previewOuterOutlineThickness() const
{
    return ui.kcfg_OuterOutlineThickness->value();
}

QColor RoundedCornersSettingsPanel::previewOutlineColor() const
{
    QColor color = ui.kcfg_OutlineColor->color();
    if (ui.kcfg_ActiveOutlineUsePalette->isChecked()) {
        const int index = ui.kcfg_ActiveOutlinePalette->currentIndex();
        if (index >= 0 && index < QPalette::NColorRoles) {
            color = m_widget->palette().color(QPalette::Active, static_cast<QPalette::ColorRole>(index));
        }
    }
    color.setAlpha(ui.kcfg_ActiveOutlineAlpha->value());
    return color;
}

QColor RoundedCornersSettingsPanel::previewSecondOutlineColor() const
{
    QColor color = ui.kcfg_SecondOutlineColor->color();
    if (ui.kcfg_ActiveSecondOutlineUsePalette->isChecked()) {
        const int index = ui.kcfg_ActiveSecondOutlinePalette->currentIndex();
        if (index >= 0 && index < QPalette::NColorRoles) {
            color = m_widget->palette().color(QPalette::Active, static_cast<QPalette::ColorRole>(index));
        }
    }
    color.setAlpha(ui.kcfg_ActiveSecondOutlineAlpha->value());
    return color;
}

QColor RoundedCornersSettingsPanel::previewOuterOutlineColor() const
{
    QColor color = ui.kcfg_OuterOutlineColor->color();
    if (ui.kcfg_ActiveOuterOutlineUsePalette->isChecked()) {
        const int index = ui.kcfg_ActiveOuterOutlinePalette->currentIndex();
        if (index >= 0 && index < QPalette::NColorRoles) {
            color = m_widget->palette().color(QPalette::Active, static_cast<QPalette::ColorRole>(index));
        }
    }
    color.setAlpha(ui.kcfg_ActiveOuterOutlineAlpha->value());
    return color;
}

void RoundedCornersSettingsPanel::updateEnabledControls()
{
    if (m_content) {
        m_content->setEnabled(isEnabled());
    }
}

void RoundedCornersSettingsPanel::setEnabledState(bool enabled)
{
    if (!m_enabled || m_enabled->isChecked() == enabled) {
        return;
    }
    const QSignalBlocker blocker(m_enabled);
    m_enabled->setChecked(enabled);
    updateEnabledControls();
    refreshPreview();
}

void RoundedCornersSettingsPanel::load()
{
    ThemeStorage::ensureDefaults();
    auto config = ThemeStorage::defaultsConfig();
    config->reparseConfiguration();
    m_defaultConfig.load();
    m_config.load();
    m_manager->updateWidgets();
    const QSignalBlocker blocker(m_enabled);
    m_enabled->setChecked(effectEnabled(QStringLiteral("kwin4_effect_shapecornersEnabled"), true));
    loadUi();
    updateColors();
    updateUrgentControls();
    updateEnabledControls();
    if (m_modeOverrides) {
        refreshResetControls();
    } else {
        refreshPreview();
    }
    m_dirty = false;
}

void RoundedCornersSettingsPanel::loadForMode(const QString &mode)
{
    ThemeStorage::ensureDefaults();
    auto config = ThemeStorage::defaultsConfig();
    config->reparseConfiguration();
    m_defaultConfig.load();
    for (KConfigSkeletonItem *item : m_config.items()) {
        if (KConfigSkeletonItem *def = m_defaultConfig.findItem(item->name())) {
            item->setProperty(def->property());
        }
    }
    applyOverrides(ThemeStorage::modeGroupOverrides(mode, QStringLiteral("Round-Corners")));
    m_manager->updateWidgets();
    loadUi();
    updateColors();
    updateUrgentControls();
    updateEnabledControls();
    refreshResetControls();
    m_dirty = false;
}

void RoundedCornersSettingsPanel::applyOverrides(const QJsonObject &overrides)
{
    for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it) {
        KConfigSkeletonItem *item = m_config.findItem(it.key());
        if (!item) {
            continue;
        }
        ThemeStorage::applyOverrideValue(item, it.value());
    }
}

QJsonObject RoundedCornersSettingsPanel::collectOverrides() const
{
    QJsonObject overrides;
    for (KConfigSkeletonItem *item : m_config.items()) {
        KConfigSkeletonItem *def = m_defaultConfig.findItem(item->name());
        if (!def) {
            continue;
        }
        const QVariant current = item->property();
        const QVariant defaultValue = def->property();
        if (!ThemeStorage::variantsEqual(current, defaultValue)) {
            overrides.insert(item->key(), ThemeStorage::variantToJson(current));
        }
    }
    return overrides;
}

void RoundedCornersSettingsPanel::save()
{
    QStringList inclusions;
    for (int i = 0; i < ui.InclusionList->count(); ++i) {
        inclusions.push_back(ui.InclusionList->item(i)->text());
    }
    m_config.setInclusions(inclusions);

    QStringList exclusions;
    for (int i = 0; i < ui.ExclusionList->count(); ++i) {
        exclusions.push_back(ui.ExclusionList->item(i)->text());
    }
    m_config.setExclusions(exclusions);

    if (!ui.kcfg_AnimationDuration->isEnabled()) {
        m_config.setAnimationDuration(0);
    }

    m_manager->updateSettings();
    m_config.save();
    ThemeStorage::sync(ThemeStorage::defaultsConfig());
    writeEffectEnabled(QStringLiteral("kwin4_effect_shapecornersEnabled"), isEnabled());
    m_dirty = false;
}

void RoundedCornersSettingsPanel::saveForMode(const QString &mode)
{
    QStringList inclusions;
    for (int i = 0; i < ui.InclusionList->count(); ++i) {
        inclusions.push_back(ui.InclusionList->item(i)->text());
    }
    m_config.setInclusions(inclusions);

    QStringList exclusions;
    for (int i = 0; i < ui.ExclusionList->count(); ++i) {
        exclusions.push_back(ui.ExclusionList->item(i)->text());
    }
    m_config.setExclusions(exclusions);

    if (!ui.kcfg_AnimationDuration->isEnabled()) {
        m_config.setAnimationDuration(0);
    }

    m_manager->updateSettings();
    ThemeStorage::setModeGroupOverrides(mode, QStringLiteral("Round-Corners"), collectOverrides());
    m_dirty = false;
}

void RoundedCornersSettingsPanel::defaults()
{
    if (m_modeOverrides) {
        for (KConfigSkeletonItem *item : m_config.items()) {
            if (KConfigSkeletonItem *def = m_defaultConfig.findItem(item->name())) {
                item->setProperty(def->property());
            }
        }
    } else {
        m_config.setDefaults();
    }
    m_manager->updateWidgets();
    const QSignalBlocker blocker(m_enabled);
    m_enabled->setChecked(true);
    loadUi();
    updateColors();
    updateUrgentControls();
    updateEnabledControls();
    if (m_modeOverrides) {
        refreshResetControls();
    } else {
        refreshPreview();
    }
    m_dirty = true;
}

void RoundedCornersSettingsPanel::setPreviewContext(const ThemePreviewContext &context)
{
    m_previewContext = context;
    refreshPreview();
}

void RoundedCornersSettingsPanel::refreshPreview()
{
    if (!m_preview) {
        return;
    }
    if (m_previewContext.name.isEmpty()) {
        m_preview->hide();
        return;
    }
    ThemePreviewOptions options = m_previewContext.options;
    options.cornerRadius = previewCornerRadius();
    options.outlineThickness = previewOutlineThickness();
    options.secondOutlineThickness = previewSecondOutlineThickness();
    options.outerOutlineThickness = previewOuterOutlineThickness();
    options.outlineColor = previewOutlineColor();
    options.secondOutlineColor = previewSecondOutlineColor();
    options.outerOutlineColor = previewOuterOutlineColor();
    options.hasPanelOutlineColors = true;
    m_preview->setMode(m_previewContext.name, m_previewContext.wallpaper, m_previewContext.tint,
                       m_previewContext.opaqueWindow, m_previewContext.glassOn,
                       m_previewContext.outlineActive, m_previewContext.outlineInactive, isEnabled(),
                       m_previewContext.shadow, m_previewContext.shadowOn, options);
    m_preview->show();
}

void RoundedCornersSettingsPanel::setupResetControls()
{
    QHash<QWidget *, QList<QRadioButton *>> radioGroups;
    for (QRadioButton *radio : m_content->findChildren<QRadioButton *>()) {
        if (radio->autoExclusive()) {
            radioGroups[radio->parentWidget()].append(radio);
        }
    }
    for (const QList<QRadioButton *> &group : std::as_const(radioGroups)) {
        if (group.size() < 2) {
            continue;
        }
        auto *buttonGroup = new QButtonGroup(this);
        buttonGroup->setExclusive(true);
        for (QRadioButton *radio : group) {
            radio->setAutoExclusive(false);
            buttonGroup->addButton(radio);
        }
    }
    for (QWidget *widget : m_content->findChildren<QWidget *>()) {
        const QString objectName = widget->objectName();
        if (!objectName.startsWith(QLatin1String("kcfg_"))) {
            continue;
        }
        const QString key = objectName.mid(5);
        if (!m_config.findItem(key)) {
            continue;
        }
        const QByteArray property = widgetPropertyName(widget);
        if (property.isEmpty()) {
            continue;
        }
        auto *button = makeResetButton(widget->parentWidget());
        wrapWidget(widget, button, true);
        const int index = m_resetControls.size();
        m_resetControls.append({widget, button, property, key, QString()});
        connect(button, &QToolButton::clicked, this, [this, index] { resetControl(index); });
    }
    for (const auto &entry : {std::pair<QListWidget *, const char *>{ui.InclusionList, "inclusions"},
                              std::pair<QListWidget *, const char *>{ui.ExclusionList, "exclusions"}}) {
        if (!entry.first) {
            continue;
        }
        auto *button = makeResetButton(entry.first->parentWidget());
        wrapWidget(entry.first, button, true);
        const int index = m_resetControls.size();
        m_resetControls.append({entry.first, button, QByteArray(), QString(), QLatin1String(entry.second)});
        connect(button, &QToolButton::clicked, this, [this, index] { resetControl(index); });
    }
}

void RoundedCornersSettingsPanel::refreshResetControls()
{
    for (const ResetControl &control : std::as_const(m_resetControls)) {
        if (!control.widget || !control.button) {
            continue;
        }
        bool modified = false;
        if (!control.listKind.isEmpty()) {
            auto *list = qobject_cast<QListWidget *>(control.widget);
            QStringList current;
            if (list) {
                for (int i = 0; i < list->count(); ++i) {
                    current << list->item(i)->text();
                }
            }
            const QStringList def = control.listKind == QLatin1String("inclusions") ? m_defaultConfig.inclusions()
                                                                                   : m_defaultConfig.exclusions();
            modified = current != def;
        } else {
            KConfigSkeletonItem *def = m_defaultConfig.findItem(control.key);
            if (!def) {
                continue;
            }
            const QVariant value = control.widget->property(control.property.constData());
            modified = !ThemeStorage::variantsEqual(value, def->property());
        }
        control.button->setVisible(modified);
        control.button->setEnabled(modified);
    }
}

void RoundedCornersSettingsPanel::resetControl(int index)
{
    if (index < 0 || index >= m_resetControls.size()) {
        return;
    }
    ResetControl &control = m_resetControls[index];
    if (!control.widget) {
        return;
    }
    if (!control.listKind.isEmpty()) {
        auto *list = qobject_cast<QListWidget *>(control.widget);
        if (list) {
            list->clear();
            list->addItems(control.listKind == QLatin1String("inclusions") ? m_defaultConfig.inclusions()
                                                                           : m_defaultConfig.exclusions());
        }
    } else {
        KConfigSkeletonItem *def = m_defaultConfig.findItem(control.key);
        if (!def) {
            return;
        }
        control.widget->setProperty(control.property.constData(), def->property());
    }
    updateColors();
    refreshResetControls();
    Q_EMIT modified();
}

void RoundedCornersSettingsPanel::updateColors()
{
    const auto outlineColor = [this](const QRadioButton *usePalette, const QComboBox *palette, const KColorButton *color, bool active) {
        if (!usePalette->isChecked()) {
            return color->color();
        }
        const int index = palette->currentIndex();
        if (index < 0 || index >= QPalette::NColorRoles) {
            return color->color();
        }
        return m_widget->palette().color(active ? QPalette::Active : QPalette::Inactive, static_cast<QPalette::ColorRole>(index));
    };
    ui.kcfg_ActiveOutlineAlpha->setSecondColor(outlineColor(ui.kcfg_ActiveOutlineUsePalette, ui.kcfg_ActiveOutlinePalette, ui.kcfg_OutlineColor, true));
    ui.kcfg_InactiveOutlineAlpha->setSecondColor(outlineColor(ui.kcfg_InactiveOutlineUsePalette, ui.kcfg_InactiveOutlinePalette, ui.kcfg_InactiveOutlineColor, false));
    ui.kcfg_ActiveSecondOutlineAlpha->setSecondColor(outlineColor(ui.kcfg_ActiveSecondOutlineUsePalette, ui.kcfg_ActiveSecondOutlinePalette, ui.kcfg_SecondOutlineColor, true));
    ui.kcfg_InactiveSecondOutlineAlpha->setSecondColor(outlineColor(ui.kcfg_InactiveSecondOutlineUsePalette, ui.kcfg_InactiveSecondOutlinePalette, ui.kcfg_InactiveSecondOutlineColor, false));
    ui.kcfg_ActiveOuterOutlineAlpha->setSecondColor(outlineColor(ui.kcfg_ActiveOuterOutlineUsePalette, ui.kcfg_ActiveOuterOutlinePalette, ui.kcfg_OuterOutlineColor, true));
    ui.kcfg_InactiveOuterOutlineAlpha->setSecondColor(outlineColor(ui.kcfg_InactiveOuterOutlineUsePalette, ui.kcfg_InactiveOuterOutlinePalette, ui.kcfg_InactiveOuterOutlineColor, false));
}

void RoundedCornersSettingsPanel::updateWindows()
{
    ui.currentWindowList->clear();
    ui.currentWindowList->setRowCount(0);
    ui.currentWindowList->setColumnCount(3);
    ui.currentWindowList->setHorizontalHeaderLabels({tr("Class 1"), tr("Class 2"), tr("Caption")});
    if (!QDBusConnection::sessionBus().isConnected()) {
        return;
    }
    QDBusInterface interface(QStringLiteral("org.kde.ShapeCorners"), QStringLiteral("/ShapeCornersEffect"));
    if (!interface.isValid()) {
        return;
    }
    auto *watcher = new QDBusPendingCallWatcher(interface.asyncCall(QStringLiteral("get_window_titles")), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *self) {
        self->deleteLater();
        const QDBusPendingReply<QString> reply = *self;
        if (!reply.isValid()) {
            return;
        }
        const QJsonArray array = QJsonDocument::fromJson(reply.value().toUtf8()).array();
        ui.currentWindowList->setRowCount(static_cast<int>(array.size()));
        for (int i = 0; i < array.size(); ++i) {
            const QJsonObject obj = array.at(i).toObject();
            const QStringList parts = obj.value(QStringLiteral("class")).toString().split(QLatin1Char(' '), Qt::SkipEmptyParts);
            ui.currentWindowList->setItem(i, 0, new QTableWidgetItem(parts.value(0)));
            ui.currentWindowList->setItem(i, 1, new QTableWidgetItem(parts.value(1)));
            ui.currentWindowList->setItem(i, 2, new QTableWidgetItem(obj.value(QStringLiteral("caption")).toString()));
        }
    });
}

void RoundedCornersSettingsPanel::outlineGroupToggled(const bool value) const
{
    const auto setThickness = [value](QDoubleSpinBox *box, const double defaultThickness) {
        constexpr double outlineThicknessMin = 0.75;
        box->setValue(value ? std::max(defaultThickness, outlineThicknessMin) : 0);
    };
    if (sender() == ui.primaryOutline) {
        setThickness(ui.kcfg_OutlineThickness, m_config.defaultOutlineThicknessValue());
        setThickness(ui.kcfg_InactiveOutlineThickness, m_config.defaultInactiveOutlineThicknessValue());
    } else if (sender() == ui.secondaryOutline) {
        setThickness(ui.kcfg_SecondOutlineThickness, m_config.defaultSecondOutlineThicknessValue());
        setThickness(ui.kcfg_InactiveSecondOutlineThickness, m_config.defaultInactiveSecondOutlineThicknessValue());
    } else if (sender() == ui.outerOutline) {
        setThickness(ui.kcfg_OuterOutlineThickness, m_config.defaultOuterOutlineThicknessValue());
        setThickness(ui.kcfg_InactiveOuterOutlineThickness, m_config.defaultInactiveOuterOutlineThicknessValue());
    }
}

void RoundedCornersSettingsPanel::loadUi() const
{
    ui.InclusionList->clear();
    ui.ExclusionList->clear();
    ui.InclusionList->addItems(m_config.inclusions());
    ui.ExclusionList->addItems(m_config.exclusions());
    // Loading must not run the toggle handlers: they would replace a loaded custom thickness/duration with the default.
    const QSignalBlocker primaryBlocker(ui.primaryOutline);
    const QSignalBlocker secondaryBlocker(ui.secondaryOutline);
    const QSignalBlocker outerBlocker(ui.outerOutline);
    const QSignalBlocker animationBlocker(ui.AnimationCheckbox);
    ui.primaryOutline->setChecked(ui.kcfg_OutlineThickness->value() > 0);
    ui.secondaryOutline->setChecked(ui.kcfg_SecondOutlineThickness->value() > 0);
    ui.outerOutline->setChecked(ui.kcfg_OuterOutlineThickness->value() > 0);
    ui.AnimationCheckbox->setChecked(ui.kcfg_AnimationDuration->value() > 0);
    ui.kcfg_AnimationDuration->setEnabled(ui.AnimationCheckbox->isChecked());
}
