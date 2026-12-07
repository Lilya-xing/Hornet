#include "widget.h"

#include <QApplication>
#include <QIcon>

int main(int argc, char *argv[])
{
    QApplication a(argc, argv);
    // Recreating the pet window when toggling controls must not quit the app.
    a.setQuitOnLastWindowClosed(false);
    QCoreApplication::setOrganizationName("HornetProtector");
    QCoreApplication::setApplicationName("Hornet");
    QApplication::setWindowIcon(QIcon(":/img/icon.png"));
    Widget w;
    w.show();
    return a.exec();
}
