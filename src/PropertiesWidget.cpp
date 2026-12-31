#include "PropertiesWidget.hpp"

#include <QHash>
#include <QRegularExpression>

// The properties come with English names, which Lua scripts and the BibTeX
// export look them up by. They are only translated here, to be shown. Names
// that are not listed come from the file and stay as they are.
QString
PropertiesWidget::displayName(const QString &name) noexcept
{
    static const char *const names[] = {
        QT_TR_NOOP("Path"),
        QT_TR_NOOP("Type"),
        QT_TR_NOOP("Size"),
        QT_TR_NOOP("Width"),
        QT_TR_NOOP("Height"),
        QT_TR_NOOP("Format"),
        QT_TR_NOOP("Animated"),
        QT_TR_NOOP("Encrypted"),
        QT_TR_NOOP("Page Count"),
        QT_TR_NOOP("PDF Version"),
        QT_TR_NOOP("Title"),
        QT_TR_NOOP("Author"),
        QT_TR_NOOP("Subject"),
        QT_TR_NOOP("Keywords"),
        QT_TR_NOOP("Images"),
        QT_TR_NOOP("Image Count"),
        QT_TR_NOOP("Digital Signatures"),
    };
    for (const char *known : names)
        if (name == QLatin1String(known))
            return tr(known);

    static const QRegularExpression signature(
        QStringLiteral("^Signature (\\d+) (\\w+)$"));
    const QRegularExpressionMatch match = signature.match(name);
    if (match.hasMatch())
    {
        static const QHash<QString, const char *> parts = {
            {"Status", QT_TR_NOOP("Signature %1 Status")},
            {"Signer", QT_TR_NOOP("Signature %1 Signer")},
            {"Date", QT_TR_NOOP("Signature %1 Date")},
            {"Reason", QT_TR_NOOP("Signature %1 Reason")},
            {"Location", QT_TR_NOOP("Signature %1 Location")},
        };
        if (const char *part = parts.value(match.captured(2)))
            return tr(part).arg(match.captured(1));
    }
    return name;
}

// Only for the values Lektra makes up itself, not for those from the file
QString
PropertiesWidget::displayValue(const QString &name,
                               const QString &value) noexcept
{
    if (name == QLatin1String("Encrypted") || name == QLatin1String("Animated"))
        return value == QLatin1String("Yes") ? tr("Yes") : tr("No");
    if (name.startsWith(QLatin1String("Signature "))
        && name.endsWith(QLatin1String(" Status")))
        return value == QLatin1String("Signed") ? tr("Signed") : tr("Unsigned");
    return value;
}

PropertiesWidget::PropertiesWidget(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Document Properties"));
    setModal(true);
    m_formLayout = new QFormLayout(this);
    setLayout(m_formLayout);
}

void
PropertiesWidget::setProperties(
    const std::vector<std::pair<QString, QString>> &properties) noexcept
{
    QLayoutItem *child;
    while ((child = m_formLayout->takeAt(0)) != nullptr)
    {
        delete child->widget();
        delete child;
    }

    for (const auto &[k, v] : properties)
    {
        QLabel *keyLabel   = new QLabel(displayName(k) + ":", this);
        QLabel *valueLabel = new QLabel(displayValue(k, v), this);
        valueLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        valueLabel->setWordWrap(true);
        valueLabel->setSizePolicy(
            QSizePolicy::Expanding,
            QSizePolicy::Fixed);
        m_formLayout->addRow(keyLabel, valueLabel);
    }

    adjustSize();
}
