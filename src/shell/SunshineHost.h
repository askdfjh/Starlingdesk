#pragma once

#include <QObject>
#include <QString>

class QProcess;

// 被控端：由壳托管 Sunshine 进程，并把 Web 凭据改成固定值（供远程一键配对使用）
class SunshineHost : public QObject {
    Q_OBJECT

public:
    explicit SunshineHost(QObject *parent = nullptr);
    ~SunshineHost() override;

    bool running() const;
    void setEnabled(bool on);

signals:
    void changed();

private:
    bool ensureCredentials(QString *detail);
    bool startHost(QString *detail);
    void stopHost();
    bool stopSystemService();
    void waitForPort(bool up);

    QString binary() const;
    QString statePath() const;
    QString logPath() const;

    QProcess *m_proc = nullptr;
};
