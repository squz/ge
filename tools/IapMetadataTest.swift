// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Compiled alongside the real Apple bridge on macOS. The module-local
// Product stands in for StoreKit.Product. No store or account is involved.
import Foundation
import StoreKit

enum AppStore {
    static func sync() async throws { throw StoreKitError.userCancelled }
}

// Module-local Transaction stands in for StoreKit.Transaction.
struct Transaction {
    let productID: String
    var revocationDate: Date? = nil
    var expirationDate: Date? = nil
    var isUpgraded = false
    func finish() async {}

    @MainActor static var latestBySku: [String: Transaction] = [:]
    @MainActor static var duringLatest: (() -> Void)?

    static var currentEntitlements: AsyncStream<VerificationResult<Transaction>> {
        AsyncStream { $0.finish() }
    }
    static var updates: AsyncStream<VerificationResult<Transaction>> {
        AsyncStream { $0.finish() }
    }
    @MainActor static func latest(for sku: String) async -> VerificationResult<Transaction>? {
        duringLatest?()
        return latestBySku[sku].map { .verified($0) }
    }
}

struct Product {
    @MainActor static var requests: [[String]] = []
    let id: String
    let displayName = "Pack", description = "Pack", displayPrice = "$1.99"
    struct Price { let currencyCode = "USD" }
    let priceFormatStyle = Price()

    // "never" always fails; the first request for "pack" fails once.
    @MainActor static func products(for skus: [String]) async throws -> [Product] {
        requests.append(skus)
        if skus.contains("never") { throw URLError(.notConnectedToInternet) }
        if requests(for: "pack") == 1 { throw URLError(.notConnectedToInternet) }
        return skus.map { Product(id: $0) }
    }

    @MainActor static func requests(for sku: String) -> Int {
        requests.filter { $0.contains(sku) }.count
    }

    func purchase() async throws -> StoreKit.Product.PurchaseResult {
        guard id == "pack" else { fatalError("Loading a missing price must never resume checkout") }
        throw StoreKitError.systemError(NSError(domain: NSURLErrorDomain,
            code: NSURLErrorNotConnectedToInternet, userInfo: [NSLocalizedDescriptionKey: "Sin conexión"]))
    }
}

@main final class MetadataTest: NSObject, GEStoreKit2Listener {
    var prices: [String: String] = [:]
    var failures: [String] = []
    var syncFailure: String?
    var reconnects = 0

    func onProductFetched(_ sku: String, title: String, description: String, price: String, currency: String) {
        prices[sku] = price
    }

    func onPurchaseResult(_ op: UInt64, sku: String, outcome: GEPurchaseOutcome, error: String) {
        precondition(outcome == .failed && ((op == 1 && sku == "another") || (op == 2 && sku == "pack")))
        failures.append(error)
    }

    func onLiveTransaction(_ sku: String, revoked: Bool) {}
    func onQueryUnverified(_ qid: UInt64) {}
    var revoked: [String] = []
    var walked: UInt64 = 0

    func onQueryEntitlement(_ qid: UInt64, sku: String, revoked: Bool) {
        if revoked { self.revoked.append(sku) }
    }
    func onQueryFinished(_ qid: UInt64, online: Bool) { walked = qid }

    // One walk with nothing current, so every cached sku takes the fallback.
    @MainActor func walk(_ bridge: GEStoreKit2BridgeImpl, _ qid: UInt64) async throws -> [String] {
        revoked = []
        bridge.queryEntitlements(qid, cached: Transaction.latestBySku.keys.sorted() + ["silent"])
        while walked != qid { try await Task.sleep(nanoseconds: 10 * NSEC_PER_MSEC) }
        return revoked.sorted()
    }
    func onStoreReconnect() { reconnects += 1 }
    func onSyncFinished(_ id: UInt64, ok: Bool, error: String) {
        precondition(id == 3 && !ok)
        syncFailure = error
    }

    @MainActor static func main() async throws {
        let listener = MetadataTest()
        let bridge = GEStoreKit2BridgeImpl()
        bridge.listener = listener
        bridge.pathChanged(true)
        precondition(listener.reconnects == 0)
        bridge.pathChanged(false)
        bridge.pathChanged(true)
        bridge.pathChanged(true)
        precondition(listener.reconnects == 1, "one refresh when connectivity returns")

        // Only positive evidence ends a cached purchase.
        let past = Date().addingTimeInterval(-60), future = Date().addingTimeInterval(60)
        Transaction.latestBySku = [
            "refunded": Transaction(productID: "refunded", revocationDate: past),
            "lapsed": Transaction(productID: "lapsed", expirationDate: past),
            "upgraded": Transaction(productID: "upgraded", isUpgraded: true),
            "renewed": Transaction(productID: "renewed", expirationDate: future),
            "owned": Transaction(productID: "owned"),
        ]
        // An expiry is only the device's cache and clock speaking: a renewal
        // may not have arrived, or the clock may be set forward.
        let online = try await listener.walk(bridge, 101)
        guard online == ["refunded", "upgraded"] else {
            print("FAIL: online walk revoked \(online)")
            exit(1)
        }
        Transaction.duringLatest = { bridge.pathChanged(false) }
        let interrupted = try await listener.walk(bridge, 102)
        Transaction.duringLatest = nil
        bridge.pathChanged(true)
        guard interrupted == ["refunded", "upgraded"] else {
            print("FAIL: interrupted walk revoked \(interrupted)")
            exit(1)
        }
        listener.reconnects = 1
        print("PASS StoreKit missing-item walk removes only on positive evidence")
        let start = Date()
        // A listing that keeps failing: four attempts (1 s, 2 s, 4 s backoff), then stop.
        bridge.fetchProducts(["never"])
        // Dedup: a second fetch while the first is in flight issues no request.
        bridge.fetchProducts(["pack"])
        bridge.fetchProducts(["pack"])
        try await Task.sleep(nanoseconds: 300 * NSEC_PER_MSEC)
        precondition(Product.requests(for: "pack") == 1, "a duplicate fetch issued its own request")
        let deadline = start.addingTimeInterval(15)
        while listener.prices["pack"] == nil && Date() < deadline {
            try await Task.sleep(nanoseconds: 10 * NSEC_PER_MSEC)
        }
        precondition(listener.prices["pack"] == "$1.99")
        precondition(Product.requests(for: "pack") == 2)
        bridge.purchase("another", op: 1)
        while listener.prices["another"] == nil && Date() < deadline {
            try await Task.sleep(nanoseconds: 10 * NSEC_PER_MSEC)
        }
        bridge.purchase("pack", op: 2)
        bridge.sync(3)
        while (listener.failures.count < 2 || listener.syncFailure == nil) && Date() < deadline {
            try await Task.sleep(nanoseconds: 10 * NSEC_PER_MSEC)
        }
        guard listener.failures == ["productNotFetched", "serviceUnavailable"],
              listener.syncFailure == "userCancelled" else {
            print("FAIL: StoreKit purchase and restore must return stable codes")
            exit(1)
        }
        print("PASS: StoreKit offline purchase and cancelled restore")
        precondition(listener.prices["another"] == "$1.99")
        // Retry bound: wait past the last backoff (7 s) plus margin; a fifth
        // attempt would be due 8 s after the fourth if the loop were unbounded.
        while Date() < start.addingTimeInterval(9) {
            try await Task.sleep(nanoseconds: 50 * NSEC_PER_MSEC)
        }
        precondition(Product.requests(for: "never") == 4, "retry bound: \(Product.requests(for: "never")) attempts")
        precondition(listener.prices["never"] == nil)
        // The finished fetch released its in-flight mark: a later fetch asks again.
        bridge.fetchProducts(["never"])
        try await Task.sleep(nanoseconds: 300 * NSEC_PER_MSEC)
        precondition(Product.requests(for: "never") == 5, "in-flight mark not released")
        print("PASS StoreKit metadata retries (bounded at 4, deduplicated) and missing listing without checkout")
    }
}
