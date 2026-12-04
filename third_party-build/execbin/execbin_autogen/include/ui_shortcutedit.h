/********************************************************************************
** Form generated from reading UI file 'shortcutedit.ui'
**
** Created by: Qt User Interface Compiler version 6.11.3
**
** WARNING! All changes made in this file will be lost when recompiling UI file!
********************************************************************************/

#ifndef UI_SHORTCUTEDIT_H
#define UI_SHORTCUTEDIT_H

#include <QtCore/QVariant>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>

QT_BEGIN_NAMESPACE

class Ui_ShortcutEdit
{
public:
    QDialogButtonBox *buttonBox;
    QLineEdit *shortcut;
    QLabel *label;
    QLineEdit *shortcutTo;

    void setupUi(QDialog *ShortcutEdit)
    {
        if (ShortcutEdit->objectName().isEmpty())
            ShortcutEdit->setObjectName("ShortcutEdit");
        ShortcutEdit->resize(261, 63);
        buttonBox = new QDialogButtonBox(ShortcutEdit);
        buttonBox->setObjectName("buttonBox");
        buttonBox->setGeometry(QRect(5, 30, 251, 32));
        buttonBox->setOrientation(Qt::Orientation::Horizontal);
        buttonBox->setStandardButtons(QDialogButtonBox::StandardButton::Cancel|QDialogButtonBox::StandardButton::Ok);
        shortcut = new QLineEdit(ShortcutEdit);
        shortcut->setObjectName("shortcut");
        shortcut->setGeometry(QRect(5, 5, 113, 22));
        label = new QLabel(ShortcutEdit);
        label->setObjectName("label");
        label->setGeometry(QRect(125, 5, 16, 21));
        shortcutTo = new QLineEdit(ShortcutEdit);
        shortcutTo->setObjectName("shortcutTo");
        shortcutTo->setGeometry(QRect(145, 5, 113, 22));

        retranslateUi(ShortcutEdit);
        QObject::connect(buttonBox, &QDialogButtonBox::accepted, ShortcutEdit, qOverload<>(&QDialog::accept));
        QObject::connect(buttonBox, &QDialogButtonBox::rejected, ShortcutEdit, qOverload<>(&QDialog::reject));

        QMetaObject::connectSlotsByName(ShortcutEdit);
    } // setupUi

    void retranslateUi(QDialog *ShortcutEdit)
    {
        ShortcutEdit->setWindowTitle(QCoreApplication::translate("ShortcutEdit", "Dialog", nullptr));
        label->setText(QCoreApplication::translate("ShortcutEdit", "->", nullptr));
    } // retranslateUi

};

namespace Ui {
    class ShortcutEdit: public Ui_ShortcutEdit {};
} // namespace Ui

QT_END_NAMESPACE

#endif // UI_SHORTCUTEDIT_H
