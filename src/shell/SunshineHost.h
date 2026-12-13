#pragma once

#include <QObject>
#include <QString>

#include <functional>

class QProcess;

// 被控端：由壳托管 Sunshine 进程，并把 Web 凭据写成账号登录时下发的配对口令
// （同一账号各机器一致，远程自动配对才能通过鉴权）
class SunshineHost : public QObject {
    Q_OBJECT

public:
    explicit SunshineHost(QObject *parent = nullptr);
    ~SunshineHost() override;

    bool running() const;
    bool busy() const { return m_busy; }
    // 异步启停；结果通过 toggleFinished 返回
    void setEnabled(bool on);
    // 退出程序时同步结束被控端，确保不残留进程
    void shutdown();
    QString lastError() const { return m_lastError; }

signals:
    void changed();
    void toggleFinished(bool on, bool ok, const QString &error);

private:
    bool ensureCredentials(QString *detail);
    bool startHost(QString *detail);
    void stopHost();
    void stopSystemServiceAsync(std::function<void()> then);
    void pollPort(int attempt);
    void finishToggle(bool on, bool ok, const QString &error);

    QString binary() const;
    QString configDir() const;
    QString configPath() const;
    QString statePath() const;
    QString logPath() const;

    QProcess *m_proc = nullptr;
    QString m_lastError;
    bool m_busy = false;
    bool m_portUp = false;
};
