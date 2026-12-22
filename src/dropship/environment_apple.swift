// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Dropship's iOS environment decision (apple.mm resolveEnvironment). Compile
// it into the app target with the other Dropship sources. "beta" only for a
// StoreKit-verified AppTransaction for this bundle in the sandbox
// environment, which is how TestFlight installs (and App Review) run.
// Everything else, errors included, is "production", and Dropship is inert.
import Foundation
import StoreKit

@objc(GEDropshipEnvironment)
public final class GEDropshipEnvironment: NSObject {
    @objc public static func resolve(_ bundleID: String, completion: @escaping (String) -> Void) {
        guard #available(iOS 16.0, macOS 13.0, *) else {
            completion("production")
            return
        }
        Task.detached {
            var answer = "production"
            if let result = try? await AppTransaction.shared,
               case .verified(let transaction) = result,
               transaction.bundleID == bundleID,
               Bundle.main.bundleIdentifier == bundleID,
               transaction.environment == .sandbox {
                answer = "beta"
            }
            completion(answer)
        }
    }
}
