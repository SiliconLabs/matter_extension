/*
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

#include <headers/ProvisionStorage.h>
#include <lib/support/CodeUtils.h>
#include <lib/support/Span.h>
#include <platform/CHIPDeviceError.h>

#include <provision/flash/ProvisionStorageCustom.h>
#include <provision/flash/ProvisionStorageFlash.h>

#include <cstring>

#include <sl_status.h>

namespace chip {
namespace DeviceLayer {
namespace Silabs {
namespace Provision {

namespace {
bool IsCustomKey(uint16_t id)
{
    return (id >= Parameters::ID::kMinCustomId) && (id <= Parameters::ID::kMaxCustomId);
}

bool IsKnownCustomId(uint16_t id)
{
    switch (id)
    {
    case kHttpsRootCa:
    case kHttpsOtaUrl:
    case kHttpsUsername:
    case kHttpsPassword:
    case kMqttTlsEnabled:
    case kMqttRootCa:
    case kMqttClientKey:
    case kMqttClientCert:
    case kMqttServerAddress:
    case kMqttServerPort:
    case kMqttClientId:
    case kMqttUsername:
    case kMqttPassword:
        return true;
    default:
        return false;
    }
}

size_t MaxSizeForId(uint16_t id)
{
    switch (id)
    {
    case kHttpsRootCa:
    case kMqttRootCa:
    case kMqttClientKey:
    case kMqttClientCert:
        return kMaxBinarySize;
    case kMqttTlsEnabled:
        return sizeof(uint8_t);
    case kMqttServerAddress:
        return kMaxServerAddressSize;
    case kMqttServerPort:
        return kMaxServerPortSize;
    case kMqttClientId:
        return kMaxClientIdSize;
    case kMqttUsername:
        return kMaxMqttUsernameSize;
    case kMqttPassword:
        return kMaxMqttPasswordSize;
    case kHttpsOtaUrl:
        return kMaxOtaUrlSize;
    case kHttpsUsername:
        return kMaxHttpsUsernameSize;
    case kHttpsPassword:
        return kMaxHttpsPasswordSize;
    default:
        return 0;
    }
}

CHIP_ERROR MapNotFound(CHIP_ERROR err)
{
    return (err == CHIP_DEVICE_ERROR_CONFIG_NOT_FOUND) ? CHIP_ERROR_NOT_FOUND : err;
}

} // namespace

CHIP_ERROR CustomStorage::Set(uint16_t id, const uint8_t * value)
{
    VerifyOrReturnError(IsCustomKey(id), CHIP_ERROR_INVALID_ARGUMENT);
    VerifyOrReturnError(IsKnownCustomId(id), CHIP_ERROR_UNKNOWN_RESOURCE_ID);
    VerifyOrReturnError(nullptr != value, CHIP_ERROR_INVALID_ARGUMENT);
    return Flash::Set(id, *value);
}

CHIP_ERROR CustomStorage::Get(uint16_t id, uint8_t & value)
{
    VerifyOrReturnError(IsCustomKey(id), CHIP_ERROR_INVALID_ARGUMENT);
    VerifyOrReturnError(IsKnownCustomId(id), CHIP_ERROR_UNKNOWN_RESOURCE_ID);
    return MapNotFound(Flash::Get(id, value));
}

CHIP_ERROR CustomStorage::Set(uint16_t id, const uint16_t * value)
{
    VerifyOrReturnError(IsCustomKey(id), CHIP_ERROR_INVALID_ARGUMENT);
    VerifyOrReturnError(IsKnownCustomId(id), CHIP_ERROR_UNKNOWN_RESOURCE_ID);
    VerifyOrReturnError(nullptr != value, CHIP_ERROR_INVALID_ARGUMENT);
    return Flash::Set(id, *value);
}

CHIP_ERROR CustomStorage::Get(uint16_t id, uint16_t & value)
{
    VerifyOrReturnError(IsCustomKey(id), CHIP_ERROR_INVALID_ARGUMENT);
    VerifyOrReturnError(IsKnownCustomId(id), CHIP_ERROR_UNKNOWN_RESOURCE_ID);
    return MapNotFound(Flash::Get(id, value));
}

CHIP_ERROR CustomStorage::Set(uint16_t id, const uint32_t * value)
{
    VerifyOrReturnError(IsCustomKey(id), CHIP_ERROR_INVALID_ARGUMENT);
    VerifyOrReturnError(IsKnownCustomId(id), CHIP_ERROR_UNKNOWN_RESOURCE_ID);
    VerifyOrReturnError(nullptr != value, CHIP_ERROR_INVALID_ARGUMENT);
    return Flash::Set(id, *value);
}

CHIP_ERROR CustomStorage::Get(uint16_t id, uint32_t & value)
{
    VerifyOrReturnError(IsCustomKey(id), CHIP_ERROR_INVALID_ARGUMENT);
    VerifyOrReturnError(IsKnownCustomId(id), CHIP_ERROR_UNKNOWN_RESOURCE_ID);
    return MapNotFound(Flash::Get(id, value));
}

CHIP_ERROR CustomStorage::Set(uint16_t id, const uint64_t * value)
{
    VerifyOrReturnError(IsCustomKey(id), CHIP_ERROR_INVALID_ARGUMENT);
    VerifyOrReturnError(IsKnownCustomId(id), CHIP_ERROR_UNKNOWN_RESOURCE_ID);
    VerifyOrReturnError(nullptr != value, CHIP_ERROR_INVALID_ARGUMENT);
    return Flash::Set(id, reinterpret_cast<const uint8_t *>(value), sizeof(uint64_t));
}

CHIP_ERROR CustomStorage::Get(uint16_t id, uint64_t & value)
{
    VerifyOrReturnError(IsCustomKey(id), CHIP_ERROR_INVALID_ARGUMENT);
    VerifyOrReturnError(IsKnownCustomId(id), CHIP_ERROR_UNKNOWN_RESOURCE_ID);
    size_t size = 0;
    ReturnErrorOnFailure(MapNotFound(Flash::Get(id, reinterpret_cast<uint8_t *>(&value), sizeof(value), size)));
    VerifyOrReturnError(size == sizeof(value), CHIP_ERROR_INVALID_ARGUMENT);
    return CHIP_NO_ERROR;
}

CHIP_ERROR CustomStorage::Set(uint16_t id, const uint8_t * value, size_t size)
{
    VerifyOrReturnError(IsCustomKey(id), CHIP_ERROR_INVALID_ARGUMENT);
    VerifyOrReturnError(IsKnownCustomId(id), CHIP_ERROR_UNKNOWN_RESOURCE_ID);

    const size_t max_size = MaxSizeForId(id);
    VerifyOrReturnError(size <= max_size, CHIP_ERROR_INVALID_ARGUMENT);

    return Flash::Set(id, value, size);
}

CHIP_ERROR CustomStorage::Get(uint16_t id, uint8_t * value, size_t max_size, size_t & size)
{
    VerifyOrReturnError((nullptr != value) && (max_size > 0), CHIP_ERROR_INVALID_ARGUMENT);
    VerifyOrReturnError(IsCustomKey(id), CHIP_ERROR_INVALID_ARGUMENT);
    VerifyOrReturnError(IsKnownCustomId(id), CHIP_ERROR_UNKNOWN_RESOURCE_ID);

    return MapNotFound(Flash::Get(id, value, max_size, size));
}

} // namespace Provision
} // namespace Silabs
} // namespace DeviceLayer
} // namespace chip
