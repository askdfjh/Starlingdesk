#pragma once

#include <QObject>
#include <QString>

class QProcess;

// 被控端：由壳托管 Sunshine 进程，并把 Web 凭据写成账号登录时下发的配对口令
// （同一账号各机器一致，远程自动配对才能通过鉴权）
class SunshineHost : public QObject {
    Q_OBJECT

public:
    explicit SunshineHost(QObject *parent = nullptr);
    ~SunshineHost() override;

    bool running() const;
    // 成功返回 true；失败原因见 lastError()
    bool setEnabled(bool on);
    QString lastError() const { return m_lastError; }

signals:
    void changed();

private:
    bool ensureCredentials(QString *detail);
    bool startHost(QString *detail);
    void stopHost();
    bool stopSystemService();
    void waitForPort(bool up);

    QString binary() const;
    QString configDir() const;
    QString configPath() const;
    QString statePath() const;
    QString logPath() const;

    QProcess *m_proc = nullptr;
    QString m_lastError;
};
