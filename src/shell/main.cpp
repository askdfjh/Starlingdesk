#include "MainWindow.h"

#include <QApplication>

namespace {

const char *kQss = R"QSS(
QWidget {
    background: #14161a;
    color: #e6e8eb;
    font-family: "Noto Sans CJK SC", "Microsoft YaHei UI", sans-serif;
    font-size: 13px;
}
QFrame#card {
    background: #1c1f25;
    border: 1px solid #272b33;
    border-radius: 10px;
}
QFrame#card:hover {
    border: 1px solid #3a4150;
}
QLabel#title {
    font-size: 22px;
    font-weight: 600;
}
QLabel#dim {
    color: #8b93a1;
}
QLabel#tag {
    color: #8b93a1;
    font-size: 11px;
}
QPushButton {
    background: #2a2f38;
    border: none;
    border-radius: 7px;
    padding: 7px 16px;
}
QPushButton:hover {
    background: #353b46;
}
QPushButton:disabled {
    background: #23262c;
    color: #5b626e;
}
QPushButton#primary {
    background: #2f6bff;
    color: #ffffff;
    font-weight: 600;
}
QPushButton#primary:hover {
    background: #3f78ff;
}
QPushButton#primary:disabled {
    background: #262b36;
    color: #555c68;
}
QScrollArea {
    border: none;
}
)QSS";

} // namespace

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("RemoteDesk"));
    app.setStyleSheet(QString::fromUtf8(kQss));

    MainWindow window;
    window.show();
    return app.exec();
}
