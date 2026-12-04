/********************************************************************************
** Form generated from reading UI file 'configdlg.ui'
**
** Created by: Qt User Interface Compiler version 6.11.3
**
** WARNING! All changes made in this file will be lost when recompiling UI file!
********************************************************************************/

#ifndef UI_CONFIGDLG_H
#define UI_CONFIGDLG_H

#include <QtCore/QVariant>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSpacerItem>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

QT_BEGIN_NAMESPACE

class Ui_ConfigDlg
{
public:
    QDialogButtonBox *buttonBox;
    QTabWidget *tabWidget;
    QWidget *tab_general;
    QVBoxLayout *verticalLayout;
    QGroupBox *positioningGroup;
    QVBoxLayout *verticalLayout_4;
    QCheckBox *autoPos;
    QHBoxLayout *horizontalLayout_2;
    QLabel *label;
    QSpinBox *x_spinbox;
    QHBoxLayout *horizontalLayout_4;
    QLabel *label_2;
    QSpinBox *y_spinbox;
    QSpacerItem *verticalSpacer_3;
    QWidget *tab_shortcuts;
    QHBoxLayout *horizontalLayout;
    QListWidget *listWidget;
    QVBoxLayout *verticalLayout_2;
    QPushButton *addShortcut;
    QPushButton *removeShortcut;
    QPushButton *modifyShortcut;
    QSpacerItem *verticalSpacer_2;

    void setupUi(QDialog *ConfigDlg)
    {
        if (ConfigDlg->objectName().isEmpty())
            ConfigDlg->setObjectName("ConfigDlg");
        ConfigDlg->setWindowModality(Qt::WindowModality::ApplicationModal);
        ConfigDlg->resize(400, 300);
        ConfigDlg->setMinimumSize(QSize(400, 157));
        ConfigDlg->setMaximumSize(QSize(400, 300));
        buttonBox = new QDialogButtonBox(ConfigDlg);
        buttonBox->setObjectName("buttonBox");
        buttonBox->setEnabled(true);
        buttonBox->setGeometry(QRect(6, 266, 386, 31));
        buttonBox->setOrientation(Qt::Orientation::Horizontal);
        buttonBox->setStandardButtons(QDialogButtonBox::StandardButton::Cancel|QDialogButtonBox::StandardButton::Ok);
        tabWidget = new QTabWidget(ConfigDlg);
        tabWidget->setObjectName("tabWidget");
        tabWidget->setGeometry(QRect(5, 5, 386, 256));
        tab_general = new QWidget();
        tab_general->setObjectName("tab_general");
        verticalLayout = new QVBoxLayout(tab_general);
        verticalLayout->setSpacing(2);
        verticalLayout->setObjectName("verticalLayout");
        verticalLayout->setContentsMargins(0, 0, 0, 0);
        positioningGroup = new QGroupBox(tab_general);
        positioningGroup->setObjectName("positioningGroup");
        positioningGroup->setEnabled(true);
        verticalLayout_4 = new QVBoxLayout(positioningGroup);
        verticalLayout_4->setSpacing(2);
        verticalLayout_4->setObjectName("verticalLayout_4");
        verticalLayout_4->setContentsMargins(0, 0, 0, 0);
        autoPos = new QCheckBox(positioningGroup);
        autoPos->setObjectName("autoPos");

        verticalLayout_4->addWidget(autoPos);

        horizontalLayout_2 = new QHBoxLayout();
        horizontalLayout_2->setObjectName("horizontalLayout_2");
        label = new QLabel(positioningGroup);
        label->setObjectName("label");

        horizontalLayout_2->addWidget(label);

        x_spinbox = new QSpinBox(positioningGroup);
        x_spinbox->setObjectName("x_spinbox");
        x_spinbox->setMaximum(1000);
        x_spinbox->setSingleStep(20);

        horizontalLayout_2->addWidget(x_spinbox);


        verticalLayout_4->addLayout(horizontalLayout_2);

        horizontalLayout_4 = new QHBoxLayout();
        horizontalLayout_4->setObjectName("horizontalLayout_4");
        label_2 = new QLabel(positioningGroup);
        label_2->setObjectName("label_2");

        horizontalLayout_4->addWidget(label_2);

        y_spinbox = new QSpinBox(positioningGroup);
        y_spinbox->setObjectName("y_spinbox");

        horizontalLayout_4->addWidget(y_spinbox);


        verticalLayout_4->addLayout(horizontalLayout_4);


        verticalLayout->addWidget(positioningGroup);

        verticalSpacer_3 = new QSpacerItem(357, 53, QSizePolicy::Policy::Minimum, QSizePolicy::Policy::Expanding);

        verticalLayout->addItem(verticalSpacer_3);

        tabWidget->addTab(tab_general, QString());
        tab_shortcuts = new QWidget();
        tab_shortcuts->setObjectName("tab_shortcuts");
        horizontalLayout = new QHBoxLayout(tab_shortcuts);
        horizontalLayout->setSpacing(2);
        horizontalLayout->setObjectName("horizontalLayout");
        horizontalLayout->setContentsMargins(0, 0, 0, 0);
        listWidget = new QListWidget(tab_shortcuts);
        listWidget->setObjectName("listWidget");

        horizontalLayout->addWidget(listWidget);

        verticalLayout_2 = new QVBoxLayout();
        verticalLayout_2->setObjectName("verticalLayout_2");
        addShortcut = new QPushButton(tab_shortcuts);
        addShortcut->setObjectName("addShortcut");

        verticalLayout_2->addWidget(addShortcut);

        removeShortcut = new QPushButton(tab_shortcuts);
        removeShortcut->setObjectName("removeShortcut");

        verticalLayout_2->addWidget(removeShortcut);

        modifyShortcut = new QPushButton(tab_shortcuts);
        modifyShortcut->setObjectName("modifyShortcut");

        verticalLayout_2->addWidget(modifyShortcut);

        verticalSpacer_2 = new QSpacerItem(20, 40, QSizePolicy::Policy::Minimum, QSizePolicy::Policy::Expanding);

        verticalLayout_2->addItem(verticalSpacer_2);


        horizontalLayout->addLayout(verticalLayout_2);

        tabWidget->addTab(tab_shortcuts, QString());

        retranslateUi(ConfigDlg);
        QObject::connect(buttonBox, &QDialogButtonBox::accepted, ConfigDlg, qOverload<>(&QDialog::accept));
        QObject::connect(buttonBox, &QDialogButtonBox::rejected, ConfigDlg, qOverload<>(&QDialog::reject));

        tabWidget->setCurrentIndex(0);


        QMetaObject::connectSlotsByName(ConfigDlg);
    } // setupUi

    void retranslateUi(QDialog *ConfigDlg)
    {
        ConfigDlg->setWindowTitle(QCoreApplication::translate("ConfigDlg", "ExecBin configuration", nullptr));
        positioningGroup->setTitle(QCoreApplication::translate("ConfigDlg", "Positioning", nullptr));
        autoPos->setText(QCoreApplication::translate("ConfigDlg", "Automatic", nullptr));
        label->setText(QCoreApplication::translate("ConfigDlg", "X:", nullptr));
        x_spinbox->setSuffix(QString());
        label_2->setText(QCoreApplication::translate("ConfigDlg", "Y:", nullptr));
        tabWidget->setTabText(tabWidget->indexOf(tab_general), QCoreApplication::translate("ConfigDlg", "General", nullptr));
        addShortcut->setText(QCoreApplication::translate("ConfigDlg", "Add", nullptr));
        removeShortcut->setText(QCoreApplication::translate("ConfigDlg", "Remove", nullptr));
        modifyShortcut->setText(QCoreApplication::translate("ConfigDlg", "Modify", nullptr));
        tabWidget->setTabText(tabWidget->indexOf(tab_shortcuts), QCoreApplication::translate("ConfigDlg", "Shortcuts", nullptr));
    } // retranslateUi

};

namespace Ui {
    class ConfigDlg: public Ui_ConfigDlg {};
} // namespace Ui

QT_END_NAMESPACE

#endif // UI_CONFIGDLG_H
