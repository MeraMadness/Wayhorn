#include "executedlg.h"

#include "ui_executedlg.h"

#include "messagebox.h"
#include "clickableqlabel.h"
#include "configdlg.h"

#include <QWindow>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QScreen>

// #include <PlasmaQuick/PlasmaShellWaylandIntegration>

#include <KWindowSystem>

ExecuteDlg::ExecuteDlg(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::ExecuteDlg)
{
    ui->setupUi(this);

    show();

    refreshSettings();

    connect(ui->icon, &ClickableQLabel::clicked, this, [=](){
        new ConfigDlg(this);
    });

    ui->lineEdit->setFocus(Qt::OtherFocusReason);
    ui->lineEdit->setText(s_lastExec);
    ui->lineEdit->selectAll();
    ui->okBtn->setEnabled(s_lastExec != "");
}
ExecuteDlg::~ExecuteDlg()
{
    delete ui;
}

void ExecuteDlg::refreshSettings()
{
    QSettings settings;

    s_autoPos = settings.value("autoPos", true).toBool();
    s_lastExec = settings.value("lastExec", "").toString();

    s_x = settings.value("x", 0).toInt();
    s_y = settings.value("y", 0).toInt();

    refreshPosition();

    s_shortcuts = settings.value("shortcuts", "").toStringList();
}

bool ExecuteDlg::exists(QString &file)
{
    if(file.at(0) == '~') file.replace('~', QDir::homePath());

    QString PATH = qEnvironmentVariable("PATH");
    QStringList availablePaths = PATH.split(":");

    foreach(const QString &path, availablePaths) {
        QFileInfo fileInfo(QDir(path), file);
        if(fileInfo.exists()) return true;
    }

    return QFileInfo::exists(file);
}
void ExecuteDlg::executeFile()
{
    hide();

    binary = new QProcess(this);

    QString input = ui->lineEdit->text();

    QSettings settings;
    settings.setValue("lastExec", input);

    QStringList arguments = input.split(" ");
    QString program = arguments.takeFirst();

    // handle shortcuts
    foreach(QString shortcutPair, s_shortcuts) {
        QStringList shortcut = shortcutPair.split('=');
        if(shortcut.first() == program) program = shortcut.last();
    }

    // I could've started the program once to see if it existed, killed it and restarted detached from ourselves or
    // just look for the program in PATH through repeated QFileInfo creation and checking if the specified path existed.
    // I believe the latter is the best because I feel like an app could error out or something with the first solution.
    if(exists(program)) {
        binary->startDetached(program, arguments);
        QCoreApplication::exit();
    } else {
        MessageBox::create(
            program,
            "Windows cannot find '" + program + "'. Make sure you typed the name correctly, and then try again.",
            "dialog-error"
        );
        show();
    }
}

void ExecuteDlg::on_cancelBtn_clicked()
{ close(); }
void ExecuteDlg::on_okBtn_clicked()
{ executeFile(); }

void ExecuteDlg::on_browseBtn_clicked()
{
    filedlg = new QFileDialog();
    connect (filedlg, SIGNAL(fileSelected(QString)), this, SLOT(setCurrentFile(QString)));

    filedlg->show();
}
void ExecuteDlg::setCurrentFile(QString file)
{ ui->lineEdit->setText(file); }

void ExecuteDlg::on_lineEdit_returnPressed()
{
    if(ui->lineEdit->text() != "")
        executeFile();
}
void ExecuteDlg::on_lineEdit_textChanged(const QString &arg1)
{ ui->okBtn->setEnabled(arg1 != ""); }


void ExecuteDlg::refreshPosition()
{
    // bool ilovewayland = KWindowSystem::isPlatformWayland();

    // TODO FIXME: decoration size isn't taken into account for when positioning in Wayland, find workaround
    if(s_autoPos) {
        QRect screenRect = screen()->availableVirtualGeometry();
        // TODO FIXME: QScreen::availableGeometry() == QScreen::geometry() in Wayland, find workaround
        bool goTop = screenRect.y() > 0 && screenRect.height() == screenRect.y() + screenRect.height();

        int l_p = 18;
        int v_p = 1;

        s_x = l_p;

        if(goTop) s_y = screenRect.y() + v_p + height();
        else s_y = screenRect.height() - v_p - height();
    }

    QSettings settings;

    settings.setValue("x", s_x);
    settings.setValue("y", s_y);

    QPoint pos(s_x, s_y);

    // client can't position the window themselves in Wayland
    // if(ilovewayland)
    //     PlasmaShellWaylandIntegration::get(windowHandle())->setPosition(pos);
    // else
        move(s_x, s_y);
}
