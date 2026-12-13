#ifndef EXECUTEDLG_H
#define EXECUTEDLG_H

#include <QMainWindow>
#include <QProcess>
#include <QFileDialog>
#include <QSettings>
#include <QStringListModel>
#include <QLineEdit>

QT_BEGIN_NAMESPACE
namespace Ui {
class ExecuteDlg;
}
QT_END_NAMESPACE

class ExecuteDlg : public QMainWindow
{
    Q_OBJECT
public:
    ExecuteDlg(QWidget *parent = nullptr);
    ~ExecuteDlg();

    void refreshSettings();

    bool exists(QString &file);
    void executeFile();

private slots:
    void on_okBtn_clicked();
    void on_cancelBtn_clicked();

    void on_browseBtn_clicked();
    void setCurrentFile(QString file);

    void onEditReturnPressed();
    void onEditTextChanged(const QString &arg1);

protected:
    bool eventFilter(QObject *obj, QEvent *event) override;

private:
    void refreshPosition();
    void rememberCommand(const QString &input);
    void stepHistory(int dir);

    Ui::ExecuteDlg *ui;
    QLineEdit *edit;          // the text field of the Open box (an editable drop-down of the history, as Vista's)
    QFileDialog* filedlg;

    QProcess *binary;

    bool s_autoPos;
    QString s_lastExec;
    int s_x;
    int s_y;
    QStringList s_shortcuts;

    // command history, newest first (what Up / Down and the completion list walk through)
    QStringList s_history;
    QStringListModel *historyModel = nullptr;
    int historyPos = -1;      // -1: the text being typed
    QString historyDraft;
};
#endif // EXECUTEDLG_H
