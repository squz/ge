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

    @MainActor static func products(for skus: [String]) async throws -> [Product] {
        requests.append(skus)
        if requests.count == 1 { throw URLError(.notConnectedToInternet) }
        return skus.map { Product(id: $0) }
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
        bridge.fetchProducts(["pack"])
        bridge.fetchProducts(["pack"])
        let deadline = Date().addingTimeInterval(10)
        while listener.prices["pack"] == nil && Date() < deadline {
            try await Task.sleep(nanoseconds: 10 * NSEC_PER_MSEC)
        }
        precondition(listener.prices["pack"] == "$1.99")
        precondition(Product.requests == [["pack"], ["pack"]])
        bridge.purchase("another", op: 1)
        while listener.prices["another"] == nil && Date() < deadline {
            try await Task.sleep(nanoseconds: 10 * NSEC_PER_MSEC)
        }
        precondition(listener.failures == ["product not yet fetched from store"])
        precondition(listener.prices["another"] == "$1.99")
        print("PASS StoreKit metadata retries and missing listing without checkout")
    }
}
