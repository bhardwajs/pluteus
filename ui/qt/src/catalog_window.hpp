#pragma once

#include <QWidget>

class QLabel;

class CatalogWindow final : public QWidget {
    Q_OBJECT

public:
    CatalogWindow();

private slots:
    void refresh();

private:
    QLabel* count_label_;
};
