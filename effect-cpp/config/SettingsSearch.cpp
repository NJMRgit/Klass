#include "SettingsSearch.h"

#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QComboBox>
#include <QFormLayout>
#include <QKeySequence>
#include <QLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QShortcut>
#include <QStackedWidget>
#include <QTextEdit>
#include <QTimer>
#include <QVBoxLayout>

#include <utility>

namespace
{
bool allWordsMatch(const QString &haystack, const QStringList &words)
{
    for (const QString &word : words) {
        if (!haystack.contains(word)) {
            return false;
        }
    }
    return true;
}
}

SettingsSearch::SettingsSearch(QWidget *page, QListWidget *sections, QStackedWidget *pages, QLineEdit *search, QObject *parent)
    : QObject(parent)
    , m_page(page)
    , m_sections(sections)
    , m_pages(pages)
    , m_search(search)
{
    if (!m_page || !m_sections || !m_pages) {
        return;
    }
    m_noResults = new QLabel(tr("No settings match"), m_pages);
    m_noResults->setAlignment(Qt::AlignCenter);
    m_noResults->setEnabled(false);
    m_pages->addWidget(m_noResults);
    m_matches = m_sections->count();
    m_pages->setCurrentIndex(m_sections->currentRow() >= 0 ? m_sections->currentRow() : 0);

    if (m_search) {
        m_query = m_search->text();
        connect(m_search, &QLineEdit::textChanged, this, [this](const QString &text) { setQuery(text); });
        auto *find = new QShortcut(QKeySequence::Find, m_page);
        find->setContext(Qt::WidgetWithChildrenShortcut);
        connect(find, &QShortcut::activated, this, [this] {
            m_search->setFocus(Qt::ShortcutFocusReason);
            m_search->selectAll();
        });
    }
    connect(m_sections, &QListWidget::currentRowChanged, this, [this](int row) {
        if (m_updating || row < 0) {
            return;
        }
        if (m_search && !m_search->text().trimmed().isEmpty()) {
            // picking a section ends the search, like on the Shortcuts tab
            m_search->clear();
            return;
        }
        if (!m_query.trimmed().isEmpty()) {
            Q_EMIT sectionPicked();
            return;
        }
        if (row != m_pages->currentIndex()) {
            m_pages->setCurrentIndex(row);
        }
    });
    connect(m_sections, &QListWidget::itemClicked, this, [this] {
        if (m_search && !m_search->text().trimmed().isEmpty()) {
            m_search->clear();
        } else if (!m_query.trimmed().isEmpty()) {
            Q_EMIT sectionPicked();
        }
    });
}

void SettingsSearch::setQuery(const QString &query)
{
    m_query = query;
    if (m_search && m_search->text() != query) {
        const QSignalBlocker block(m_search);
        m_search->setText(query);
    }
    apply();
}

void SettingsSearch::collectWidgets(QLayoutItem *item, QList<QWidget *> &out)
{
    if (!item) {
        return;
    }
    if (QWidget *w = item->widget()) {
        if (!out.contains(w)) {
            out.append(w);
        }
    } else if (QLayout *layout = item->layout()) {
        for (int i = 0; i < layout->count(); ++i) {
            collectWidgets(layout->itemAt(i), out);
        }
    }
}

QString SettingsSearch::widgetText(const QWidget *w)
{
    QString text;
    auto add = [&text](const QString &part) {
        if (!part.isEmpty()) {
            text += part;
            text += QLatin1Char(' ');
        }
    };
    if (auto *label = qobject_cast<const QLabel *>(w)) {
        QString t = label->text();
        t.replace(QStringLiteral("&&"), QStringLiteral("&"));
        t.remove(QLatin1Char('&'));
        add(t);
    }
    if (auto *button = qobject_cast<const QAbstractButton *>(w)) {
        QString t = button->text();
        t.replace(QStringLiteral("&&"), QStringLiteral("&"));
        t.remove(QLatin1Char('&'));
        add(t);
    }
    add(w->toolTip());
    add(w->accessibleName());
    add(w->accessibleDescription());
    if (auto *edit = qobject_cast<const QLineEdit *>(w)) {
        add(edit->placeholderText());
    } else if (auto *plain = qobject_cast<const QPlainTextEdit *>(w)) {
        add(plain->placeholderText());
    } else if (auto *text = qobject_cast<const QTextEdit *>(w)) {
        add(text->placeholderText());
    } else if (auto *combo = qobject_cast<const QComboBox *>(w)) {
        for (int i = 0; i < combo->count(); ++i) {
            add(combo->itemText(i));
        }
    }
    if (w->objectName().startsWith(QLatin1String("kcfg_"))) {
        add(w->objectName().mid(5));
    }
    return text;
}

void SettingsSearch::buildRows()
{
    m_data.clear();
    if (!m_sections || !m_pages) {
        return;
    }
    const int count = m_sections->count();
    for (int i = 0; i < count; ++i) {
        Section section;
        section.title = m_sections->item(i) ? m_sections->item(i)->text() : QString();
        QWidget *page = m_pages->widget(i);
        if (!page) {
            m_data.append(section);
            continue;
        }
        const auto forms = page->findChildren<QFormLayout *>();
        for (QFormLayout *form : forms) {
            struct RawRow
            {
                QList<QWidget *> widgets;
            };
            QList<RawRow> raw;
            for (int r = 0; r < form->rowCount(); ++r) {
                QList<QWidget *> widgets;
                const auto addItem = [&](QLayoutItem *item) {
                    QList<QWidget *> found;
                    collectWidgets(item, found);
                    for (QWidget *w : std::as_const(found)) {
                        if (!widgets.contains(w)) {
                            widgets.append(w);
                        }
                    }
                };
                addItem(form->itemAt(r, QFormLayout::LabelRole));
                addItem(form->itemAt(r, QFormLayout::FieldRole));
                addItem(form->itemAt(r, QFormLayout::SpanningRole));
                if (!widgets.isEmpty()) {
                    raw.append({widgets});
                }
            }
            // A label on its own row followed by its field on the next row ("above" rows) is one row.
            for (int r = 0; r < raw.size(); ++r) {
                QList<QWidget *> widgets = raw[r].widgets;
                if (widgets.size() == 1 && qobject_cast<QLabel *>(widgets[0]) && r + 1 < raw.size()) {
                    const QList<QWidget *> &next = raw[r + 1].widgets;
                    if (next.size() == 1 && !qobject_cast<QLabel *>(next[0])) {
                        widgets.append(next[0]);
                        ++r;
                    }
                }
                Row row;
                row.widgets = widgets;
                QString text = section.title + QLatin1Char(' ');
                for (QWidget *w : std::as_const(widgets)) {
                    row.wasHidden.append(w->isHidden());
                    text += widgetText(w);
                }
                row.text = text.toLower();
                section.rows.append(row);
            }
        }
        m_data.append(section);
    }
    m_built = true;
}

void SettingsSearch::refresh()
{
    buildRows();
    apply();
}

void SettingsSearch::apply()
{
    if (!m_sections || !m_pages) {
        return;
    }
    if (!m_built) {
        buildRows();
    }
    m_updating = true;
    const QString query = m_query.trimmed().toLower();
    const QStringList words = query.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    if (words.isEmpty()) {
        for (int i = 0; i < m_data.size(); ++i) {
            if (QListWidgetItem *item = m_sections->item(i)) {
                item->setHidden(false);
            }
            for (const Row &row : std::as_const(m_data[i].rows)) {
                for (int k = 0; k < row.widgets.size(); ++k) {
                    row.widgets[k]->setVisible(!row.wasHidden.value(k, false));
                }
            }
        }
        int current = m_sections->currentRow();
        if (current < 0 || current >= m_data.size() || m_sections->item(current)->isHidden()) {
            current = 0;
            for (int i = 0; i < m_sections->count(); ++i) {
                if (!m_sections->item(i)->isHidden()) {
                    current = i;
                    break;
                }
            }
            m_sections->setCurrentRow(current);
        }
        if (current >= 0 && current < m_data.size()) {
            m_pages->setCurrentIndex(current);
        }
        m_matches = m_sections->count();
        m_updating = false;
        if (m_noResults) {
            m_noResults->hide();
        }
        Q_EMIT filterChanged();
        return;
    }

    int firstMatch = -1;
    int matches = 0;
    for (int i = 0; i < m_data.size(); ++i) {
        const Section &section = m_data[i];
        bool sectionMatch = allWordsMatch(section.title.toLower(), words);
        bool anyMatch = false;
        for (const Row &row : std::as_const(section.rows)) {
            const bool match = sectionMatch || allWordsMatch(row.text, words);
            if (match) {
                anyMatch = true;
            }
            for (int k = 0; k < row.widgets.size(); ++k) {
                row.widgets[k]->setVisible(match && !row.wasHidden.value(k, false));
            }
        }
        const bool visible = sectionMatch || anyMatch || section.rows.isEmpty() && sectionMatch;
        if (QListWidgetItem *item = m_sections->item(i)) {
            item->setHidden(!visible);
        }
        if (visible) {
            ++matches;
            if (firstMatch < 0) {
                firstMatch = i;
            }
        }
    }
    m_matches = matches;

    if (firstMatch < 0) {
        m_sections->clearSelection();
        m_sections->setCurrentRow(-1);
        if (m_noResults) {
            m_pages->setCurrentWidget(m_noResults);
        }
    } else {
        int current = m_sections->currentRow();
        if (current < 0 || current >= m_data.size() || m_sections->item(current)->isHidden()) {
            current = firstMatch;
            m_sections->setCurrentRow(current);
        }
        m_pages->setCurrentIndex(current);
    }
    m_updating = false;
    Q_EMIT filterChanged();
}
