/*
    Search for settings pages: filters the rows of a sidebar page (or effect panel) by what the user types.
    A row matches when every word is found in its label, tooltip, widget text or its sidebar section name.
    Sections with no matching row disappear from the sidebar, and the first matching section is shown.
    License: GPL-3.0-or-later.
*/
#pragma once

#include <QObject>
#include <QList>
#include <QString>
#include <QVector>

class QFormLayout;
class QLabel;
class QLayoutItem;
class QLineEdit;
class QListWidget;
class QStackedWidget;
class QTimer;
class QWidget;

class SettingsSearch : public QObject
{
    Q_OBJECT

public:
    SettingsSearch(QWidget *page, QListWidget *sections, QStackedWidget *pages, QLineEdit *search = nullptr, QObject *parent = nullptr);
    void refresh();
    void setQuery(const QString &query);
    // apply a pending debounced search now (e.g. before an action reads the results)
    void flush();
    QString query() const { return m_pending ? m_pendingQuery : m_query; }
    bool hasMatches() const { return m_matches > 0; }

Q_SIGNALS:
    void filterChanged();
    // the user picked a sidebar section (used to end an external search)
    void sectionPicked();

private:
    struct Row
    {
        QList<QWidget *> widgets;
        QVector<bool> wasHidden;
        QString text;
    };
    struct Section
    {
        QString title;
        QString lowerTitle;
        QList<Row> rows;
    };

    void buildRows();
    void apply();
    static QString widgetText(const QWidget *w);
    static void collectWidgets(QLayoutItem *item, QList<QWidget *> &out);

    QWidget *m_page = nullptr;
    QListWidget *m_sections = nullptr;
    QStackedWidget *m_pages = nullptr;
    QLineEdit *m_search = nullptr;
    QLabel *m_noResults = nullptr;
    QTimer *m_debounce = nullptr;
    QList<Section> m_data;
    QString m_query;
    QString m_pendingQuery;
    int m_matches = 0;
    bool m_built = false;
    bool m_updating = false;
    bool m_pending = false;
};
