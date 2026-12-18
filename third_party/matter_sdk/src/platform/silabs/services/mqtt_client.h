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

#include "matter_service.h"

#include <lib/core/CHIPError.h>
#include <lib/support/Span.h>

#include <cstddef>
#include <cstdint>

#include "sl_status.h"

#if (SL_MATTER_GN_BUILD == 0)
#include "sl_matter_mqtt_config.h"
#endif // SL_MATTER_GN_BUILD

#include <provision/flash/ProvisionStorageCustom.h>

#ifdef __cplusplus
extern "C" {
#endif
#include "MQTTClient.h"
#include "sl_net.h"
#ifdef __cplusplus
}
#endif

// MQTT_USE_HOST_LWIP_TLS to use the host LwIP TLS context
// making it MQTTs client else it will be a MQTT client
#ifndef MQTT_USE_HOST_LWIP_TLS
#define MQTT_USE_HOST_LWIP_TLS 0
#endif // MQTT_USE_HOST_LWIP_TLS

// Paho MQTTClient TX/RX scratch buffers for one MQTT packet at a time.
// These are the practical size limits for publish/subscribe traffic:
//   topic + payload + PUBLISH framing must fit in the buffer.
// Framing overhead is roughly: 1 fixed-header byte + 1-4 remaining-length bytes +
// 2 topic-length bytes (+ 2 packet-id bytes when QoS > 0).
// MQTT wire topic max is 65535 bytes; payload has no separate library cap beyond
// remaining length. Increase these if larger topics or payloads are required.
#ifndef MQTT_CLIENT_TX_BUFFER_SIZE
#define MQTT_CLIENT_TX_BUFFER_SIZE 1024
#endif // MQTT_CLIENT_TX_BUFFER_SIZE

#ifndef MQTT_CLIENT_RX_BUFFER_SIZE
#define MQTT_CLIENT_RX_BUFFER_SIZE 1024
#endif // MQTT_CLIENT_RX_BUFFER_SIZE

namespace chip {
namespace DeviceLayer {
namespace Silabs {

/**
 * @brief MQTT quality-of-service levels (maps to Paho QOS0 / QOS1 / QOS2).
 */
enum class MqttQoS : uint8_t
{
    QoS0 = 0,
    QoS1 = 1,
    QoS2 = 2,
};

/**
 * @brief Configuration for @ref MqttClient::Init.
 *
 * When @p useTls is true, Connect installs non-null CA and optional client cert/key PEMs
 * into the host LwIP TLS context before NetworkConnect.
 *
 * Paho TX/RX buffer sizes are compile-time via @ref MQTT_CLIENT_TX_BUFFER_SIZE /
 * @ref MQTT_CLIENT_RX_BUFFER_SIZE.
 */
struct MqttClientConfig
{
    bool useTls                   = true;
    uint16_t keepAliveIntervalSec = 100;
    unsigned int commandTimeoutMs = 20000;
    uint8_t mqttVersion           = 4;
    bool cleanSession             = true;
    uint32_t idleYieldTimeoutMs   = 1000; // This is the timeout for the idle yield operation.

    char clientId[chip::DeviceLayer::Silabs::Provision::kMaxClientIdSize + 1]     = { 0 };
    char username[chip::DeviceLayer::Silabs::Provision::kMaxMqttUsernameSize + 1] = { 0 };
    char password[chip::DeviceLayer::Silabs::Provision::kMaxMqttPasswordSize + 1] = { 0 };

    bool willEnable          = false;
    const char * willTopic   = nullptr;
    const char * willMessage = nullptr;
    // Defaults used when Subscribe / Publish omit an explicit QoS.
    MqttQoS willQoS   = MqttQoS::QoS1; ///< Last Will QoS when willEnable is true.
    bool willRetained = false;
    MqttQoS pubQoS    = MqttQoS::QoS1; ///< Default Publish QoS.
    MqttQoS subQoS    = MqttQoS::QoS1; ///< Default Subscribe QoS.

    uint8_t tlsCaCert[chip::DeviceLayer::Silabs::Provision::kMaxBinarySize + 1]  = { 0 };
    uint8_t clientCert[chip::DeviceLayer::Silabs::Provision::kMaxBinarySize + 1] = { 0 };
    uint8_t clientKey[chip::DeviceLayer::Silabs::Provision::kMaxBinarySize + 1]  = { 0 };
};

/**
 * @brief Broker destination for @ref MqttClient::Connect.
 *
 * @p brokerEndpoint is a DNS name or IPv4 string. Connect uses sl_net_inet_addr for
 * literals, otherwise DNS; when @p tlsHostname is unset, it defaults to @p brokerEndpoint.
 */
struct MqttBroker
{
    ///< Required DNS name or IPv4 string
    char brokerEndpoint[chip::DeviceLayer::Silabs::Provision::kMaxServerAddressSize + 1] = { 0 };
    ///< SNI / cert verify name when TLS is enabled.
    char tlsHostname[chip::DeviceLayer::Silabs::Provision::kMaxServerAddressSize + 1] = { 0 };

    uint16_t brokerPort = 0; ///< Broker port (1883 or 8883 typical).
    uint16_t clientPort = 0; ///< Local source port.
};

/**
 * @brief Completion callback for a queued MqttClient operation.
 *
 * Invoked on the MqttClient service thread when the operation finishes.
 */
using MqttOperationCallback = void (*)(CHIP_ERROR result, void * context);

/**
 * @brief Incoming publish handler.
 *
 * Invoked on the MqttClient service thread from Yield / Subscribe delivery.
 * @p topic is a length-delimited view (not null-terminated). @p topic and @p payload are valid only for the call duration.
 */
using MqttSubscriptionCallback = void (*)(chip::CharSpan topic, chip::ByteSpan payload, void * context);

/** Work item executed on the MqttClient service thread (@ref MqttClient::ScheduleWork). */
using MqttWorkFn = void (*)(const uint8_t * data, size_t len);

/**
 * @brief Host LwIP Paho MQTT client usable from Matter C++ code.
 *
 * Lifecycle: Start → Init → Connect → Subscribe/Publish → Disconnect → Deinit → Stop.
 * Operations are queued to the service thread and report completion via @ref MqttOperationCallback.
 * Disconnect / Deinit cancel any still-queued operations with @ref CHIP_ERROR_CANCELLED.
 * While connected and idle, the service thread auto-runs MQTTYield for keepalive and inbound publishes.
 *
 * @ref MqttClientConfig and @ref MqttBroker are instance state shared by all operations.
 * They may only change while disconnected (before Connect, or after Disconnect).
 */
class MqttClient : public MatterService
{
public:
    /**
     * Max bytes copied per @ref ScheduleWork item (sized for Matter MQTT bridge ReportWork; see static_assert in
     * MatterMqttBridge.h).
     */
    static constexpr size_t kWorkDataSize = 32;

    /**
     * @brief Queue client buffer / Network / MQTTClient setup on the service thread.
     *
     * Uses static TX/RX buffers sized by @ref MQTT_CLIENT_TX_BUFFER_SIZE /
     * @ref MQTT_CLIENT_RX_BUFFER_SIZE.
     */
    CHIP_ERROR Init(MqttOperationCallback callback, void * context = nullptr);

    /**
     * @brief Queue teardown of an initialized (and preferably disconnected) client.
     *
     * Cancels any still-queued operations before teardown.
     */
    CHIP_ERROR Deinit(MqttOperationCallback callback, void * context = nullptr);

    CHIP_ERROR Start() override;
    CHIP_ERROR Stop() override;
    bool IsRunning() const override;
    bool IsBusy() const;
    bool IsInitialized() const { return mInitialized; }
    bool IsConnected() const { return mConnected; }

    /**
     * @brief Set handler for MQTT connection status.
     *
     * @p callback is called when the MQTT connection status changes, either on success or failure. The callback is called on the
     * MqttClient service thread as part of autoyielding.
     * @p context is the context passed to the callback.
     */
    using ConnectionStatusCallback = void (*)(CHIP_ERROR error, void * context);
    void SetConnectionStatusCallback(ConnectionStatusCallback callback, void * context = nullptr);

    /**
     * @brief Set handler for subscribed publishes. Safe to call before Connect.
     */
    void SetSubscriptionCallback(MqttSubscriptionCallback callback, void * context = nullptr);

    /**
     * @brief TCP/TLS NetworkConnect + MQTT CONNECT.
     */
    CHIP_ERROR Connect(MqttOperationCallback callback, void * context = nullptr);

    /**
     * @brief Queue MQTT / network disconnect.
     *
     * Cancels any still-queued operations before disconnect.
     */
    CHIP_ERROR Disconnect(MqttOperationCallback callback, void * context = nullptr);

    /**
     * @brief Subscribe with the instance message callback (@ref SetSubscriptionCallback).
     *
     * @p topic must remain valid until the operation completes or is cancelled.
     */
    CHIP_ERROR Subscribe(const char * topic, MqttQoS qos, MqttOperationCallback callback, void * context = nullptr);

    /**
     * @brief Subscribe using @ref MqttClientConfig::subQoS from Init.
     */
    CHIP_ERROR Subscribe(const char * topic, MqttOperationCallback callback, void * context = nullptr);

    CHIP_ERROR Unsubscribe(const char * topic, MqttOperationCallback callback, void * context = nullptr);

    /**
     * @brief Publish @p payload to @p topic.
     *
     * @p topic and @p payload must remain valid until the operation completes or is cancelled.
     */
    CHIP_ERROR Publish(const char * topic, ByteSpan payload, MqttQoS qos, bool retained, MqttOperationCallback callback,
                       void * context = nullptr);

    /**
     * @brief Publish using @ref MqttClientConfig::pubQoS from Init.
     */
    CHIP_ERROR Publish(const char * topic, ByteSpan payload, bool retained, MqttOperationCallback callback,
                       void * context = nullptr);

    /**
     * @brief Queue a one-shot MQTTYield (optional; idle auto-yield covers keepalive/receive).
     */
    CHIP_ERROR Yield(uint32_t timeoutMs, MqttOperationCallback callback, void * context = nullptr);

    /**
     * @brief Queue a one-shot work item for the service thread.
     *
     * @p data is copied into the queue entry (at most @ref kWorkDataSize bytes).
     */
    CHIP_ERROR ScheduleWork(MqttWorkFn fn, const void * data, size_t len);

    /**
     * @brief Load the broker and client config.
     *
     * @p defaultBroker is the default broker configuration. Loaded from Storage if present, otherwise default values are used.
     * @p defaultConfig is the default client configuration. Loaded from Storage if present, otherwise default values are used.
     *
     * @return CHIP_ERROR_NONE if the config is loaded successfully, otherwise CHIP_ERROR_INTERNAL.
     */
    virtual CHIP_ERROR LoadUserConfig(MqttBroker & defaultBroker, MqttClientConfig & defaultConfig) { return CHIP_NO_ERROR; }

private:
    static constexpr size_t kDefaultThreadStackSize = 4 * 1024;
    static constexpr size_t kQueueSize              = 4;

    enum class Operation : uint8_t
    {
        Stop,
        Init,
        Deinit,
        Connect,
        Disconnect,
        Subscribe,
        Unsubscribe,
        Publish,
        Yield,
        Work,
    };

    struct ServiceMessage
    {
        Operation operation            = Operation::Stop;
        MqttOperationCallback callback = nullptr;
        void * context                 = nullptr;
        const char * topic             = nullptr;
        ByteSpan payload               = {};
        MqttQoS qos                    = MqttQoS::QoS0;
        bool retained                  = false;
        uint32_t yieldTimeoutMs        = 0;
        MqttWorkFn workFn              = nullptr;
        uint8_t workData[kWorkDataSize];
        size_t workDataLen = 0;
    };

    static void ServiceThread(void * arg);
    static void PahoMessageHandler(MessageData * md);
    // Status mappers are API-specific: the same integer can mean different things
    // across NetworkConnect / MQTTConnect / MQTTSubscribe / other client calls.
    static CHIP_ERROR MapNetworkConnectStatus(int status);
    static CHIP_ERROR MapMqttConnectStatus(int status);
    static CHIP_ERROR MapMqttSubscribeStatus(int status);
    static CHIP_ERROR MapMqttReturnCode(int status);
    static enum QoS ToPahoQos(MqttQoS qos);
    static void InvokeCallback(const ServiceMessage & message, CHIP_ERROR error);

    CHIP_ERROR PostMessage(const ServiceMessage & message);
    void ProcessMessage(const ServiceMessage & message);
    void DrainQueuedOperations(CHIP_ERROR reason);
    void IdleYield();
    uint32_t GetIdleYieldTimeoutMs();
    bool HasQueuedMessages() const;

    CHIP_ERROR ProcessInit();
    CHIP_ERROR ProcessDeinit();
    CHIP_ERROR ProcessConnect();
    CHIP_ERROR ProcessDisconnect();
    CHIP_ERROR ProcessSubscribe(const ServiceMessage & message);
    CHIP_ERROR ProcessUnsubscribe(const ServiceMessage & message);
    CHIP_ERROR ProcessPublish(const ServiceMessage & message);
    CHIP_ERROR ProcessYield(const ServiceMessage & message);
    void ProcessWork(const ServiceMessage & message);

    void FreeTlsContext();

    CHIP_ERROR LoadConfigFromStorage(MqttBroker & broker, MqttClientConfig & config);

    Client mClient{};
    Network mNetwork{};
#if MQTT_USE_HOST_LWIP_TLS && MQTT_TLS_ENABLE
    uint8_t * mTlsCaCert     = nullptr;
    uint8_t * mTlsClientCert = nullptr;
    uint8_t * mTlsClientKey  = nullptr;
    char * mTlsHostname      = nullptr;
#endif
    uint8_t mTxBuffer[MQTT_CLIENT_TX_BUFFER_SIZE];
    uint8_t mRxBuffer[MQTT_CLIENT_RX_BUFFER_SIZE];

    MqttQoS pubQoS                                         = MqttQoS::QoS1; ///< Default Publish QoS.
    MqttQoS subQoS                                         = MqttQoS::QoS1; ///< Default Subscribe QoS.
    uint32_t mIdleYieldTimeoutMs                           = 1000;
    uint16_t mKeepAliveIntervalSec                         = 100;
    static constexpr unsigned int kDefaultCommandTimeoutMs = 20000;

    void * mThreadId     = nullptr; // osThreadId_t
    void * mMessageQueue = nullptr; // osMessageQueueId_t

    bool mInitialized = false;
    bool mConnected   = false;

    ConnectionStatusCallback mConnectionStatusCallback = nullptr;
    void * mConnectionStatusCallbackContext            = nullptr;

    MqttSubscriptionCallback mMessageCallback = nullptr;
    void * mMessageCallbackContext            = nullptr;

    static MqttClient * sActiveClient;

#if defined(SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES) && (SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES)
    static constexpr bool kMqttTlsEnabled       = (SL_MATTER_MQTT_TLS_ENABLED != 0);
    static constexpr char kMqttBrokerEndpoint[] = SL_MATTER_MQTT_BROKER_ENDPOINT;
    static constexpr char kMqttTlsHostname[]    = SL_MATTER_MQTT_TLS_HOSTNAME;
    static constexpr uint16_t kMqttBrokerPort   = SL_MATTER_MQTT_BROKER_PORT;
    static constexpr uint16_t kMqttClientPort   = SL_MATTER_MQTT_CLIENT_PORT;

    static constexpr char kMqttClientId[]             = SL_MATTER_MQTT_CLIENT_ID;
    static constexpr char kMqttUsername[]             = SL_MATTER_MQTT_CLIENT_USERNAME;
    static constexpr char kMqttPassword[]             = SL_MATTER_MQTT_CLIENT_PASSWORD;
    static constexpr char kMqttTlsCaCertificate[]     = SL_MATTER_MQTT_TLS_CA_CERTIFICATE;
    static constexpr char kMqttTlsClientCertificate[] = SL_MATTER_MQTT_TLS_CLIENT_CERTIFICATE;
    static constexpr char kMqttTlsClientKey[]         = SL_MATTER_MQTT_TLS_CLIENT_KEY;

    // check for overflow
    static_assert(sizeof(kMqttBrokerEndpoint) <= Provision::kMaxServerAddressSize, "kMqttBrokerEndpoint overflow");
    static_assert(sizeof(kMqttTlsHostname) <= Provision::kMaxServerAddressSize, "kMqttTlsHostname overflow");
    static_assert(sizeof(kMqttTlsCaCertificate) <= Provision::kMaxBinarySize, "kMqttTlsCaCertificate overflow");
    static_assert(sizeof(kMqttTlsClientCertificate) <= Provision::kMaxBinarySize, "kMqttTlsClientCertificate overflow");
    static_assert(sizeof(kMqttTlsClientKey) <= Provision::kMaxBinarySize, "kMqttTlsClientKey overflow");
    static_assert(sizeof(kMqttClientId) <= Provision::kMaxClientIdSize, "kMqttClientId overflow");
    static_assert(sizeof(kMqttUsername) <= Provision::kMaxMqttUsernameSize, "kMqttUsername overflow");
    static_assert(sizeof(kMqttPassword) <= Provision::kMaxMqttPasswordSize, "kMqttPassword overflow");
#endif // SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES
};

} // namespace Silabs
} // namespace DeviceLayer
} // namespace chip
