#include "ArgvParser.h"

#include <QString>
#include <QStringList>

namespace dot {

// PowerShell 7 (with the default PSNativeCommandArgumentPassing=Legacy) mangles
// native-exe invocations when any arg contains `.\`, `/`, or other special
// chars. Single-arg case: `.\foo.txt` arrives as `".\foo.txt"`. Multi-arg case:
// `.\foo.txt -O .\bar.txt` arrives as ONE arg `".\foo.txt" "-O" ".\bar.txt"`.
// MSVC CRT and CommandLineToArgvW both parse this faithfully — both end up
// returning the merged single arg. The fix lives entirely on our side.
static void appendNormalized(const QString &raw, QStringList &out) {
    if(raw.size() >= 2 && raw.startsWith(QLatin1Char('"')) && raw.endsWith(QLatin1Char('"'))) {
        const QString inner = raw.mid(1, raw.size() - 2);
        if(inner.contains(QStringLiteral("\" \""))) {
            // pwsh crushed multiple args into one quoted token.
            for(const QString &piece: inner.split(QStringLiteral("\" \""))) { out << piece; }
            return;
        }
        out << inner;
        return;
    }
    out << raw;
}

DotArgs parseArgv(int argc, const char *const *argv) {
    DotArgs arguments;
    QStringList tokens;
    for(int i = 1; i < argc; ++i) { appendNormalized(QString::fromLocal8Bit(argv[i]), tokens); }

    for(const QString &arg: tokens) {
        if(arg == QStringLiteral("--help") || arg == QStringLiteral("-h")) {
            arguments.helpRequested = true;
            continue;
        }
        if(arg == QStringLiteral("--version") || arg == QStringLiteral("-v")) {
            arguments.versionRequested = true;
            continue;
        }
        if(arg == QStringLiteral("-")) {
            // Consumed by dot — forwarding to nvim --embed would conflict
            // with the RPC channel that already owns nvim's stdin.
            arguments.stdinAsBuffer = true;
            continue;
        }
        arguments.editorArgs << arg;
    }

    return arguments;
}

} // namespace dot
