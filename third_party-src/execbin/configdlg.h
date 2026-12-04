#ifndef CONFIGDLG_H
#define CONFIGDLG_H

#include <QDialog>
#include <QSettings>

QT_BEGIN_NAMESPACE
namespace Ui {
class ConfigDlg;
}
QT_END_NAMESPACE

class ConfigDlg : public QDialog
{
    Q_OBJECT
public:
    explicit ConfigDlg(QWidget *parent = nullptr);
    ~ConfigDlg();

private slots:
    void addShortcut();
    void removeShortcut();
    void modifyShortcut();

    void onApplied();

private:
    Ui::ConfigDlg *ui;
};

#endif // CONFIGDLG_H
