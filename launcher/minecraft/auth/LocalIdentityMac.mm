// SPDX-License-Identifier: GPL-3.0-only
#include "LocalIdentity.h"
#import <LocalAuthentication/LocalAuthentication.h>
#include <future>
#include <memory>
namespace LocalIdentity {
Result verifyMac(const QString& reason)
{
    @autoreleasepool {
        LAContext* auth = [[LAContext alloc] init];
        auto done = std::make_shared<std::promise<Result>>();
        auto future = done->get_future();
        [auth evaluatePolicy:LAPolicyDeviceOwnerAuthentication localizedReason:reason.toNSString()
                      reply:^(BOOL success, NSError* error) {
            if (success) done->set_value(Result::Verified);
            else if (error.code == LAErrorUserCancel || error.code == LAErrorAppCancel || error.code == LAErrorSystemCancel)
                done->set_value(Result::Cancelled);
            else if (error.code == LAErrorAuthenticationFailed) done->set_value(Result::Denied);
            else done->set_value(Result::Unavailable);
        }];
        if (future.wait_for(std::chrono::seconds(90)) != std::future_status::ready) [auth invalidate];
#if !__has_feature(objc_arc)
        [auth release];
#endif
        return future.wait_for(std::chrono::seconds(0)) == std::future_status::ready ? future.get() : Result::Cancelled;
    }
}
}
