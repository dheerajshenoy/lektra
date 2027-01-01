#pragma once

#include "SharedFileLock.hpp"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStringList>
#include <algorithm>
#include <functional>
#include <unordered_map>
#include <vector>

class Lektra;

// `count` is the number typed before the key, like 5 in `5j`; 0 if none was.
using CommandAction
    = std::function<void(const QStringList &args, int count)>;

struct Command
{
    QString name;
    QString description;
    CommandAction action;
};

class CommandManager
{
public:
    void unreg(const QString &name) noexcept
    {
        m_commands.erase(name);
    }

    // A command that has no use for a count. It is ignored, unless the command
    // is one of setRepeatable().
    void
    reg(const QString &name, const QString &description,
        std::function<void(const QStringList &args)> action) noexcept
    {
        reg(name, description,
            CommandAction([action = std::move(action)](const QStringList &args,
                                                       int)
        { action(args); }));
    }

    // A command that does something of its own with the count
    void reg(const QString &name, const QString &description,
             CommandAction action) noexcept
    {
        m_commands[name] = Entry{name, description, std::move(action), false};
    }

    // Makes registered commands run as many times as the count says.
    void setRepeatable(const QStringList &names) noexcept
    {
        for (const QString &name : names)
        {
            auto it = m_commands.find(name);
            Q_ASSERT(it != m_commands.end());
            if (it != m_commands.end())
                it->second.repeatable = true;
        }
    }

    // A command that stands for a function bound to a key with
    // lektra.keymap.set(). It is named after the key, and goes away with it.
    void setKeyFunction(const QString &name) noexcept
    {
        auto it = m_commands.find(name);
        if (it != m_commands.end())
            it->second.key_function = true;
    }

    bool isKeyFunction(const QString &name) const noexcept
    {
        auto it = m_commands.find(name);
        return it != m_commands.end() && it->second.key_function;
    }

    // Runs the command that was run most recently again, with the same
    // arguments, and the same count unless there is a new one. Returns false if
    // nothing has been run yet.
    bool runLast(int count = 0) noexcept
    {
        if (m_last_name.isEmpty())
            return false;
        // Copy: the command may record itself again while running.
        const QString name     = m_last_name;
        const QStringList args = m_last_args;
        return execute(name, args, count > 0 ? count : m_last_count);
    }

    bool execute(const QString &name, const QStringList &args = {},
                 int count = 0) noexcept
    {
        auto it = m_commands.find(name);
        if (it != m_commands.end())
        {
            // Copy: the command may unregister itself while running.
            const Entry entry = it->second;
            run(entry, args, count);
            return true;
        }

        return false;
    }

    const std::vector<Command> &const_commands() noexcept
    {
        static std::vector<Command> cmds;
        cmds = commands();
        return cmds;
    }

    std::vector<Command> commands() noexcept
    {
        std::vector<Command> cmds;
        for (const auto &[name, entry] : m_commands)
            cmds.push_back(toCommand(name, entry));
        return cmds;
    }

    const QStringList commandNames() const noexcept
    {
        QStringList names;
        for (const auto &[name, _] : m_commands)
            names << name;
        return names;
    }

    bool hasCommand(const QString &name) const noexcept
    {
        return m_commands.find(name) != m_commands.end();
    }

    Command find(const QString &name) noexcept
    {
        auto it = m_commands.find(name);
        if (it != m_commands.end())
            return toCommand(name, it->second);
        return Command{};
    }

    void alias(const QString &existingName,
                      const QString &aliasName) noexcept
    {
        auto it = m_commands.find(existingName);
        if (it != m_commands.end())
            m_commands[aliasName] = it->second;
    }

    // Per-command usage counts, for smex-style "most frequently used first"
    // sorting in CommandPicker (Config::CommandPalette::sort_by_frequency).
    // Recorded only for commands picked through the command palette itself
    // (CommandPicker::onItemAccepted) — not every invocation regardless of
    // source — so the ranking reflects what you look up via the palette,
    // not commands you already have a keybinding for.
    void recordUsage(const QString &name) noexcept
    {
        ++m_usage_counts[name];
        ++m_usage_added[name];
    }

    int usageCount(const QString &name) const noexcept
    {
        auto it = m_usage_counts.find(name);
        return it != m_usage_counts.end() ? it->second : 0;
    }

    // Persist/restore usage counts across sessions (JSON: {"name": count}).
    // Load failures (missing file, bad JSON) are silently treated as "no
    // history yet" — there is nothing to recover, every count just starts
    // at 0.
    void loadUsageCounts(const QString &path) noexcept
    {
        const QJsonObject obj = readUsageCounts(path);
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it)
            m_usage_counts[it.key()] = it.value().toInt();
    }

    // Adds what was counted here to the file, which other windows also use.
    void saveUsageCounts(const QString &path) noexcept
    {
        if (m_usage_added.empty())
            return;

        const SharedFileLock lock(path);
        QJsonObject obj = readUsageCounts(path);
        for (const auto &[name, count] : m_usage_added)
            obj[name] = obj.value(name).toInt() + count;

        QSaveFile file(path); // written to a temp file, then renamed
        if (!file.open(QIODevice::WriteOnly))
            return;
        file.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
        if (file.commit())
            m_usage_added.clear();
    }

private:
    struct Entry
    {
        QString name; // not the alias
        QString description;
        CommandAction action;
        bool repeatable   = false;
        bool key_function = false;
    };

    // So that a mistyped count does not block the window for long
    static constexpr int kMaxRepeat = 1000;

    Command toCommand(const QString &name, const Entry &entry) noexcept
    {
        return {name, entry.description,
                [this, entry](const QStringList &args, int count)
        { run(entry, args, count); }};
    }

    void run(const Entry &entry, const QStringList &args, int count) noexcept
    {
        // Every command is remembered as "the last command" so
        // run_last_command works no matter how it was triggered (keybinding,
        // palette, Lua, command line). Palette/repeat commands are skipped:
        // repeating those would be useless.
        if (entry.name != "run_last_command" && entry.name != "command_palette")
        {
            m_last_name  = entry.name;
            m_last_args  = args;
            m_last_count = count;
        }

        const int times
            = entry.repeatable ? std::clamp(count, 1, kMaxRepeat) : 1;
        for (int i = 0; i < times; ++i)
            entry.action(args, count);
    }

    static QJsonObject readUsageCounts(const QString &path) noexcept
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return {};
        return QJsonDocument::fromJson(file.readAll()).object();
    }

    std::unordered_map<QString, Entry> m_commands;
    QString m_last_name;
    QStringList m_last_args;
    int m_last_count = 0;
    std::unordered_map<QString, int> m_usage_counts;
    // The part of them that is not in the file yet
    std::unordered_map<QString, int> m_usage_added;
};
