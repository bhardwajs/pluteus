#pragma once

#include "pluteus/c_api.h"

#include <QString>
#include <QWidget>

#include <memory>

class QLabel;
class QListWidget;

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
    void clear_details();
    void show_error(const QString& operation, pluteus_status_t status);

    QString library_dir_;
    QLabel* count_label_;
    QListWidget* item_list_;
    QLabel* cover_label_;
    QLabel* details_label_;
    QListWidget* photo_list_;
};
