// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// StoreKit 2 worker for ge::iap (🎯T68). Compiled only on iOS / iPadOS
// / tvOS / watchOS — driven by the consumer's Xcode project; macOS
// desktop builds (Module.mk) skip this file entirely and fall back to
// the stub backend.
//
// Implements `GEStoreKit2Bridge` declared in `iap_apple_bridge.h`.
// The C++ adapter in `iap_apple.mm` owns one instance, sets a
// listener, and invokes coarse async methods. We use SK2 internally
// (Transaction.updates listener, Transaction.currentEntitlements,
// Product.purchase, AppStore.sync) and call back to the listener on
// the main actor when async work resolves.
//
// Verification policy: only `.verified` results from
// `VerificationResult<Transaction>` reach the listener. `.unverified`
// transactions mark a walk incomplete without forwarding an untrusted
// product ID. This is the on-device JWS verification floor that
// motivated the migration.

import Foundation
import Network
import os.log
import StoreKit
#if canImport(UIKit)
import UIKit
#endif

@available(iOS 15.0, macOS 12.0, tvOS 15.0, watchOS 8.0, *)
@objc(GEStoreKit2BridgeImpl)
public final class GEStoreKit2BridgeImpl: NSObject, GEStoreKit2Bridge {
    @objc public weak var listener: GEStoreKit2Listener?

    private var products: [String: Product] = [:]
    private var fetching = Set<String>()
    private var updatesTask: Task<Void, Never>?
    private let monitor = NWPathMonitor()
    @MainActor private var online = false
    @MainActor private var disconnects: UInt64 = 0
    @MainActor private var checkedOffline = false
    private let log = OSLog(subsystem: "ge.iap", category: "storekit2")

    // Never use a translated description as a wire value. StoreKit can
    // wrap an NSError from the underlying network or payment service.
    private func failureCode(_ error: Error) -> String {
        os_log("StoreKit: %{private}@", log: log, type: .error, error.localizedDescription)
        var cause = error
        // Bound the walk even if an NSError has a cyclic underlying error.
        for _ in 0..<8 {
            switch cause {
            case StoreKitError.userCancelled, is CancellationError: return "userCancelled"
            case StoreKitError.networkError: return "serviceUnavailable"
            case StoreKitError.notAvailableInStorefront: return "itemUnavailable"
            case StoreKitError.systemError(let nested):
                cause = nested
                continue
            default: break
            }
            let ns = cause as NSError
            if ns.domain == NSURLErrorDomain { return "serviceUnavailable" }
            if ns.domain == SKErrorDomain {
                switch SKError.Code(rawValue: ns.code) {
                case .paymentCancelled: return "userCancelled"
                case .paymentNotAllowed: return "billingUnavailable"
                case .storeProductNotAvailable: return "itemUnavailable"
                case .cloudServiceNetworkConnectionFailed: return "serviceUnavailable"
                default: break
                }
            }
            guard let nested = ns.userInfo[NSUnderlyingErrorKey] as? Error else { break }
            cause = nested
        }
        return "failed"
    }

    // MARK: - Lifecycle

    // 🎯T242: Transaction.updates is its own path. An approved Ask to Buy or a
    // pending payment that cleared arrives here with no purchase call waiting;
    // it is reported (and persisted by the C++ ledger) before it is finished.
    @objc public func start() {
        guard updatesTask == nil else { return }
        monitor.pathUpdateHandler = { [weak self] path in
            // The monitor delivers on the main queue, in order.
            MainActor.assumeIsolated { self?.pathChanged(path.status == .satisfied) }
        }
        monitor.start(queue: .main)
        updatesTask = Task.detached { [weak self] in
            for await result in Transaction.updates {
                await self?.handleLiveUpdate(result)
            }
        }
    }

    @objc public func stop() {
        monitor.cancel()
        updatesTask?.cancel()
        updatesTask = nil
    }

    @MainActor func pathChanged(_ available: Bool) {
        guard online != available else { return }
        online = available
        // The first path may arrive after the launch walk started. A path
        // is a reason to ask again, never evidence of a refund.
        if !online {
            disconnects += 1
            checkedOffline = true
        }
        if online && checkedOffline {
            checkedOffline = false
            listener?.onStoreReconnect()
        }
    }

    // MARK: - Product catalogue

    @objc public func fetchProducts(_ skus: [String]) {
        Task { @MainActor [weak self] in
            guard let self else { return }
            let missing = skus.filter { self.products[$0] == nil && self.fetching.insert($0).inserted }
            guard !missing.isEmpty else { return }
            defer { self.fetching.subtract(missing) }
            // Retry transient errors briefly. A legacy restore-only product
            // may have no listing, so do not keep polling a successful reply.
            let retryDelays: [UInt64] = [1, 2, 4]
            for attempt in 0...retryDelays.count {
                do {
                    let fetched = try await Product.products(for: missing)
                    for p in fetched {
                        self.products[p.id] = p
                        let currency = p.priceFormatStyle.currencyCode
                        self.listener?.onProductFetched(p.id,
                                                        title: p.displayName,
                                                        description: p.description,
                                                        price: p.displayPrice,
                                                        currency: currency)
                    }
                    let returned = Set(fetched.map(\.id))
                    for sku in missing where !returned.contains(sku) {
                        os_log("StoreKit 2 product not found: %{public}@",
                               log: self.log, type: .info, sku)
                    }
                    return
                } catch {
                    os_log("Product.products failed: %{public}@",
                           log: self.log, type: .error, error.localizedDescription)
                    guard attempt < retryDelays.count else { return }
                    do { try await Task.sleep(nanoseconds: retryDelays[attempt] * NSEC_PER_SEC) }
                    catch { return }  // cancelled during backoff
                }
            }
        }
    }

    // MARK: - Purchase

    @objc public func purchase(_ sku: String, op: UInt64) {
        Task { @MainActor [weak self] in
            guard let self else { return }
            // Even after the ledger check, the app may have become inactive
            // before StoreKit's presentation task reached the main actor.
            #if canImport(UIKit)
            guard UIApplication.shared.applicationState == .active else {
                self.listener?.onPurchaseResult(op, sku: sku, outcome: .failed, error: "ownershipUnconfirmed")
                return
            }
            #endif
            guard let product = self.products[sku] else {
                self.listener?.onPurchaseResult(op, sku: sku, outcome: .failed,
                                               error: "productNotFetched")
                self.fetchProducts([sku])  // prices only, never reopen the player's tap
                return
            }
            do {
                let result = try await product.purchase()
                switch result {
                case .success(.verified(let transaction)):
                    guard transaction.productID == sku, transaction.revocationDate == nil else {
                        await MainActor.run {
                            self.listener?.onPurchaseResult(op, sku: sku, outcome: .failed,
                                                            error: "ownershipUnconfirmed")
                        }
                        return
                    }
                    await MainActor.run {
                        self.listener?.onPurchaseResult(op, sku: sku, outcome: .purchased, error: "")
                    }
                    await transaction.finish()
                case .success(.unverified(let transaction, let error)):
                    os_log("Purchase unverified for %{public}@: %{public}@", log: self.log,
                           type: .error, transaction.productID, error.localizedDescription)
                    await MainActor.run {
                        self.listener?.onPurchaseResult(op, sku: sku, outcome: .failed,
                                                        error: "ownershipUnconfirmed")
                    }
                    // Not finished: StoreKit offers it again.
                case .pending:
                    await MainActor.run {
                        self.listener?.onPurchaseResult(op, sku: sku, outcome: .pending, error: "pending")
                    }
                case .userCancelled:
                    await MainActor.run {
                        self.listener?.onPurchaseResult(op, sku: sku, outcome: .cancelled, error: "userCancelled")
                    }
                @unknown default:
                    await MainActor.run {
                        self.listener?.onPurchaseResult(op, sku: sku, outcome: .failed, error: "unknownPurchaseResult")
                    }
                }
            } catch {
                await MainActor.run {
                    self.listener?.onPurchaseResult(op, sku: sku, outcome: .failed,
                                                    error: self.failureCode(error))
                }
            }
        }
    }

    // MARK: - Entitlement query (launch, foreground, restore)

    @objc public func queryEntitlements(_ qid: UInt64, cached: [String]) {
        Task { @MainActor [weak self] in
            guard let self else { return }
            let startedOnline = self.online
            let disconnectsAtStart = self.disconnects
            if !startedOnline { self.checkedOffline = true }
            var missing = Set(cached)
            for await result in Transaction.currentEntitlements {
                guard case .verified(let transaction) = result else {
                    if case .unverified(let transaction, let error) = result {
                        os_log("Entitlement unverified for %{public}@: %{public}@", log: self.log,
                               type: .error, transaction.productID, error.localizedDescription)
                    }
                    self.listener?.onQueryUnverified(qid)
                    continue
                }
                missing.remove(transaction.productID)
                self.listener?.onQueryEntitlement(qid, sku: transaction.productID,
                                                  revoked: transaction.revocationDate != nil)
            }
            // currentEntitlements omits refunds, lapsed subscriptions and
            // upgraded ones. The latest transaction is the positive evidence
            // that ends a cached purchase; silence never does.
            for sku in missing {
                switch await Transaction.latest(for: sku) {
                case .verified(let transaction) where transaction.productID == sku:
                    // An expiry counts only if no renewal could have been missed.
                    let lapsed = startedOnline && self.disconnects == disconnectsAtStart
                        && (transaction.expirationDate.map { $0 < Date() } ?? false)
                    if transaction.revocationDate != nil || transaction.isUpgraded || lapsed {
                        self.listener?.onQueryEntitlement(qid, sku: sku, revoked: true)
                    }
                case .unverified:
                    self.listener?.onQueryUnverified(qid)
                default: break
                }
            }
            // Even a brief interruption makes an empty answer inconclusive.
            self.listener?.onQueryFinished(qid, online: startedOnline && self.disconnects == disconnectsAtStart)
        }
    }

    // MARK: - Restore (user-driven)

    @objc public func sync(_ syncId: UInt64) {
        Task { [weak self] in
            guard let self else { return }
            do {
                try await AppStore.sync()
                await MainActor.run { self.listener?.onSyncFinished(syncId, ok: true, error: "") }
            } catch {
                await MainActor.run {
                    self.listener?.onSyncFinished(syncId, ok: false, error: self.failureCode(error))
                }
            }
        }
    }

    // MARK: - Internal

    private func handleLiveUpdate(_ result: VerificationResult<Transaction>) async {
        switch result {
        case .verified(let transaction):
            let revoked = transaction.revocationDate != nil || transaction.isUpgraded
            // An expired transaction neither grants nor, with a renewal maybe
            // behind it, revokes. The next walk decides.
            let expired = transaction.expirationDate.map { $0 < Date() } ?? false
            if revoked || !expired {
                await MainActor.run {
                    self.listener?.onLiveTransaction(transaction.productID, revoked: revoked)
                }
            }
            await transaction.finish()
        case .unverified(let transaction, let error):
            os_log("Transaction update unverified for %{public}@: %{public}@",
                   log: log, type: .error,
                   transaction.productID, error.localizedDescription)
            // Not finished: StoreKit offers it again.
        }
    }
}
