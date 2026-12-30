#pragma once

#include <QDir>
#include <QRegularExpression>
#include <QString>
#include <optional>

// Where a SyncTeX forward search goes, as given to --synctex-forward.
struct SynctexTarget
{
    QString pdfPath;
    QString texPath;
    int line   = 0;
    int column = 0;

    // Reads "file.pdf#file.tex:line:column". A ~ at the start of a path stands
    // for the home folder; any other one is part of the name.
    static std::optional<SynctexTarget> parse(const QString &arg)
    {
        static const QRegularExpression re(
            QStringLiteral(R"(^(.*)#(.*):(\d+):(\d+)$)"));
        const QRegularExpressionMatch match = re.match(arg);
        if (!match.hasMatch())
            return std::nullopt;

        const auto expandHome = [](const QString &path)
        {
            return path == QLatin1String("~")
                           || path.startsWith(QLatin1String("~/"))
                       ? QDir::homePath() + path.mid(1)
                       : path;
        };
        return SynctexTarget{expandHome(match.captured(1)),
                             expandHome(match.captured(2)),
                             match.captured(3).toInt(),
                             match.captured(4).toInt()};
    }
};
