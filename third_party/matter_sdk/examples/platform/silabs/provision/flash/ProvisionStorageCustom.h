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
#pragma once

#include <headers/ProvisionStorage.h>
#include <lib/core/CHIPError.h>
#include <lib/support/CodeUtils.h>
#include <lib/support/Span.h>
#include <platform/CHIPDeviceError.h>
#include <provision/flash/ProvisionStorageFlash.h>

#include <utility>

namespace chip {
namespace DeviceLayer {
namespace Silabs {
namespace Provision {

// HTTPS OTA Configuration (Silabs custom IDs, counted down from kMaxCustomId)
constexpr uint16_t kHttpsRootCa   = Parameters::ID::kMaxCustomId - 1; // 0xFFFE
constexpr uint16_t kHttpsOtaUrl   = Parameters::ID::kMaxCustomId - 2;
constexpr uint16_t kHttpsUsername = Parameters::ID::kMaxCustomId - 3;
constexpr uint16_t kHttpsPassword = Parameters::ID::kMaxCustomId - 4;

// MQTT Configuration (Silabs custom IDs, counted down from kMaxCustomId)
constexpr uint16_t kMqttTlsEnabled    = Parameters::ID::kMaxCustomId - 16; // 0xFFEF
constexpr uint16_t kMqttRootCa        = Parameters::ID::kMaxCustomId - 17;
constexpr uint16_t kMqttClientKey     = Parameters::ID::kMaxCustomId - 18;
constexpr uint16_t kMqttClientCert    = Parameters::ID::kMaxCustomId - 19;
constexpr uint16_t kMqttServerAddress = Parameters::ID::kMaxCustomId - 20;
constexpr uint16_t kMqttServerPort    = Parameters::ID::kMaxCustomId - 21;
constexpr uint16_t kMqttClientId      = Parameters::ID::kMaxCustomId - 22;
constexpr uint16_t kMqttUsername      = Parameters::ID::kMaxCustomId - 23;
constexpr uint16_t kMqttPassword      = Parameters::ID::kMaxCustomId - 24;

// Flash binary encode buffer holds at most 2048 payload bytes.
constexpr size_t kMaxBinarySize        = 2048;
constexpr size_t kMaxServerAddressSize = 128;
constexpr size_t kMaxServerPortSize    = sizeof(uint16_t);
constexpr size_t kMaxClientIdSize      = 128;
constexpr size_t kMaxMqttUsernameSize  = 128;
constexpr size_t kMaxMqttPasswordSize  = 128;
constexpr size_t kMaxOtaUrlSize        = 256;
constexpr size_t kMaxHttpsUsernameSize = 139; // sl_http_client_credentials_t limit
constexpr size_t kMaxHttpsPasswordSize = 139;

} // namespace Provision
} // namespace Silabs
} // namespace DeviceLayer
} // namespace chip
