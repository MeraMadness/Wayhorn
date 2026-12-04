#include "messagebox.h"

#include <QLabel>
#include <QIcon>
#include <QWidget>
#include <QPushButton>
#include <QHBoxLayout>
#include <QVBoxLayout>

void MessageBox::create(const QString &title, const QString &description, const QString &icon)
{
    MessageBox window(title, description, icon);
    window.show();
    window.exec();
}

MessageBox::MessageBox(const QString &title, const QString &description, const QString &icon)
    : QDialog{nullptr}
{
    setWindowTitle(title);
    setFixedWidth(556);

    setAutoFillBackground(true);
    QPalette palettecopy = palette();
    palettecopy.setColor(QPalette::Window, QColor(223, 223, 223));
    setPalette(palettecopy);

    setLayout(new QVBoxLayout);
    layout()->setContentsMargins(0, 0, 0, 0);
    layout()->setSpacing(1);

    {
        QWidget *infoArea = new QWidget(this);
        infoArea->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);

        infoArea->setAutoFillBackground(true);
        QPalette palettecopy2 = infoArea->palette();
        palettecopy2.setColor(QPalette::Window, QColor(255, 255, 255));
        infoArea->setPalette(palettecopy2);

        infoArea->setLayout(new QHBoxLayout);
        infoArea->layout()->setSpacing(10);
        infoArea->layout()->setContentsMargins(10, 10, 10, 18);

        QLabel *iconLbl = new QLabel(infoArea);
        QSize iconSize(32, 32);
        iconLbl->setPixmap(QIcon::fromTheme(icon).pixmap(iconSize));
        iconLbl->setFixedSize(iconSize);
        iconLbl->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Maximum);

        QLabel *descriptionLbl = new QLabel(infoArea);
        descriptionLbl->setText(description);
        descriptionLbl->setContentsMargins(0, 8, 0, 0);
        descriptionLbl->setWordWrap(true);
        descriptionLbl->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);

        infoArea->layout()->addWidget(iconLbl);
        infoArea->layout()->addWidget(descriptionLbl);
        infoArea->adjustSize();

        layout()->addWidget(infoArea);
    }

    {
        QWidget *controlArea = new QWidget(this);
        controlArea->setMinimumHeight(40);
        controlArea->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);

        controlArea->setAutoFillBackground(true);
        QPalette palettecopy2 = controlArea->palette();
        palettecopy2.setColor(QPalette::Window, QColor(240, 240, 240));
        controlArea->setPalette(palettecopy2);

        controlArea->setLayout(new QHBoxLayout);
        controlArea->layout()->setSpacing(5);
        controlArea->layout()->setAlignment(Qt::AlignRight);
        controlArea->layout()->setContentsMargins(11, 9, 11, 10);

        QPushButton *okButton = new QPushButton(controlArea);
        okButton->setText("OK");
        okButton->setDefault(true);
        okButton->setFocus();
        okButton->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Minimum);
        connect(okButton, &QPushButton::clicked, this, &QDialog::close);

        controlArea->layout()->addWidget(okButton);
        controlArea->adjustSize();

        layout()->addWidget(controlArea);
    }
}
