#pragma once

#include "Config.hpp"
#include "Picker.hpp"

// Lists the tabs of the window, to switch to one of them.
class TabsPicker : public Picker
{
    Q_OBJECT
public:
    struct Tab
    {
        // The page of the tab. Tabs can move or close while the picker is
        // open, so an index would not do.
        QPointer<QWidget> page;
        QString title;
        QStringList files;    // Absolute paths, empty for e.g. Messages
        bool renamed = false; // `title` was set by the user
    };

    explicit TabsPicker(const Config::Picker &config,
                        QWidget *parent = nullptr);

    QList<Item> collectItems() override;
    void onItemAccepted(const Item &item) override;
    void setTabs(QList<Tab> tabs) noexcept
    {
        m_tabs = std::move(tabs);
    }
    // Selects the row of the tab at `index`; call it after launch()
    void selectTab(int index) noexcept;

signals:
    void tabRequested(QWidget *page);

private:
    QList<Tab> m_tabs;
};
