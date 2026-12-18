/*
 *    Copyright (c) 2024 Project CHIP Authors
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

#include <headers/ProvisionCryptoInterface.h>
#include <headers/ProvisionStorageGeneric.h>
#include <headers/ProvisionStorageInterfaces.h>

#include <lib/core/CHIPError.h>
#include <lib/support/Span.h>
#include <stddef.h>
#include <stdint.h>

namespace chip {
namespace DeviceLayer {
namespace Silabs {
namespace Provision {

namespace Parameters {

enum ID : uint16_t
{
    // Custom (vendor/user): 0x0001..0x00FF
    kMinCustomId = 0x0001,
    kMaxCustomId = 0x00FF,
    // Internal,
    kFlashAddress  = 0x0101,
    kFlashSize     = 0x0102,
    kFlashPageSize = 0x0103,
    kCredsAddress  = 0x0104,
    kCsrFile       = 0x0105,
    // Options,
    kVersion       = 0x0111,
    kAction        = 0x0112,
    kExtra         = 0x0113,
    kStop          = 0x0114,
    kParamsPath    = 0x0121,
    kInputsPath    = 0x0122,
    kOutputPath    = 0x0123,
    kTemporaryDir  = 0x0124,
    kTargetDevice  = 0x0131,
    kChannel       = 0x0132,
    kGenerateCreds = 0x0133,
    kCsrMode       = 0x0134,
    kGeneratorFW   = 0x0135,
    kProductionFW  = 0x0136,
    kCertToolPath  = 0x0137,
    kPylinkLib     = 0x013a,
    kBufferSize    = 0x013b,
    // Instance Info,
    kSerialNumber       = 0x0141,
    kVendorId           = 0x0142,
    kVendorName         = 0x0143,
    kProductId          = 0x0144,
    kProductName        = 0x0145,
    kProductLabel       = 0x0146,
    kProductUrl         = 0x0147,
    kPartNumber         = 0x0148,
    kHwVersion          = 0x0151,
    kHwVersionStr       = 0x0152,
    kManufacturingDate  = 0x0153,
    kPersistentUniqueId = 0x0154,
    // Commissionable Data,
    kDiscriminator     = 0x0161,
    kSpake2pPasscode   = 0x0162,
    kSpake2pIterations = 0x0163,
    kSpake2pSalt       = 0x0164,
    kSpake2pVerifier   = 0x0165,
    kSetupPayload      = 0x0166,
    kCommissioningFlow = 0x0167,
    kRendezvousFlags   = 0x0168,
    // Attestation Credentials,
    kFirmwareInfo        = 0x0181,
    kCertification       = 0x0182,
    kCdCert              = 0x0183,
    kCdKey               = 0x0184,
    kPaaCert             = 0x0191,
    kPaaKey              = 0x0192,
    kPaiCert             = 0x0193,
    kPaiKey              = 0x0194,
    kDacCert             = 0x0195,
    kDacKey              = 0x0196,
    kKeyId               = 0x0197,
    kKeyPass             = 0x0198,
    kPKCS12              = 0x0199,
    kCommonName          = 0x01a1,
    kOtaTlvEncryptionKey = 0x01a2,
    // Testing
    kTestEventTriggerKey = 0x01b1,
};

} // namespace Parameters

struct CustomStorage : public GenericStorage
{
    CHIP_ERROR Set(uint16_t id, const uint8_t * value) override;
    CHIP_ERROR Get(uint16_t id, uint8_t & value) override;
    CHIP_ERROR Set(uint16_t id, const uint16_t * value) override;
    CHIP_ERROR Get(uint16_t id, uint16_t & value) override;
    CHIP_ERROR Set(uint16_t id, const uint32_t * value) override;
    CHIP_ERROR Get(uint16_t id, uint32_t & value) override;
    CHIP_ERROR Set(uint16_t id, const uint64_t * value) override;
    CHIP_ERROR Get(uint16_t id, uint64_t & value) override;
    CHIP_ERROR Get(uint16_t id, uint8_t * value, size_t max_size, size_t & size) override;
    CHIP_ERROR Set(uint16_t id, const uint8_t * value, size_t size) override;
};
struct Storage : public GenericStorage
{
    static constexpr size_t kArgumentSizeMax             = 512;
    static constexpr size_t kVersionLengthMax            = 16;
    static constexpr size_t kSerialNumberLengthMax       = 32;
    static constexpr size_t kVendorNameLengthMax         = 32;
    static constexpr size_t kProductNameLengthMax        = 32;
    static constexpr size_t kProductLabelLengthMax       = 32;
    static constexpr size_t kProductUrlLengthMax         = 32;
    static constexpr size_t kPartNumberLengthMax         = 32;
    static constexpr size_t kHardwareVersionStrLengthMax = 32;
    static constexpr size_t kManufacturingDateLengthMax  = 16; // yyyymmddhhmmssxx
    static constexpr size_t kPersistentUniqueIdMaxLength = 16;
    static constexpr size_t kSpake2pVerifierLength       = 97;
    static constexpr size_t kSpake2pSaltLengthMax        = 32;
    static constexpr size_t kSpake2pVerifierB64LengthMax = ((kSpake2pVerifierLength + 2) / 3) * 4 + 1;
    static constexpr size_t kSpake2pSaltB64LengthMax     = ((kSpake2pSaltLengthMax + 2) / 3) * 4 + 1;
    static constexpr size_t kFirmwareInfoSizeMax         = 32;
    static constexpr size_t kCertificationSizeMax        = 350;
    static constexpr size_t kSetupPayloadSizeMax         = 32;
    static constexpr size_t kCsrLengthMax                = 512;
    // X.509 (RFC 5280, Appendix A.1): CommonName attribute value is limited to 64 characters
    static constexpr size_t kCommonNameMax = 64;

public:
    friend class Manager;
    friend struct Protocol1;
    friend struct Command;
    friend struct CsrCommand;
    friend struct ReadCommand;
    friend struct WriteCommand;

    Storage();
    explicit Storage(IProvisionStorageReader & reader, IProvisionStorageWriter * writer = nullptr);
    void SetStorageBackend(IProvisionStorageReader & reader, IProvisionStorageWriter * writer = nullptr);
    void SetCryptoProvider(IProvisionCrypto & crypto) { mCrypto = &crypto; }
    bool IsWritable() const { return mWriter != nullptr; }

    //
    // Initialization
    //

    CHIP_ERROR Initialize(uint32_t flash_addr = 0, uint32_t flash_size = 0);
    CHIP_ERROR Commit();

    //
    // Generic Interface
    //

    CHIP_ERROR Get(uint16_t id, uint8_t & value) override;
    CHIP_ERROR Get(uint16_t id, uint16_t & value) override;
    CHIP_ERROR Get(uint16_t id, uint32_t & value) override;
    CHIP_ERROR Get(uint16_t id, uint64_t & value) override;
    CHIP_ERROR Get(uint16_t id, uint8_t * value, size_t max_size, size_t & size) override;

    //
    // Other functions used by the provision manager
    //

    CHIP_ERROR SetCredentialsBaseAddress(uint32_t addr);
    CHIP_ERROR GetCredentialsBaseAddress(uint32_t & addr);
    CHIP_ERROR GetFlashPageSize(uint32_t & size);
    CHIP_ERROR SetProvisionRequest(bool value);
    CHIP_ERROR GetProvisionRequest(bool & value);
    void SetBufferSize(size_t size) { mBufferSize = size > 0 ? size : kArgumentSizeMax; }
    size_t GetBufferSize() { return mBufferSize; }
    CHIP_ERROR GetDeviceAttestationCSR(uint16_t vid, uint16_t pid, const CharSpan & cn, MutableCharSpan & csr);
    CHIP_ERROR Hash256(const ByteSpan & input, MutableByteSpan & output);

private:
    // Generic Interface
    CHIP_ERROR Set(uint16_t id, const uint8_t * value) override;
    CHIP_ERROR Set(uint16_t id, const uint16_t * value) override;
    CHIP_ERROR Set(uint16_t id, const uint32_t * value) override;
    CHIP_ERROR Set(uint16_t id, const uint64_t * value) override;
    CHIP_ERROR Set(uint16_t id, const uint8_t * value, size_t size) override;

    IProvisionStorageReader * mReader = nullptr;
    IProvisionStorageWriter * mWriter = nullptr;
    IProvisionCrypto * mCrypto        = nullptr;

    CHIP_ERROR SetDeviceAttestationKey(const ByteSpan & value);

    uint16_t mVendorId               = 0;
    uint16_t mProductId              = 0;
    uint16_t mHwVersion              = 0;
    uint16_t mDiscriminator          = 0; // 12-bit
    uint32_t mCommissioningFlow      = 0;
    uint32_t mRendezvousFlags        = 0;
    uint32_t mPasscode               = 0;
    uint32_t mKeyId                  = 0;
    uint32_t mBufferSize             = kArgumentSizeMax;
    char mCommonName[kCommonNameMax] = { 0 };
    CustomStorage mCustom;
};

} // namespace Provision
} // namespace Silabs
} // namespace DeviceLayer
} // namespace chip
