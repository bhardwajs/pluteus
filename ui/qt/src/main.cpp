#include "catalog_window.hpp"
#include "ui_catalog.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFile>
#include <QImageReader>
#include <QPixmap>
#include <QPixmapCache>
#include <QSignalBlocker>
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
    case PLUTEUS_JOURNAL_UNAVAILABLE:
        return QObject::tr("SQLite cannot create the catalog's journal or WAL sidecar files. "
                           "Close all applications using the catalog, then copy the entire "
                           "library to a writable directory and open the copy.");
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

QString path_tooltip(const QString& path) {
    return QStringLiteral("<pre>%1</pre>").arg(path.toHtmlEscaped());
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

CatalogWindow::Repo CatalogWindow::open_repo() {
    pluteus_repo_t* raw_repo = nullptr;
    const QByteArray dir = library_dir_.toUtf8();
    if (const auto status = pluteus_repo_open(dir.constData(), &raw_repo); status != PLUTEUS_OK) {
        show_error(tr("Could not open %1").arg(library_dir_), status);
    }
    return Repo(raw_repo, pluteus_repo_destroy);
}

// Reopens the library so changes made elsewhere, such as by the CLI, are visible.
void CatalogWindow::refresh() {
    const QSignalBlocker block_selection(item_list_);
    const QVariant selected = item_list_->currentItem()
        ? item_list_->currentItem()->data(kItemIdRole) : QVariant();
    item_list_->clear();
    clear_details();
    QPixmapCache::clear();

    auto repo = open_repo();
    if (!repo) {
        return;
    }
    uint64_t count = 0;
    if (const auto status = pluteus_repo_count(repo.get(), &count); status != PLUTEUS_OK) {
        show_error(tr("Could not read the catalog"), status);
        return;
    }
    QListWidgetItem* restored = nullptr;
    for (uint64_t index = 0; index < count; ++index) {
        pluteus_item_summary_t item{};
        if (const auto status = pluteus_repo_summary_at(repo.get(), index, &item);
            status != PLUTEUS_OK) {
            item_list_->clear();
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
            restored = row;
        }
    }
    repo.reset();
    item_list_->setCurrentItem(restored ? restored : item_list_->item(0));
    show_selected_item();
}

void CatalogWindow::clear_details() {
    cover_label_->clear();
    cover_label_->setToolTip(QString());
    details_label_->clear();
    photo_list_->clear();
}

void CatalogWindow::show_selected_item() {
    clear_details();
    count_label_->setText(tr("%n item(s) in %1", nullptr, item_list_->count()).arg(library_dir_));
    const auto* current = item_list_->currentItem();
    if (!current) {
        return;
    }
    const auto repo = open_repo();
    if (!repo) {
        return;
    }
    const auto id = current->data(kItemIdRole).toULongLong();
    pluteus_item_view_t item{};
    uint64_t image_count = 0;
    if (const auto status = pluteus_repo_get(repo.get(), id, &item); status != PLUTEUS_OK) {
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
    if (const auto status = pluteus_image_count(repo.get(), id, &image_count);
        status != PLUTEUS_OK) {
        show_error(tr("Could not read images for item %1").arg(id), status);
        return;
    }
    for (uint64_t index = 0; index < image_count; ++index) {
        pluteus_image_view_t image{};
        if (const auto status = pluteus_image_at(repo.get(), id, index, &image);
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
            cover_label_->setToolTip(path_tooltip(path));
            continue;
        }
        const QPixmap pixmap = present ? load_scaled(path, photo_list_->iconSize()) : QPixmap();
        auto* row = new QListWidgetItem(photo_list_);
        const QString photo_name = tr("Photo %1").arg(photo_list_->count());
        row->setToolTip(path_tooltip(path));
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
