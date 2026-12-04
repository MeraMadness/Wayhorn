#include "configdlg.h"
#include "ui_configdlg.h"

#include "executedlg.h"
#include "shortcutedit.h"

#include <QListWidgetItem>

ConfigDlg::ConfigDlg(QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::ConfigDlg)
{
    ui->setupUi(this);

    connect(this, &QDialog::accepted, this, &ConfigDlg::onApplied);

    connect(ui->addShortcut, &QPushButton::clicked, this, &ConfigDlg::addShortcut);
    connect(ui->removeShortcut, &QPushButton::clicked, this, &ConfigDlg::removeShortcut);
    connect(ui->modifyShortcut, &QPushButton::clicked, this, &ConfigDlg::modifyShortcut);

    connect(ui->autoPos, &QCheckBox::toggled, this, [&](bool checked){
        ui->x_spinbox->setEnabled(!checked);
        ui->y_spinbox->setEnabled(!checked);
    });
    connect(ui->listWidget, &QListWidget::currentItemChanged, this, [&](QListWidgetItem *currItem, QListWidgetItem *prevItem){
        Q_UNUSED(prevItem)
        ui->removeShortcut->setEnabled(currItem != nullptr);
        ui->modifyShortcut->setEnabled(currItem != nullptr);
    });

    QSettings settings;

    ui->autoPos->setChecked(settings.value("autoPos", true).toBool());

    ui->x_spinbox->setMaximum(100000);
    ui->y_spinbox->setMaximum(100000);

    ui->x_spinbox->setValue(settings.value("x", "").toInt());
    ui->y_spinbox->setValue(settings.value("y", "").toInt());

    foreach(QString shortcut, settings.value("shortcuts", "").toStringList()) {
        QStringList pair = shortcut.split("=");
        ui->listWidget->addItem(QString("%1 -> %2").arg(pair.first(), pair.last()));
    }

    show();
}

ConfigDlg::~ConfigDlg()
{
    delete ui;
}

void ConfigDlg::addShortcut()
{
    ShortcutEdit *edit = new ShortcutEdit(this);

    connect(edit, &ShortcutEdit::finished, this, [&](QString shortcut, QString shortcutTo){
        ui->listWidget->addItem(QString("%1 -> %2").arg(shortcut, shortcutTo));
    });
}
void ConfigDlg::removeShortcut()
{
    delete ui->listWidget->takeItem(ui->listWidget->currentRow());
}
void ConfigDlg::modifyShortcut()
{
    QListWidgetItem *shortcutDel = ui->listWidget->currentItem();
    QStringList pair = shortcutDel->text().split(" -> ");

    ShortcutEdit *edit = new ShortcutEdit(this, pair.first(), pair.last());

    connect(edit, &ShortcutEdit::finished, this, [&](QString shortcut, QString shortcutTo){
        shortcutDel->setText(QString("%1 -> %2").arg(shortcut, shortcutTo));
    });
}

void ConfigDlg::onApplied()
{
    QSettings settings;

    settings.setValue("autoPos", ui->autoPos->isChecked());

    settings.setValue("x", ui->x_spinbox->value());
    settings.setValue("y", ui->y_spinbox->value());

    QStringList shortcuts;
    for(int i = 0; i < ui->listWidget->count(); i++) {
        QModelIndex index = ui->listWidget->model()->index(i, 0);
        QListWidgetItem *shortcut = ui->listWidget->itemFromIndex(index);

        QStringList pair = shortcut->text().split(" -> ");
        shortcuts.append(QString("%1=%2").arg(pair.first(), pair.last()));
    }
    settings.setValue("shortcuts", shortcuts);

    dynamic_cast<ExecuteDlg *>(parent())->refreshSettings();
}
