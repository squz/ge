// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Native glass effects on Apple platforms (🎯T219.2 / 🎯T219.5), for direct
// builds. iOS: UIFeedbackGenerator haptics, UIActivityViewController share
// sheet, SKStoreReviewController review prompt — all on the main queue.
// macOS desktop direct builds have no haptic actuator to drive and no
// sheet worth showing from a dev window: they log. (Server builds never
// reach these; effects.cpp forwards to the glass instead.)

#include "effects_internal.h"

#include <TargetConditionals.h>
#include <spdlog/spdlog.h>

#if TARGET_OS_IOS
#import <StoreKit/StoreKit.h>
#import <UIKit/UIKit.h>
#endif

#if __has_feature(objc_arc)
#define GE_FX_AUTORELEASE(x) (x)
#else
#define GE_FX_AUTORELEASE(x) [(x) autorelease]
#endif

namespace ge::detail::native {

#if TARGET_OS_IOS

namespace {

UIWindowScene* activeScene() {
    for (UIScene* scene in [UIApplication sharedApplication].connectedScenes) {
        if ([scene isKindOfClass:[UIWindowScene class]] &&
            scene.activationState == UISceneActivationStateForegroundActive)
            return (UIWindowScene*)scene;
    }
    for (UIScene* scene in [UIApplication sharedApplication].connectedScenes) {
        if ([scene isKindOfClass:[UIWindowScene class]]) return (UIWindowScene*)scene;
    }
    return nil;
}

UIViewController* topViewController() {
    UIWindowScene* scene = activeScene();
    if (!scene) return nil;
    UIWindow* window = nil;
    for (UIWindow* w in scene.windows) {
        if (w.isKeyWindow) { window = w; break; }
    }
    if (!window) window = scene.windows.firstObject;
    UIViewController* vc = window.rootViewController;
    while (vc.presentedViewController) vc = vc.presentedViewController;
    return vc;
}

} // namespace

bool haptic(std::uint8_t style) {
    dispatch_async(dispatch_get_main_queue(), ^{
        switch (style) {
        case wire::kGlassHapticImpactLight:
        case wire::kGlassHapticImpactMedium:
        case wire::kGlassHapticImpactHeavy:
        case wire::kGlassHapticImpactSoft:
        case wire::kGlassHapticImpactRigid: {
            UIImpactFeedbackStyle s = UIImpactFeedbackStyleMedium;
            if (style == wire::kGlassHapticImpactLight) s = UIImpactFeedbackStyleLight;
            if (style == wire::kGlassHapticImpactHeavy) s = UIImpactFeedbackStyleHeavy;
            if (style == wire::kGlassHapticImpactSoft) s = UIImpactFeedbackStyleSoft;
            if (style == wire::kGlassHapticImpactRigid) s = UIImpactFeedbackStyleRigid;
            UIImpactFeedbackGenerator* g =
                GE_FX_AUTORELEASE([[UIImpactFeedbackGenerator alloc] initWithStyle:s]);
            [g impactOccurred];
            break;
        }
        case wire::kGlassHapticNotifySuccess:
        case wire::kGlassHapticNotifyWarning:
        case wire::kGlassHapticNotifyError: {
            UINotificationFeedbackType t = UINotificationFeedbackTypeSuccess;
            if (style == wire::kGlassHapticNotifyWarning) t = UINotificationFeedbackTypeWarning;
            if (style == wire::kGlassHapticNotifyError) t = UINotificationFeedbackTypeError;
            UINotificationFeedbackGenerator* g =
                GE_FX_AUTORELEASE([[UINotificationFeedbackGenerator alloc] init]);
            [g notificationOccurred:t];
            break;
        }
        default: {
            UISelectionFeedbackGenerator* g =
                GE_FX_AUTORELEASE([[UISelectionFeedbackGenerator alloc] init]);
            [g selectionChanged];
            break;
        }
        }
    });
    SPDLOG_INFO("ge::haptics: {} (UIFeedbackGenerator)", glassHapticStyleName(style));
    return true;
}

bool share(const std::string& text, const std::string& url) {
    NSMutableArray* items = [NSMutableArray array];
    if (!text.empty()) [items addObject:[NSString stringWithUTF8String:text.c_str()]];
    if (!url.empty()) {
        NSURL* u = [NSURL URLWithString:[NSString stringWithUTF8String:url.c_str()]];
        if (u) [items addObject:u];
    }
    if (items.count == 0) return false;
    NSArray* captured = [NSArray arrayWithArray:items];
    dispatch_async(dispatch_get_main_queue(), ^{
        UIViewController* top = topViewController();
        if (!top) {
            SPDLOG_WARN("ge::share: no view controller to present from");
            return;
        }
        UIActivityViewController* sheet = GE_FX_AUTORELEASE(
            [[UIActivityViewController alloc] initWithActivityItems:captured
                                              applicationActivities:nil]);
        // iPad presents the sheet as a popover, which needs an anchor.
        if (sheet.popoverPresentationController) {
            UIView* v = top.view;
            sheet.popoverPresentationController.sourceView = v;
            sheet.popoverPresentationController.sourceRect =
                CGRectMake(CGRectGetMidX(v.bounds), CGRectGetMidY(v.bounds), 1, 1);
            sheet.popoverPresentationController.permittedArrowDirections = 0;
        }
        [top presentViewController:sheet animated:YES completion:nil];
    });
    SPDLOG_INFO("ge::share: presenting share sheet (text={}B url={})", text.size(), url);
    return true;
}

bool requestReview() {
    dispatch_async(dispatch_get_main_queue(), ^{
        if (UIWindowScene* scene = activeScene()) {
            [SKStoreReviewController requestReviewInScene:scene];
        } else {
            SPDLOG_WARN("ge::requestReview: no window scene");
        }
    });
    SPDLOG_INFO("ge::requestReview: SKStoreReviewController requested");
    return true;
}

#else  // macOS desktop direct build

bool haptic(std::uint8_t style) {
    SPDLOG_DEBUG("ge::haptics: {} ignored (no actuator on desktop)",
                 glassHapticStyleName(style));
    return false;
}

bool share(const std::string& text, const std::string& url) {
    SPDLOG_INFO("ge::share (desktop, not shown): text='{}' url='{}'", text, url);
    return false;
}

bool requestReview() {
    SPDLOG_INFO("ge::requestReview (desktop, not shown)");
    return false;
}

#endif

} // namespace ge::detail::native
