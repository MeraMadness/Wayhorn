#include "shortcutedit.h"
#include "ui_shortcutedit.h"

ShortcutEdit::ShortcutEdit(QWidget *parent, QString shortcut, QString shortcutTo)
    : QDialog(parent)
    , ui(new Ui::ShortcutEdit)
{
    ui->setupUi(this);

    ui->shortcut->setText(shortcut);
    ui->shortcutTo->setText(shortcutTo);

    connect(ui->buttonBox, &QDialogButtonBox::accepted, this, [&](){
        deleteLater();
        emit finished(ui->shortcut->text(), ui->shortcutTo->text());
    });

    show();
}

ShortcutEdit::~ShortcutEdit()
{
    delete ui;
}
