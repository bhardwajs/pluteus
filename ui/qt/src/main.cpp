#include "catalog_window.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QFile>
#include <QStandardPaths>

#include <cstdlib>

namespace {

QString default_library() {
    const QString env = qEnvironmentVariable("PLUTEUS_LIBRARY");
    if (!env.isEmpty()) {
        return env;
    }
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
           QStringLiteral("/pluteus");
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("pluteus"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Pluteus media catalog"));
    parser.addHelpOption();
    const QCommandLineOption library_option(
        QStringLiteral("library"),
        QStringLiteral("Library folder (default: $PLUTEUS_LIBRARY, else $XDG_DATA_HOME/pluteus)."),
        QStringLiteral("dir"));
    parser.addOption(library_option);
    parser.process(app);

    QFile style(":/pluteus/catalog.qss");
    if (!style.open(QIODevice::ReadOnly)) {
        qCritical("Could not load catalog style: %s", qPrintable(style.errorString()));
        return EXIT_FAILURE;
    }
    app.setStyleSheet(QString::fromUtf8(style.readAll()));
    CatalogWindow window(parser.isSet(library_option) ? parser.value(library_option)
                                                      : default_library());
    window.show();
    return app.exec();
}
