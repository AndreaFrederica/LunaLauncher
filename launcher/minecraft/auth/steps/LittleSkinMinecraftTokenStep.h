#pragma once
#include "minecraft/auth/AuthStep.h"
#include "net/NetJob.h"
#include "net/Request.h"
class LittleSkinMinecraftTokenStep : public AuthStep {
    Q_OBJECT
   public:
    explicit LittleSkinMinecraftTokenStep(AccountData* data);
    QString describe() override;
    void perform() override;
    void abort() override;
   private slots:
    void onDone();

   private:
    Net::Request::Ptr m_request;
    NetJob::Ptr m_task;
    QByteArray* m_response = nullptr;
};
