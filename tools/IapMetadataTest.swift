// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Compiled alongside the real Apple bridge on macOS. The module-local
// Product stands in for StoreKit.Product. No store or account is involved.
import Foundation
import StoreKit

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
        fatalError("Loading a missing price must never resume checkout")
    }
}

@main final class MetadataTest: NSObject, GEStoreKit2Listener {
    var prices: [String: String] = [:]
    var failures: [String] = []

    func onProductFetched(_ sku: String, title: String, description: String, price: String, currency: String) {
        prices[sku] = price
    }

    func onPurchaseResult(_ op: UInt64, sku: String, outcome: GEPurchaseOutcome, error: String) {
        precondition(op == 1 && outcome == .failed && sku == "another")
        failures.append(error)
    }

    func onLiveTransaction(_ sku: String, revoked: Bool) {}
    func onQueryUnverified(_ qid: UInt64) {}
    func onQueryEntitlement(_ qid: UInt64, sku: String, revoked: Bool) {}
    func onQueryFinished(_ qid: UInt64) {}
    func onSyncFinished(_ id: UInt64, ok: Bool, error: String) {}

    @MainActor static func main() async throws {
        let listener = MetadataTest()
        let bridge = GEStoreKit2BridgeImpl()
        bridge.listener = listener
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
        precondition(listener.failures == ["product not yet fetched from store"])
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
