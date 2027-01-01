#include "catalog_window.hpp"
#include "ui_catalog.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QImageReader>
#include <QLineEdit>
#include <QMessageBox>
#include <QPixmap>
#include <QPixmapCache>
#include <QPlainTextEdit>
#include <QSignalBlocker>
#include <QStringConverter>
#include <QTextDocument>

#include <limits>

namespace {

constexpr int kItemIdRole = Qt::UserRole;
constexpr int kItemTitleRole = Qt::UserRole + 1;
constexpr int kImageIdRole = Qt::UserRole;

QString describe(pluteus_status_t status) {
    switch (status) {
    case PLUTEUS_INVALID_ARGUMENT:
        return QObject::tr("invalid catalog input");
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
    case PLUTEUS_UNSUPPORTED_FORMAT:
        return QObject::tr("not a JPEG, PNG, GIF, WebP or BMP image");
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

QString decode_utf8(const char* value) {
    QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::ConvertInitialBom);
    return decoder(QByteArray(value));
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

QString path_tooltip(const QString& path) {
    return QStringLiteral("<pre>%1</pre>").arg(path.toHtmlEscaped());
}

QLineEdit* item_text_field(QDialog* dialog, const QString& name, const QString& text) {
    auto* field = new QLineEdit(dialog);
    field->setObjectName(name);
    field->setMaxLength(std::numeric_limits<int>::max());
    field->setText(text);
    return field;
}

} // namespace

CatalogWindow::CatalogWindow(QString library_dir) : library_dir_(std::move(library_dir)) {
    Ui::CatalogWindow ui;
    ui.setupUi(this);
    title_search_ = ui.titleSearch;
    count_label_ = ui.countLabel;
    item_list_ = ui.itemList;
    cover_label_ = ui.coverLabel;
    details_label_ = ui.detailsLabel;
    photo_list_ = ui.photoList;
    edit_button_ = ui.editButton;
    delete_button_ = ui.deleteButton;
    set_cover_button_ = ui.setCoverButton;
    remove_cover_button_ = ui.removeCoverButton;
    add_photo_button_ = ui.addPhotoButton;
    remove_photo_button_ = ui.removePhotoButton;
    ui.splitter->setStretchFactor(1, 2);
    connect(ui.refreshButton, &QPushButton::clicked, this, &CatalogWindow::refresh);
    connect(ui.addButton, &QPushButton::clicked, this, [this] { open_item_form(std::nullopt); });
    connect(edit_button_, &QPushButton::clicked, this, [this] {
        if (const auto id = selected_id()) {
            open_item_form(id);
        }
    });
    connect(delete_button_, &QPushButton::clicked, this, &CatalogWindow::confirm_delete);
    connect(set_cover_button_, &QPushButton::clicked, this,
            [this] { choose_image(PLUTEUS_IMAGE_COVER); });
    connect(add_photo_button_, &QPushButton::clicked, this,
            [this] { choose_image(PLUTEUS_IMAGE_PHOTO); });
    connect(remove_cover_button_, &QPushButton::clicked, this, [this] {
        if (cover_id_) {
            remove_image(*cover_id_);
        }
    });
    connect(remove_photo_button_, &QPushButton::clicked, this, [this] {
        const auto selected = photo_list_->selectedItems();
        if (selected.size() == 1) {
            remove_image(selected.front()->data(kImageIdRole).toULongLong());
        }
    });
    connect(photo_list_, &QListWidget::itemSelectionChanged, this, [this] {
        remove_photo_button_->setEnabled(photo_list_->selectedItems().size() == 1);
    });
    connect(title_search_, &QLineEdit::textChanged, this, &CatalogWindow::apply_title_filter);
    connect(item_list_, &QListWidget::itemSelectionChanged, this,
            &CatalogWindow::show_selected_item);
    refresh();
}

void CatalogWindow::show_error(const QString& operation, pluteus_status_t status) {
    status_error_ = true;
    count_label_->setText(tr("%1: %2").arg(operation, describe(status)));
}

void CatalogWindow::show_image_error(const QString& operation, pluteus_status_t status) {
    show_error(operation, status);
    auto* box = new QMessageBox(QMessageBox::Warning, operation, describe(status) + QChar('.'),
                                QMessageBox::Ok, this);
    box->setObjectName(QStringLiteral("imageError"));
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open();
}

CatalogWindow::Repo CatalogWindow::open_repo() {
    pluteus_status_t status;
    auto repo = open_repo(status);
    if (!repo) {
        show_error(tr("Could not open %1").arg(library_dir_), status);
    }
    return repo;
}

CatalogWindow::Repo CatalogWindow::open_repo(pluteus_status_t& status) const {
    pluteus_repo_t* raw_repo = nullptr;
    const QByteArray dir = library_dir_.toUtf8();
    status = pluteus_repo_open(dir.constData(), &raw_repo);
    return Repo(raw_repo, pluteus_repo_destroy);
}

// Reopens the library so changes made elsewhere, such as by the CLI, are visible.
void CatalogWindow::refresh() {
    const auto* current = item_list_->currentItem();
    const auto current_id = current ? std::optional(current->data(kItemIdRole).toULongLong())
                                    : std::nullopt;
    reload(current_id, true, !current || current->isSelected());
}

QListWidgetItem* CatalogWindow::selected_row() const {
    const auto selected = item_list_->selectedItems();
    return selected.size() == 1 ? selected.front() : nullptr;
}

std::optional<uint64_t> CatalogWindow::selected_id() const {
    if (const auto* row = selected_row()) {
        return row->data(kItemIdRole).toULongLong();
    }
    return std::nullopt;
}

void CatalogWindow::apply_title_filter() {
    if (!title_search_->isEnabled()) {
        return;
    }
    const QSignalBlocker block_selection(item_list_);
    auto* selected = selected_row();
    filter_rows();
    if (const auto* current = item_list_->currentItem(); current && current->isHidden()) {
        if (selected && !selected->isHidden()) {
            item_list_->setCurrentItem(selected, QItemSelectionModel::NoUpdate);
        } else {
            item_list_->selectionModel()->clearCurrentIndex();
        }
    }
    if (selected && selected->isHidden()) {
        item_list_->clearSelection();
        show_selected_item();
    } else if (!status_error_) {
        update_count_label();
    }
}

QListWidgetItem* CatalogWindow::filter_rows() {
    const QString query = title_search_->text();
    QListWidgetItem* first_match = nullptr;
    visible_count_ = 0;
    for (int index = 0; index < item_list_->count(); ++index) {
        auto* row = item_list_->item(index);
        const bool matches = row->data(kItemTitleRole).toString()
                                 .contains(query, Qt::CaseInsensitive);
        row->setHidden(!matches);
        if (matches) {
            if (!first_match) {
                first_match = row;
            }
            ++visible_count_;
        }
    }
    return first_match;
}

void CatalogWindow::update_count_label() {
    status_error_ = false;
    if (title_search_->text().isEmpty()) {
        count_label_->setText(tr("%n item(s) in %1", nullptr, visible_count_).arg(library_dir_));
    } else if (visible_count_ == 0) {
        count_label_->setText(tr("No matching titles"));
    } else {
        count_label_->setText(tr("%n matching title(s)", nullptr, visible_count_));
    }
}

// Restores `current` as the current row, selecting it unless `select_current` is false.
void CatalogWindow::reload(std::optional<uint64_t> current, bool select_first,
                           bool select_current) {
    const QSignalBlocker block_selection(item_list_);
    item_list_->clear();
    clear_details();
    edit_button_->setEnabled(false);
    delete_button_->setEnabled(false);
    QPixmapCache::clear();

    auto repo = open_repo();
    if (!repo) {
        title_search_->setEnabled(false);
        return;
    }
    uint64_t count = 0;
    if (const auto status = pluteus_repo_count(repo.get(), &count); status != PLUTEUS_OK) {
        title_search_->setEnabled(false);
        show_error(tr("Could not read the catalog"), status);
        return;
    }
    QListWidgetItem* restored = nullptr;
    for (uint64_t index = 0; index < count; ++index) {
        pluteus_item_summary_t item{};
        if (const auto status = pluteus_repo_summary_at(repo.get(), index, &item);
            status != PLUTEUS_OK) {
            item_list_->clear();
            title_search_->setEnabled(false);
            show_error(tr("Could not read the catalog"), status);
            return;
        }
        const QString title = QString::fromUtf8(item.title);
        auto* row = new QListWidgetItem(
            tr("%1 — %2 (%3)")
                .arg(title, QString::fromUtf8(item.creator), QString::number(item.release_year)),
            item_list_);
        row->setData(kItemIdRole, QVariant::fromValue<qulonglong>(item.id));
        row->setData(kItemTitleRole, title);
        if (item.id == current) {
            restored = row;
        }
    }
    repo.reset();
    title_search_->setEnabled(true);
    auto* first_match = filter_rows();
    if (restored && !restored->isHidden()) {
        item_list_->setCurrentItem(restored, select_current ? QItemSelectionModel::ClearAndSelect
                                                            : QItemSelectionModel::NoUpdate);
    } else if (!restored && select_first) {
        item_list_->setCurrentItem(first_match);
    } else {
        item_list_->setCurrentItem(nullptr);
    }
    show_selected_item();
}

void CatalogWindow::open_item_form(std::optional<uint64_t> id) {
    int32_t type = PLUTEUS_MEDIA_BOOK;
    int32_t year = 0;
    QString title, creator, external_id, notes;
    if (id) {
        const auto repo = open_repo();
        if (!repo) {
            return;
        }
        pluteus_item_view_t item{};
        if (const auto status = pluteus_repo_get(repo.get(), *id, &item); status != PLUTEUS_OK) {
            show_error(tr("Could not read item %1").arg(*id), status);
            return;
        }
        type = item.type;
        year = item.release_year;
        title = decode_utf8(item.title);
        creator = decode_utf8(item.creator);
        external_id = decode_utf8(item.external_id);
        notes = decode_utf8(item.notes);
    }

    auto* dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName(QStringLiteral("itemForm"));
    dialog->setWindowTitle(id ? tr("Edit item") : tr("Add item"));
    auto* form = new QFormLayout(dialog);
    auto* type_field = new QComboBox(dialog);
    type_field->setObjectName(QStringLiteral("typeField"));
    for (const int32_t value : {PLUTEUS_MEDIA_BOOK, PLUTEUS_MEDIA_CD, PLUTEUS_MEDIA_DVD}) {
        type_field->addItem(type_name(value), value);
    }
    type_field->setCurrentIndex(type_field->findData(type));
    auto* title_field = item_text_field(dialog, QStringLiteral("titleField"), title);
    auto* creator_field = item_text_field(dialog, QStringLiteral("creatorField"), creator);
    auto* year_field = item_text_field(dialog, QStringLiteral("yearField"), QString::number(year));
    auto* external_id_field = item_text_field(dialog, QStringLiteral("externalIdField"), external_id);
    auto* notes_field = new QPlainTextEdit(notes, dialog);
    notes_field->setObjectName(QStringLiteral("notesField"));
    form->addRow(tr("T&ype"), type_field);
    form->addRow(tr("&Title"), title_field);
    form->addRow(tr("&Creator"), creator_field);
    form->addRow(tr("&Release year"), year_field);
    form->addRow(tr("E&xternal ID"), external_id_field);
    form->addRow(tr("&Notes"), notes_field);
    auto* error = new QLabel(dialog);
    error->setObjectName(QStringLiteral("formError"));
    error->setTextFormat(Qt::PlainText);
    error->setWordWrap(true);
    error->hide();
    form->addRow(error);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, dialog,
            [=, this, initial_notes = notes_field->document()->toRawText()] {
        const auto report = [error](const QString& message) {
            error->setText(message);
            error->show();
        };
        bool valid_year = false;
        const int32_t new_year = year_field->text().toInt(&valid_year);
        if (!valid_year) {
            report(tr("Release year must be a whole number from %1 to %2.")
                       .arg(std::numeric_limits<int32_t>::min())
                       .arg(std::numeric_limits<int32_t>::max()));
            year_field->setFocus();
            return;
        }
        const auto new_type = type_field->currentData().toInt();
        const QByteArray new_title = title_field->text().toUtf8();
        const QByteArray new_creator = creator_field->text().toUtf8();
        const QByteArray new_external_id = external_id_field->text().toUtf8();
        QString entered_notes = notes_field->document()->toRawText();
        // Keep untouched line endings, and avoid toPlainText(), which replaces nonbreaking spaces.
        if (entered_notes == initial_notes) {
            entered_notes = notes;
        } else {
            entered_notes.replace(QChar::ParagraphSeparator, QChar('\n'));
        }
        const QByteArray new_notes = entered_notes.toUtf8();
        if (new_title.contains('\0') || new_creator.contains('\0') ||
            new_external_id.contains('\0') || new_notes.contains('\0')) {
            report(tr("Item text cannot contain a NUL character."));
            return;
        }
        pluteus_status_t status;
        auto repo = open_repo(status);
        if (!repo) {
            report(tr("Could not open %1: %2").arg(library_dir_, describe(status)));
            return;
        }
        uint64_t saved_id = id.value_or(0);
        if (id) {
            status = pluteus_repo_update(repo.get(), *id, new_type, new_title.constData(),
                                         new_creator.constData(), new_year,
                                         new_external_id.constData(), new_notes.constData());
        } else {
            status = pluteus_repo_add(repo.get(), new_type, new_title.constData(),
                                      new_creator.constData(), new_year,
                                      new_external_id.constData(), new_notes.constData(), &saved_id);
        }
        if (status != PLUTEUS_OK) {
            report(tr("Could not save item: %1").arg(describe(status)));
            return;
        }
        repo.reset();
        dialog->accept();
        reload(saved_id, false);
    });
    dialog->open();
}

void CatalogWindow::confirm_delete() {
    const auto* row = selected_row();
    if (!row) {
        return;
    }
    const std::optional<uint64_t> id = row->data(kItemIdRole).toULongLong();
    auto* confirmation = new QMessageBox(QMessageBox::Question, tr("Delete item"),
                                         tr("Delete this item from the catalog?\n\n%1")
                                             .arg(row->text()),
                                         QMessageBox::NoButton, this);
    confirmation->setTextFormat(Qt::PlainText);
    confirmation->setAttribute(Qt::WA_DeleteOnClose);
    auto* cancel = confirmation->addButton(QMessageBox::Cancel);
    auto* remove = confirmation->addButton(tr("Delete"), QMessageBox::DestructiveRole);
    confirmation->setDefaultButton(cancel);
    confirmation->setEscapeButton(cancel);
    connect(confirmation, &QMessageBox::finished, this, [this, confirmation, remove, id](int) {
        if (confirmation->clickedButton() != remove) {
            return;
        }
        auto repo = open_repo();
        if (!repo) {
            return;
        }
        if (const auto status = pluteus_repo_remove(repo.get(), *id); status != PLUTEUS_OK) {
            show_error(tr("Could not delete item %1").arg(*id), status);
            return;
        }
        repo.reset();
        reload(std::nullopt, false);
    });
    confirmation->open();
}

void CatalogWindow::choose_image(int32_t role) {
    const auto id = selected_id();
    if (!id) {
        return;
    }
    const bool cover = role == PLUTEUS_IMAGE_COVER;
    auto* dialog = new QFileDialog(this, cover ? tr("Set cover") : tr("Add photo"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFileMode(QFileDialog::ExistingFile);
    connect(dialog, &QFileDialog::fileSelected, this, [this, id = *id, role, cover](const QString& path) {
        pluteus_status_t status;
        auto repo = open_repo(status);
        if (!repo) {
            show_image_error(tr("Could not open %1").arg(library_dir_), status);
            return;
        }
        const QByteArray source = path.toUtf8();
        status = pluteus_image_add_file(repo.get(), id, role, source.constData(), nullptr);
        if (status != PLUTEUS_OK) {
            show_image_error(cover ? tr("Could not set cover") : tr("Could not add photo"), status);
            return;
        }
        repo.reset();
        reload(id, false);
    });
    dialog->open();
}

void CatalogWindow::remove_image(uint64_t image_id) {
    const auto item_id = selected_id();
    if (!item_id) {
        return;
    }
    pluteus_status_t status;
    auto repo = open_repo(status);
    if (!repo) {
        show_image_error(tr("Could not open %1").arg(library_dir_), status);
        return;
    }
    if (status = pluteus_image_remove(repo.get(), image_id); status != PLUTEUS_OK) {
        show_image_error(tr("Could not remove image"), status);
        return;
    }
    repo.reset();
    reload(item_id, false);
}

void CatalogWindow::clear_details() {
    cover_id_.reset();
    cover_label_->clear();
    cover_label_->setToolTip(QString());
    details_label_->clear();
    photo_list_->clear();
    set_cover_button_->setEnabled(false);
    remove_cover_button_->setEnabled(false);
    add_photo_button_->setEnabled(false);
    remove_photo_button_->setEnabled(false);
}

void CatalogWindow::show_selected_item() {
    clear_details();
    update_count_label();
    const auto id = selected_id();
    edit_button_->setEnabled(id.has_value());
    delete_button_->setEnabled(id.has_value());
    if (!id) {
        return;
    }
    const auto repo = open_repo();
    if (!repo) {
        return;
    }
    pluteus_item_view_t item{};
    uint64_t image_count = 0;
    if (const auto status = pluteus_repo_get(repo.get(), *id, &item); status != PLUTEUS_OK) {
        show_error(tr("Could not read item %1").arg(*id), status);
        return;
    }
    set_cover_button_->setEnabled(true);
    add_photo_button_->setEnabled(true);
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
    if (const auto status = pluteus_image_count(repo.get(), *id, &image_count);
        status != PLUTEUS_OK) {
        show_error(tr("Could not read images for item %1").arg(*id), status);
        return;
    }
    for (uint64_t index = 0; index < image_count; ++index) {
        pluteus_image_view_t image{};
        if (const auto status = pluteus_image_at(repo.get(), *id, index, &image);
            status != PLUTEUS_OK) {
            show_error(tr("Could not read images for item %1").arg(*id), status);
            return;
        }
        const QString path = QString::fromUtf8(image.path);
        // Only a present copy is safe to load; anything else may point outside the library.
        const bool present = image.file_state == PLUTEUS_IMAGE_FILE_PRESENT;
        const bool missing = image.file_state == PLUTEUS_IMAGE_FILE_MISSING;
        if (image.role == PLUTEUS_IMAGE_COVER) {
            cover_id_ = image.id;
            remove_cover_button_->setEnabled(true);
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
        row->setData(kImageIdRole, QVariant::fromValue<qulonglong>(image.id));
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
