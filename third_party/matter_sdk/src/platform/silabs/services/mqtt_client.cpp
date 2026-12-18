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

#include "mqtt_client.h"

#include "cmsis_os2.h"

#ifdef __cplusplus
extern "C" {
#endif
#include "sl_net_dns.h"
#ifdef __cplusplus
}
#endif

#include <lib/support/CHIPMem.h>
#include <lib/support/CodeUtils.h>
#include <lib/support/logging/CHIPLogging.h>

#include <cinttypes>
#include <cstdlib>
#include <cstring>

namespace chip {
namespace DeviceLayer {
namespace Silabs {

MqttClient * MqttClient::sActiveClient = nullptr;

namespace {
// TODO: Remove this once we have a proper enum for SUBACK return codes.
// MQTT 3.1.1 SUBACK return code: subscription refused by broker (not a named Paho enum).
constexpr int kMqttSubackFailure = 0x80;

// Empty string -> 0 (unused); otherwise include the trailing NUL for PEM parsers.
size_t PemCredentialLen(const uint8_t * pem, size_t maxLen)
{
    const size_t len = strnlen(reinterpret_cast<const char *>(pem), maxLen);
    return len == 0 ? 0 : len + 1; // +1 to include the trailing NUL
}
} // namespace

CHIP_ERROR MqttClient::MapNetworkConnectStatus(int status)
{
    switch (status)
    {
    case SUCCESS:
        return CHIP_NO_ERROR;
    case NETWORK_ERROR_NULL_STRUCTURE:
        return CHIP_ERROR_INVALID_ARGUMENT;
    case NETWORK_ERROR_NULL_ADDRESS:
        return CHIP_ERROR_INVALID_ARGUMENT;
    case NETWORK_ERROR_INVALID_TYPE:
        return CHIP_ERROR_INVALID_ARGUMENT;
#if defined(NETWORK_ERROR_TLS_HOSTNAME_REQUIRED)
    case NETWORK_ERROR_TLS_HOSTNAME_REQUIRED:
        return CHIP_ERROR_INVALID_ARGUMENT;
#endif // NETWORK_ERROR_TLS_HOSTNAME_REQUIRED
#if defined(NETWORK_ERROR_CONNECT_FAILED)
    case NETWORK_ERROR_CONNECT_FAILED:
        return CHIP_ERROR_INTERNAL;
#endif // NETWORK_ERROR_CONNECT_FAILED
    default:
        return CHIP_ERROR_INTERNAL;
    }
}

CHIP_ERROR MqttClient::MapMqttConnectStatus(int status)
{
    // MQTTConnect returns CONNACK codes (0-5) or client returnCode (FAILURE / BUFFER_OVERFLOW).
    switch (status)
    {
    case SUCCESS: // also MQTT_CONNECTION_ACCEPTED
        return CHIP_NO_ERROR;
    case MQTT_UNNACCEPTABLE_PROTOCOL:
        return CHIP_ERROR_VERSION_MISMATCH;
    case MQTT_CLIENTID_REJECTED:
        return CHIP_ERROR_INVALID_ARGUMENT;
    case MQTT_SERVER_UNAVAILABLE:
        return CHIP_ERROR_BUSY;
    case MQTT_BAD_USERNAME_OR_PASSWORD:
        return CHIP_ERROR_ACCESS_DENIED;
    case MQTT_NOT_AUTHORIZED:
        return CHIP_ERROR_ACCESS_DENIED;
    case BUFFER_OVERFLOW:
        return CHIP_ERROR_BUFFER_TOO_SMALL;
    case FAILURE:
    default:
        return CHIP_ERROR_INTERNAL;
    }
}

CHIP_ERROR MqttClient::MapMqttSubscribeStatus(int status)
{
    // MQTTSubscribe returns SUCCESS, SUBACK failure 0x80, or client returnCode.
    switch (status)
    {
    case SUCCESS:
        return CHIP_NO_ERROR;
    case kMqttSubackFailure:
        return CHIP_ERROR_ACCESS_DENIED;
    case BUFFER_OVERFLOW:
        return CHIP_ERROR_BUFFER_TOO_SMALL;
    case FAILURE:
    default:
        return CHIP_ERROR_INTERNAL;
    }
}

CHIP_ERROR MqttClient::MapMqttReturnCode(int status)
{
    // MQTTPublish / MQTTUnsubscribe / MQTTYield / MQTTDisconnect: client returnCode only.
    switch (status)
    {
    case SUCCESS:
        return CHIP_NO_ERROR;
    case BUFFER_OVERFLOW:
        return CHIP_ERROR_BUFFER_TOO_SMALL;
    case FAILURE:
    default:
        return CHIP_ERROR_INTERNAL;
    }
}

enum QoS MqttClient::ToPahoQos(MqttQoS qos)
{
    switch (qos)
    {
    case MqttQoS::QoS0:
        return QOS0;
    case MqttQoS::QoS2:
        return QOS2;
    case MqttQoS::QoS1:
    default:
        return QOS1;
    }
}

bool MqttClient::IsRunning() const
{
    return mThreadId != nullptr;
}

bool MqttClient::HasQueuedMessages() const
{
    VerifyOrReturnValue(mMessageQueue != nullptr, false);
    return osMessageQueueGetCount(static_cast<osMessageQueueId_t>(mMessageQueue)) > 0;
}

bool MqttClient::IsBusy() const
{
    return HasQueuedMessages();
}

void MqttClient::SetConnectionStatusCallback(ConnectionStatusCallback callback, void * context)
{
    mConnectionStatusCallback        = callback;
    mConnectionStatusCallbackContext = context;
}

void MqttClient::SetSubscriptionCallback(MqttSubscriptionCallback callback, void * context)
{
    mMessageCallback        = callback;
    mMessageCallbackContext = context;
}

void MqttClient::InvokeCallback(const ServiceMessage & message, CHIP_ERROR error)
{
    if (message.callback != nullptr)
    {
        message.callback(error, message.context);
    }
}

void MqttClient::PahoMessageHandler(MessageData * md)
{
    MqttClient * self = sActiveClient;
    VerifyOrReturn(self != nullptr);
    VerifyOrReturn(md != nullptr && md->message != nullptr && md->topicName != nullptr);
    VerifyOrReturn(md->topicName->lenstring.data != nullptr);
    VerifyOrReturn(md->topicName->lenstring.len >= 0);
    VerifyOrReturn(static_cast<size_t>(md->topicName->lenstring.len) <= MQTT_CLIENT_RX_BUFFER_SIZE);

    // MQTT topic is length-prefixed in the RX buffer (not null-terminated); pass through as CharSpan.
    const chip::CharSpan topic(md->topicName->lenstring.data, static_cast<size_t>(md->topicName->lenstring.len));

    ChipLogDetail(DeviceLayer, "[MQTT] message received on topic: %.*s", static_cast<int>(topic.size()), topic.data());

    const ByteSpan payload(static_cast<const uint8_t *>(md->message->payload), md->message->payloadlen);
    if (self->mMessageCallback != nullptr)
    {
        self->mMessageCallback(topic, payload, self->mMessageCallbackContext);
    }
}

const char * GetNetworkErrorString(int status)
{
    switch (status)
    {
    case NETWORK_ERROR_NULL_STRUCTURE:
        return "MQTT network connect failed: null structure";
    case NETWORK_ERROR_NULL_ADDRESS:
        return "MQTT broker address is NULL";
    case NETWORK_ERROR_INVALID_TYPE:
        return "MQTT invalid transport type";
#if defined(NETWORK_ERROR_TLS_HOSTNAME_REQUIRED)
    case NETWORK_ERROR_TLS_HOSTNAME_REQUIRED:
        return "MQTT TLS requires NetworkSetTlsHostname before connect";
#endif // NETWORK_ERROR_TLS_HOSTNAME_REQUIRED
#if defined(NETWORK_ERROR_CONNECT_FAILED)
    case NETWORK_ERROR_CONNECT_FAILED:
        return "MQTT socket connect failed";
#endif // NETWORK_ERROR_CONNECT_FAILED
    default:
        return "MQTT TCP/TLS connect failed";
    }
}

const char * GetConnackErrorString(int status)
{
    switch (status)
    {
    case MQTT_CONNECTION_ACCEPTED:
        return "MQTT connection accepted";
    case MQTT_UNNACCEPTABLE_PROTOCOL:
        return "MQTT unacceptable protocol version";
    case MQTT_CLIENTID_REJECTED:
        return "MQTT client ID rejected";
    case MQTT_SERVER_UNAVAILABLE:
        return "MQTT server unavailable";
    case MQTT_BAD_USERNAME_OR_PASSWORD:
        return "MQTT bad username or password";
    case MQTT_NOT_AUTHORIZED:
        return "MQTT not authorized";
    case BUFFER_OVERFLOW:
        return "MQTT connect buffer too small";
    case FAILURE:
        return "MQTT connect failed (timeout or transport)";
    default:
        return "MQTT connect failed";
    }
}

const char * GetSubscribeErrorString(int status)
{
    switch (status)
    {
    case SUCCESS:
        return "MQTT subscribe succeeded";
    case kMqttSubackFailure:
        return "MQTT subscribe refused by broker (SUBACK 0x80)";
    case BUFFER_OVERFLOW:
        return "MQTT subscribe buffer too small";
    case FAILURE:
        return "MQTT subscribe failed (timeout or transport)";
    default:
        return "MQTT subscribe failed";
    }
}

const char * GetMqttReturnCodeString(int status)
{
    switch (status)
    {
    case SUCCESS:
        return "succeeded";
    case BUFFER_OVERFLOW:
        return "buffer too small";
    case FAILURE:
        return "failed (timeout or transport)";
    default:
        return "failed";
    }
}

// Frees only the pre-connect TLS stub (cert holder) allocated in ProcessConnect.
// After NetworkConnect succeeds, the transport owns the live context and frees it via
// NetworkDisconnect; do not raw-free an initialized TLS context here.
void MqttClient::FreeTlsContext()
{
#if MQTT_USE_HOST_LWIP_TLS && MQTT_TLS_ENABLE
    if (mNetwork.tls != nullptr)
    {
        free(mNetwork.tls);
        mNetwork.tls = nullptr;
    }
    if (mTlsCaCert != nullptr)
    {
        free(mTlsCaCert);
        mTlsCaCert = nullptr;
    }
    if (mTlsClientCert != nullptr)
    {
        free(mTlsClientCert);
        mTlsClientCert = nullptr;
    }
    if (mTlsClientKey != nullptr)
    {
        free(mTlsClientKey);
        mTlsClientKey = nullptr;
    }
    if (mTlsHostname != nullptr)
    {
        free(mTlsHostname);
        mTlsHostname          = nullptr;
        mNetwork.tls_hostname = nullptr;
    }
#endif // MQTT_USE_HOST_LWIP_TLS && MQTT_TLS_ENABLE
}

CHIP_ERROR MqttClient::PostMessage(const ServiceMessage & message)
{
    VerifyOrReturnError(mMessageQueue != nullptr, CHIP_ERROR_INCORRECT_STATE);

    const osStatus_t status = osMessageQueuePut(static_cast<osMessageQueueId_t>(mMessageQueue), &message, 0, 0);
    if (status != osOK)
    {
        ChipLogError(DeviceLayer, "[MQTT] unable to post message: 0x%" PRIx32, static_cast<uint32_t>(status));
        return CHIP_ERROR_INTERNAL;
    }
    return CHIP_NO_ERROR;
}

void MqttClient::DrainQueuedOperations(CHIP_ERROR reason)
{
    VerifyOrReturn(mMessageQueue != nullptr);

    auto messageQueue = static_cast<osMessageQueueId_t>(mMessageQueue);
    ServiceMessage message{};
    bool stopPending = false;

    while (osMessageQueueGet(messageQueue, &message, nullptr, 0) == osOK)
    {
        if (message.operation == Operation::Stop)
        {
            stopPending = true;
            continue;
        }
        InvokeCallback(message, reason);
    }

    if (stopPending)
    {
        ServiceMessage stopMessage{};
        stopMessage.operation = Operation::Stop;
        LogErrorOnFailure(PostMessage(stopMessage));
    }
}

void MqttClient::ProcessMessage(const ServiceMessage & message)
{
    CHIP_ERROR err = CHIP_ERROR_INTERNAL;

    switch (message.operation)
    {
    case Operation::Init:
        err = ProcessInit();
        break;
    case Operation::Deinit:
        DrainQueuedOperations(CHIP_ERROR_CANCELLED);
        err = ProcessDeinit();
        break;
    case Operation::Connect:
        err = ProcessConnect();
        break;
    case Operation::Disconnect:
        DrainQueuedOperations(CHIP_ERROR_CANCELLED);
        err = ProcessDisconnect();
        break;
    case Operation::Subscribe:
        err = ProcessSubscribe(message);
        break;
    case Operation::Unsubscribe:
        err = ProcessUnsubscribe(message);
        break;
    case Operation::Publish:
        err = ProcessPublish(message);
        break;
    case Operation::Yield:
        err = ProcessYield(message);
        break;
    case Operation::Work:
        ProcessWork(message);
        return;
    case Operation::Stop:
    default:
        err = CHIP_ERROR_INCORRECT_STATE;
        break;
    }

    InvokeCallback(message, err);
}

void MqttClient::ServiceThread(void * arg)
{
    auto * self = static_cast<MqttClient *>(arg);
    VerifyOrReturn(self != nullptr);

    auto messageQueue = static_cast<osMessageQueueId_t>(self->mMessageQueue);
    while (true)
    {
        ServiceMessage message{};
        // While connected, poll the queue (timeout 0) then MQTTYield so the socket is read
        // for subscribed publishes / keepalive. Do not block on the queue first — that starves
        // MQTTYield and drops inbound topic traffic until the wait expires.
        // While disconnected, block forever waiting for Init / Connect / Stop.
        const uint32_t waitMs   = self->mConnected ? 0 : osWaitForever;
        const osStatus_t status = osMessageQueueGet(messageQueue, &message, nullptr, waitMs);

        if (status == osOK)
        {
            if (message.operation == Operation::Stop)
            {
                break;
            }
            self->ProcessMessage(message);
            continue;
        }

        // Empty queue: CMSIS returns osErrorResource for timeout 0, osErrorTimeout for timed waits.
        if (status == osErrorTimeout || status == osErrorResource)
        {
            if (self->mConnected)
            {
                self->IdleYield();
            }
            continue;
        }

        ChipLogError(DeviceLayer, "[MQTT] service queue get failed: 0x%" PRIx32, static_cast<uint32_t>(status));
        break;
    }

    // Release socket/TLS before the service thread exits (Stop or queue-get failure).
    ChipLogDetail(DeviceLayer, "[MQTT] service thread exiting");

    self->DrainQueuedOperations(CHIP_ERROR_CANCELLED);
    LogErrorOnFailure(self->ProcessDisconnect());
    LogErrorOnFailure(self->ProcessDeinit());

    osMessageQueueDelete(static_cast<osMessageQueueId_t>(self->mMessageQueue));
    self->mMessageQueue = nullptr;
    self->mThreadId     = nullptr;
    osThreadTerminate(osThreadGetId());
}

uint32_t MqttClient::GetIdleYieldTimeoutMs()
{
    // If the idle yield timeout is not set, use the default value of 1000 ms.
    // Though this is set in the constructor, it is possible to change the value later.
    if (mIdleYieldTimeoutMs == 0)
    {
        ChipLogDetail(DeviceLayer, "[MQTT] idleYieldTimeoutMs is 0 (ignored); using default 1000 ms");
        mIdleYieldTimeoutMs = 1000;
    }

    const uint32_t configuredMs = mIdleYieldTimeoutMs;

    // MQTTYield timeout_ms must be <= keepAliveInterval * 1000 so PINGREQ can fire in time.
    VerifyOrReturnValue(mKeepAliveIntervalSec > 0, configuredMs);

    const uint32_t keepAliveMs = static_cast<uint32_t>(mKeepAliveIntervalSec) * 1000u;
    return (configuredMs < keepAliveMs) ? configuredMs : keepAliveMs;
}

void MqttClient::IdleYield()
{
    VerifyOrReturn(mConnected);

    const uint32_t yieldMs = GetIdleYieldTimeoutMs();
    const int status       = MQTTYield(&mClient, static_cast<int>(yieldMs));
    if (status != SUCCESS)
    {
        ChipLogError(DeviceLayer, "[MQTT] idle yield failed: %d (session marked disconnected)", status);
        CHIP_ERROR err = ProcessDisconnect();
        if (err != CHIP_NO_ERROR)
        {
            ChipLogError(DeviceLayer, "[MQTT] idle yield disconnect failed: %" CHIP_ERROR_FORMAT, err.Format());
        }

        if (mConnectionStatusCallback != nullptr)
        {
            // returning a timeout error since the idle yield failed
            mConnectionStatusCallback(CHIP_ERROR_TIMEOUT, mConnectionStatusCallbackContext);
        }
    }
}

CHIP_ERROR MqttClient::Start()
{
    VerifyOrReturnError(mThreadId == nullptr, CHIP_NO_ERROR);

    mMessageQueue = osMessageQueueNew(kQueueSize, sizeof(ServiceMessage), nullptr);
    VerifyOrReturnError(mMessageQueue != nullptr, CHIP_ERROR_NO_MEMORY);

    osThreadAttr_t attrs = {};
    attrs.name           = "mqtt_client";
    attrs.stack_size     = kDefaultThreadStackSize;
    attrs.priority       = osPriorityAboveNormal;

    mThreadId = osThreadNew(ServiceThread, this, &attrs);
    if (mThreadId == nullptr)
    {
        osMessageQueueDelete(static_cast<osMessageQueueId_t>(mMessageQueue));
        mMessageQueue = nullptr;
        return CHIP_ERROR_INTERNAL;
    }
    ChipLogDetail(DeviceLayer, "[MQTT] client service thread started");
    return CHIP_NO_ERROR;
}

CHIP_ERROR MqttClient::Stop()
{
    VerifyOrReturnError(mMessageQueue != nullptr, CHIP_ERROR_INCORRECT_STATE);

    ServiceMessage message{};
    message.operation = Operation::Stop;
    ReturnErrorOnFailure(PostMessage(message));

    return CHIP_NO_ERROR;
}

CHIP_ERROR MqttClient::ProcessInit()
{
    VerifyOrReturnError(!mInitialized, CHIP_ERROR_INCORRECT_STATE);

    memset(&mClient, 0, sizeof(mClient));
    memset(&mNetwork, 0, sizeof(mNetwork));
    memset(mTxBuffer, 0, sizeof(mTxBuffer));
    memset(mRxBuffer, 0, sizeof(mRxBuffer));

    mNetwork.transport_type = MQTT_TRANSPORT_TCP;
    NetworkInit(&mNetwork);

    MQTTClient(&mClient, &mNetwork, kDefaultCommandTimeoutMs, mTxBuffer, MQTT_CLIENT_TX_BUFFER_SIZE, mRxBuffer,
               MQTT_CLIENT_RX_BUFFER_SIZE);

    mInitialized  = true;
    mConnected    = false;
    sActiveClient = this;
    ChipLogDetail(DeviceLayer, "[MQTT] initialized");
    return CHIP_NO_ERROR;
}

CHIP_ERROR MqttClient::ProcessDeinit()
{
    VerifyOrReturnError(mInitialized, CHIP_ERROR_INCORRECT_STATE);

    if (mConnected)
    {
        CHIP_ERROR err = ProcessDisconnect();
        if (err != CHIP_NO_ERROR)
        {
            ChipLogError(DeviceLayer, "[MQTT] deinit disconnect failed: %" CHIP_ERROR_FORMAT, err.Format());
        }
    }

    // Defensive: free any leftover pre-connect stub after NetworkDisconnect in ProcessDisconnect.
    FreeTlsContext();
    mInitialized = false;
    if (sActiveClient == this)
    {
        sActiveClient = nullptr;
    }
    ChipLogDetail(DeviceLayer, "[MQTT] de-initialized");
    return CHIP_NO_ERROR;
}

CHIP_ERROR MqttClient::ProcessConnect()
{
    VerifyOrReturnError(mInitialized, CHIP_ERROR_INCORRECT_STATE);
    VerifyOrReturnError(!mConnected, CHIP_ERROR_INCORRECT_STATE);

    auto brokerPtr = Platform::MakeUnique<MqttBroker>();
    auto configPtr = Platform::MakeUnique<MqttClientConfig>();
    VerifyOrReturnError(brokerPtr != nullptr && configPtr != nullptr, CHIP_ERROR_NO_MEMORY);

    MqttBroker & broker       = *brokerPtr;
    MqttClientConfig & config = *configPtr;

    // load default values from storage or compile time
    ReturnErrorOnFailure(LoadConfigFromStorage(broker, config));

    // delegate to the user to load user config
    VerifyOrReturnError(LoadUserConfig(broker, config) == CHIP_NO_ERROR, CHIP_ERROR_INTERNAL);

    VerifyOrReturnError(broker.brokerEndpoint[0] != '\0', CHIP_ERROR_INVALID_ARGUMENT);
    VerifyOrReturnError(broker.brokerPort != 0, CHIP_ERROR_INVALID_ARGUMENT);

    sl_ip_address_t serverIp = { 0 };
    serverIp.type            = SL_IPV4; // Set the server IP address type to IPv4

    // brokerEndpoint may be an IPv4 literal or a hostname.
    if (sl_net_inet_addr(broker.brokerEndpoint, reinterpret_cast<uint32_t *>(&serverIp.ip.v4.value)) == SL_STATUS_OK)
    {
        // if the broker endpoint is an IPv4 literal, use it directly
        ChipLogDetail(DeviceLayer, "[MQTT] using broker IP %s", broker.brokerEndpoint);
    }
    else
    {
        // if the broker endpoint is a hostname, resolve it using DNS
        // Blocking DNS: initial_timeout_sec in [5, 10], retry_count additional attempts.
        constexpr uint8_t kDnsInitialTimeoutSec = 5;
        constexpr uint8_t kDnsRetryCount        = 1;

        const sl_status_t status = sl_net_dns_resolve_hostname_v2(broker.brokerEndpoint, kDnsInitialTimeoutSec, kDnsRetryCount,
                                                                  SL_NET_DNS_TYPE_IPV4, &serverIp);
        if (status != SL_STATUS_OK)
        {
            ChipLogError(DeviceLayer, "[MQTT] DNS resolve failed for %s: 0x%" PRIx32, broker.brokerEndpoint,
                         static_cast<uint32_t>(status));
            return CHIP_ERROR_INTERNAL;
        }

        ChipLogDetail(DeviceLayer, "[MQTT] resolved %s -> %u.%u.%u.%u", broker.brokerEndpoint, serverIp.ip.v4.bytes[0],
                      serverIp.ip.v4.bytes[1], serverIp.ip.v4.bytes[2], serverIp.ip.v4.bytes[3]);
    }

    ChipLogDetail(DeviceLayer, "[MQTT] connecting to broker %s port %u (TLS=%s)", broker.brokerEndpoint, broker.brokerPort,
                  config.useTls ? "yes" : "no");

#if MQTT_USE_HOST_LWIP_TLS && MQTT_TLS_ENABLE
    if (config.useTls)
    {
        // if the TLS hostname is not set, use the broker endpoint
        if (broker.tlsHostname[0] == '\0')
        {
            memcpy(broker.tlsHostname, broker.brokerEndpoint, sizeof(broker.tlsHostname));
        }
        ChipLogDetail(DeviceLayer, "[MQTT] using TLS hostname %s", broker.tlsHostname);

        FreeTlsContext();
        mNetwork.tls = static_cast<mqtt_tls_context_t *>(malloc(sizeof(mqtt_tls_context_t)));
        VerifyOrReturnError(mNetwork.tls != nullptr, CHIP_ERROR_NO_MEMORY);
        memset(mNetwork.tls, 0, sizeof(mqtt_tls_context_t));

        const size_t caCertLen = PemCredentialLen(config.tlsCaCert, sizeof(config.tlsCaCert));
        if (caCertLen > 0)
        {
            mTlsCaCert = static_cast<uint8_t *>(malloc(caCertLen));
            if (mTlsCaCert == nullptr)
            {
                FreeTlsContext();
                return CHIP_ERROR_NO_MEMORY;
            }
            memcpy(mTlsCaCert, config.tlsCaCert, caCertLen);
            mNetwork.tls->cert_ctx.cacert     = mTlsCaCert;
            mNetwork.tls->cert_ctx.cacert_len = caCertLen;
        }

        const size_t clientCertLen = PemCredentialLen(config.clientCert, sizeof(config.clientCert));
        if (clientCertLen > 0)
        {
            mTlsClientCert = static_cast<uint8_t *>(malloc(clientCertLen));
            if (mTlsClientCert == nullptr)
            {
                FreeTlsContext();
                return CHIP_ERROR_NO_MEMORY;
            }
            memcpy(mTlsClientCert, config.clientCert, clientCertLen);
            mNetwork.tls->cert_ctx.client_cert     = mTlsClientCert;
            mNetwork.tls->cert_ctx.client_cert_len = clientCertLen;
        }

        const size_t clientKeyLen = PemCredentialLen(config.clientKey, sizeof(config.clientKey));
        if (clientKeyLen > 0)
        {
            mTlsClientKey = static_cast<uint8_t *>(malloc(clientKeyLen));
            if (mTlsClientKey == nullptr)
            {
                FreeTlsContext();
                return CHIP_ERROR_NO_MEMORY;
            }
            memcpy(mTlsClientKey, config.clientKey, clientKeyLen);
            mNetwork.tls->cert_ctx.client_key     = mTlsClientKey;
            mNetwork.tls->cert_ctx.client_key_len = clientKeyLen;
        }

        const size_t hostnameLen = strnlen(broker.tlsHostname, sizeof(broker.tlsHostname) - 1);
        mTlsHostname             = static_cast<char *>(malloc(hostnameLen + 1));
        if (mTlsHostname == nullptr)
        {
            FreeTlsContext();
            return CHIP_ERROR_NO_MEMORY;
        }
        memcpy(mTlsHostname, broker.tlsHostname, hostnameLen);
        mTlsHostname[hostnameLen] = '\0';

        if (NetworkSetTlsHostname(&mNetwork, mTlsHostname) != 0)
        {
            ChipLogError(DeviceLayer, "MQTT invalid TLS hostname");
            FreeTlsContext();
            return CHIP_ERROR_INVALID_ARGUMENT;
        }
    }
#endif

    const int netStatus =
        sl_paho_network_connect(&mNetwork, SL_PAHO_NETWORK_FLAG_IPV4, reinterpret_cast<char *>(serverIp.ip.v4.bytes),
                                broker.brokerPort, broker.clientPort, config.useTls);
    if (netStatus != SUCCESS)
    {
        ChipLogError(DeviceLayer, "%s (%d)", GetNetworkErrorString(netStatus), netStatus);
        // Recover leftover pre-connect stub if transport did not take ownership.
        FreeTlsContext();
        return MapNetworkConnectStatus(netStatus);
    }
    ChipLogDetail(DeviceLayer, "[MQTT] TCP/TLS connection established");

    MQTTPacket_connectData connectData = MQTTPacket_connectData_initializer;
    connectData.willFlag               = config.willEnable ? 1 : 0;
    connectData.will.topicName.cstring = const_cast<char *>(config.willTopic);
    connectData.will.message.cstring   = const_cast<char *>(config.willMessage);
    connectData.will.qos               = ToPahoQos(config.willQoS);
    connectData.will.retained          = config.willRetained ? 1 : 0;
    connectData.MQTTVersion            = config.mqttVersion;
    connectData.clientID.cstring       = const_cast<char *>(config.clientId);
    connectData.username.cstring       = (config.username[0] != '\0') ? config.username : nullptr;
    connectData.password.cstring       = (config.password[0] != '\0') ? config.password : nullptr;
    connectData.keepAliveInterval      = config.keepAliveIntervalSec;
    connectData.cleansession           = config.cleanSession ? 1 : 0;

    pubQoS                = config.pubQoS;
    subQoS                = config.subQoS;
    mIdleYieldTimeoutMs   = config.idleYieldTimeoutMs;
    mKeepAliveIntervalSec = config.keepAliveIntervalSec;

    mClient.command_timeout_ms = config.commandTimeoutMs;

    const int mqttStatus = MQTTConnect(&mClient, &connectData);
    if (mqttStatus != SUCCESS)
    {
        ChipLogError(DeviceLayer, "[MQTT] connect failed: %s (%d)", GetConnackErrorString(mqttStatus), mqttStatus);
        // Transport frees the live TLS context; FreeTlsContext is stub-only if still set.
        NetworkDisconnect(&mNetwork);
        FreeTlsContext();
        return MapMqttConnectStatus(mqttStatus);
    }

    mConnected = true;
    ChipLogDetail(DeviceLayer, "[MQTT] connected");
    return CHIP_NO_ERROR;
}

CHIP_ERROR MqttClient::ProcessDisconnect()
{
    VerifyOrReturnError(mInitialized, CHIP_ERROR_INCORRECT_STATE);

    if (mConnected)
    {
        const int status = MQTTDisconnect(&mClient);
        if (status != SUCCESS)
        {
            ChipLogError(DeviceLayer, "[MQTT] disconnect failed: %d", status);
        }
        mConnected = false;
    }

    // Paho MQTTDisconnect frees topicFilter but leaves dangling non-null pointers.
    // Clear slots without freeing again so the next disconnect cannot double-free and
    // subscribe can reuse empty handler slots on reconnect.
    for (int i = 0; i < MAX_MESSAGE_HANDLERS; ++i)
    {
        mClient.messageHandlers[i].topicFilter = nullptr;
        mClient.messageHandlers[i].fp          = nullptr;
    }

    // NetworkDisconnect frees the live TLS context; FreeTlsContext clears any leftover stub.
    NetworkDisconnect(&mNetwork);
    FreeTlsContext();
    ChipLogDetail(DeviceLayer, "[MQTT] disconnected");
    return CHIP_NO_ERROR;
}

CHIP_ERROR MqttClient::ProcessSubscribe(const ServiceMessage & message)
{
    VerifyOrReturnError(mConnected, CHIP_ERROR_INCORRECT_STATE);
    VerifyOrReturnError(message.topic != nullptr, CHIP_ERROR_INVALID_ARGUMENT);

    // Paho expects a null-terminated filter string; see also PahoMessageHandler for inbound lenstring topics.
    const int status = MQTTSubscribe(&mClient, const_cast<char *>(message.topic), ToPahoQos(message.qos), PahoMessageHandler);
    if (status != SUCCESS)
    {
        ChipLogError(DeviceLayer, "[MQTT] subscribe failed: %s (%d)", GetSubscribeErrorString(status), status);
        return MapMqttSubscribeStatus(status);
    }

    ChipLogDetail(DeviceLayer, "[MQTT] subscribed to %s", message.topic);
    return CHIP_NO_ERROR;
}

CHIP_ERROR MqttClient::ProcessUnsubscribe(const ServiceMessage & message)
{
    VerifyOrReturnError(mConnected, CHIP_ERROR_INCORRECT_STATE);
    VerifyOrReturnError(message.topic != nullptr, CHIP_ERROR_INVALID_ARGUMENT);

    const int status = MQTTUnsubscribe(&mClient, message.topic);
    if (status != SUCCESS)
    {
        ChipLogError(DeviceLayer, "[MQTT] unsubscribe %s (%d)", GetMqttReturnCodeString(status), status);
        return MapMqttReturnCode(status);
    }

    ChipLogDetail(DeviceLayer, "[MQTT] unsubscribed from %s", message.topic);
    return CHIP_NO_ERROR;
}

CHIP_ERROR MqttClient::ProcessPublish(const ServiceMessage & message)
{
    VerifyOrReturnError(mConnected, CHIP_ERROR_INCORRECT_STATE);
    VerifyOrReturnError(message.topic != nullptr, CHIP_ERROR_INVALID_ARGUMENT);

    // Topic is caller-owned C string; payload is a span into caller memory until publish completes.
    MQTTMessage mqttMessage = {};
    mqttMessage.qos         = ToPahoQos(message.qos);
    mqttMessage.retained    = message.retained ? 1 : 0;
    mqttMessage.dup         = 0;
    mqttMessage.payload     = const_cast<uint8_t *>(message.payload.data());
    mqttMessage.payloadlen  = message.payload.size();

    const int status = MQTTPublish(&mClient, message.topic, &mqttMessage);
    if (status != SUCCESS)
    {
        ChipLogError(DeviceLayer, "[MQTT] publish %s (%d)", GetMqttReturnCodeString(status), status);
        return MapMqttReturnCode(status);
    }

    ChipLogDetail(DeviceLayer, "[MQTT] published to %s", message.topic);
    return CHIP_NO_ERROR;
}

CHIP_ERROR MqttClient::ProcessYield(const ServiceMessage & message)
{
    VerifyOrReturnError(mConnected, CHIP_ERROR_INCORRECT_STATE);

    const int status = MQTTYield(&mClient, static_cast<int>(message.yieldTimeoutMs));
    if (status != SUCCESS)
    {
        ChipLogError(DeviceLayer, "[MQTT] yield %s (%d)", GetMqttReturnCodeString(status), status);
        CHIP_ERROR err = ProcessDisconnect();
        if (err != CHIP_NO_ERROR)
        {
            ChipLogError(DeviceLayer, "[MQTT] yield disconnect failed: %" CHIP_ERROR_FORMAT, err.Format());
        }
        return MapMqttReturnCode(status);
    }
    return CHIP_NO_ERROR;
}

CHIP_ERROR MqttClient::Init(MqttOperationCallback callback, void * context)
{
    VerifyOrReturnError(IsRunning(), CHIP_ERROR_INCORRECT_STATE);
    VerifyOrReturnError(!mConnected, CHIP_ERROR_INCORRECT_STATE);

    ServiceMessage message{};
    message.operation = Operation::Init;
    message.callback  = callback;
    message.context   = context;
    return PostMessage(message);
}

CHIP_ERROR MqttClient::Deinit(MqttOperationCallback callback, void * context)
{
    VerifyOrReturnError(IsRunning(), CHIP_ERROR_INCORRECT_STATE);
    if (!mInitialized)
    {
        if (callback != nullptr)
        {
            callback(CHIP_NO_ERROR, context);
        }
        return CHIP_NO_ERROR;
    }

    ServiceMessage message{};
    message.operation = Operation::Deinit;
    message.callback  = callback;
    message.context   = context;
    return PostMessage(message);
}

CHIP_ERROR MqttClient::Connect(MqttOperationCallback callback, void * context)
{
    VerifyOrReturnError(IsRunning(), CHIP_ERROR_INCORRECT_STATE);
    VerifyOrReturnError(!mConnected, CHIP_ERROR_INCORRECT_STATE);

    ServiceMessage message{};
    message.operation = Operation::Connect;
    message.callback  = callback;
    message.context   = context;
    return PostMessage(message);
}

CHIP_ERROR MqttClient::Disconnect(MqttOperationCallback callback, void * context)
{
    VerifyOrReturnError(IsRunning(), CHIP_ERROR_INCORRECT_STATE);

    ServiceMessage message{};
    message.operation = Operation::Disconnect;
    message.callback  = callback;
    message.context   = context;
    return PostMessage(message);
}

CHIP_ERROR MqttClient::Subscribe(const char * topic, MqttQoS qos, MqttOperationCallback callback, void * context)
{
    VerifyOrReturnError(IsRunning(), CHIP_ERROR_INCORRECT_STATE);
    VerifyOrReturnError(topic != nullptr, CHIP_ERROR_INVALID_ARGUMENT);

    ServiceMessage message{};
    message.operation = Operation::Subscribe;
    message.callback  = callback;
    message.context   = context;
    message.topic     = topic;
    message.qos       = qos;
    return PostMessage(message);
}

CHIP_ERROR MqttClient::Subscribe(const char * topic, MqttOperationCallback callback, void * context)
{
    return Subscribe(topic, subQoS, callback, context);
}

CHIP_ERROR MqttClient::Unsubscribe(const char * topic, MqttOperationCallback callback, void * context)
{
    VerifyOrReturnError(IsRunning(), CHIP_ERROR_INCORRECT_STATE);
    VerifyOrReturnError(topic != nullptr, CHIP_ERROR_INVALID_ARGUMENT);

    ServiceMessage message{};
    message.operation = Operation::Unsubscribe;
    message.callback  = callback;
    message.context   = context;
    message.topic     = topic;
    return PostMessage(message);
}

CHIP_ERROR MqttClient::Publish(const char * topic, ByteSpan payload, MqttQoS qos, bool retained, MqttOperationCallback callback,
                               void * context)
{
    VerifyOrReturnError(IsRunning(), CHIP_ERROR_INCORRECT_STATE);
    VerifyOrReturnError(topic != nullptr, CHIP_ERROR_INVALID_ARGUMENT);

    ServiceMessage message{};
    message.operation = Operation::Publish;
    message.callback  = callback;
    message.context   = context;
    message.topic     = topic;
    message.payload   = payload;
    message.qos       = qos;
    message.retained  = retained;
    return PostMessage(message);
}

CHIP_ERROR MqttClient::Publish(const char * topic, ByteSpan payload, bool retained, MqttOperationCallback callback, void * context)
{
    return Publish(topic, payload, pubQoS, retained, callback, context);
}

CHIP_ERROR MqttClient::Yield(uint32_t timeoutMs, MqttOperationCallback callback, void * context)
{
    VerifyOrReturnError(IsRunning(), CHIP_ERROR_INCORRECT_STATE);

    ServiceMessage message{};
    message.operation      = Operation::Yield;
    message.callback       = callback;
    message.context        = context;
    message.yieldTimeoutMs = timeoutMs;
    return PostMessage(message);
}

void MqttClient::ProcessWork(const ServiceMessage & message)
{
    const MqttWorkFn fn = message.workFn;
    if (fn != nullptr)
    {
        fn(message.workData, message.workDataLen);
    }
}

CHIP_ERROR MqttClient::ScheduleWork(MqttWorkFn fn, const void * data, size_t len)
{
    VerifyOrReturnError(IsRunning(), CHIP_ERROR_INCORRECT_STATE);
    VerifyOrReturnError(fn != nullptr, CHIP_ERROR_INVALID_ARGUMENT);
    VerifyOrReturnError(len <= kWorkDataSize, CHIP_ERROR_BUFFER_TOO_SMALL);

    ServiceMessage message{};
    message.operation   = Operation::Work;
    message.workFn      = fn;
    message.workDataLen = len;
    if (len > 0 && data != nullptr)
    {
        memcpy(message.workData, data, len);
    }
    return PostMessage(message);
}

CHIP_ERROR MqttClient::LoadConfigFromStorage(MqttBroker & broker, MqttClientConfig & config)
{
    Provision::CustomStorage storage;
    CHIP_ERROR err = CHIP_NO_ERROR;
    size_t size    = 0;

    // load default values from compile time

#if defined(SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES) && (SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES)
    broker.clientPort = kMqttClientPort;

    size = strnlen(kMqttTlsHostname, sizeof(kMqttTlsHostname));
    memcpy(broker.tlsHostname, kMqttTlsHostname, size);
#endif // SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES

    // load default values from storage or fallback to compile time values

    uint8_t tlsEnabled = 1;
    err                = storage.Get(Provision::kMqttTlsEnabled, tlsEnabled);
#if defined(SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES) && (SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES)
    if (CHIP_ERROR_NOT_FOUND == err || CHIP_ERROR_UNKNOWN_RESOURCE_ID == err)
    {
        tlsEnabled = kMqttTlsEnabled ? 1 : 0;
        err        = CHIP_NO_ERROR;
    }
#endif // SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES
    VerifyOrReturnError(
        err == CHIP_NO_ERROR || err == CHIP_ERROR_NOT_FOUND || err == CHIP_ERROR_UNKNOWN_RESOURCE_ID, err,
        ChipLogError(DeviceLayer, "[MQTT] failed to load TLS enabled from storage: %" CHIP_ERROR_FORMAT, err.Format()));
    if (err == CHIP_NO_ERROR)
    {
        config.useTls = (tlsEnabled != 0);
    }

    err = storage.Get(Provision::kMqttClientId, reinterpret_cast<uint8_t *>(config.clientId), sizeof(config.clientId) - 1, size);
#if defined(SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES) && (SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES)
    if (CHIP_ERROR_NOT_FOUND == err || CHIP_ERROR_UNKNOWN_RESOURCE_ID == err)
    {
        size = strnlen(kMqttClientId, sizeof(kMqttClientId));
        memcpy(config.clientId, kMqttClientId, size);
        err = CHIP_NO_ERROR;
    }
#endif // SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES
    VerifyOrReturnError(
        err == CHIP_NO_ERROR || err == CHIP_ERROR_NOT_FOUND || err == CHIP_ERROR_UNKNOWN_RESOURCE_ID, err,
        ChipLogError(DeviceLayer, "[MQTT] failed to load client ID from storage: %" CHIP_ERROR_FORMAT, err.Format()));

    err = storage.Get(Provision::kMqttUsername, reinterpret_cast<uint8_t *>(config.username), sizeof(config.username) - 1, size);
#if defined(SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES) && (SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES)
    if (CHIP_ERROR_NOT_FOUND == err || CHIP_ERROR_UNKNOWN_RESOURCE_ID == err)
    {
        size = strnlen(kMqttUsername, sizeof(kMqttUsername));
        memcpy(config.username, kMqttUsername, size);
        err = CHIP_NO_ERROR;
    }
#endif // SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES
    VerifyOrReturnError(
        err == CHIP_NO_ERROR || err == CHIP_ERROR_NOT_FOUND || err == CHIP_ERROR_UNKNOWN_RESOURCE_ID, err,
        ChipLogError(DeviceLayer, "[MQTT] failed to load username from storage: %" CHIP_ERROR_FORMAT, err.Format()));

    err = storage.Get(Provision::kMqttPassword, reinterpret_cast<uint8_t *>(config.password), sizeof(config.password) - 1, size);
#if defined(SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES) && (SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES)
    if (CHIP_ERROR_NOT_FOUND == err || CHIP_ERROR_UNKNOWN_RESOURCE_ID == err)
    {
        size = strnlen(kMqttPassword, sizeof(kMqttPassword));
        memcpy(config.password, kMqttPassword, size);
        err = CHIP_NO_ERROR;
    }
#endif // SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES
    VerifyOrReturnError(
        err == CHIP_NO_ERROR || err == CHIP_ERROR_NOT_FOUND || err == CHIP_ERROR_UNKNOWN_RESOURCE_ID, err,
        ChipLogError(DeviceLayer, "[MQTT] failed to load password from storage: %" CHIP_ERROR_FORMAT, err.Format()));

    err = storage.Get(Provision::kMqttRootCa, config.tlsCaCert, sizeof(config.tlsCaCert) - 1, size);
#if defined(SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES) && (SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES)
    if (CHIP_ERROR_NOT_FOUND == err || CHIP_ERROR_UNKNOWN_RESOURCE_ID == err)
    {
        size = strnlen(kMqttTlsCaCertificate, sizeof(kMqttTlsCaCertificate));
        memcpy(config.tlsCaCert, kMqttTlsCaCertificate, size);
        err = CHIP_NO_ERROR;
    }
#endif // SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES
    VerifyOrReturnError(err == CHIP_NO_ERROR || err == CHIP_ERROR_NOT_FOUND || err == CHIP_ERROR_UNKNOWN_RESOURCE_ID, err,
                        ChipLogError(DeviceLayer, "[MQTT] failed to load root CA from storage: %" CHIP_ERROR_FORMAT, err.Format()));

    err = storage.Get(Provision::kMqttClientCert, config.clientCert, sizeof(config.clientCert) - 1, size);
#if defined(SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES) && (SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES)
    if (CHIP_ERROR_NOT_FOUND == err || CHIP_ERROR_UNKNOWN_RESOURCE_ID == err)
    {
        size = strnlen(kMqttTlsClientCertificate, sizeof(kMqttTlsClientCertificate));
        memcpy(config.clientCert, kMqttTlsClientCertificate, size);
        err = CHIP_NO_ERROR;
    }
#endif // SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES
    VerifyOrReturnError(
        err == CHIP_NO_ERROR || err == CHIP_ERROR_NOT_FOUND || err == CHIP_ERROR_UNKNOWN_RESOURCE_ID, err,
        ChipLogError(DeviceLayer, "[MQTT] failed to load client cert from storage: %" CHIP_ERROR_FORMAT, err.Format()));

    err = storage.Get(Provision::kMqttClientKey, config.clientKey, sizeof(config.clientKey) - 1, size);
#if defined(SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES) && (SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES)
    if (CHIP_ERROR_NOT_FOUND == err || CHIP_ERROR_UNKNOWN_RESOURCE_ID == err)
    {
        size = strnlen(kMqttTlsClientKey, sizeof(kMqttTlsClientKey));
        memcpy(config.clientKey, kMqttTlsClientKey, size);
        err = CHIP_NO_ERROR;
    }
#endif // SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES
    VerifyOrReturnError(
        err == CHIP_NO_ERROR || err == CHIP_ERROR_NOT_FOUND || err == CHIP_ERROR_UNKNOWN_RESOURCE_ID, err,
        ChipLogError(DeviceLayer, "[MQTT] failed to load client key from storage: %" CHIP_ERROR_FORMAT, err.Format()));

    err = storage.Get(Provision::kMqttServerAddress, reinterpret_cast<uint8_t *>(broker.brokerEndpoint),
                      sizeof(broker.brokerEndpoint) - 1, size);
#if defined(SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES) && (SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES)
    if (CHIP_ERROR_NOT_FOUND == err || CHIP_ERROR_UNKNOWN_RESOURCE_ID == err)
    {
        size = strnlen(kMqttBrokerEndpoint, sizeof(kMqttBrokerEndpoint));
        memcpy(broker.brokerEndpoint, kMqttBrokerEndpoint, size);
        err = CHIP_NO_ERROR;
    }
#endif // SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES
    VerifyOrReturnError(
        err == CHIP_NO_ERROR || err == CHIP_ERROR_NOT_FOUND || err == CHIP_ERROR_UNKNOWN_RESOURCE_ID, err,
        ChipLogError(DeviceLayer, "[MQTT] failed to load server address from storage: %" CHIP_ERROR_FORMAT, err.Format()));

    err = storage.Get(Provision::kMqttServerPort, broker.brokerPort);
#if defined(SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES) && (SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES)
    if (CHIP_ERROR_NOT_FOUND == err || CHIP_ERROR_UNKNOWN_RESOURCE_ID == err)
    {
        broker.brokerPort = kMqttBrokerPort;
        err               = CHIP_NO_ERROR;
    }
#endif // SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES
    VerifyOrReturnError(
        err == CHIP_NO_ERROR || err == CHIP_ERROR_NOT_FOUND || err == CHIP_ERROR_UNKNOWN_RESOURCE_ID, err,
        ChipLogError(DeviceLayer, "[MQTT] failed to load server port from storage: %" CHIP_ERROR_FORMAT, err.Format()));

    return CHIP_NO_ERROR;
}

} // namespace Silabs
} // namespace DeviceLayer
} // namespace chip
