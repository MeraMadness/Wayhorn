#ifndef MESSAGEBOX_H
#define MESSAGEBOX_H

#include <QObject>
#include <QDialog>
#include <QString>

class MessageBox : public QDialog
{
    Q_OBJECT
public:
    static void create(const QString &title, const QString &description, const QString &icon);

private:
    explicit MessageBox(const QString &title, const QString &description, const QString &icon);
};

#endif // MESSAGEBOX_H
