#pragma once

#include <QDialog>
#include <QFormLayout>
#include <QLabel>
#include <QString>
#include <QWidget>

class PropertiesWidget : public QDialog
{
    Q_OBJECT

public:
    explicit PropertiesWidget(QWidget *parent = nullptr);
    void setProperties(
        const std::vector<std::pair<QString, QString>> &properties) noexcept;

private:
    static QString displayName(const QString &name) noexcept;
    static QString displayValue(const QString &name,
                                const QString &value) noexcept;

    QFormLayout *m_formLayout;
};
