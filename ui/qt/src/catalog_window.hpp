#pragma once

#include "pluteus/c_api.h"

#include <QString>
#include <QWidget>

#include <memory>
#include <optional>

class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;

class CatalogWindow final : public QWidget {
    Q_OBJECT

public:
    explicit CatalogWindow(QString library_dir);

private slots:
    void refresh();
    void show_selected_item();

private:
    using Repo = std::unique_ptr<pluteus_repo_t, decltype(&pluteus_repo_destroy)>;

    Repo open_repo();
    Repo open_repo(pluteus_status_t& status) const;
    QListWidgetItem* selected_row() const;
    std::optional<uint64_t> selected_id() const;
    void apply_title_filter();
    QListWidgetItem* filter_rows();
    void update_count_label();
    void reload(std::optional<uint64_t> current, bool select_first, bool select_current = true);
    void open_item_form(std::optional<uint64_t> id);
    void confirm_delete();
    void choose_image(int32_t role);
    void remove_image(uint64_t image_id);
    void clear_details();
    void show_error(const QString& operation, pluteus_status_t status);
    void show_image_error(const QString& operation, pluteus_status_t status);

    QString library_dir_;
    QLineEdit* title_search_;
    int visible_count_ = 0;
    bool status_error_ = false;
    QLabel* count_label_;
    QListWidget* item_list_;
    QLabel* cover_label_;
    QLabel* details_label_;
    QListWidget* photo_list_;
    QPushButton* edit_button_;
    QPushButton* delete_button_;
    QPushButton* set_cover_button_;
    QPushButton* remove_cover_button_;
    QPushButton* add_photo_button_;
    QPushButton* remove_photo_button_;
    std::optional<uint64_t> cover_id_;
};
