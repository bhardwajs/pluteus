#include "catalog_window.hpp"
#include "pluteus/c_api.h"
#include "ui_catalog.h"

#include <QApplication>
#include <QFile>

#include <cstdlib>
#include <memory>

CatalogWindow::CatalogWindow() {
    Ui::CatalogWindow ui;
    ui.setupUi(this);
    count_label_ = ui.countLabel;
    connect(ui.refreshButton, &QPushButton::clicked, this, &CatalogWindow::refresh);
    refresh();
}

void CatalogWindow::refresh() {
    pluteus_repo_t* raw_repo = nullptr;
    auto status = pluteus_repo_create(&raw_repo);
    const std::unique_ptr<pluteus_repo_t, decltype(&pluteus_repo_destroy)> repo(
        raw_repo, pluteus_repo_destroy);
    uint64_t count = 0;
    if (status == PLUTEUS_OK) {
        status = pluteus_repo_count(repo.get(), &count);
    }
    count_label_->setText(status == PLUTEUS_OK
        ? tr("Catalog items: %1").arg(count)
        : tr("Could not read the catalog (status %1).").arg(status));
}

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QFile style(":/pluteus/catalog.qss");
    if (!style.open(QIODevice::ReadOnly)) {
        qCritical("Could not load catalog style: %s", qPrintable(style.errorString()));
        return EXIT_FAILURE;
    }
    app.setStyleSheet(QString::fromUtf8(style.readAll()));
    CatalogWindow window;
    window.show();
    return app.exec();
}
