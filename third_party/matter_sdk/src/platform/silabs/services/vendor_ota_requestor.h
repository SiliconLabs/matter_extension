/*
 *
 *    Copyright (c) 2026 Project CHIP Authors
 *    All rights reserved.
 *
 *    Licensed under the Apache License, Version 2.0 (the "License");
 *    you may not use this file except in compliance with the License.
 *    You may obtain a copy of the License at
 *
 *        http://www.apache.org/licenses/LICENSE-2.0
 *
 *    Unless required by applicable law or agreed to in writing, software
 *    distributed under the License is distributed on an "AS IS" BASIS,
 *    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *    See the License for the specific language governing permissions and
 *    limitations under the License.
 */

#pragma once

#include "http_client.h"
#include "https_downloader.h"
#include "vendor_ota_matter_gate.h"
#include "vendor_ota_requestor_driver.h"

#include <app/clusters/ota-requestor/DefaultOTARequestorStorage.h>
#include <app/clusters/ota-requestor/OTARequestorInterface.h>
#include <lib/support/CHIPMem.h>
#include <platform/silabs/multi-ota/OTAMultiImageProcessorImpl.h>
#include <provision/flash/ProvisionStorageCustom.h>

#if (SL_MATTER_GN_BUILD == 0)
#include "sl_matter_https_ota_config.h"
#endif // SL_MATTER_GN_BUILD

namespace chip {

/**
 * Vendor HTTPS OTA controller. Installed as the global OTARequestorInterface while a
 * download/apply session is active so ImageProcessor CancelImageUpdate/Reset hit this object.
 * Owns the NWP HttpClient and parses https:// URLs for the downloader.
 * Requires multi-image OTA (OTAMultiImageProcessorImpl).
 */
class VendorOTARequestor : public OTARequestorInterface, public HttpsDownloader::StateDelegate, public HttpsDownloader::UriComposer
{
public:
    enum class LastResultReason : uint8_t
    {
        kOk = 0,
        kAborted,
        kVersionMismatch,
        kStall,
        kBusy,
        kHttp,
        kNoUrl,
        kClientStart,
    };

    static VendorOTARequestor & GetInstance();

    void Init(HttpsDownloader & httpsDownloader, DeviceLayer::Silabs::MultiOTA::OTAMultiImageProcessorImpl & imageProcessor,
              OTARequestorInterface & matterRequestor, OTADownloader & bdxDownloader, DefaultOTARequestorStorage & matterStorage,
              VendorOtaMatterGate & gate, VendorOTARequestorDriver & vendorDriver);

    /** RAM-only periodic check URL. CHIP_ERROR_NOT_FOUND when empty. */
    CHIP_ERROR GetPeriodicUrl(MutableCharSpan & outUrl);
    CHIP_ERROR SetPeriodicUrl(CharSpan url);

    /** Parse https://<host>[:port]/path (DNS or IPv4 host; no IPv6). */
    CHIP_ERROR ComposeImageUri(CharSpan uri, MutableCharSpan & serverEndpoint, MutableCharSpan & tlsHostname, uint16_t & port,
                               MutableCharSpan & path) override;

    /** Start a one-shot HTTPS OTA session. Does not write NVM. */
    CHIP_ERROR StartUpdate(CharSpan httpsUrl);

    void OnWiFiConnectivityChanged(bool established);

    void OnDownloadStateChanged(OTADownloader::State state,
                                app::Clusters::OtaSoftwareUpdateRequestor::OTAChangeReasonEnum reason) override;
    void OnUpdateProgressChanged(app::DataModel::Nullable<uint8_t> percent) override;

    void Reset() override;
    void CancelImageUpdate() override;
    OTAUpdateStateEnum GetCurrentUpdateState() override { return mUpdateState; }
    uint32_t GetTargetVersion() override { return mTargetVersion; }
    CHIP_ERROR GetUpdateStateAttribute(EndpointId endpointId, OTAUpdateStateEnum & state) override;
    CHIP_ERROR GetUpdateStateProgressAttribute(EndpointId endpointId, app::DataModel::Nullable<uint8_t> & progress) override;

    CHIP_ERROR GetLastResult(CHIP_ERROR & err, LastResultReason & reason) const;
    static const char * LastResultReasonToString(LastResultReason reason);

    HttpsDownloader * GetHttpsDownloader() const { return mHttpsDownloader; }
    DeviceLayer::Silabs::MultiOTA::OTAMultiImageProcessorImpl * GetImageProcessor() const { return mImageProcessor; }

    void HandleAnnounceOTAProvider(
        app::CommandHandler * commandObj, const app::ConcreteCommandPath & commandPath,
        const app::Clusters::OtaSoftwareUpdateRequestor::Commands::AnnounceOTAProvider::DecodableType & commandData) override;
    void OnFabricRemoved(FabricIndex fabricIndex) override;

    CHIP_ERROR TriggerImmediateQuery(FabricIndex fabricIndex = kUndefinedFabricIndex) override;
    void TriggerImmediateQueryInternal() override;
    void DownloadUpdate() override;
    void DownloadUpdateDelayedOnUserConsent() override;
    void ApplyUpdate() override;
    void NotifyUpdateApplied() override;
    CHIP_ERROR ClearDefaultOtaProviderList(FabricIndex fabricIndex) override;
    void SetCurrentProviderLocation(ProviderLocationType providerLocation) override;
    void SetMetadataForProvider(ByteSpan metadataForProvider) override;
    void GetProviderLocation(Optional<ProviderLocationType> & providerLocation) override;
    CHIP_ERROR AddDefaultOtaProvider(const ProviderLocationType & providerLocation) override;
    ProviderLocationList::Iterator GetDefaultOTAProviderListIterator() override;

private:
    CHIP_ERROR TakeOwnership();
    void RestoreMatterOwnership();
    bool IsMatterIdle() const;
    void RecordState(OTAUpdateStateEnum state, app::Clusters::OtaSoftwareUpdateRequestor::OTAChangeReasonEnum reason);
    CHIP_ERROR PersistApplyingForConfirm(uint32_t targetVersion);
    void SetLastResult(CHIP_ERROR err, LastResultReason reason);

    /** Start + Init owned HttpClient once; no-op when ready or Init already queued. */
    CHIP_ERROR EnsureHttpClientStarted();
    static void OnHttpClientInitDone(CHIP_ERROR result, void * context);

#if defined(SL_MATTER_ENABLE_HTTPS_OTA_DEFAULT_VALUES) && (SL_MATTER_ENABLE_HTTPS_OTA_DEFAULT_VALUES)
    static constexpr char kHttpsOtaDefaultUrl[] = SL_MATTER_HTTPS_OTA_DEFAULT_URL;
#endif // SL_MATTER_ENABLE_HTTPS_OTA_DEFAULT_VALUES

    void LoadPeriodicUrlFromStorage();

    HttpsDownloader * mHttpsDownloader                                          = nullptr;
    DeviceLayer::Silabs::MultiOTA::OTAMultiImageProcessorImpl * mImageProcessor = nullptr;
    OTARequestorInterface * mMatterRequestor                                    = nullptr;
    OTADownloader * mBdxDownloader                                              = nullptr;
    DefaultOTARequestorStorage * mMatterStorage                                 = nullptr;
    VendorOtaMatterGate * mGate                                                 = nullptr;
    VendorOTARequestorDriver * mVendorDriver                                    = nullptr;

    DeviceLayer::Silabs::HttpClient mHttpClient;
    bool mClientReady       = false;
    bool mClientInitPending = false;

    char mPeriodicUrl[HttpsDownloader::kMaxUrlLen]{};
    size_t mPeriodicUrlLen = 0;

    bool mActive                    = false;
    OTAUpdateStateEnum mUpdateState = OTAUpdateStateEnum::kIdle;
    uint32_t mTargetVersion         = 0;
    app::DataModel::Nullable<uint8_t> mProgress;
    ProviderLocationList mEmptyProviderList;

    CHIP_ERROR mLastResultError        = CHIP_NO_ERROR;
    LastResultReason mLastResultReason = LastResultReason::kOk;
};

} // namespace chip
