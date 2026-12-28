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

// same splitting as QRegularExpression("\\s+") with Qt::SkipEmptyParts, without building a regex per apply()
QStringList splitWords(const QString &query)
{
    QStringList words;
    int start = -1;
    const auto flush = [&](int end) {
        if (start >= 0) {
            words << query.mid(start, end - start);
            start = -1;
        }
    };
    for (int i = 0; i < query.size(); ++i) {
        const ushort c = query.at(i).unicode();
        const bool space = c == 0x20 || (c >= 0x09 && c <= 0x0d);
        if (space) {
            flush(i);
        } else if (start < 0) {
            start = i;
        }
    }
    flush(query.size());
    return words;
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
        m_debounce = new QTimer(this);
        m_debounce->setSingleShot(true);
        m_debounce->setInterval(130);
        connect(m_debounce, &QTimer::timeout, this, [this] { flush(); });
        m_query = m_search->text();
        connect(m_search, &QLineEdit::textChanged, this, [this](const QString &text) {
            if (text.trimmed().isEmpty()) {
                setQuery(text); // clearing the search ends filtering at once
                return;
            }
            if (text == m_query && !m_pending) {
                return;
            }
            m_pendingQuery = text;
            m_pending = true;
            m_debounce->start(); // restarts the single-shot timer
        });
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
    const QString nextQuery = query;
    if (m_debounce) {
        m_debounce->stop();
    }
    m_pending = false;
    m_query = nextQuery;
    m_pendingQuery.clear();
    if (m_search && m_search->text() != nextQuery) {
        const QSignalBlocker block(m_search);
        m_search->setText(nextQuery);
    }
    apply();
}

void SettingsSearch::flush()
{
    if (!m_pending) {
        if (m_debounce) {
            m_debounce->stop();
        }
        return;
    }
    setQuery(m_pendingQuery);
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
        section.lowerTitle = section.title.toLower();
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
    if (m_debounce) {
        m_debounce->stop();
    }
    if (m_pending) {
        m_pending = false;
        m_query = m_pendingQuery;
        m_pendingQuery.clear();
        if (m_search && m_search->text() != m_query) {
            const QSignalBlocker block(m_search);
            m_search->setText(m_query);
        }
    }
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
    const QStringList words = splitWords(query);
    const int oldMatches = m_matches;
    bool changed = false;
    if (words.isEmpty()) {
        for (int i = 0; i < m_data.size(); ++i) {
            if (QListWidgetItem *item = m_sections->item(i)) {
                if (item->isHidden()) {
                    item->setHidden(false);
                    changed = true;
                }
            }
            for (const Row &row : std::as_const(m_data[i].rows)) {
                for (int k = 0; k < row.widgets.size(); ++k) {
                    QWidget *w = row.widgets[k];
                    const bool show = !row.wasHidden.value(k, false);
                    if (w->isHidden() == show) {
                        w->setVisible(show);
                        changed = true;
                    }
                }
            }
        }
        int current = m_sections->currentRow();
        const auto sectionHidden = [this](int row) {
            const QListWidgetItem *item = m_sections ? m_sections->item(row) : nullptr;
            return !item || item->isHidden();
        };
        if (current < 0 || current >= m_sections->count() || current >= m_data.size() || sectionHidden(current)) {
            current = 0;
            for (int i = 0; i < m_sections->count(); ++i) {
                if (!sectionHidden(i)) {
                    current = i;
                    break;
                }
            }
            if (m_sections->currentRow() != current) {
                m_sections->setCurrentRow(current);
                changed = true;
            }
        }
        if (current >= 0 && current < m_data.size() && m_pages->currentIndex() != current) {
            m_pages->setCurrentIndex(current);
            changed = true;
        }
        m_matches = m_sections->count();
        if (m_noResults && !m_noResults->isHidden()) {
            m_noResults->hide();
            changed = true;
        }
        changed = changed || m_matches != oldMatches;
        m_updating = false;
        if (changed) {
            Q_EMIT filterChanged();
        }
        return;
    }

    int firstMatch = -1;
    int matches = 0;
    for (int i = 0; i < m_data.size(); ++i) {
        const Section &section = m_data[i];
        const bool sectionMatch = allWordsMatch(section.lowerTitle, words);
        bool anyMatch = false;
        for (const Row &row : std::as_const(section.rows)) {
            const bool match = sectionMatch || allWordsMatch(row.text, words);
            if (match) {
                anyMatch = true;
            }
            for (int k = 0; k < row.widgets.size(); ++k) {
                QWidget *w = row.widgets[k];
                const bool show = match && !row.wasHidden.value(k, false);
                if (w->isHidden() == show) {
                    w->setVisible(show);
                    changed = true;
                }
            }
        }
        const bool visible = sectionMatch || anyMatch;
        if (QListWidgetItem *item = m_sections->item(i)) {
            if (item->isHidden() == visible) {
                item->setHidden(!visible);
                changed = true;
            }
        }
        if (visible) {
            ++matches;
            if (firstMatch < 0) {
                firstMatch = i;
            }
        }
    }
    m_matches = matches;
    changed = changed || m_matches != oldMatches;

    if (firstMatch < 0) {
        if (m_sections->currentRow() != -1 || !m_sections->selectedItems().isEmpty()) {
            m_sections->clearSelection();
            m_sections->setCurrentRow(-1);
            changed = true;
        }
        if (m_noResults && m_pages->currentWidget() != m_noResults) {
            m_pages->setCurrentWidget(m_noResults);
            changed = true;
        }
    } else {
        int current = m_sections->currentRow();
        const QListWidgetItem *currentItem = (current >= 0 && current < m_sections->count()) ? m_sections->item(current) : nullptr;
        if (current < 0 || current >= m_sections->count() || current >= m_data.size() || !currentItem || currentItem->isHidden()) {
            current = firstMatch;
            if (m_sections->currentRow() != current) {
                m_sections->setCurrentRow(current);
                changed = true;
            }
        }
        if (m_pages->currentIndex() != current) {
            m_pages->setCurrentIndex(current);
            changed = true;
        }
    }
    m_updating = false;
    if (changed) {
        Q_EMIT filterChanged();
    }
}
