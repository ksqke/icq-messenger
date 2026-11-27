#include <QApplication>
#include <QIcon>

#include "icq/client/app_controller.h"

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("ICQ"));
    QApplication::setOrganizationName(QStringLiteral("ICQ Course Project"));
    QApplication::setApplicationVersion(QStringLiteral("0.1.0"));

    icq::client::AppController controller;
    controller.start();

    return QApplication::exec();
}
