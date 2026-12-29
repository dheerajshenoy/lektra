#include "AttachmentPicker.hpp"

#include <QLocale>

namespace
{
constexpr int SAVE_ALL = -1;
}

AttachmentPicker::AttachmentPicker(const Config::Picker &config,
                                   QWidget *parent)
    : Picker(config, parent)
{
    setColumns({{.header = tr("Name"), .stretch = 4},
                {.header = tr("Size"), .stretch = 1},
                {.header = tr("Page"), .stretch = 1}});
    setStructureMode(StructureMode::Flat);
    setPrompt(tr("Save attachment"));
}

void
AttachmentPicker::setFiles(std::vector<Model::EmbeddedFile> files) noexcept
{
    m_files = std::move(files);
}

QList<Picker::Item>
AttachmentPicker::collectItems()
{
    QList<Item> items;
    items.reserve(static_cast<qsizetype>(m_files.size()) + 1);
    for (size_t i = 0; i < m_files.size(); ++i)
    {
        const Model::EmbeddedFile &file = m_files[i];
        items.push_back({
            .columns  = {file.name,
                         file.size < 0
                             ? QString()
                             : QLocale().formattedDataSize(file.size),
                         file.page < 0 ? QString()
                                       : QString::number(file.page + 1)},
            .data     = static_cast<int>(i),
            .children = {},
        });
    }
    if (m_files.size() > 1)
        items.push_back({
            .columns  = {tr("Save all %1 files to a folder…")
                             .arg(m_files.size()),
                         {}, {}},
            .data     = SAVE_ALL,
            .children = {},
        });
    return items;
}

void
AttachmentPicker::onItemAccepted(const Item &item)
{
    const int index = item.data.toInt();
    if (index == SAVE_ALL)
        emit saveAllRequested(m_files);
    else if (index >= 0 && index < static_cast<int>(m_files.size()))
        emit saveRequested(m_files[static_cast<size_t>(index)]);
}
