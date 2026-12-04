#ifndef SHORTCUTEDIT_H
#define SHORTCUTEDIT_H

#include <QObject>
#include <QWidget>
#include <QDialog>

QT_BEGIN_NAMESPACE
namespace Ui {
class ShortcutEdit;
}
QT_END_NAMESPACE

class ShortcutEdit : public QDialog
{
    Q_OBJECT

public:
    explicit ShortcutEdit(QWidget *parent = nullptr, QString shortcut = "", QString shortcutTo = "");
    ~ShortcutEdit();

signals:
    void finished(QString shortcut, QString shortcutTo);

private:
    Ui::ShortcutEdit *ui;
};

#endif // SHORTCUTEDIT_H
