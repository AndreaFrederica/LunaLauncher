#pragma once
#include <QNetworkReply>
#include <QPointer>
#include <QTimer>
#include "minecraft/auth/AuthStep.h"
#include "net/NetJob.h"
#include "net/Request.h"

class LittleSkinOAuthStep : public AuthStep {
    Q_OBJECT
   public:
    explicit LittleSkinOAuthStep(AccountData* data);
    QString describe() override;
    void perform() override;
    void abort() override;
   signals:
    void authorizeWithBrowser(QString url, QString code, int expiresIn);

   private:
    void requestDeviceCode();
    void pollToken();
    void fetchProfiles();
    void startPost(const QUrl& url, const QByteArray& body);
    void onPostDone();
    void onProfilesDone();
    QString m_deviceCode;
    QString m_oauthAccessToken;
    int m_interval = 5;
    QTimer m_pollTimer;
    QTimer m_expiryTimer;
    QPointer<QNetworkReply> m_request;
    Net::Request::Ptr m_profileRequest;
    NetJob::Ptr m_task;
    QByteArray* m_response = nullptr;
    bool m_aborted = false;
};
