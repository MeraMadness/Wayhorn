#ifndef EXECUTEDLG_H
#define EXECUTEDLG_H

#include <QMainWindow>
#include <QProcess>
#include <QFileDialog>
#include <QSettings>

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

    void on_lineEdit_returnPressed();
    void on_lineEdit_textChanged(const QString &arg1);

private:
    void refreshPosition();

    Ui::ExecuteDlg *ui;
    QFileDialog* filedlg;

    QProcess *binary;

    bool s_autoPos;
    QString s_lastExec;
    int s_x;
    int s_y;
    QStringList s_shortcuts;
};
#endif // EXECUTEDLG_H
