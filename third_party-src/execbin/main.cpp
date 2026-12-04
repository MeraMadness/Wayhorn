#include "executedlg.h"

#include <QApplication>
#include <QGuiApplication>
#include <QScreen>
#include <QCoreApplication>

int main(int argc, char *argv[])
{
    QCoreApplication::setOrganizationName("catpswin56");
    QCoreApplication::setApplicationName("execbin");

    QApplication a(argc, argv);

    ExecuteDlg w;

    return a.exec();
}
