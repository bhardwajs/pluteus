#include "catalog_window.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QImage>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTextDocument>

#include <limits>
#include <source_location>

namespace {

void check(bool condition, std::source_location where = std::source_location::current()) {
    if (!condition) {
        qFatal("%s:%u: check failed", where.file_name(), where.line());
    }
}

template <typename T>
T& child(QWidget& parent, const char* name = nullptr) {
    auto* widget = parent.findChild<T*>(QLatin1StringView(name));
    if (!widget) {
        qFatal("Missing widget: %s (%s)", name ? name : "unnamed", T::staticMetaObject.className());
    }
    return *widget;
}

using Repo = std::unique_ptr<pluteus_repo_t, decltype(&pluteus_repo_destroy)>;

Repo open(const QString& path) {
    pluteus_repo_t* repo = nullptr;
    check(pluteus_repo_open(path.toUtf8().constData(), &repo) == PLUTEUS_OK);
    return Repo(repo, pluteus_repo_destroy);
}

QDialog& form(CatalogWindow& window, const char* action) {
    child<QPushButton>(window, action).click();
    auto& dialog = child<QDialog>(window, "itemForm");
    check(dialog.isVisible());
    return dialog;
}

void click(QDialog& dialog, QDialogButtonBox::StandardButton button) {
    child<QDialogButtonBox>(dialog).button(button)->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

uint64_t selection(QListWidget& list) {
    check(list.currentItem() != nullptr);
    return list.currentItem()->data(Qt::UserRole).toULongLong();
}

void create_and_edit(const QString& path, uint64_t& dvd_id) {
    CatalogWindow window(path);
    window.show();
    auto& list = child<QListWidget>(window, "itemList");
    auto& details = child<QLabel>(window, "detailsLabel");
    auto& edit = child<QPushButton>(window, "editButton");
    auto& remove = child<QPushButton>(window, "deleteButton");
    check(!edit.isEnabled() && !remove.isEnabled());
    const auto title = QStringLiteral("Caf\u00e9");
    const auto creator = QStringLiteral("Bj\u00f6rk");
    const auto external_id = QStringLiteral("\u76ee\u9332-42");
    const auto notes = QStringLiteral("\u7b2c\u4e00\u884c\n<\u00a0&>");
    uint64_t book_id = 0;
    for (const int32_t type : {PLUTEUS_MEDIA_BOOK, PLUTEUS_MEDIA_CD, PLUTEUS_MEDIA_DVD}) {
        auto& dialog = form(window, "addButton");
        auto& types = child<QComboBox>(dialog, "typeField");
        types.setCurrentIndex(types.findData(type));
        child<QLineEdit>(dialog, "titleField").setText(title);
        child<QLineEdit>(dialog, "creatorField").setText(creator);
        child<QLineEdit>(dialog, "externalIdField").setText(external_id);
        child<QPlainTextEdit>(dialog, "notesField").setPlainText(notes);
        auto& year = child<QLineEdit>(dialog, "yearField");
        if (type == PLUTEUS_MEDIA_BOOK) {
            year.setText(QStringLiteral("2147483648"));
            click(dialog, QDialogButtonBox::Save);
            check(dialog.isVisible() && child<QLabel>(dialog, "formError").isVisible());
            check(list.count() == 0);
            uint64_t count = 0;
            check(pluteus_repo_count(open(path).get(), &count) == PLUTEUS_OK && count == 0);
            year.setText(QString::number(std::numeric_limits<int32_t>::min()));
        }
        click(dialog, QDialogButtonBox::Save);
        const auto id = selection(list);
        check(details.text().contains(title) &&
              details.text().contains(QStringLiteral("&lt;\u00a0&amp;&gt;")));
        const auto repo = open(path);
        pluteus_item_view_t item{};
        check(pluteus_repo_get(repo.get(), id, &item) == PLUTEUS_OK);
        check(item.type == type && QString::fromUtf8(item.title) == title &&
              QString::fromUtf8(item.creator) == creator &&
              QString::fromUtf8(item.external_id) == external_id &&
              QString::fromUtf8(item.notes) == notes);
        if (type == PLUTEUS_MEDIA_BOOK) {
            check(item.release_year == std::numeric_limits<int32_t>::min());
            book_id = id;
        } else if (type == PLUTEUS_MEDIA_DVD) {
            dvd_id = id;
        }
    }
    check(list.count() == 3 && list.currentRow() == 2 && edit.isEnabled() && remove.isEnabled());
    auto* current = list.currentItem();
    list.setCurrentItem(current, QItemSelectionModel::Toggle);
    check(list.currentItem() == current && list.selectedItems().empty());
    check(!edit.isEnabled() && !remove.isEnabled() && details.text().isEmpty());
    edit.click();
    check(!window.findChild<QDialog*>("itemForm"));
    child<QPushButton>(window, "refreshButton").click();
    current = list.currentItem();
    check(current && current->data(Qt::UserRole).toULongLong() == dvd_id);
    check(list.selectedItems().empty() && !edit.isEnabled() && !remove.isEnabled());
    list.setCurrentItem(current, QItemSelectionModel::Select);
    check(selection(list) == dvd_id && edit.isEnabled() && remove.isEnabled());
    {
        auto& dialog = form(window, "editButton");
        check(child<QComboBox>(dialog, "typeField").currentData().toInt() == PLUTEUS_MEDIA_DVD);
        check(child<QLineEdit>(dialog, "titleField").text() == title);
        check(child<QLineEdit>(dialog, "creatorField").text() == creator);
        check(child<QLineEdit>(dialog, "yearField").text() == QStringLiteral("0"));
        check(child<QLineEdit>(dialog, "externalIdField").text() == external_id);
        const auto* document = child<QPlainTextEdit>(dialog, "notesField").document();
        check(document->toRawText() == QStringLiteral("\u7b2c\u4e00\u884c\u2029<\u00a0&>"));
        child<QLineEdit>(dialog, "titleField").setText(QStringLiteral("Uncommitted"));
        click(dialog, QDialogButtonBox::Cancel);
        check(selection(list) == dvd_id && details.text().contains(title));
        const auto repo = open(path);
        pluteus_item_view_t item{};
        check(pluteus_repo_get(repo.get(), dvd_id, &item) == PLUTEUS_OK &&
              QString::fromUtf8(item.title) == title);
    }
    {
        const auto repo = open(path);
        check(pluteus_repo_update(repo.get(), dvd_id, PLUTEUS_MEDIA_DVD, title.toUtf8().constData(),
                                 creator.toUtf8().constData(), 0, external_id.toUtf8().constData(),
                                 "original\r\nnotes") == PLUTEUS_OK);
        auto& dialog = form(window, "editButton");
        auto& types = child<QComboBox>(dialog, "typeField");
        types.setCurrentIndex(types.findData(PLUTEUS_MEDIA_CD));
        child<QLineEdit>(dialog, "titleField").setText(QStringLiteral("A revised title"));
        click(dialog, QDialogButtonBox::Save);
        check(selection(list) == dvd_id && list.currentRow() == 0);
        check(details.text().contains(QStringLiteral("A revised title")));
        pluteus_item_view_t item{};
        check(pluteus_repo_get(repo.get(), book_id, &item) == PLUTEUS_OK &&
              QString::fromUtf8(item.title) == title && item.type == PLUTEUS_MEDIA_BOOK);
    }
    remove.click();
    auto& cancel_delete = child<QMessageBox>(window);
    check(cancel_delete.defaultButton() == cancel_delete.button(QMessageBox::Cancel));
    cancel_delete.button(QMessageBox::Cancel)->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    check(selection(list) == dvd_id && list.count() == 3);
    list.setCurrentRow(1);
    check(selection(list) == book_id);
    const QString book_text = list.item(1)->text();
    list.setCurrentRow(0, QItemSelectionModel::NoUpdate);
    check(list.selectedItems() == QList{list.item(1)} && list.currentRow() == 0);
    remove.click();
    auto& confirm_delete = child<QMessageBox>(window);
    check(confirm_delete.text().contains(book_text) &&
          !confirm_delete.text().contains(list.item(0)->text()));
    for (auto* button : confirm_delete.buttons()) {
        if (confirm_delete.buttonRole(button) == QMessageBox::DestructiveRole) {
            button->click();
            break;
        }
    }
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    check(list.count() == 2 && !list.currentItem() && details.text().isEmpty());
    check(!edit.isEnabled() && !remove.isEnabled());
    pluteus_item_view_t deleted{};
    check(pluteus_repo_get(open(path).get(), book_id, &deleted) == PLUTEUS_NOT_FOUND);
}

void reopen_and_check_failed_write(const QString& path, uint64_t edited_id) {
    CatalogWindow window(path);
    window.show();
    auto& list = child<QListWidget>(window, "itemList");
    check(list.count() == 2 && selection(list) == edited_id);
    const auto repo = open(path);
    pluteus_item_view_t item{};
    check(pluteus_repo_get(repo.get(), edited_id, &item) == PLUTEUS_OK);
    check(item.type == PLUTEUS_MEDIA_CD &&
          QString::fromUtf8(item.title) == QStringLiteral("A revised title") &&
          QByteArray(item.notes) == "original\r\nnotes");
    auto& dialog = form(window, "editButton");
    auto& title = child<QLineEdit>(dialog, "titleField");
    title.setText(QStringLiteral("Not saved"));
    check(pluteus_repo_remove(repo.get(), edited_id) == PLUTEUS_OK);
    click(dialog, QDialogButtonBox::Save);
    check(dialog.isVisible() && child<QLabel>(dialog, "formError").text().contains(QStringLiteral("not found")));
    check(title.text() == QStringLiteral("Not saved") && selection(list) == edited_id);
    check(!list.currentItem()->text().contains(title.text()));
    click(dialog, QDialogButtonBox::Cancel);
    child<QPushButton>(window, "refreshButton").click();
    check(list.count() == 1 && selection(list) != edited_id);
}

void preserve_leading_bom(const QString& path) {
    const QByteArray title("\xef\xbb\xbfTitle", 8);
    const QByteArray creator("\xef\xbb\xbf" "Creator", 10);
    const QByteArray external_id("\xef\xbb\xbf" "External", 11);
    const QByteArray notes("\xef\xbb\xbfNotes", 8);
    const auto repo = open(path);
    uint64_t id = 0;
    check(pluteus_repo_add(repo.get(), PLUTEUS_MEDIA_BOOK, title.constData(), creator.constData(),
                          2000, external_id.constData(), notes.constData(), &id) == PLUTEUS_OK);
    CatalogWindow window(path);
    window.show();
    auto& list = child<QListWidget>(window, "itemList");
    QListWidgetItem* item_row = nullptr;
    for (int row = 0; row < list.count(); ++row) {
        if (list.item(row)->data(Qt::UserRole).toULongLong() == id) {
            item_row = list.item(row);
            break;
        }
    }
    check(item_row != nullptr);
    list.setCurrentItem(item_row);
    auto& dialog = form(window, "editButton");
    const QChar bom(0xfeff);
    check(child<QLineEdit>(dialog, "titleField").text().startsWith(bom));
    check(child<QLineEdit>(dialog, "creatorField").text().startsWith(bom));
    check(child<QLineEdit>(dialog, "externalIdField").text().startsWith(bom));
    check(child<QPlainTextEdit>(dialog, "notesField").document()->toRawText().startsWith(bom));
    child<QLineEdit>(dialog, "yearField").setText(QStringLiteral("2001"));
    click(dialog, QDialogButtonBox::Save);

    const auto reloaded = open(path);
    pluteus_item_view_t saved{};
    check(pluteus_repo_get(reloaded.get(), id, &saved) == PLUTEUS_OK);
    check(QByteArray(saved.title) == title && QByteArray(saved.creator) == creator &&
          QByteArray(saved.external_id) == external_id && QByteArray(saved.notes) == notes);
}

void choose_file(CatalogWindow& window, const char* action, const QString& file) {
    child<QPushButton>(window, action).click();
    auto& dialog = child<QFileDialog>(window);
    check(dialog.isVisible());
    if (file.isEmpty()) {
        dialog.reject();
    } else {
        dialog.selectFile(file);
        check(QMetaObject::invokeMethod(&dialog, "accept", Qt::DirectConnection));
    }
    check(!dialog.isVisible());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void dismiss_image_error(CatalogWindow& window, const QString& title) {
    auto& box = child<QMessageBox>(window, "imageError");
    check(box.isVisible() && box.isModal() && box.windowTitle() == title);
    box.button(QMessageBox::Ok)->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    check(!window.findChild<QMessageBox*>("imageError"));
}

void verify_restarted_images(const QString& path) {
    CatalogWindow window(path);
    window.show();
    child<QListWidget>(window, "itemList").setCurrentRow(1);
    const auto& cover = child<QLabel>(window, "coverLabel").pixmap();
    const auto& photos = child<QListWidget>(window, "photoList");
    check(!cover.isNull() && cover.toImage().pixelColor(0, 0) == QColor(Qt::green));
    check(photos.count() == 2);
    for (int row = 0; row < photos.count(); ++row) {
        check(!photos.item(row)->icon().pixmap(photos.iconSize()).isNull());
    }
}

void manage_images() {
    const QTemporaryDir library;
    const QTemporaryDir sources;
    check(library.isValid() && sources.isValid());
    uint64_t id = 0;
    check(pluteus_repo_add(open(library.path()).get(), PLUTEUS_MEDIA_BOOK, "Book", "Author",
                          2000, "", "", &id) == PLUTEUS_OK);
    uint64_t other = 0;
    check(pluteus_repo_add(open(library.path()).get(), PLUTEUS_MEDIA_CD, "Album", "Artist",
                          2000, "", "", &other) == PLUTEUS_OK);
    const QString first_cover = sources.filePath(QStringLiteral("couverture-\u00e9.bmp"));
    const QString photo = sources.filePath(QStringLiteral("photo.data"));
    const QString next_cover = sources.filePath(QStringLiteral("new-cover.bmp"));
    const QString invalid_path = sources.filePath(QStringLiteral("invalid.bmp"));
    QImage image(20, 30, QImage::Format_RGB32);
    for (const auto& [path, color] : {std::pair{first_cover, Qt::red}, std::pair{photo, Qt::blue},
                                      std::pair{next_cover, Qt::green}}) {
        image.fill(color);
        check(image.save(path, "BMP"));
    }
    {
        QFile invalid(invalid_path);
        check(invalid.open(QIODevice::WriteOnly) && invalid.write("not an image") == 12);
    }
    const auto image_count = [&] {
        uint64_t count = 0;
        check(pluteus_image_count(open(library.path()).get(), id, &count) == PLUTEUS_OK);
        return count;
    };
    QString managed_photo, managed_cover;
    {
        CatalogWindow window(library.path());
        window.show();
        auto& items = child<QListWidget>(window, "itemList");
        auto& photos = child<QListWidget>(window, "photoList");
        auto& cover = child<QLabel>(window, "coverLabel");
        auto& status = child<QLabel>(window, "countLabel");
        auto& set_cover = child<QPushButton>(window, "setCoverButton");
        auto& add_photo = child<QPushButton>(window, "addPhotoButton");
        auto& remove_cover = child<QPushButton>(window, "removeCoverButton");
        auto& remove_photo = child<QPushButton>(window, "removePhotoButton");
        check(selection(items) == other);
        items.clearSelection();
        check(!set_cover.isEnabled() && !add_photo.isEnabled() &&
              !remove_cover.isEnabled() && !remove_photo.isEnabled());
        items.setCurrentRow(1);
        check(selection(items) == id && set_cover.isEnabled() && add_photo.isEnabled());
        items.setCurrentRow(0, QItemSelectionModel::NoUpdate);
        choose_file(window, "setCoverButton", first_cover);
        check(selection(items) == id && remove_cover.isEnabled() && !cover.pixmap().isNull());
        choose_file(window, "addPhotoButton", photo);
        check(photos.count() == 1 && !photos.item(0)->icon().isNull());
        check(!remove_photo.isEnabled());
        photos.setCurrentRow(0);
        const QString before_cancel = status.text();
        choose_file(window, "addPhotoButton", {});
        check(status.text() == before_cancel && image_count() == 2 &&
              photos.count() == 1 && remove_photo.isEnabled());
        choose_file(window, "setCoverButton", invalid_path);
        dismiss_image_error(window, QStringLiteral("Could not set cover"));
        check(status.text().contains(QStringLiteral("not a JPEG")) &&
              image_count() == 2 && !cover.pixmap().isNull() && photos.count() == 1);
        choose_file(window, "setCoverButton", next_cover);
        check(selection(items) == id && image_count() == 3 &&
              cover.pixmap().toImage().pixelColor(0, 0) == QColor(Qt::green));
        check(photos.count() == 2 && !photos.item(1)->icon().isNull());

        const auto repo = open(library.path());
        pluteus_image_view_t view{};
        check(pluteus_image_at(repo.get(), id, 0, &view) == PLUTEUS_OK);
        managed_cover = QString::fromUtf8(view.path);
        check(pluteus_image_at(repo.get(), id, 1, &view) == PLUTEUS_OK);
        managed_photo = QString::fromUtf8(view.path);
        check(managed_cover != next_cover && managed_photo != photo);
    }
    check(QFile::remove(first_cover) && QFile::remove(photo) && QFile::remove(next_cover));

    QProcess restart;
    restart.setProcessChannelMode(QProcess::ForwardedChannels);
    restart.start(QCoreApplication::applicationFilePath(),
                  {QStringLiteral("--verify-restarted-images"), library.path()});
    if (!restart.waitForStarted()) {
        qFatal("Could not start image restart check: %s", qPrintable(restart.errorString()));
    }
    if (!restart.waitForFinished(10'000)) {
        restart.kill();
        restart.waitForFinished();
        qFatal("Image restart check did not finish");
    }
    check(restart.exitStatus() == QProcess::NormalExit && restart.exitCode() == 0);

    {
        CatalogWindow window(library.path());
        window.show();
        child<QListWidget>(window, "itemList").setCurrentRow(1);
        auto& photos = child<QListWidget>(window, "photoList");
        auto& cover = child<QLabel>(window, "coverLabel");
        check(photos.count() == 2);
        photos.setCurrentRow(0);
        photos.setCurrentRow(1, QItemSelectionModel::NoUpdate);
        child<QPushButton>(window, "removePhotoButton").click();
        check(image_count() == 2 && photos.count() == 1 && QFile::exists(managed_photo));
        const auto repo = open(library.path());
        pluteus_image_view_t remaining{};
        check(pluteus_image_at(repo.get(), id, 1, &remaining) == PLUTEUS_OK &&
              QString::fromUtf8(remaining.path) != managed_photo);
        child<QPushButton>(window, "removeCoverButton").click();
        check(image_count() == 1 && cover.text() == QStringLiteral("No cover") &&
              QFile::exists(managed_cover) && photos.count() == 1);
        check(QFile::remove(QString::fromUtf8(remaining.path)));
        child<QPushButton>(window, "refreshButton").click();
        check(photos.count() == 1 && photos.item(0)->text().contains(QStringLiteral("Missing")));
        photos.setCurrentRow(0);
        child<QPushButton>(window, "removePhotoButton").click();
        check(image_count() == 0 && photos.count() == 0);

        const QString stale = sources.filePath(QStringLiteral("stale.bmp"));
        check(image.save(stale, "BMP"));
        uint64_t stale_id = 0;
        check(pluteus_image_add_file(open(library.path()).get(), id, PLUTEUS_IMAGE_PHOTO,
                                     stale.toUtf8().constData(), &stale_id) == PLUTEUS_OK);
        child<QPushButton>(window, "refreshButton").click();
        check(photos.count() == 1);
        photos.setCurrentRow(0);
        check(pluteus_image_remove(open(library.path()).get(), stale_id) == PLUTEUS_OK);
        child<QPushButton>(window, "removePhotoButton").click();
        dismiss_image_error(window, QStringLiteral("Could not remove image"));
        check(child<QLabel>(window, "countLabel").text().startsWith(
                  QStringLiteral("Could not remove image")) && image_count() == 0);
    }
}

void search_titles(const QString& path) {
    const auto repo = open(path);
    const auto add = [&](const QString& title, const char* creator) {
        uint64_t id = 0;
        check(pluteus_repo_add(repo.get(), PLUTEUS_MEDIA_BOOK, title.toUtf8().constData(),
                              creator, 2000, "external", "notes", &id) == PLUTEUS_OK);
        return id;
    };
    const auto zulu = add(QStringLiteral("Zulu Caf\u00e9"), "Creator");
    const auto atlas = add(QStringLiteral("Atlas"), "Caf\xc3\xa9");
    const auto alpha = add(QStringLiteral("Alpha Caf\u00c9"), "Creator");

    CatalogWindow window(path);
    window.show();
    auto& list = child<QListWidget>(window, "itemList");
    auto& search = child<QLineEdit>(window, "titleSearch");
    auto& count = child<QLabel>(window, "countLabel");
    auto& details = child<QLabel>(window, "detailsLabel");
    auto& cover = child<QLabel>(window, "coverLabel");
    auto& photos = child<QListWidget>(window, "photoList");
    auto& edit = child<QPushButton>(window, "editButton");
    auto& remove = child<QPushButton>(window, "deleteButton");
    auto& refresh = child<QPushButton>(window, "refreshButton");
    const auto visible_ids = [&] {
        QList<uint64_t> ids;
        for (int row = 0; row < list.count(); ++row) {
            if (!list.item(row)->isHidden()) {
                ids.append(list.item(row)->data(Qt::UserRole).toULongLong());
            }
        }
        return ids;
    };
    const auto no_selection = [&] {
        check(!list.currentItem() && list.selectedItems().empty());
        check(details.text().isEmpty() && cover.text().isEmpty() && photos.count() == 0);
        check(!edit.isEnabled() && !remove.isEnabled());
    };

    check(visible_ids() == QList{alpha, atlas, zulu});
    list.setCurrentRow(2);
    list.setCurrentRow(1, QItemSelectionModel::NoUpdate);
    check(selection(list) == atlas && list.selectedItems() == QList{list.item(2)});
    const auto beta = add(QStringLiteral("Beta Caf\u00e9"), "Creator");
    search.setText(QStringLiteral("aF\u00c9"));
    check(visible_ids() == QList{alpha, zulu});
    check(selection(list) == zulu && details.text().contains(QStringLiteral("Zulu")));
    check(edit.isEnabled() && remove.isEnabled());

    refresh.click();
    check(visible_ids() == QList{alpha, beta, zulu} && selection(list) == zulu);
    check(list.selectedItems() == QList{list.currentItem()} &&
          details.text().contains(QStringLiteral("Zulu")));
    auto& dialog = form(window, "editButton");
    child<QLineEdit>(dialog, "titleField").setText(QStringLiteral("Zulu renamed"));
    click(dialog, QDialogButtonBox::Save);
    check(visible_ids() == QList{alpha, beta});
    no_selection();

    list.setCurrentRow(0);
    search.setText(QStringLiteral("bETa"));
    check(visible_ids() == QList{beta});
    no_selection();
    search.setText(QStringLiteral("2000"));
    check(visible_ids().isEmpty() && count.text() == QStringLiteral("No matching titles"));
    no_selection();
    search.clear();
    check(visible_ids() == QList{alpha, atlas, beta, zulu});
    no_selection();

    check(pluteus_repo_remove(repo.get(), zulu) == PLUTEUS_OK);
    list.setCurrentRow(3);
    check(count.text().contains(QStringLiteral("not found")));
    search.setText(QStringLiteral("zULu"));
    check(count.text().contains(QStringLiteral("not found")));
}

} // namespace

int main(int argc, char** argv) {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() == 3 && args.at(1) == QStringLiteral("--verify-restarted-images")) {
        verify_restarted_images(args.at(2));
        return 0;
    }
    const QTemporaryDir library;
    check(library.isValid());
    uint64_t edited_id = 0;
    create_and_edit(library.path(), edited_id);
    reopen_and_check_failed_write(library.path(), edited_id);
    preserve_leading_bom(library.path());
    manage_images();
    const QTemporaryDir search_library;
    check(search_library.isValid());
    search_titles(search_library.path());
}
