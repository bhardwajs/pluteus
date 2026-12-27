#include "catalog_window.hpp"
#include "ui_catalog.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFile>
#include <QImageReader>
#include <QPixmap>
#include <QPixmapCache>
#include <QStandardPaths>

#include <cstdlib>

namespace {

constexpr int kItemIdRole = Qt::UserRole;

QString describe(pluteus_status_t status) {
    switch (status) {
    case PLUTEUS_NOT_FOUND:
        return QObject::tr("not found");
    case PLUTEUS_IO_ERROR:
        return QObject::tr("file or database I/O error");
    case PLUTEUS_CORRUPT:
        return QObject::tr("the catalog database is damaged or is not a Pluteus catalog");
    case PLUTEUS_UNSUPPORTED_VERSION:
        return QObject::tr("the catalog was written by a newer version of Pluteus");
    default:
        return QObject::tr("error %1").arg(status);
    }
}

QString type_name(int32_t type) {
    switch (type) {
    case PLUTEUS_MEDIA_BOOK:
        return QObject::tr("Book");
    case PLUTEUS_MEDIA_CD:
        return QObject::tr("CD");
    default:
        return QObject::tr("DVD");
    }
}

// Decodes directly at the display size and honours EXIF orientation. Empty on failure.
QPixmap load_scaled(const QString& path, QSize box) {
    const QString key = QStringLiteral("%1@%2x%3")
                            .arg(path, QString::number(box.width()),
                                 QString::number(box.height()));
    QPixmap pixmap;
    if (QPixmapCache::find(key, &pixmap)) {
        return pixmap;
    }
    QImageReader reader(path);
    reader.setAutoTransform(true);
    QSize size = reader.size();
    if (size.isValid()) {
        // The scaled size applies before rotation.
        if (reader.transformation() & QImageIOHandler::TransformationRotate90) {
            box.transpose();
        }
        reader.setScaledSize(size.scaled(box, Qt::KeepAspectRatio));
    }
    const QImage image = reader.read();
    if (image.isNull()) {
        return {};
    }
    pixmap = QPixmap::fromImage(image);
    QPixmapCache::insert(key, pixmap);
    return pixmap;
}

QString default_library() {
    const QString env = qEnvironmentVariable("PLUTEUS_LIBRARY");
    if (!env.isEmpty()) {
        return env;
    }
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
           QStringLiteral("/pluteus");
}

} // namespace

CatalogWindow::CatalogWindow(QString library_dir) : library_dir_(std::move(library_dir)) {
    Ui::CatalogWindow ui;
    ui.setupUi(this);
    count_label_ = ui.countLabel;
    item_list_ = ui.itemList;
    cover_label_ = ui.coverLabel;
    details_label_ = ui.detailsLabel;
    photo_list_ = ui.photoList;
    ui.splitter->setStretchFactor(1, 2);
    connect(ui.refreshButton, &QPushButton::clicked, this, &CatalogWindow::refresh);
    connect(item_list_, &QListWidget::currentRowChanged, this,
            &CatalogWindow::show_selected_item);
    refresh();
}

void CatalogWindow::show_error(const QString& operation, pluteus_status_t status) {
    count_label_->setText(tr("%1: %2").arg(operation, describe(status)));
}

// Reopens the library so changes made elsewhere, such as by the CLI, are visible.
void CatalogWindow::refresh() {
    const QVariant selected = item_list_->currentItem()
        ? item_list_->currentItem()->data(kItemIdRole) : QVariant();
    item_list_->clear();
    repo_.reset();
    QPixmapCache::clear();

    pluteus_repo_t* raw_repo = nullptr;
    const QByteArray dir = library_dir_.toUtf8();
    if (const auto status = pluteus_repo_open(dir.constData(), &raw_repo); status != PLUTEUS_OK) {
        show_error(tr("Could not open %1").arg(library_dir_), status);
        return;
    }
    repo_.reset(raw_repo);

    uint64_t count = 0;
    if (const auto status = pluteus_repo_count(repo_.get(), &count); status != PLUTEUS_OK) {
        show_error(tr("Could not read the catalog"), status);
        return;
    }
    for (uint64_t index = 0; index < count; ++index) {
        pluteus_item_view_t item{};
        if (const auto status = pluteus_repo_item_at(repo_.get(), index, &item);
            status != PLUTEUS_OK) {
            show_error(tr("Could not read the catalog"), status);
            return;
        }
        auto* row = new QListWidgetItem(
            tr("%1 — %2 (%3)")
                .arg(QString::fromUtf8(item.title), QString::fromUtf8(item.creator),
                     QString::number(item.release_year)),
            item_list_);
        row->setData(kItemIdRole, QVariant::fromValue<qulonglong>(item.id));
        if (row->data(kItemIdRole) == selected) {
            item_list_->setCurrentItem(row);
        }
    }
    count_label_->setText(tr("%n item(s) in %1", nullptr, static_cast<int>(count))
                              .arg(library_dir_));
    if (!item_list_->currentItem() && count > 0) {
        item_list_->setCurrentRow(0);
    }
    show_selected_item();
}

void CatalogWindow::show_selected_item() {
    cover_label_->clear();
    details_label_->clear();
    photo_list_->clear();
    const auto* current = item_list_->currentItem();
    if (!repo_ || !current) {
        return;
    }
    const auto id = current->data(kItemIdRole).toULongLong();
    pluteus_item_view_t item{};
    uint64_t image_count = 0;
    if (const auto status = pluteus_repo_get(repo_.get(), id, &item); status != PLUTEUS_OK) {
        show_error(tr("Could not read item %1").arg(id), status);
        return;
    }
    QString notes = QString::fromUtf8(item.notes).toHtmlEscaped();
    notes.replace(QStringLiteral("\r\n"), QStringLiteral("<br>"));
    notes.replace(QChar('\n'), QStringLiteral("<br>"));
    notes.replace(QChar('\r'), QStringLiteral("<br>"));
    details_label_->setText(tr("<h2>%1</h2><p>%2</p><p>%3 · %4</p><p>%5</p><p>%6</p>")
                                 .arg(QString::fromUtf8(item.title).toHtmlEscaped(),
                                      QString::fromUtf8(item.creator).toHtmlEscaped(),
                                      type_name(item.type), QString::number(item.release_year),
                                      QString::fromUtf8(item.external_id).toHtmlEscaped(),
                                      notes));
    cover_label_->setText(tr("No cover"));
    if (const auto status = pluteus_image_count(repo_.get(), id, &image_count);
        status != PLUTEUS_OK) {
        show_error(tr("Could not read images for item %1").arg(id), status);
        return;
    }
    for (uint64_t index = 0; index < image_count; ++index) {
        pluteus_image_view_t image{};
        if (const auto status = pluteus_image_at(repo_.get(), id, index, &image);
            status != PLUTEUS_OK) {
            show_error(tr("Could not read images for item %1").arg(id), status);
            return;
        }
        const QString path = QString::fromUtf8(image.path);
        // Only a present copy is safe to load; anything else may point outside the library.
        const bool present = image.file_state == PLUTEUS_IMAGE_FILE_PRESENT;
        const bool missing = image.file_state == PLUTEUS_IMAGE_FILE_MISSING;
        if (image.role == PLUTEUS_IMAGE_COVER) {
            const QPixmap pixmap = present ? load_scaled(path, cover_label_->size()) : QPixmap();
            if (pixmap.isNull()) {
                cover_label_->setText(missing ? tr("Cover file missing")
                                              : tr("Cover cannot be displayed"));
            } else {
                cover_label_->setPixmap(pixmap);
            }
            cover_label_->setToolTip(path);
            continue;
        }
        const QPixmap pixmap = present ? load_scaled(path, photo_list_->iconSize()) : QPixmap();
        auto* row = new QListWidgetItem(photo_list_);
        const QString photo_name = tr("Photo %1").arg(photo_list_->count());
        row->setToolTip(path);
        if (pixmap.isNull()) {
            row->setText(tr("%1 — %2").arg(photo_name,
                                           missing ? tr("Missing") : tr("Unreadable")));
        } else {
            row->setText(photo_name);
            row->setIcon(QIcon(pixmap));
        }
        row->setData(Qt::AccessibleTextRole, row->text());
    }
}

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
