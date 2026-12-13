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
#include <QCompleter>
#include <QKeyEvent>

// #include <PlasmaQuick/PlasmaShellWaylandIntegration>

#include <KWindowSystem>

ExecuteDlg::ExecuteDlg(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::ExecuteDlg)
{
    ui->setupUi(this);
    edit = ui->combo->lineEdit();
    edit->setContextMenuPolicy(Qt::NoContextMenu);
    connect(edit, &QLineEdit::returnPressed, this, &ExecuteDlg::onEditReturnPressed);
    connect(edit, &QLineEdit::textChanged, this, &ExecuteDlg::onEditTextChanged);

    show();

    refreshSettings();

    connect(ui->icon, &ClickableQLabel::clicked, this, [=](){
        new ConfigDlg(this);
    });

    // command history: the entries are offered while typing, and Up / Down walk through them
    historyModel = new QStringListModel(s_history, this);
    QCompleter *completer = new QCompleter(historyModel, this);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setCompletionMode(QCompleter::PopupCompletion);
    edit->setCompleter(completer);
    edit->installEventFilter(this);

    edit->setFocus(Qt::OtherFocusReason);
    ui->combo->addItems(s_history);              // the drop-down: the commands run before, newest first
    edit->setText(s_lastExec);
    edit->selectAll();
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
    s_history = settings.value("history", QStringList()).toStringList();
    if(s_history.isEmpty() && !s_lastExec.isEmpty()) s_history << s_lastExec;     // from before there was a history
}

void ExecuteDlg::rememberCommand(const QString &input)
{
    const QString cmd = input.trimmed();
    if(cmd.isEmpty()) return;

    s_history.removeAll(cmd);
    s_history.prepend(cmd);
    while(s_history.size() > 26) s_history.removeLast();      // Windows keeps 26 as well

    QSettings settings;
    settings.setValue("history", s_history);
    if(historyModel) historyModel->setStringList(s_history);
    const QString keep = edit->text();
    ui->combo->clear(); ui->combo->addItems(s_history); edit->setText(keep);
}

void ExecuteDlg::stepHistory(int dir)
{
    // dir < 0: an older command, dir > 0: a newer one, past the newest comes back what was being typed
    if(s_history.isEmpty()) return;

    if(historyPos < 0) historyDraft = edit->text();

    int next = historyPos - dir;
    if(next >= s_history.size()) next = s_history.size() - 1;
    if(next < -1) next = -1;
    historyPos = next;

    edit->setText(historyPos < 0 ? historyDraft : s_history.at(historyPos));
    edit->selectAll();
}

bool ExecuteDlg::eventFilter(QObject *obj, QEvent *event)
{
    if(obj == edit && event->type() == QEvent::KeyPress) {
        QCompleter *completer = edit->completer();
        if(completer && completer->popup() && completer->popup()->isVisible())
            return QMainWindow::eventFilter(obj, event);       // the completion list handles its own keys

        int key = static_cast<QKeyEvent *>(event)->key();
        if(key == Qt::Key_Up)   { stepHistory(+1); return true; }
        if(key == Qt::Key_Down) { stepHistory(-1); return true; }
    }
    return QMainWindow::eventFilter(obj, event);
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

    QString input = edit->text();

    QSettings settings;
    settings.setValue("lastExec", input);
    rememberCommand(input);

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
    QString target = input.trimmed();
    if(target.startsWith('~')) target.replace(0, 1, QDir::homePath());
    bool url = target.contains("://") || target.startsWith("www.");
    if(exists(program)) {
        binary->startDetached(program, arguments);
        QCoreApplication::exit();
    } else if(url || QFileInfo::exists(target)) {
        // a folder, a document or an Internet resource, as the dialog says: opened with its program, as Windows does
        if(target.startsWith("www.")) target.prepend("https://");
        binary->startDetached("xdg-open", QStringList() << target);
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
{ edit->setText(file); }

void ExecuteDlg::onEditReturnPressed()
{
    if(edit->text() != "")
        executeFile();
}
void ExecuteDlg::onEditTextChanged(const QString &arg1)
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

    // A Wayland client can't position its own window. The workaround: the compositor does it. x, y and autoPos are
    // saved above (and in the config dialog) in the settings file, and a compositor that knows ExecBin (Wayhorn)
    // reads them from there when it maps the window. Other compositors place the window themselves.
    if(QGuiApplication::platformName().startsWith("wayland"))
        return;

    move(pos);
}
