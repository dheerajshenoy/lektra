#pragma once

#include "Model.hpp"
#include "Picker.hpp"

// Lists the files that are attached to a PDF, to save one or all of them.
class AttachmentPicker : public Picker
{
    Q_OBJECT
public:
    explicit AttachmentPicker(const Config::Picker &config,
                              QWidget *parent = nullptr);

    void setFiles(std::vector<Model::EmbeddedFile> files) noexcept;

    QList<Item> collectItems() override;
    void onItemAccepted(const Item &item) override;

signals:
    void saveRequested(const Model::EmbeddedFile &file);
    void saveAllRequested(const std::vector<Model::EmbeddedFile> &files);

private:
    std::vector<Model::EmbeddedFile> m_files;
};
