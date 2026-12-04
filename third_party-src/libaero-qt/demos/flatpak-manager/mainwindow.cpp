#include <QApplication>
#include <QtWidgets>

#include <AeroQt/stylesheet.h>
#include <AeroQt/navbuttons.h>
#include <AeroQt/insetwindow.h>
#include <AeroQt/usericon.h>
#include <AeroQt/util/objecteventlistener.h>
#include <AeroQt/util/scopefn.h>
#include <AeroQt/util/path.h>

#include "installwizard_qt.h"

#include "mainwindow.h"
#include "ui_mainwindow.h"

int main(int argc, char *argv[])
{
    QApplication a(argc, argv);
    MainWindow w;
    w.show();
    return a.exec();
}

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
{
    ui->setupUi(this);

    auto nb = new Aero::NavButtons();
    nb->forward()->setEnabled(false);
    nb->back()->setEnabled(false);
    // auto m = new QMenu(nb); nb->setMenu(m);
    ui->toolBar->insertWidget(nullptr, nb);
    ui->toolBar->insertWidget(nullptr, new QPushButton("Hello"));

    connect(ui->aInstallFlatpak, &QAction::triggered, [&]() {
        auto i = new InstallWizard_Qt(nullptr);
        i->show();
    });

    bind_prop(ui->showMenubarBox, "checked", menuBar(), "visible", &QAbstractButton::toggled, true);

    //

    ui->is->setIcon(QIcon::fromTheme("system-software-install"));

    //

    // ui->notif->setAction(new QAction(QIcon::fromTheme("weather-few-clouds"), "Testing", this) + also {
    //     connect(it, &QAction::triggered, [=]() {
    //         QMessageBox::information(this, "Title Text", "Your message goes here.");
    //     });
    //     it->setProperty("elevatedPriv", true);
    // });
    connect(ui->pushButton_4, &QAbstractButton::clicked, [=]() {
        // ui->notif->show();
        ui->kmsg->animatedShow();
    });

    //

    bind_prop(ui->slid, "value", ui->kcapb, "value", &QAbstractSlider::valueChanged, true);

    //

    ui->lay->insertWidget(0, new Aero::UserIcon(Aero::UserIcon::Size_60) + also {
        it->setIcon(QIcon::fromTheme("avatar-default"));
    });

    //

    ui->ap->setTitleAction(ui->aActions + also {
        // it->setToolTip("The actions available to this application.");
    });
    ui->ap->addAction(ui->aInstallFlatpak + also { it->setProperty("elevatedPriv", true); });
    ui->ap->addAction(ui->aWeather);
    ui->ap->addAction(ui->aTest);

    //

    ui->sb->addAction(ui->aInstallFlatpak);
    ui->sb->addAction(ui->aTest);

    //

    const char *svg = R"(
        <svg width="20" height="19" viewBox="0 0 20 19" fill="none" xmlns="http://www.w3.org/2000/svg">
            <path d="M8.8389 2.67711C9.14691 1.7743 10.4238 1.7743 10.7318 2.67711L11.9117 6.13571C12.0499 6.54063 12.4303 6.81281 12.8582 6.81281H16.5688C17.5493 6.81281 17.9441 8.07724 17.1378 8.63515L14.2211 10.6533C13.8534 10.9078 13.6993 11.3754 13.8437 11.7985L14.9773 15.1214C15.2888 16.0342 14.255 16.8154 13.4619 16.2666L10.3543 14.1164C10.012 13.8795 9.55869 13.8795 9.21633 14.1164L6.10879 16.2666C5.31568 16.8154 4.28193 16.0342 4.59334 15.1214L5.72698 11.7985C5.87136 11.3754 5.71725 10.9078 5.34955 10.6533L2.43288 8.63515C1.62659 8.07724 2.02139 6.81281 3.00189 6.81281H6.71251C7.14036 6.81281 7.5208 6.54063 7.65895 6.13571L8.8389 2.67711Z" fill="green"/>
        </svg>
    )";

    auto path = scrapeSvgPath(svg);

    ui->drawLabel->setPixmap(QPixmap(50, 50) + also {
        it.fill(Qt::transparent);
        QPainter p(&it);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillPath(path, Qt::blue);
    });

    ui->toolBar->insertWidget(nullptr, Aero::NavButtons::makeOrb(path));

    //

    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_NoSystemBackground, true);

    Aero::makeInsetWindow(this, ui->contents, ui->topInsetContents, ui->bottomInsetContents);
}

MainWindow::~MainWindow()
{
    delete ui;
}
