#pragma once

#include <QStringList>

// The commands that need no window, for scripts and coding agents.
bool isCliCommand(const QString &word);
QString cliSummary();
// Runs `arguments[1]` and returns the exit code: 0, or 1 with the reason on stderr.
int runCli(const QStringList &arguments);
