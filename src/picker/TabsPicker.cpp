#include "TabsPicker.hpp"

#include <QFileInfo>

TabsPicker::TabsPicker(const Config::Picker &config, QWidget *parent)
    : Picker(config, parent)
{
    setColumns({{.header = tr("#"), .stretch = 0},
                {.header = tr("Name"), .stretch = 1},
                {.header = tr("Path"), .stretch = 1}});
    setStructureMode(StructureMode::Flat);
    setPrompt(tr("Tabs"));
}

QList<Picker::Item>
TabsPicker::collectItems()
{
    QList<Item> items;
    items.reserve(m_tabs.size());
    for (const Tab &tab : std::as_const(m_tabs))
    {
        QStringList names, folders;
        for (const QString &file : tab.files)
        {
            const QFileInfo fi(file);
            names.append(fi.fileName());
            if (!folders.contains(fi.path()))
                folders.append(fi.path());
        }

        // The name of a renamed tab does not tell which files it shows, so
        // the path does (which also lets them be searched for)
        const bool useTitle = tab.renamed || names.isEmpty();
        const QString separator = QStringLiteral(", ");
        items.push_back({
            .columns  = {QString::number(items.size() + 1),
                         useTitle ? tab.title : names.join(separator),
                         (useTitle ? tab.files : folders).join(separator)},
            .data     = QVariant::fromValue(tab.page),
            .children = {},
        });
    }
    return items;
}

void
TabsPicker::onItemAccepted(const Item &item)
{
    if (QWidget *page = item.data.value<QPointer<QWidget>>())
        emit tabRequested(page);
}

void
TabsPicker::selectTab(int index) noexcept
{
    const QModelIndex row
        = m_proxy->mapFromSource(m_proxy->sourceModel()->index(index, 0));
    if (!row.isValid())
        return;
    m_listView->setCurrentIndex(row);
    m_listView->scrollTo(row, QAbstractItemView::PositionAtCenter);
}
